/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  This program is free software: you can redistribute it and/or modify
*  it under the terms of the GNU General Public License as published by
*  the Free Software Foundation, either version 3 of the License, or
*  (at your option) any later version.
*
*  This program is distributed in the hope that it will be useful,
*  but WITHOUT ANY WARRANTY; without even the implied warranty of
*  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.See the
*  GNU General Public License for more details.
*
*  You should have received a copy of the GNU General Public License
*  along with this program.If not, see <http://www.gnu.org/licenses/>.
*/

// winsock2 must come before anything that drags in windows.h/winsock.h.
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Spawner/Limits.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mmsystem.h>

#include "V5Net.h"
#include <Spawner/FaultInject.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "winmm.lib")

namespace
{
	constexpr uint32_t Magic = 0x31354E43; // "CN51"
	// 2: the server checks the seat token against the hash the host registered.
	constexpr uint16_t ProtocolVersion = 2;

	constexpr uint8_t MsgHello = 0x01;
	constexpr uint8_t MsgUp = 0x02;
	constexpr uint8_t MsgBye = 0x03;
	constexpr uint8_t MsgRelay = 0x10;
	constexpr uint8_t MsgRelayHello = 0x11;
	constexpr uint8_t MsgWelcome = 0x81;
	constexpr uint8_t MsgDown = 0x82;
	constexpr uint8_t MsgRelayDeliver = 0x90;
	constexpr uint8_t MsgError = 0xA1;

	constexpr int MaxDatagram = 1200;
	constexpr int RelayHeaderSize = 4 + 1 + 4 + 1 + 1 + 8;   // magic,type,game,from,to,token
	constexpr int DeliverHeaderSize = 4 + 1 + 4 + 1;         // magic,type,game,from

	// ---------------------------------------------------------------- byte helpers

	struct Writer
	{
		uint8_t* p;
		int cap;
		int len = 0;

		bool Fits(int n) const { return len + n <= cap; }
		void U8(uint8_t v) { p[len++] = v; }
		void U16(uint16_t v) { memcpy(p + len, &v, 2); len += 2; }
		void U32(uint32_t v) { memcpy(p + len, &v, 4); len += 4; }
		void U64(uint64_t v) { memcpy(p + len, &v, 8); len += 8; }
		void Bytes(const void* b, int n) { memcpy(p + len, b, n); len += n; }
		void Header(uint8_t type) { U32(Magic); U8(type); }
	};

	struct Reader
	{
		const uint8_t* p;
		int len;
		int pos = 0;
		bool ok = true;

		bool Need(int n) { if (!ok || pos + n > len) { ok = false; return false; } return true; }
		uint8_t U8() { if (!Need(1)) return 0; return p[pos++]; }
		uint16_t U16() { if (!Need(2)) return 0; uint16_t v; memcpy(&v, p + pos, 2); pos += 2; return v; }
		uint32_t U32() { if (!Need(4)) return 0; uint32_t v; memcpy(&v, p + pos, 4); pos += 4; return v; }
		const uint8_t* Bytes(int n) { if (!Need(n)) return nullptr; auto r = p + pos; pos += n; return r; }
	};

	// ---------------------------------------------------------------- state

	std::mutex g_lock;
	std::atomic<bool> g_running { false };
	HANDLE g_thread = nullptr;
	SOCKET g_socket = INVALID_SOCKET;
	sockaddr_in g_server {};
	V5Net::Config g_config {};
	std::atomic<uintptr_t> g_relaySocket { 0 };

	// HELLO
	bool g_helloSet = false;
	uint8_t g_house = 0;
	uint32_t g_startFrame = 0;
	uint32_t g_scenarioCrc = 0;
	uint32_t g_contentKey = 0;
	uint16_t g_fps = 60;
	std::vector<std::pair<uint8_t, uint8_t>> g_slotHouses;
	std::string g_name;
	bool g_ready = false;

	V5Net::State g_state = V5Net::State::Connecting;
	std::string g_error;
	int g_baseFrame = 0;
	int g_serverFps = 0;

	// Downlink
	int g_closedThrough = -1;
	bool g_gotFirstDown = false;
	std::map<int, V5Net::Frame> g_frames;
	uint32_t g_highestDownSeq = 0;
	uint32_t g_downRecv = 0;
	uint32_t g_downLost = 0;
	uint32_t g_downDup = 0;
	uint32_t g_lastServerTime = 0;
	DWORD g_lastServerTimeAt = 0;
	DWORD g_lastDownAt = 0;
	int g_rttMs = -1;
	std::deque<V5Net::Ctrl> g_ctrls;
	std::deque<uint16_t> g_seenCtrlIds;

	// Uplink
	uint32_t g_upSeq = 0;
	uint32_t g_nextCmdSeq = 1;
	std::deque<std::pair<uint32_t, std::vector<uint8_t>>> g_unacked;
	uint32_t g_commandsQueued = 0;
	uint32_t g_commandsAcked = 0;
	std::deque<std::pair<int, uint32_t>> g_crcs;  // recent (frame, crc)
	int g_execFrame = 0;
	int g_behind = 0;
	int g_logicX10 = 0;
	int g_renderX10 = 0;
	uint8_t g_upFlags = 0;
	// While the unacknowledged commands don't fit one UP: the last one an earlier UP carried (0 otherwise),
	// when UPs last started again from the oldest, and when the sequencer last acknowledged one.
	constexpr uint8_t UpFlagContinuing = 0x08; // this UP's commands go on from an earlier UP's, not the oldest
	uint32_t g_upSentThrough = 0;
	DWORD g_upSentThroughSince = 0;
	DWORD g_cmdAckAt = 0;
	constexpr uint8_t UpFlagPanelOpenBit = 0x04; // V5Host UpFlagPanelOpen
	DWORD g_lastUpAt = 0;
	DWORD g_lastHelloAt = 0;
	DWORD g_lastRelayHelloAt = 0;
	uint32_t g_upSent = 0;
	uint32_t g_bytesUp = 0;
	uint32_t g_bytesDown = 0;
	uint32_t g_relaySent = 0;
	uint32_t g_relayRecv = 0;
	uint32_t g_anomalies = 0;

	std::deque<std::string> g_logLines;

	// Host-clocked games: datagrams that came in through Deliver.
	std::mutex g_inLock;
	std::deque<std::vector<uint8_t>> g_inbound;

	// The sequencer moved and hasn't answered this player's HELLO yet.
	bool g_rejoining = false;
	DWORD g_rejoinedFrom = 0;

	// For a takeover from a sequencer that went silent (see V5Net::TakeoverPoint). Every closed frame
	// taken, for a while after it is executed, so this player can give the successor the ones it lacks;
	// the history is complete after g_historyFrom.
	constexpr int HistoryFrames = 1800;
	std::map<int, V5Net::Frame> g_history;
	int g_historyFrom = -1;
	// This player's own orders in the closed frames taken.
	uint32_t g_ownClosed = 0;
	// Houses whose EXIT is in a closed frame taken (bit mask).
	uint32_t g_exitsSeen = 0;
	constexpr uint8_t ExitEventType = 0x13; // the engine's EXIT, packed alone: V5Host's ExitBlob
	// The most command bytes a host-clocked frame can hold (V5Host's FrameByteLimit: its datagram less
	// the term trailer and the room it keeps for the control block).
	constexpr int HostClockedFrameBytes = 1000 - 6 - 360;
	// Orders the sequencer has acknowledged but that are in no closed frame yet: a sequencer that dies
	// has them only in its memory.
	std::deque<std::pair<uint32_t, std::vector<uint8_t>>> g_ackedOpen;
	// A takeover is being agreed: no frames are taken meanwhile.
	bool g_takeoverFrozen = false;

	bool UsesOwnSocket()
	{
		return g_config.Send == nullptr;
	}

	int MaxDatagramSize()
	{
		return std::min(g_config.MaxDatagram, MaxDatagram);
	}

	void LogLine(const std::string& s)
	{
		if (g_logLines.size() < 500)
			g_logLines.push_back(s);
	}

	void LogF(const char* fmt, ...)
	{
		char buf[512];
		va_list args;
		va_start(args, fmt);
		vsnprintf(buf, sizeof(buf), fmt, args);
		va_end(args);
		LogLine(buf);
	}

	const char* StateName(V5Net::State s)
	{
		switch (s)
		{
		case V5Net::State::Connecting: return "connecting";
		case V5Net::State::Waiting: return "waiting";
		case V5Net::State::Running: return "running";
		case V5Net::State::Ended: return "ended";
		case V5Net::State::Failed: return "failed";
		}
		return "?";
	}

	void SetState(V5Net::State s)
	{
		if (s != g_state)
		{
			LogF("[V5] state %s -> %s", StateName(g_state), StateName(s));
			g_state = s;
		}
	}

	void SendRaw(const uint8_t* data, int len)
	{
		if (!UsesOwnSocket())
		{
			g_config.Send(data, len);
			g_bytesUp += len;
			return;
		}

		if (g_socket == INVALID_SOCKET)
			return;
		FaultInject::SendTo((uintptr_t)g_socket, reinterpret_cast<const char*>(data), len, 0, &g_server, sizeof(g_server), FaultInject::ServerKey);
		g_bytesUp += len;
	}

	// ---------------------------------------------------------------- builders (lock held)

	void SendHelloLocked()
	{
		uint8_t buf[MaxDatagram];
		Writer w { buf, sizeof(buf) };
		w.Header(MsgHello);
		w.U32(g_config.GameId);
		w.U8(g_config.Slot);
		w.U64(g_config.Token);
		w.U16(ProtocolVersion);
		w.U8(g_ready ? 1 : 0);
		w.U8(g_house);
		w.U32(g_startFrame);
		w.U32(g_scenarioCrc);
		w.U32(g_contentKey);
		w.U16(g_fps);
		const uint8_t n = (uint8_t)std::min<size_t>(g_slotHouses.size(), Limits::MaxPlayers);
		w.U8(n);
		for (uint8_t i = 0; i < n; ++i)
		{
			w.U8(g_slotHouses[i].first);
			w.U8(g_slotHouses[i].second);
		}
		const uint8_t nameLen = (uint8_t)std::min<size_t>(g_name.size(), 60);
		w.U8(nameLen);
		w.Bytes(g_name.data(), nameLen);
		SendRaw(buf, w.len);
		g_lastHelloAt = timeGetTime();
	}

	void SendUpLocked()
	{
		uint8_t buf[MaxDatagram];
		Writer w { buf, MaxDatagramSize() };
		const DWORD now = timeGetTime();

		w.Header(MsgUp);
		w.U32(g_config.GameId);
		w.U8(g_config.Slot);
		w.U64(g_config.Token);
		w.U32(++g_upSeq);
		w.U32((uint32_t)g_closedThrough);
		w.U32((uint32_t)g_execFrame);
		w.U32(now);
		w.U32(g_lastServerTime);
		w.U16((uint16_t)(g_lastServerTime ? std::min<DWORD>(65535, now - g_lastServerTimeAt) : 0));
		w.U32(g_downRecv);
		w.U32(g_downLost);
		w.U16((uint16_t)std::clamp(g_behind, 0, 65535));
		w.U16((uint16_t)std::clamp(g_logicX10, 0, 65535));
		w.U16((uint16_t)std::clamp(g_renderX10, 0, 65535));
		const int flagsAt = w.len;
		w.U8(g_upFlags);

		// Every unacknowledged command, oldest first, as many as fit. Leave room for CRCs.
		// When they don't all fit (many orders on a long round trip), repeating the oldest would give the
		// sequencer one datagram of new orders a round trip (fix59: 5 s delays on a 300 ms relay). Then each
		// UP goes on from the commands the earlier ones carried, flagged so the sequencer doesn't take the
		// gap a lost UP leaves for orders taken before, and starts again from the oldest if no command has
		// been acknowledged for a round trip and a half.
		const int crcRoom = 4 + 1 + 4 * 8;
		uint32_t first = g_unacked.empty() ? g_nextCmdSeq : g_unacked.front().first;
		int unackedBytes = 0;
		for (auto& [seq, blob] : g_unacked)
			unackedBytes += 2 + (int)blob.size();
		const bool overflow = g_unacked.size() > 255 || !w.Fits(4 + 1 + unackedBytes + crcRoom);
		bool continuing = false;
		if (overflow)
		{
			const DWORD rttMs = (DWORD)std::max(g_rttMs, 50);
			const DWORD progress = (int)(g_cmdAckAt - g_upSentThroughSince) > 0 ? g_cmdAckAt : g_upSentThroughSince;
			if (g_upSentThrough >= first && now - progress < rttMs * 3 / 2 + 50)
			{
				first = g_upSentThrough + 1;
				continuing = true;
			}
			else
			{
				g_upSentThroughSince = now;
			}
		}
		if (continuing)
			buf[flagsAt] = (uint8_t)(g_upFlags | UpFlagContinuing);
		w.U32(first);
		const int countAt = w.len;
		w.U8(0);
		uint8_t count = 0;
		for (auto& [seq, blob] : g_unacked)
		{
			if (seq < first)
				continue;
			if (count == 255 || !w.Fits(2 + (int)blob.size() + crcRoom))
				break;
			w.U16((uint16_t)blob.size());
			w.Bytes(blob.data(), (int)blob.size());
			++count;
		}
		buf[countAt] = count;
		if (!overflow)
			g_upSentThrough = 0;
		else if (count > 0)
			g_upSentThrough = first + count - 1;

		// Recent CRCs, repeated in every datagram so a lost one is covered by the next.
		if (!g_crcs.empty())
		{
			const size_t n = std::min<size_t>(g_crcs.size(), 8);
			auto it = g_crcs.end() - n;
			w.U32((uint32_t)it->first);
			w.U8((uint8_t)n);
			for (; it != g_crcs.end(); ++it)
				w.U32(it->second);
		}

		SendRaw(buf, w.len);
		g_lastUpAt = now;
		++g_upSent;
	}

	// ---------------------------------------------------------------- receive (lock held)

	void HandleWelcome(Reader& r)
	{
		const uint32_t gameId = r.U32();
		r.U8(); // slot
		const uint8_t state = r.U8();
		const uint8_t joined = r.U8();
		const uint8_t ready = r.U8();
		const uint8_t total = r.U8();
		const uint32_t base = r.U32();
		const uint16_t fps = r.U16();
		if (!r.ok || gameId != g_config.GameId || g_takeoverFrozen)
			return;

		if (g_rejoining)
		{
			g_rejoining = false;
			LogF("[V5] the new host answered after %lums", timeGetTime() - g_rejoinedFrom);
		}

		g_serverFps = fps;
		if (state == 1)
		{
			g_baseFrame = (int)base;
			if (g_state < V5Net::State::Running)
			{
				LogF("[V5] game running: base frame %u, %u/%u ready, %u fps", base, ready, total, fps);
				SetState(V5Net::State::Running);
			}
		}
		else if (state == 0)
		{
			if (g_state == V5Net::State::Connecting)
			{
				LogF("[V5] joined; %u/%u players connected, %u ready", joined, total, ready);
				SetState(V5Net::State::Waiting);
			}
		}
		else if (g_state < V5Net::State::Ended)
		{
			SetState(V5Net::State::Ended);
		}
	}

	void HandleDown(Reader& r, DWORD now)
	{
		const uint32_t gameId = r.U32();
		const uint32_t downSeq = r.U32();
		const int coverFrom = (int)r.U32();
		const int closedThrough = (int)r.U32();
		const uint32_t cmdAck = r.U32();
		const uint32_t echoClient = r.U32();
		const uint16_t echoHold = r.U16();
		const uint32_t serverTime = r.U32();
		const uint16_t fps = r.U16();
		const uint8_t flags = r.U8();
		if (!r.ok || gameId != g_config.GameId || g_takeoverFrozen)
			return;

		// Sequence accounting (copies share a sequence number).
		if (downSeq > g_highestDownSeq)
		{
			if (g_highestDownSeq != 0 && downSeq > g_highestDownSeq + 1)
				g_downLost += downSeq - g_highestDownSeq - 1;
			g_highestDownSeq = downSeq;
			++g_downRecv;
		}
		else
		{
			++g_downDup;
		}

		g_lastDownAt = now;
		g_lastServerTime = serverTime;
		g_lastServerTimeAt = now;
		g_serverFps = fps;

		if (echoClient != 0)
		{
			const int rtt = (int)(now - echoClient) - echoHold;
			if (rtt >= 0 && rtt < 5000)
				g_rttMs = g_rttMs < 0 ? rtt : (g_rttMs * 7 + rtt) / 8;
		}

		if (g_state < V5Net::State::Running)
			SetState(V5Net::State::Running);

		if (!g_gotFirstDown)
		{
			g_gotFirstDown = true;
			if (coverFrom > g_closedThrough)
				g_closedThrough = coverFrom;
			g_historyFrom = g_closedThrough;
			LogF("[V5] first DOWN: cover %d closed %d", coverFrom, closedThrough);
		}

		// Commands the server has assigned. Kept until a closed frame holds them.
		while (!g_unacked.empty() && g_unacked.front().first <= cmdAck)
		{
			g_ackedOpen.push_back(std::move(g_unacked.front()));
			g_unacked.pop_front();
			++g_commandsAcked;
			g_cmdAckAt = now;
		}

		const bool usable = coverFrom <= g_closedThrough;
		if (!usable)
		{
			if (++g_anomalies <= 20)
				LogF("[V5] DOWN #%u covers from %d but we hold through %d - ignored", downSeq, coverFrom, g_closedThrough);
		}

		const uint16_t frameCount = r.U16();
		for (uint16_t i = 0; i < frameCount && r.ok; ++i)
		{
			const int frame = (int)r.U32();
			const uint8_t blobs = r.U8();
			V5Net::Frame f { frame, {} };
			for (uint8_t b = 0; b < blobs && r.ok; ++b)
			{
				const uint8_t house = r.U8();
				const uint16_t len = r.U16();
				const uint8_t* data = r.Bytes(len);
				if (!r.ok)
					break;
				f.Blobs.push_back({ house, std::vector<uint8_t>(data, data + len) });
			}

			if (usable && r.ok && frame > g_closedThrough && frame <= closedThrough && g_history.emplace(frame, f).second)
			{
				for (auto& blob : f.Blobs)
				{
					g_ownClosed += blob.House == g_house ? 1 : 0;
					if (blob.Data.size() == 1 && blob.Data[0] == ExitEventType && blob.House < 32)
						g_exitsSeen |= 1u << blob.House;
				}
				g_frames.emplace(frame, std::move(f));
			}
		}

		if (r.ok && usable && closedThrough > g_closedThrough)
		{
			g_closedThrough = closedThrough;
			if (g_closedThrough - HistoryFrames > g_historyFrom)
			{
				g_historyFrom = g_closedThrough - HistoryFrames;
				g_history.erase(g_history.begin(), g_history.upper_bound(g_historyFrom));
			}
		}

		while (!g_ackedOpen.empty() && g_ackedOpen.front().first <= g_ownClosed)
			g_ackedOpen.pop_front();
		// Kept however many: dropping one would lose it in a takeover. Only said, as the count is
		// likely out of step with the stream.
		if (g_ackedOpen.size() > 1024 && (g_ackedOpen.size() & 1023) == 1 && ++g_anomalies <= 20)
			LogF("[V5] %u acknowledged orders not seen in a closed frame (own closed %u)", (unsigned)g_ackedOpen.size(), g_ownClosed);

		const uint8_t ctrlCount = r.U8();
		for (uint8_t i = 0; i < ctrlCount && r.ok; ++i)
		{
			const uint8_t type = r.U8();
			const uint16_t id = r.U16();
			const uint16_t len = r.U16();
			const uint8_t* data = r.Bytes(len);
			if (!r.ok)
				break;

			bool seen = false;
			for (auto s : g_seenCtrlIds)
			{
				if (s == id)
				{
					seen = true;
					break;
				}
			}
			if (seen)
				continue;

			g_seenCtrlIds.push_back(id);
			if (g_seenCtrlIds.size() > 512)
				g_seenCtrlIds.pop_front();

			if (g_ctrls.size() < 256)
				g_ctrls.push_back({ type, std::vector<uint8_t>(data, data + len) });
		}

		if ((flags & 1) && g_state == V5Net::State::Running)
			SetState(V5Net::State::Ended);
	}

	void HandleError(Reader& r)
	{
		const uint32_t gameId = r.U32();
		const uint8_t code = r.U8();
		const uint8_t n = r.U8();
		const uint8_t* text = r.Bytes(n);
		if (!r.ok || gameId != g_config.GameId)
			return;

		g_error.assign(reinterpret_cast<const char*>(text), n);
		LogF("[V5] server error %u: %s", code, g_error.c_str());

		// Before the game runs an error is fatal; afterwards it is only reported, unless the server
		// has removed this player (code 9) and won't send it any more frames.
		if (g_state < V5Net::State::Running)
			SetState(V5Net::State::Failed);
		else if (code == 9 && g_state == V5Net::State::Running)
			SetState(V5Net::State::Ended);
	}

	void HandleDatagram(const uint8_t* data, int len, DWORD now)
	{
		Reader r { data, len };
		if (r.U32() != Magic)
			return;

		g_bytesDown += len;
		const uint8_t type = r.U8();
		switch (type)
		{
		case MsgWelcome: HandleWelcome(r); break;
		case MsgDown: HandleDown(r, now); break;
		case MsgError: HandleError(r); break;
		default: break;
		}
	}

	void SendRelayHello()
	{
		const uintptr_t s = g_relaySocket.load();
		if (!s)
			return;

		uint8_t buf[32];
		Writer w { buf, sizeof(buf) };
		w.Header(MsgRelayHello);
		w.U32(g_config.GameId);
		w.U8(g_config.Slot);
		w.U64(g_config.Token);
		FaultInject::SendTo((uintptr_t)s, reinterpret_cast<const char*>(buf), w.len, 0, &g_server, sizeof(g_server), FaultInject::ServerKey);
	}

	// Everything of a session, so a transport started again in the same game (host-clocked, after a
	// desync's save was loaded) starts as the first did.
	void ResetState()
	{
		g_helloSet = false;
		g_house = 0;
		g_startFrame = 0;
		g_scenarioCrc = 0;
		g_contentKey = 0;
		g_fps = 60;
		g_slotHouses.clear();
		g_name.clear();
		g_ready = false;

		g_state = V5Net::State::Connecting;
		g_error.clear();
		g_baseFrame = 0;
		g_serverFps = 0;

		g_closedThrough = -1;
		g_gotFirstDown = false;
		g_frames.clear();
		g_highestDownSeq = 0;
		g_downRecv = 0;
		g_downLost = 0;
		g_downDup = 0;
		g_lastServerTime = 0;
		g_lastServerTimeAt = 0;
		g_lastDownAt = 0;
		g_rttMs = -1;
		g_ctrls.clear();
		g_seenCtrlIds.clear();

		g_upSeq = 0;
		g_nextCmdSeq = 1;
		g_unacked.clear();
		g_commandsQueued = 0;
		g_commandsAcked = 0;
		g_crcs.clear();
		g_execFrame = 0;
		g_behind = 0;
		g_logicX10 = 0;
		g_renderX10 = 0;
		g_upFlags = 0;
		g_upSentThrough = 0;
		g_upSentThroughSince = 0;
		g_cmdAckAt = 0;
		g_lastUpAt = 0;
		g_lastHelloAt = 0;
		g_upSent = 0;
		g_bytesUp = 0;
		g_bytesDown = 0;
		g_anomalies = 0;

		g_rejoining = false;
		g_rejoinedFrom = 0;

		g_history.clear();
		g_historyFrom = -1;
		g_ownClosed = 0;
		g_exitsSeen = 0;
		g_ackedOpen.clear();
		g_takeoverFrozen = false;
	}

	DWORD WINAPI NetThread(LPVOID)
	{
		uint8_t buf[2048];

		while (g_running.load())
		{
			int ready = 0;
			std::deque<std::vector<uint8_t>> inbound;
			if (UsesOwnSocket())
			{
				fd_set set;
				FD_ZERO(&set);
				FD_SET(g_socket, &set);
				timeval tv { 0, 2000 };
				ready = select(0, &set, nullptr, nullptr, &tv);
			}
			else
			{
				Sleep(1);
				std::lock_guard<std::mutex> in(g_inLock);
				inbound.swap(g_inbound);
			}

			const DWORD now = timeGetTime();
			std::lock_guard<std::mutex> lock(g_lock);

			for (auto& datagram : inbound)
				HandleDatagram(datagram.data(), (int)datagram.size(), now);

			if (ready > 0)
			{
				for (int i = 0; i < 64; ++i)
				{
					sockaddr_in from {};
					int fromLen = sizeof(from);
					const int n = recvfrom(g_socket, reinterpret_cast<char*>(buf), sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
					if (n <= 0)
						break;
					if (from.sin_addr.s_addr != g_server.sin_addr.s_addr || from.sin_port != g_server.sin_port)
						continue;
					HandleDatagram(buf, n, now);
				}
			}

			if (g_state == V5Net::State::Failed || g_state == V5Net::State::Ended)
				continue;

			if (g_helloSet && (g_state != V5Net::State::Running || g_rejoining) && now - g_lastHelloAt >= 200)
				SendHelloLocked();

			if (g_state == V5Net::State::Running && now - g_lastUpAt >= 16)
				SendUpLocked();

			if (now - g_lastRelayHelloAt >= 3000)
			{
				g_lastRelayHelloAt = now;
				SendRelayHello();
			}
		}

		return 0;
	}
}

bool V5Net::Start(const Config& config)
{
	if (g_running.load())
		return true;

	{
		std::lock_guard<std::mutex> lock(g_lock);
		ResetState();
	}

	if (config.Send != nullptr)
	{
		// Host-clocked: no socket; the game's connection carries the datagrams.
		g_config = config;
		{
			std::lock_guard<std::mutex> in(g_inLock);
			g_inbound.clear();
		}

		timeBeginPeriod(1);
		g_running = true;
		g_thread = CreateThread(nullptr, 0, NetThread, nullptr, 0, nullptr);
		if (g_thread)
			SetThreadPriority(g_thread, THREAD_PRIORITY_ABOVE_NORMAL);

		std::lock_guard<std::mutex> lock(g_lock);
		LogF("[V5] transport started: game %08X, host-clocked through the game's connection (%d-byte datagrams)",
			config.GameId, MaxDatagramSize());
		return g_thread != nullptr;
	}

	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
		return false;

	g_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (g_socket == INVALID_SOCKET)
		return false;

	sockaddr_in local {};
	local.sin_family = AF_INET;
	local.sin_addr.s_addr = INADDR_ANY;
	local.sin_port = 0;
	if (bind(g_socket, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0)
	{
		closesocket(g_socket);
		g_socket = INVALID_SOCKET;
		return false;
	}

	u_long nonBlocking = 1;
	ioctlsocket(g_socket, FIONBIO, &nonBlocking);

	int bufSize = 1 << 20;
	setsockopt(g_socket, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));

	g_config = config;
	g_server = {};
	g_server.sin_family = AF_INET;
	g_server.sin_addr.s_addr = config.ServerIp;
	g_server.sin_port = htons(config.ServerPort);

	timeBeginPeriod(1);

	g_running = true;
	g_thread = CreateThread(nullptr, 0, NetThread, nullptr, 0, nullptr);
	if (g_thread)
		SetThreadPriority(g_thread, THREAD_PRIORITY_ABOVE_NORMAL);

	std::lock_guard<std::mutex> lock(g_lock);
	LogF("[V5] transport started: game %08X slot %u server %u.%u.%u.%u:%u",
		config.GameId, config.Slot,
		config.ServerIp & 0xFF, (config.ServerIp >> 8) & 0xFF, (config.ServerIp >> 16) & 0xFF, (config.ServerIp >> 24) & 0xFF,
		config.ServerPort);
	return g_thread != nullptr;
}

void V5Net::Stop(uint8_t byeReason)
{
	if (!g_running.load())
		return;

	{
		std::lock_guard<std::mutex> lock(g_lock);
		uint8_t buf[32];
		Writer w { buf, sizeof(buf) };
		w.Header(MsgBye);
		w.U32(g_config.GameId);
		w.U8(g_config.Slot);
		w.U64(g_config.Token);
		w.U8(byeReason);
		for (int i = 0; i < 3; ++i)
			SendRaw(buf, w.len);
	}

	g_running = false;
	if (g_thread)
	{
		// The thread must be gone before a restart in the same game starts another (V5::AfterReload).
		if (WaitForSingleObject(g_thread, 5000) != WAIT_OBJECT_0)
			LogF("[V5] WARNING: the network thread didn't stop within 5 s");
		CloseHandle(g_thread);
		g_thread = nullptr;
	}

	if (g_socket != INVALID_SOCKET)
		closesocket(g_socket);
	g_socket = INVALID_SOCKET;
	timeEndPeriod(1);
}

bool V5Net::IsStarted()
{
	return g_running.load();
}

void V5Net::Deliver(const uint8_t* data, int len)
{
	if (!g_running.load() || len <= 0 || len > 2048)
		return;

	std::lock_guard<std::mutex> in(g_inLock);
	if (g_inbound.size() < 4096)
		g_inbound.emplace_back(data, data + len);
}

void V5Net::SetSlot(uint8_t slot)
{
	std::lock_guard<std::mutex> lock(g_lock);
	g_config.Slot = slot;
}

void V5Net::Rejoin(SendFn send)
{
	std::lock_guard<std::mutex> lock(g_lock);
	if (send)
		g_config.Send = send;
	g_rejoining = true;
	g_rejoinedFrom = timeGetTime();
	LogF("[V5] the sequencer moved; saying HELLO to the new host");
	if (g_helloSet)
		SendHelloLocked();
}

V5Net::TakeoverPoint V5Net::TakeoverFreeze()
{
	{
		// Whatever of the old sequencer's is still queued is for nobody now.
		std::lock_guard<std::mutex> in(g_inLock);
		g_inbound.clear();
	}

	std::lock_guard<std::mutex> lock(g_lock);
	g_takeoverFrozen = true;
	TakeoverPoint point;
	point.ClosedThrough = g_closedThrough;
	point.OwnClosed = g_ownClosed;
	point.ExitedHouses = g_exitsSeen;
	point.HistoryFrom = g_historyFrom;
	point.ServerFps = g_serverFps;
	LogF("[V5] takeover: no more frames taken; closed through %d, %u own orders closed, %u acknowledged in no closed frame, "
		"%u unacknowledged, history from %d", g_closedThrough, g_ownClosed, (unsigned)g_ackedOpen.size(),
		(unsigned)g_unacked.size(), g_historyFrom);
	return point;
}

void V5Net::TakeoverThaw()
{
	std::lock_guard<std::mutex> lock(g_lock);
	if (!g_takeoverFrozen)
		return;
	g_takeoverFrozen = false;
	LogF("[V5] takeover called off: taking frames again");
}

uint32_t V5Net::ExitedHouses()
{
	std::lock_guard<std::mutex> lock(g_lock);
	return g_exitsSeen;
}

void V5Net::RejoinAfterTakeover(SendFn send, bool fresh)
{
	std::lock_guard<std::mutex> lock(g_lock);
	g_takeoverFrozen = false;

	// In order: the acknowledged ones are older than any unacknowledged one.
	const size_t resent = g_ackedOpen.size();
	for (auto it = g_ackedOpen.rbegin(); it != g_ackedOpen.rend(); ++it)
		g_unacked.push_front(std::move(*it));
	g_ackedOpen.clear();
	g_upSentThrough = 0; // the next sequencer is sent the oldest first

	g_highestDownSeq = 0;
	g_lastServerTime = 0;
	g_lastServerTimeAt = 0;
	if (fresh)
		g_seenCtrlIds.clear();
	// The silence before the next sequencer is heard counts from now.
	g_lastDownAt = timeGetTime();

	if (send)
		g_config.Send = send;
	g_rejoining = true;
	g_rejoinedFrom = timeGetTime();
	LogF("[V5] following %s; %u acknowledged orders go out again, from #%u",
		fresh ? "the sequencer that took over" : "the old sequencer again", (unsigned)resent,
		g_unacked.empty() ? g_nextCmdSeq : g_unacked.front().first);
	if (g_helloSet)
		SendHelloLocked();
}

bool V5Net::GetClosedFrames(int after, int through, std::vector<Frame>& out)
{
	std::lock_guard<std::mutex> lock(g_lock);
	out.clear();
	if (after < g_historyFrom || through > g_closedThrough || through < after)
		return false;
	for (auto it = g_history.upper_bound(after); it != g_history.end() && it->first <= through; ++it)
		out.push_back(it->second);
	return true;
}

void V5Net::SetHello(uint8_t house, uint32_t startFrame, uint32_t scenarioCrc, uint32_t contentKey, uint16_t fps,
	const std::vector<std::pair<uint8_t, uint8_t>>& slotHouses, const std::string& name, bool ready)
{
	std::lock_guard<std::mutex> lock(g_lock);
	g_fps = fps;
	g_house = house;
	g_startFrame = startFrame;
	g_scenarioCrc = scenarioCrc;
	g_contentKey = contentKey;
	g_slotHouses = slotHouses;
	g_name = name;
	g_ready = ready;
	g_helloSet = true;
	SendHelloLocked();
}

V5Net::State V5Net::GetState()
{
	std::lock_guard<std::mutex> lock(g_lock);
	return g_state;
}

std::string V5Net::GetError()
{
	std::lock_guard<std::mutex> lock(g_lock);
	return g_error;
}

int V5Net::GetBaseFrame()
{
	std::lock_guard<std::mutex> lock(g_lock);
	return g_baseFrame;
}

int V5Net::ClosedThrough()
{
	std::lock_guard<std::mutex> lock(g_lock);
	return g_closedThrough;
}

bool V5Net::PopFrame(Frame& out)
{
	std::lock_guard<std::mutex> lock(g_lock);
	auto it = g_frames.begin();
	if (it == g_frames.end() || it->first > g_closedThrough)
		return false;
	out = std::move(it->second);
	g_frames.erase(it);
	return true;
}

bool V5Net::PopCtrl(Ctrl& out)
{
	std::lock_guard<std::mutex> lock(g_lock);
	if (g_ctrls.empty())
		return false;
	out = std::move(g_ctrls.front());
	g_ctrls.pop_front();
	return true;
}

void V5Net::QueueCommand(std::vector<uint8_t>&& blob)
{
	std::lock_guard<std::mutex> lock(g_lock);
	// Too big for a host-clocked frame: the sequencer would count it taken and drop it, and the count
	// of this player's orders in the stream would be one out. It isn't numbered at all.
	if (!UsesOwnSocket() && (int)blob.size() > HostClockedFrameBytes)
	{
		LogF("[V5] dropped a %u-byte order blob: too big for a frame", (unsigned)blob.size());
		return;
	}
	g_unacked.emplace_back(g_nextCmdSeq++, std::move(blob));
	++g_commandsQueued;
}

void V5Net::ReportCrc(int frame, uint32_t crc)
{
	std::lock_guard<std::mutex> lock(g_lock);
	if (!g_crcs.empty() && g_crcs.back().first + 1 != frame)
		g_crcs.clear(); // keep the window contiguous
	g_crcs.emplace_back(frame, crc);
	while (g_crcs.size() > 16)
		g_crcs.pop_front();
}

void V5Net::SetPanelOpen(bool open)
{
	if (open)
		g_upFlags |= UpFlagPanelOpenBit;
	else
		g_upFlags &= (uint8_t)~UpFlagPanelOpenBit;
}

void V5Net::SetPacing(int executedFrame, int behind, int logicMsX10, int renderMsX10, uint8_t flags)
{
	std::lock_guard<std::mutex> lock(g_lock);
	g_execFrame = executedFrame;
	g_behind = behind;
	g_logicX10 = logicMsX10;
	g_renderX10 = renderMsX10;
	// The panel-open bit is set apart (SetPanelOpen) and kept.
	g_upFlags = (uint8_t)((flags & ~UpFlagPanelOpenBit) | (g_upFlags & UpFlagPanelOpenBit));
}

void V5Net::FlushUp()
{
	std::lock_guard<std::mutex> lock(g_lock);
	if (g_state == State::Running)
		SendUpLocked();
}

V5Net::Stats V5Net::GetStats()
{
	std::lock_guard<std::mutex> lock(g_lock);
	Stats s;
	s.RttMs = g_rttMs;
	s.DownReceived = g_downRecv;
	s.DownLost = g_downLost;
	s.DownDuplicates = g_downDup;
	s.UpSent = g_upSent;
	s.CommandsQueued = g_commandsQueued;
	s.CommandsAcked = g_commandsAcked;
	s.Unacked = (uint32_t)g_unacked.size();
	s.ClosedThrough = g_closedThrough;
	s.ServerFps = g_serverFps;
	s.RelaySent = g_relaySent;
	s.RelayReceived = g_relayRecv;
	s.BytesUp = g_bytesUp;
	s.BytesDown = g_bytesDown;
	s.LastDownAgeMs = g_lastDownAt ? (int)(timeGetTime() - g_lastDownAt) : -1;
	return s;
}

void V5Net::SetRelaySocket(uintptr_t socket)
{
	g_relaySocket = socket;

	// Register the engine socket with the server straight away; until then chat and the
	// engine's load handshake have nowhere to go.
	std::lock_guard<std::mutex> lock(g_lock);
	g_lastRelayHelloAt = timeGetTime();
	SendRelayHello();
}

int V5Net::BuildRelayPacket(uint8_t toSlot, const char* payload, int length, char* out, int outSize)
{
	if (length < 0 || RelayHeaderSize + length > outSize)
		return -1;

	Writer w { reinterpret_cast<uint8_t*>(out), outSize };
	w.Header(MsgRelay);
	w.U32(g_config.GameId);
	w.U8(g_config.Slot);
	w.U8(toSlot);
	w.U64(g_config.Token);
	w.Bytes(payload, length);
	return w.len;
}

int V5Net::ParseRelayDeliver(char* buf, int length, uint8_t& fromSlot)
{
	if (length < DeliverHeaderSize)
		return -1;

	Reader r { reinterpret_cast<const uint8_t*>(buf), length };
	if (r.U32() != Magic || r.U8() != MsgRelayDeliver)
		return -1;
	if (r.U32() != g_config.GameId)
		return -1;
	fromSlot = r.U8();

	const int payload = length - DeliverHeaderSize;
	memmove(buf, buf + DeliverHeaderSize, payload);
	return payload;
}

void V5Net::NoteRelaySent()
{
	std::lock_guard<std::mutex> lock(g_lock);
	++g_relaySent;
}

void V5Net::NoteRelayReceived()
{
	std::lock_guard<std::mutex> lock(g_lock);
	++g_relayRecv;
}

uint32_t V5Net::ServerIp()
{
	return g_server.sin_addr.s_addr;
}

uint16_t V5Net::ServerPort()
{
	return g_server.sin_port;
}

bool V5Net::PopLogLine(std::string& out)
{
	std::lock_guard<std::mutex> lock(g_lock);
	if (g_logLines.empty())
		return false;
	out = std::move(g_logLines.front());
	g_logLines.pop_front();
	return true;
}
