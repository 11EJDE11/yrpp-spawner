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

// Ported from cncnet-server-rowtag Tunnels/V5 (TunnelV5.cs, V5Game.cs): what the server does for
// one running game, minus creating and registering games. The wire format is V5Protocol.cs's.

#include <Spawner/Limits.h>
#include "V5Host.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace
{
	using Clock = std::chrono::steady_clock;
	using Ms = std::chrono::milliseconds;

	constexpr uint32_t Magic = 0x31354E43; // "CN51"
	constexpr uint16_t ProtocolVersion = 2;

	constexpr uint8_t MsgHello = 0x01;
	constexpr uint8_t MsgUp = 0x02;
	constexpr uint8_t MsgBye = 0x03;
	constexpr uint8_t MsgHandoverState = 0x05; // host -> successor, in parts
	constexpr uint8_t MsgHandoverAck = 0x06;   // successor -> host
	constexpr uint8_t MsgWelcome = 0x81;
	constexpr uint8_t MsgDown = 0x82;
	constexpr uint8_t MsgError = 0xA1;

	constexpr uint8_t CtrlStatus = 1;
	constexpr uint8_t CtrlDesync = 2;
	constexpr uint8_t CtrlNotice = 3;
	constexpr uint8_t CtrlStartRefused = 4;
	constexpr uint8_t CtrlRemoved = 5;
	constexpr uint8_t CtrlRate = 6;
	constexpr uint8_t CtrlNewHost = 7; // payload: the new host's house
	constexpr uint8_t CtrlDesyncEnd = 8; // out of sync with no majority: the game ends

	constexpr uint8_t HelloFlagReady = 0x01;
	constexpr uint8_t UpFlagCatchingUp = 0x01;
	constexpr uint8_t UpFlagStalled = 0x02;
	constexpr uint8_t UpFlagPanelOpen = 0x04;
	constexpr uint8_t UpFlagContinuing = 0x08; // the UP's commands go on from an earlier UP's, not the oldest
	// However long a panel is open, the game master decides; past this the sequencer does.
	constexpr int DesyncPanelMaxSeconds = 900;

	constexpr uint8_t SlotOk = 1;
	constexpr uint8_t SlotUnstable = 2;
	constexpr uint8_t SlotDisconnected = 3;
	constexpr uint8_t SlotExited = 4;

	// The engine's EXIT event, packed: type 0x13 with an empty payload.
	const std::vector<uint8_t> ExitBlob { 0x13 };
	constexpr uint8_t ByeCrashed = 9; // a BYE's reason: the player's game crashed (V5::OnCrash)
	const std::vector<uint8_t> DestructBlob { 0x08 }; // EventType::Destruct: the house is destroyed (Flag_To_Die)

	// The server's defaults (ServiceOptions.cs TunnelV5Options).
	constexpr int MinCopies = 2;
	constexpr int MaxCopies = 3;
	constexpr int CopySpacingMs = 6;
	constexpr int DisconnectSeconds = 30;
	constexpr int MinFps = 15;
	// A game of more than 8 human players (Config::BigGame) doesn't slow below this for one slow
	// computer: that player's game runs behind instead (its own orders wait longer), and the others go
	// on at the speed the rest can keep. It is told after BehindNoticeSeconds and removed after
	// BehindRemoveSeconds. With 30 players there is nearly always one slow computer.
	constexpr int BigGameFloorFps = 45;
	constexpr int BehindNoticeSeconds = 20;
	constexpr int BehindRemoveSeconds = 60;
	// How long the clock stays stopped for the players' desync panels before the sequencer decides
	// by itself, as it did before there were panels.
	constexpr int DesyncPauseSeconds = 180;
	// The DESYNC entry of a pause says so in a trailer after the CRCs.
	constexpr uint8_t DesyncFlagPaused = 0x01;
	// Over a frame's reported cost (Process + drawing every frame) when picking the game speed.
	// At exactly the cost (the lockstep's 44 fps for a 22.7 ms frame) the slow PC kept a backlog of
	// a few frames for good, and its own orders waited 90-130 ms on a LAN; 4% under clears it for
	// about 2 fps (the earlier 7% gave it 24 ms).
	constexpr double CostMargin = 1.04;

	struct Writer
	{
		uint8_t* p;
		int cap;
		int len = 0;

		int Free() const { return cap - len; }
		void U8(uint8_t v) { p[len++] = v; }
		void U16(uint16_t v) { memcpy(p + len, &v, 2); len += 2; }
		void U32(uint32_t v) { memcpy(p + len, &v, 4); len += 4; }
		void Bytes(const void* b, int n) { memcpy(p + len, b, n); len += n; }
		void Header(uint8_t type) { U32(Magic); U8(type); }
		void PatchU16(int at, uint16_t v) { memcpy(p + at, &v, 2); }
		void PatchU32(int at, uint32_t v) { memcpy(p + at, &v, 4); }
	};

	struct Reader
	{
		const uint8_t* p;
		int len;
		int pos = 0;
		bool ok = true;

		int Remaining() const { return len - pos; }
		bool Need(int n) { if (!ok || pos + n > len) { ok = false; return false; } return true; }
		uint8_t U8() { if (!Need(1)) return 0; return p[pos++]; }
		uint16_t U16() { if (!Need(2)) return 0; uint16_t v; memcpy(&v, p + pos, 2); pos += 2; return v; }
		uint32_t U32() { if (!Need(4)) return 0; uint32_t v; memcpy(&v, p + pos, 4); pos += 4; return v; }
		uint64_t U64() { if (!Need(8)) return 0; uint64_t v; memcpy(&v, p + pos, 8); pos += 8; return v; }
		const uint8_t* Bytes(int n) { if (!Need(n)) return nullptr; auto r = p + pos; pos += n; return r; }
	};

	struct Slot
	{
		int House = -1;
		int Peer = -2;
		std::string Name;

		bool Joined = false;
		bool Ready = false;
		uint32_t StartFrame = 0;
		uint32_t ScenarioCrc = 0;
		uint32_t ContentKey = 0;
		int ReportedFps = 0;
		Clock::time_point LastHeard {};

		uint32_t NextCmdSeq = 1;
		std::vector<std::vector<uint8_t>> PendingBeforeStart;

		int RecvWatermark = -1;
		Clock::time_point RecvAdvancedAt {}; // RecvWatermark last moved on
		// While the frames it hasn't acknowledged don't fit one DOWN: the last frame earlier DOWNs
		// carried (-1 otherwise), and when DOWNs last started again from RecvWatermark.
		int SentThrough = -1;
		Clock::time_point SentThroughSince {};
		int ExecFrame = 0;
		uint32_t DownSeq = 0;
		int Copies = MinCopies;

		uint32_t LastUpSeq = 0;
		long long UpReceived = 0;
		long long UpLost = 0;

		uint32_t ClientDownRecv = 0;
		uint32_t ClientDownLost = 0;
		uint32_t WindowRecvBase = 0;
		uint32_t WindowLostBase = 0;

		int RttMs = -1;
		uint32_t LastClientTime = 0;
		Clock::time_point LastClientTimeAt {};

		int Behind = 0;
		int BehindSampled = 0;
		Clock::time_point BehindSampledAt {};
		int LogicX10 = 0;
		int RenderX10 = 0;
		uint8_t UpFlags = 0;
		Clock::time_point FarBehindSince {}; // AdaptRate's catch-up: far behind since then
		int CatchUpReports = 0;
		int StallReports = 0;
		long long CommandsAssigned = 0;
		long long CommandBytes = 0;
		int MaxCrcFrame = -1;

		bool Exited = false;
		std::string ExitReason;
		Clock::time_point FarewellUntil {};
		Clock::time_point RemovedToldAt {};
		bool UnstableNotified = false;
		bool DisconnectNotified = false;
		bool BehindNotified = false; // a big game's notice that this computer can't keep up
		// An UP of its echoed this sequencer's clock: it has had a DOWN from it (a takeover's hold).
		bool EchoSeen = false;

		bool Active() const { return Joined && !Exited; }
	};

	struct EventFrame
	{
		int Frame;
		std::vector<std::pair<uint8_t, std::vector<uint8_t>>> Blobs;
		int Bytes = 0;
	};

	struct Ctrl
	{
		uint16_t Id;
		uint8_t Type;
		std::vector<uint8_t> Payload;
		int SendsLeft;
	};

	struct Delayed
	{
		Clock::time_point Due;
		int Peer;
		std::vector<uint8_t> Data;
	};

	struct HeldCommand
	{
		Clock::time_point Due;
		std::vector<uint8_t> Blob;
		int House = -1;
	};

	enum class GameState { Waiting, Running, Ended };

	// ---------------------------------------------------------------- state

	std::mutex g_lock;
	std::atomic<bool> g_running { false };
	std::thread g_thread;
	V5Host::Config g_config;
	V5Host::SendFn g_send = nullptr;

	std::mutex g_inLock;
	std::deque<std::pair<int, std::vector<uint8_t>>> g_inbound;

	std::deque<std::string> g_logLines;

	Clock::time_point g_epoch;
	GameState g_state = GameState::Waiting;
	std::map<int, Slot> g_slots; // by house
	Clock::time_point g_firstHello {};

	int g_baseFrame = 0;
	int g_fps = 60;
	int g_nominalFps = 60;
	double g_currentFps = 60;
	int g_rateBaseFrame = 0;
	Clock::time_point g_rateBaseTime {};
	Clock::time_point g_lastRateChange {};
	Clock::time_point g_allCaughtUpSince {};
	// The last cut was for a player falling behind although its costs looked fine: climb back in steps.
	bool g_raiseInSteps = false;
	bool g_desyncEnded = false; // the game has been ended for a desync with no majority
	int g_closedThrough = -1;

	std::vector<EventFrame> g_eventFrames;
	long long g_totalBlobs = 0;

	std::map<int, std::map<int, uint32_t>> g_crcs; // frame -> house -> crc
	int g_lastComparedFrame = -1;
	int g_desyncCount = 0;
	int g_firstDesyncFrame = -1;

	// A desync every active player has reported: the clock is stopped until the host machine's
	// desync panel resolves it (V5Host::ResolveDesync*), or DesyncPauseSeconds pass.
	bool g_paused = false;
	uint8_t g_pauseId = 0;             // one more for each pause, so a client opens one panel per pause
	int g_pauseFrame = -1;             // the frame that went out of sync
	bool g_pauseLoadChosen = false;    // the players go back to a save: the clock stays stopped
	Clock::time_point g_pausedAt {};
	Clock::time_point g_lastPausedDown {};

	// Most of the other players aren't getting the frames (PauseWhenUnheard): the clock is stopped.
	bool g_unheard = false;
	Clock::time_point g_unheardSince {};
	constexpr int UnheardMs = 1000;
	std::vector<std::pair<uint32_t, uint32_t>> g_pauseGroups; // crc -> houses (bit mask) at the pause

	std::vector<Ctrl> g_ctrls;
	uint16_t g_nextCtrlId = 1;
	Clock::time_point g_lastStatus {};
	Clock::time_point g_lastSummary {};

	std::vector<Delayed> g_delayed;
	std::vector<HeldCommand> g_held;

	// The house on each connection, once the game thread has told; until then HELLOs wait.
	bool g_peerHousesKnown = false;
	int g_peerHouses[Limits::MaxPeers];

	// Which sequencer this is: 1 for the first host, and one more for each successor offered the game.
	// Everything a sequencer sends its clients carries it, and they follow the highest, so a successor
	// the host gave up on but that started anyway can't share the clients with the one that took over.
	std::atomic<uint32_t> g_term { 1 };

	// Handing over, on the host: the clock is stopped and nothing more is assigned.
	bool g_frozen = false;
	int g_successor = -1;            // house
	int g_successorPeer = -2;
	std::vector<std::vector<uint8_t>> g_handoverParts;
	std::vector<uint8_t> g_handoverSnapshot;
	uint32_t g_handoverTerm = 0;             // the term the current successor is offered
	Clock::time_point g_lastPartsSent {};    // the start of the current round of parts
	size_t g_partCursor = 0;                 // the next part of the round to send
	Clock::time_point g_successorSince {};
	std::vector<int> g_triedSuccessors;      // houses that didn't take over in time
	bool g_moving = false;                   // handing over while this player plays on (BeginMove)
	Clock::time_point g_lastFrozenDown {};
	bool g_handoverAcked = false;
	Clock::time_point g_handoverAckedAt {};

	// Taken over from a sequencer that went silent: no frame closes until g_holdQuorum players (this
	// machine's included) have had a DOWN from this one. A player locked to it can't be part of another
	// successor's quorum, so at most one successor goes on. With no quorum in time it gives up.
	constexpr int TakeoverHoldSeconds = 8;
	bool g_takeoverHold = false;
	int g_holdQuorum = 1;
	Clock::time_point g_holdSince {};

	// Taking over, on the successor, before it runs: the parts so far.
	std::mutex g_resumeLock;
	std::map<int, std::vector<uint8_t>> g_resumeParts;
	int g_resumeTotal = -1;
	int g_resumeFrom = -2;
	uint32_t g_resumeTerm = 0;

	// ---------------------------------------------------------------- helpers

	void LogLine(const std::string& s)
	{
		if (g_logLines.size() < 1000)
			g_logLines.push_back(s);
	}

	void LogF(const char* fmt, ...)
	{
		char buf[512];
		va_list args;
		va_start(args, fmt);
		vsnprintf(buf, sizeof(buf), fmt, args);
		va_end(args);
		LogLine(std::string("[V5Host] ") + buf);
	}

	uint32_t NowMs()
	{
		return (uint32_t)std::chrono::duration_cast<Ms>(Clock::now() - g_epoch).count();
	}

	double Seconds(Clock::duration d)
	{
		return std::chrono::duration<double>(d).count();
	}

	Clock::time_point Due(int frame)
	{
		const auto period = std::chrono::duration<double>(1.0 / g_currentFps);
		return g_rateBaseTime + std::chrono::duration_cast<Clock::duration>(period * (frame - g_rateBaseFrame));
	}

	void SetRate(double fps)
	{
		const int next = g_closedThrough + 1;
		const auto anchor = Due(next);
		g_rateBaseFrame = next;
		g_rateBaseTime = anchor;
		g_currentFps = fps;
	}

	void Send(int peer, const uint8_t* data, int len)
	{
		if (g_send)
			g_send(peer, data, len);
	}

	void AddCtrl(uint8_t type, std::vector<uint8_t> payload, int sends = 40)
	{
		// Handing over: the successor numbers its entries from the one after the new host's, which the
		// snapshot kept for it; any other entry now would take that number.
		if (g_frozen && type != CtrlNewHost)
			return;

		g_ctrls.push_back({ g_nextCtrlId++, type, std::move(payload), sends });
		if (g_nextCtrlId == 0)
			g_nextCtrlId = 1;
	}

	void AddNotice(const std::string& text)
	{
		LogF("NOTICE %s", text.c_str());
		const std::string clipped = text.size() > 200 ? text.substr(0, 200) : text;
		AddCtrl(CtrlNotice, std::vector<uint8_t>(clipped.begin(), clipped.end()));
	}

	// The most command bytes one frame can hold: a DOWN can't split a frame, and must still have
	// room for its header and the control block.
	int FrameByteLimit()
	{
		return g_config.MaxDatagram - 360;
	}

	int Assign(uint8_t house, std::vector<uint8_t> blob)
	{
		// The open frame, or a later one if it is full: a blob spills into the next frame rather
		// than making one too big to send. Frames stay in the order the blobs arrived.
		int open = g_closedThrough + 1;
		if (!g_eventFrames.empty() && g_eventFrames.back().Frame >= open)
		{
			open = g_eventFrames.back().Frame;
			if (g_eventFrames.back().Bytes + 3 + (int)blob.size() > FrameByteLimit())
				++open;
		}

		if (g_eventFrames.empty() || g_eventFrames.back().Frame != open)
			g_eventFrames.push_back({ open, {}, 0 });

		auto& frame = g_eventFrames.back();
		frame.Bytes += 3 + (int)blob.size();
		frame.Blobs.emplace_back(house, std::move(blob));
		++g_totalBlobs;
		return open;
	}

	size_t FirstEventFrameAfter(int after);

	// What the frames after `after`, through the last closed one, take in a DOWN.
	int UnackedBytes(int after)
	{
		int bytes = 0;
		for (size_t i = FirstEventFrameAfter(after); i < g_eventFrames.size() && g_eventFrames[i].Frame <= g_closedThrough; ++i)
			bytes += 5 + g_eventFrames[i].Bytes;
		return bytes;
	}

	size_t FirstEventFrameAfter(int after)
	{
		size_t lo = 0, hi = g_eventFrames.size();
		while (lo < hi)
		{
			const size_t mid = (lo + hi) / 2;
			if (g_eventFrames[mid].Frame <= after)
				lo = mid + 1;
			else
				hi = mid;
		}
		return lo;
	}

	Slot* SlotOfPeer(int peer)
	{
		for (auto& [house, slot] : g_slots)
		{
			if (slot.Peer == peer)
				return &slot;
		}
		return nullptr;
	}

	// The host's own commands wait as long as the best-placed other player's take to arrive and
	// come back: hosting gives no edge over the others, and no player far away makes it worse.
	int HostDelayMs()
	{
		if (g_config.HostDelayMs >= 0)
			return g_config.HostDelayMs;

		int best = -1;
		for (auto& [house, slot] : g_slots)
		{
			if (slot.Peer != V5Host::LocalPeer && slot.Active() && slot.RttMs >= 0 && (best < 0 || slot.RttMs < best))
				best = slot.RttMs;
		}
		return best < 0 ? 0 : std::min(500, best);
	}

	// How long a player's commands wait before they are given a frame. Normally only the host's,
	// as long as the best other player's round trip (its orders would otherwise always arrive first).
	// With EqualDelay, everyone waits EqualDelayPercent of the way from their own round trip to the
	// farthest player's: 100 = all as long as the farthest, 50 = halfway (the user, 2026-11-29: four
	// players at ~75 ms shouldn't all play at one far player's ~350; vpn19).
	int HoldMs(const Slot& slot)
	{
		const bool local = slot.Peer == V5Host::LocalPeer;
		if (!g_config.EqualDelay)
			return local ? HostDelayMs() : 0;
		int farthest = 0;
		for (auto& [house, s] : g_slots)
		{
			if (s.Peer != V5Host::LocalPeer && s.Active() && s.RttMs > farthest)
				farthest = s.RttMs;
		}
		// The host's own orders count as having the best other player's round trip, as without
		// EqualDelay: counted from 0, halfway put it ~30 ms ahead of the near players (half21: host 177,
		// the other near ones 205-209).
		const int own = local ? HostDelayMs() : std::max(0, slot.RttMs);
		const int gap = std::clamp(std::min(farthest, 500) - own, 0, 500);
		const int hold = gap * std::clamp(g_config.EqualDelayPercent, 0, 100) / 100;
		return local ? own + hold : hold;
	}

	// ---------------------------------------------------------------- send

	void SendWelcome(const Slot& slot)
	{
		uint8_t buf[64];
		Writer w { buf, sizeof(buf) };
		w.Header(MsgWelcome);
		w.U32(g_config.GameId);
		w.U8((uint8_t)slot.House);
		w.U8((uint8_t)g_state);
		uint8_t joined = 0, ready = 0;
		for (auto& [house, s] : g_slots)
		{
			joined += s.Joined ? 1 : 0;
			ready += s.Ready ? 1 : 0;
		}
		w.U8(joined);
		w.U8(ready);
		w.U8((uint8_t)g_config.ExpectedPlayers);
		w.U32((uint32_t)g_baseFrame);
		w.U16((uint16_t)g_fps);
		Send(slot.Peer, buf, w.len);
	}

	void SendError(int peer, uint8_t code, const char* message)
	{
		uint8_t buf[300];
		Writer w { buf, sizeof(buf) };
		w.Header(MsgError);
		w.U32(g_config.GameId);
		w.U8(code);
		const uint8_t n = (uint8_t)std::min<size_t>(strlen(message), 255);
		w.U8(n);
		w.Bytes(message, n);
		Send(peer, buf, w.len);
	}

	void SendDown(Slot& slot)
	{
		std::vector<uint8_t> buf(g_config.MaxDatagram);
		Writer w { buf.data(), (int)buf.size() };
		w.Header(MsgDown);
		w.U32(g_config.GameId);
		w.U32(++slot.DownSeq);
		const int coverAt = w.len;
		w.U32(0); // coverFrom, patched below
		const int closedAt = w.len;
		w.U32(0); // closedThrough, patched below
		w.U32(slot.NextCmdSeq - 1);

		// Echo the client's clock for its RTT measurement.
		uint32_t holdMs = 0;
		if (slot.LastClientTimeAt != Clock::time_point {})
			holdMs = (uint32_t)std::min<long long>(65535, std::chrono::duration_cast<Ms>(Clock::now() - slot.LastClientTimeAt).count());
		w.U32(slot.LastClientTime);
		w.U16((uint16_t)holdMs);
		w.U32(NowMs());
		w.U16((uint16_t)std::lround(g_currentFps));
		w.U8(g_state == GameState::Ended ? 1 : 0);

		// Frames: everything the client has not acknowledged, oldest first. Room is kept for the
		// control block so a burst of commands can never crowd out a notice.
		int ctrlBytes = 0;
		for (auto& c : g_ctrls)
			ctrlBytes += 5 + (int)c.Payload.size();
		const int ctrlReserve = std::min(300, ctrlBytes);

		// Everything the client hasn't acknowledged, when it fits: each DOWN repeats it, so any one that
		// arrives fills a gap. When it doesn't (a long round trip and many orders), repeating the oldest
		// frames would give the client one datagram of new frames a round trip (tun53: 5 players through a
		// 280 ms relay stalled a round trip at a time, nearly every DOWN a duplicate, until the host went
		// silent). Then each DOWN carries on from what the earlier ones carried, and starts again from the
		// acknowledged frame if that hasn't moved for a round trip and a half (a DOWN and its copies lost).
		int coverFrom = slot.RecvWatermark;
		const bool overflow = UnackedBytes(slot.RecvWatermark) > w.Free() - 2 - ctrlReserve - 2;
		if (overflow)
		{
			const auto now = Clock::now();
			const int rttMs = std::max(slot.RttMs, 50);
			const auto progress = std::max(slot.RecvAdvancedAt, slot.SentThroughSince);
			if (slot.SentThrough > slot.RecvWatermark && now - progress < Ms(rttMs * 3 / 2 + 50))
				coverFrom = slot.SentThrough;
			else
				slot.SentThroughSince = now;
		}
		w.PatchU32(coverAt, (uint32_t)coverFrom);

		const int countAt = w.len;
		w.U16(0);
		uint16_t frames = 0;
		int closedThrough = g_closedThrough;
		for (size_t i = FirstEventFrameAfter(coverFrom); i < g_eventFrames.size(); ++i)
		{
			const auto& f = g_eventFrames[i];
			if (f.Frame > g_closedThrough)
				break;

			const int need = 5 + f.Bytes;
			if (w.Free() - ctrlReserve - 1 < need)
			{
				// Out of room: only claim the frames before this one.
				closedThrough = f.Frame - 1;
				break;
			}

			w.U32((uint32_t)f.Frame);
			w.U8((uint8_t)f.Blobs.size());
			for (auto& [house, blob] : f.Blobs)
			{
				w.U8(house);
				w.U16((uint16_t)blob.size());
				w.Bytes(blob.data(), (int)blob.size());
			}
			++frames;
		}
		w.PatchU16(countAt, frames);
		w.PatchU32(closedAt, (uint32_t)closedThrough);
		slot.SentThrough = overflow ? closedThrough : -1;

		const int ctrlCountAt = w.len;
		w.U8(0);
		uint8_t ctrls = 0;
		for (auto& c : g_ctrls)
		{
			if (w.Free() < 5 + (int)c.Payload.size())
				break;
			w.U8(c.Type);
			w.U16(c.Id);
			w.U16((uint16_t)c.Payload.size());
			w.Bytes(c.Payload.data(), (int)c.Payload.size());
			++ctrls;
		}
		buf[ctrlCountAt] = ctrls;

		Send(slot.Peer, buf.data(), w.len);

		// The host's own client needs no copies: it is on this machine.
		if (slot.Peer != V5Host::LocalPeer)
		{
			for (int i = 1; i < slot.Copies; ++i)
				g_delayed.push_back({ Clock::now() + Ms(i * CopySpacingMs), slot.Peer, std::vector<uint8_t>(buf.begin(), buf.begin() + w.len) });
		}
	}

	// ---------------------------------------------------------------- start / exit

	// destroy: the player didn't leave by itself (lost, crashed, never loaded). In the lockstep the
	// engine removes such a player with a REMOVEPLAYER, which destroys its house (Flag_To_Die), so the
	// others can win; an EXIT alone only drops its connection and leaves the house standing. A DESTRUCT
	// from the house before its EXIT does the same here. A player that leaves by itself has already
	// sent whatever its own quitting sends.
	void ExitSlot(Slot& slot, const std::string& reason, bool announce, bool destroy = false)
	{
		if (slot.Exited)
			return;

		slot.Exited = true;
		slot.ExitReason = reason;

		if (g_state == GameState::Running && slot.House >= 0)
		{
			if (destroy)
				Assign((uint8_t)slot.House, DestructBlob);
			const int frame = Assign((uint8_t)slot.House, ExitBlob);
			LogF("EXIT injected for house %d at frame %d: %s", slot.House, frame, reason.c_str());
		}

		if (announce)
			AddNotice(slot.Name + " " + reason);
	}

	void EndGame(const char* reason)
	{
		if (g_state == GameState::Ended)
			return;

		g_state = GameState::Ended;
		LogF("END at frame %d: %s (blobs %lld, desyncs %d)", g_closedThrough, reason, g_totalBlobs, g_desyncCount);
	}

	template <typename Get>
	std::string Mismatch(const std::vector<Slot*>& slots, Get get, const char* what)
	{
		std::map<uint32_t, std::vector<Slot*>> groups;
		for (auto* s : slots)
			groups[get(*s)].push_back(s);
		if (groups.size() <= 1)
			return {};

		const auto largest = std::max_element(groups.begin(), groups.end(),
			[](auto& a, auto& b) { return a.second.size() < b.second.size(); });
		std::string odd;
		for (auto& [value, members] : groups)
		{
			if (&members == &largest->second)
				continue;
			for (auto* s : members)
				odd += (odd.empty() ? "" : ", ") + s->Name;
		}
		return std::string(what) + " mismatch: " + odd + " differ from the others";
	}

	void TryStart(bool force)
	{
		std::vector<Slot*> joined;
		for (auto& [house, slot] : g_slots)
		{
			if (slot.Joined && slot.Ready)
				joined.push_back(&slot);
		}

		const bool allReady = (int)joined.size() >= g_config.ExpectedPlayers;
		if ((!allReady && !force) || joined.empty())
			return;

		// Everyone must run the same scenario with the same rules.
		std::string mismatch = Mismatch(joined, [](const Slot& s) { return s.ScenarioCrc; }, "scenario");
		if (mismatch.empty())
			mismatch = Mismatch(joined, [](const Slot& s) { return s.ContentKey; }, "game files");
		if (mismatch.empty())
			mismatch = Mismatch(joined, [](const Slot& s) { return s.StartFrame; }, "start frame");
		if (mismatch.empty())
			mismatch = Mismatch(joined, [](const Slot& s) { return (uint32_t)s.ReportedFps; }, "game speed");

		if (!mismatch.empty())
		{
			LogF("START REFUSED: %s", mismatch.c_str());
			AddCtrl(CtrlStartRefused, std::vector<uint8_t>(mismatch.begin(), mismatch.end()), 1000);
			EndGame(("start refused: " + mismatch).c_str());
			for (int i = 0; i < 5; ++i)
			{
				for (auto* s : joined)
					SendDown(*s);
			}
			return;
		}

		// The game's own frame rate is the clock rate; it is sync-critical in the game, so every
		// player reports the same one.
		const int fps = joined[0]->ReportedFps;
		if (fps >= 10 && fps <= 60)
		{
			g_fps = fps;
			g_nominalFps = fps;
			g_currentFps = fps;
		}

		g_baseFrame = (int)joined[0]->StartFrame;
		g_closedThrough = g_baseFrame - 1;
		g_rateBaseFrame = g_baseFrame;
		g_rateBaseTime = Clock::now() + Ms(50);
		// Started ahead of a switch from the lockstep (SmoothSwitch): the clock reaches the start frame
		// when this machine's game does, not now, so nobody has to wait for it there.
		if (g_config.LocalFrame)
		{
			const int ahead = g_baseFrame - g_config.LocalFrame();
			if (ahead > 0 && ahead < 600)
				g_rateBaseTime = Clock::now() + Ms((int)(ahead * 1000.0 / g_currentFps));
			LogF("START ahead of the switch: %d frames to go", ahead);
		}
		g_state = GameState::Running;

		for (auto& [house, slot] : g_slots)
		{
			slot.RecvWatermark = g_baseFrame - 1;
			slot.RecvAdvancedAt = Clock::now();
			for (auto& blob : slot.PendingBeforeStart)
				Assign((uint8_t)slot.House, std::move(blob));
			slot.PendingBeforeStart.clear();
		}

		LogF("START base frame %d, %d/%d players, %d fps", g_baseFrame, (int)joined.size(), g_config.ExpectedPlayers, g_fps);

		for (auto& [house, slot] : g_slots)
		{
			if (!slot.Joined || !slot.Ready)
				ExitSlot(slot, "did not load in time", true, true);
		}

		// Switching mid-game, a player that never said HELLO is still in the lockstep, stuck: its house
		// leaves everyone's game as it would had it said HELLO and left, rather than stay in it idle.
		if (g_baseFrame > 0 && g_peerHousesKnown)
		{
			for (int peer = 0; peer < Limits::MaxPeers; ++peer)
			{
				const int house = g_peerHouses[peer];
				if (house < 0 || g_slots.count(house))
					continue;

				Slot& slot = g_slots[house];
				slot.House = house;
				slot.Peer = peer;
				slot.Name = "house " + std::to_string(house);
				LogF("House %d (peer %d) never joined the switch", house, peer);
				ExitSlot(slot, "did not join in time", true, true);
			}
		}

		for (auto* s : joined)
			SendWelcome(*s);
	}

	// ---------------------------------------------------------------- receive

	void HandleHello(int peer, Reader& r)
	{
		const uint32_t gameId = r.U32();
		r.U8();  // slot: the host goes by house
		r.U64(); // token: the host goes by the connection a datagram came on
		const uint16_t version = r.U16();
		const uint8_t flags = r.U8();
		const uint8_t house = r.U8();
		const uint32_t startFrame = r.U32();
		const uint32_t scenarioCrc = r.U32();
		const uint32_t contentKey = r.U32();
		const uint16_t fps = r.U16();
		const uint8_t mapCount = r.U8();
		for (int i = 0; i < mapCount && r.ok; ++i)
		{
			r.U8();
			r.U8();
		}
		const uint8_t nameLen = r.U8();
		const uint8_t* name = r.Bytes(nameLen);
		if (!r.ok || gameId != g_config.GameId)
			return;

		if (version != ProtocolVersion)
		{
			SendError(peer, 1, "Protocol version mismatch");
			return;
		}

		if (g_state == GameState::Ended)
		{
			SendError(peer, 6, "Game has ended");
			return;
		}

		// A peer speaks only for the house on its own connection. Until the game thread has said which
		// that is, no answer: the client says HELLO again.
		if (peer != V5Host::LocalPeer)
		{
			if (!g_peerHousesKnown)
				return;
			if (peer < 0 || peer >= Limits::MaxPeers || g_peerHouses[peer] != house)
			{
				LogF("Refused a HELLO for house %d from peer %d, whose house is %d", house, peer,
					peer >= 0 && peer < Limits::MaxPeers ? g_peerHouses[peer] : -1);
				SendError(peer, 8, "Wrong house for this connection");
				return;
			}
		}

		const auto now = Clock::now();
		if (g_firstHello == Clock::time_point {})
			g_firstHello = now;

		auto it = g_slots.find(house);
		if (it == g_slots.end())
		{
			if (g_state == GameState::Running)
			{
				SendError(peer, 7, "Game already started");
				LogF("Refused a late HELLO for house %d from peer %d", house, peer);
				return;
			}
			it = g_slots.emplace(house, Slot {}).first;
			it->second.House = house;
		}

		Slot& slot = it->second;
		const bool firstJoin = !slot.Joined;
		slot.Peer = peer;
		slot.LastHeard = now;
		slot.Joined = true;
		slot.StartFrame = startFrame;
		slot.ScenarioCrc = scenarioCrc;
		slot.ContentKey = contentKey;
		slot.ReportedFps = fps;
		slot.Name.assign(reinterpret_cast<const char*>(name), nameLen);

		const bool wasReady = slot.Ready;
		slot.Ready = (flags & HelloFlagReady) != 0;

		if (firstJoin)
			LogF("HELLO house %d '%s' from peer %d", house, slot.Name.c_str(), peer);
		if (slot.Ready && !wasReady)
			LogF("READY house %d startFrame=%u scenarioCrc=%08X contentKey=%08X fps=%u", house, startFrame, scenarioCrc, contentKey, fps);

		SendWelcome(slot);

		if (g_state == GameState::Waiting)
			TryStart(false);
	}

	void HandleUp(int peer, Reader& r)
	{
		const uint32_t gameId = r.U32();
		r.U8();
		r.U64();
		const uint32_t upSeq = r.U32();
		const int recvWatermark = (int)r.U32();
		const int execFrame = (int)r.U32();
		const uint32_t clientTime = r.U32();
		const uint32_t echoServerTime = r.U32();
		const uint16_t echoHold = r.U16();
		const uint32_t downRecv = r.U32();
		const uint32_t downLost = r.U32();
		const uint16_t behind = r.U16();
		const uint16_t logicX10 = r.U16();
		const uint16_t renderX10 = r.U16();
		const uint8_t flags = r.U8();
		if (!r.ok || gameId != g_config.GameId)
			return;

		Slot* pSlot = SlotOfPeer(peer);
		if (!pSlot || !pSlot->Joined)
			return;

		const auto now = Clock::now();
		if (pSlot->Exited)
		{
			// A player removed while it couldn't be heard is heard again: it is told, so that it
			// leaves instead of waiting for frames that won't come.
			// Not in a takeover's hold: a player left out for being late may still be let in.
			if (peer != V5Host::LocalPeer && !g_takeoverHold && now - pSlot->RemovedToldAt >= std::chrono::seconds(1))
			{
				pSlot->RemovedToldAt = now;
				SendError(peer, 9, ("Removed from the game: " + pSlot->ExitReason).c_str());
			}
			return;
		}

		Slot& slot = *pSlot;
		slot.LastHeard = now;
		if (slot.DisconnectNotified || slot.UnstableNotified)
		{
			AddNotice(slot.Name + " reconnected");
			slot.DisconnectNotified = false;
			slot.UnstableNotified = false;
		}

		if (slot.UpReceived > 0 && upSeq > slot.LastUpSeq + 1)
			slot.UpLost += upSeq - slot.LastUpSeq - 1;
		if (upSeq > slot.LastUpSeq)
			slot.LastUpSeq = upSeq;
		++slot.UpReceived;

		if (recvWatermark > slot.RecvWatermark)
		{
			slot.RecvWatermark = std::min(recvWatermark, g_closedThrough);
			slot.RecvAdvancedAt = now;
		}
		slot.ExecFrame = execFrame;
		slot.Behind = behind;
		slot.LogicX10 = logicX10;
		slot.RenderX10 = renderX10;
		slot.UpFlags = flags;
		if (flags & UpFlagCatchingUp)
			++slot.CatchUpReports;
		if (flags & UpFlagStalled)
			++slot.StallReports;
		slot.ClientDownRecv = downRecv;
		slot.ClientDownLost = downLost;
		slot.LastClientTime = clientTime;
		slot.LastClientTimeAt = now;

		if (echoServerTime != 0)
		{
			slot.EchoSeen = true;
			const long long rtt = (long long)(NowMs() - echoServerTime) - echoHold;
			if (rtt >= 0 && rtt < 5000)
				slot.RttMs = slot.RttMs < 0 ? (int)rtt : (int)((slot.RttMs * 7 + rtt) / 8);
		}

		// Handing over: the successor takes the commands from here on, and the clients send them
		// again until it has them.
		if (g_frozen)
			return;

		// Commands: every unacknowledged blob, oldest first.
		const uint32_t firstSeq = r.U32();
		const uint8_t count = r.U8();
		// The client's oldest order it hasn't had acknowledged is past the next this sequencer expects:
		// the ones between were acknowledged by a sequencer before it, and the client doesn't have them
		// any more. Waiting for them would take nothing from it ever again.
		// (Not when the UP goes on from an earlier one: a gap there is a lost UP, sent again in a moment.)
		if (r.ok && firstSeq > slot.NextCmdSeq && !(flags & UpFlagContinuing))
		{
			LogF("House %d's orders go on from #%u, not #%u: the ones between were taken before", slot.House, firstSeq, slot.NextCmdSeq);
			slot.NextCmdSeq = firstSeq;
		}
		for (int i = 0; i < count && r.ok; ++i)
		{
			const uint16_t len = r.U16();
			const uint8_t* bytes = r.Bytes(len);
			if (!r.ok)
				break;

			const uint32_t seq = firstSeq + (uint32_t)i;
			if (seq != slot.NextCmdSeq)
				continue;

			++slot.NextCmdSeq;

			// More than a frame can hold would hold up every frame after it. The clients never send one
			// (V5Net::QueueCommand drops them before they are numbered): one here is counted as taken but is
			// in no frame, which a crash takeover's order count would then be one out on.
			if (len > FrameByteLimit())
			{
				LogF("Dropped a %u-byte command blob from house %d: too big for a frame", len, slot.House);
				continue;
			}
			std::vector<uint8_t> blob(bytes, bytes + len);
			slot.CommandBytes += len;

			if (g_state != GameState::Running)
			{
				slot.PendingBeforeStart.push_back(std::move(blob));
			}
			else if (const int hold = HoldMs(slot); hold > 0)
			{
				// The delay follows the others' round trips; an order is still never let go before
				// the one this player gave ahead of it.
				auto due = now + Ms(hold);
				for (auto it = g_held.rbegin(); it != g_held.rend(); ++it)
				{
					if (it->House == slot.House)
					{
						if (due < it->Due)
							due = it->Due;
						break;
					}
				}
				g_held.push_back({ due, std::move(blob), slot.House });
			}
			else
			{
				Assign((uint8_t)slot.House, std::move(blob));
				++slot.CommandsAssigned;
			}
		}

		// CRCs for executed frames.
		if (r.ok && r.Remaining() >= 5)
		{
			const int fromFrame = (int)r.U32();
			const uint8_t crcCount = r.U8();
			for (int i = 0; i < crcCount && r.ok; ++i)
			{
				const uint32_t crc = r.U32();
				if (!r.ok)
					break;
				const int f = fromFrame + i;
				if (f <= g_lastComparedFrame)
					continue;
				g_crcs[f][slot.House] = crc;
				slot.MaxCrcFrame = std::max(slot.MaxCrcFrame, f);
			}
		}
	}

	void HandleBye(int peer, Reader& r)
	{
		r.U32();
		r.U8();
		r.U64();
		const uint8_t reason = r.U8();
		if (!r.ok)
			return;

		Slot* pSlot = SlotOfPeer(peer);
		if (!pSlot || pSlot->Exited)
			return;

		LogF("BYE house %d reason %u", pSlot->House, reason);
		ExitSlot(*pSlot, reason == ByeCrashed ? "crashed" : reason == 0 ? "left the game" : "left the game (reason " + std::to_string(reason) + ")",
			true, reason == ByeCrashed);
	}

	void HandleDatagram(int peer, const uint8_t* data, int len)
	{
		Reader r { data, len };
		if (r.U32() != Magic)
			return;

		switch (r.U8())
		{
		case MsgHello: HandleHello(peer, r); break;
		case MsgUp: HandleUp(peer, r); break;
		case MsgBye: HandleBye(peer, r); break;

		case MsgHandoverAck:
		{
			r.U32();
			const uint32_t term = r.U32();
			// Only the successor offered the game now; a late ack from one given up on doesn't count.
			if (r.ok && g_frozen && peer == g_successorPeer && term == g_handoverTerm && !g_handoverAcked)
			{
				g_handoverAcked = true;
				g_handoverAckedAt = Clock::now();
				LogF("HANDOVER: house %d has taken over (term %u); telling everyone", g_successor, term);
				AddCtrl(CtrlNewHost, { (uint8_t)g_successor, (uint8_t)term, (uint8_t)(term >> 8),
					(uint8_t)(term >> 16), (uint8_t)(term >> 24) }, 300);
			}
			break;
		}

		case MsgHandoverState:
		{
			// A part sent again after this sequencer started from them: the ack was lost. Only for the
			// handover it started from.
			r.U32();
			const uint32_t term = r.U32();
			if (!r.ok || term != g_term.load())
				break;

			uint8_t ack[16];
			Writer w { ack, sizeof(ack) };
			w.Header(MsgHandoverAck);
			w.U32(g_config.GameId);
			w.U32(term);
			Send(peer, ack, w.len);
			break;
		}

		default: break;
		}
	}

	// ---------------------------------------------------------------- housekeeping

	void CompareCrcs()
	{
		std::vector<Slot*> active;
		for (auto& [house, slot] : g_slots)
		{
			if (slot.Active())
				active.push_back(&slot);
		}

		if (active.size() < 2)
		{
			g_crcs.clear();
			return;
		}

		int upTo = INT32_MAX;
		for (auto* s : active)
			upTo = std::min(upTo, s->MaxCrcFrame);

		for (int f = g_lastComparedFrame + 1; f <= upTo; ++f)
		{
			auto it = g_crcs.find(f);
			if (it == g_crcs.end())
				continue;

			std::vector<std::pair<int, uint32_t>> reported;
			for (auto& [house, crc] : it->second)
			{
				auto s = g_slots.find(house);
				if (s != g_slots.end() && s->second.Active())
					reported.emplace_back(house, crc);
			}
			g_crcs.erase(it);

			if (reported.size() < 2)
				continue;

			bool same = true;
			for (auto& [house, crc] : reported)
				same &= crc == reported[0].second;
			if (same)
				continue;

			++g_desyncCount;
			if (g_firstDesyncFrame < 0)
				g_firstDesyncFrame = f;

			std::map<uint32_t, std::vector<int>> groups;
			for (auto& [house, crc] : reported)
				groups[crc].push_back(house);

			if (g_desyncCount <= 5 || g_desyncCount % 600 == 0)
			{
				std::string detail;
				for (auto& [crc, houses] : groups)
				{
					char part[32];
					snprintf(part, sizeof(part), "%s%08X:", detail.empty() ? "" : "; ", crc);
					detail += part;
					for (int h : houses)
						detail += " " + g_slots[h].Name;
				}
				LogF("DESYNC at frame %d (#%d): %s", f, g_desyncCount, detail.c_str());
			}

			if (g_desyncCount <= 3 || g_desyncCount % 600 == 0)
			{
				std::vector<uint8_t> payload(4 + 1 + reported.size() * 5);
				Writer w { payload.data(), (int)payload.size() };
				w.U32((uint32_t)f);
				w.U8((uint8_t)reported.size());
				for (auto& [house, crc] : reported)
				{
					w.U8((uint8_t)house);
					w.U32(crc);
				}
				AddCtrl(CtrlDesync, std::move(payload));
			}

			// Who is in the minority is decided on a frame everyone reported: with one CRC lost a
			// 3-player desync would look like one with no majority. A game out of sync stays out of
			// sync, so the next whole frame decides.
			if (reported.size() < active.size() || g_paused || g_desyncEnded)
				continue;

			// Every player's desync panel decides what happens, as in the lockstep: the clock stops
			// here, and the players are told in a DESYNC entry that says so, with the houses whose
			// game goes on in the stream. Those are the largest group that agrees; with no single
			// largest, the one this machine's player is in if it is one of them (the others carry on
			// alone, as in the lockstep), or else the one with the lowest house.
			const Slot* pLocal = SlotOfPeer(V5Host::LocalPeer);
			const int localHouse = pLocal ? pLocal->House : -1;
			size_t best = 0;
			for (auto& [crc, houses] : groups)
				best = std::max(best, houses.size());
			const std::vector<int>* pSurvivors = nullptr;
			int tied = 0;
			for (auto& [crc, houses] : groups)
				tied += houses.size() == best ? 1 : 0;
			for (auto& [crc, houses] : groups)
			{
				if (houses.size() != best)
					continue;
				const bool hasLocal = std::find(houses.begin(), houses.end(), localHouse) != houses.end();
				if (tied == 1 || hasLocal)
				{
					pSurvivors = &houses;
					break;
				}
				if (!pSurvivors || *std::min_element(houses.begin(), houses.end()) < *std::min_element(pSurvivors->begin(), pSurvivors->end()))
					pSurvivors = &houses;
			}

			uint32_t survivors = 0;
			for (int h : *pSurvivors)
				survivors |= h >= 0 && h < 32 ? 1u << h : 0;

			g_pauseGroups.clear();
			for (auto& [crc, houses] : groups)
			{
				uint32_t mask = 0;
				for (int h : houses)
					mask |= h >= 0 && h < 32 ? 1u << h : 0;
				g_pauseGroups.emplace_back(crc, mask);
			}

			g_paused = true;
			g_pauseLoadChosen = false;
			g_pauseFrame = f;
			g_pausedAt = Clock::now();
			if (++g_pauseId == 0)
				g_pauseId = 1;
			LogF("PAUSE at frame %d (closed through %d, pause %u): out of sync, waiting for the players' desync panels; "
				"the houses %08X go on", f, g_closedThrough, g_pauseId, survivors);

			std::vector<uint8_t> payload(4 + 1 + reported.size() * 5 + 1 + 1 + 4 + 1 + 4);
			Writer w { payload.data(), (int)payload.size() };
			w.U32((uint32_t)f);
			w.U8((uint8_t)reported.size());
			for (auto& [house, crc] : reported)
			{
				w.U8((uint8_t)house);
				w.U32(crc);
			}
			w.U8(DesyncFlagPaused);
			w.U8(g_pauseId);
			w.U32(survivors);
			w.U8(localHouse >= 0 ? (uint8_t)localHouse : 0xFF);
			w.U32((uint32_t)g_closedThrough);
			AddCtrl(CtrlDesync, std::move(payload), 240);

			// The frames after it are compared once the pause is over, among the players still in.
			break;
		}

		// Frames after a pause's are compared once it is over.
		if (g_paused && g_pauseFrame <= upTo)
			upTo = g_pauseFrame;
		if (upTo > g_lastComparedFrame)
			g_lastComparedFrame = upTo;

		if (g_crcs.size() > 4000)
		{
			const int cutoff = g_closedThrough - 2000;
			g_crcs.erase(g_crcs.begin(), g_crcs.lower_bound(cutoff));
		}
	}

	bool BigGame()
	{
		return g_config.BigGame;
	}

	// The lowest speed the clock goes to: in a big game, 45 fps (or the game's own speed if lower).
	double FloorFps()
	{
		return BigGame() ? std::min<double>(BigGameFloorFps, g_nominalFps) : (double)MinFps;
	}

	double SlotFps(const Slot& s);

	// In a big game, a computer that can't keep up even at the floor: it runs behind on its own, and
	// neither sets the speed nor holds it down.
	bool LagsAlone(const Slot& s)
	{
		const double own = SlotFps(s);
		return BigGame() && own > 0 && own < FloorFps();
	}

	// The game speed every player's computer can keep up with, from what each reports a frame
	// costs it (logic + drawing, the engine's Process figure). The lockstep slows the game to the
	// slowest player's Process before anyone falls behind; this does the same. 0 = no reports yet.
	double SustainableFps(Slot** limiting)
	{
		double best = 0;
		for (auto& [house, s] : g_slots)
		{
			if (!s.Active() || s.DisconnectNotified || s.LogicX10 + s.RenderX10 <= 0 || LagsAlone(s))
				continue;
			const double cost = (s.LogicX10 + s.RenderX10) / 10.0;
			const double fps = 1000.0 / (cost * CostMargin);
			if (best == 0 || fps < best)
			{
				best = fps;
				*limiting = &s;
			}
		}
		return best == 0 ? 0 : std::clamp(std::floor(best), FloorFps(), (double)g_nominalFps);
	}

	// What this player's computer alone could keep up with, from its reported costs; 0 = no reports.
	double SlotFps(const Slot& s)
	{
		const double cost = (s.LogicX10 + s.RenderX10) / 10.0;
		return cost > 0 ? 1000.0 / (cost * CostMargin) : 0;
	}

	// Behind, with a computer fast enough to clear it by itself at this speed (it skips drawing to
	// catch up): a network gap left it behind, not its speed, and the game needn't wait for it. In a
	// chaos test one player or another was always catching up after an outage, and the game stayed
	// at the catch-up speed for a minute after the slow computer had sped up.
	bool CatchesUpAlone(const Slot& s, double fps)
	{
		const double own = SlotFps(s);
		return own > 0 && own >= fps * 1.25;
	}

	void ChangeRate(double fps, double next, Clock::time_point now, const std::string& why, bool notice)
	{
		SetRate(next);
		g_lastRateChange = now;
		g_allCaughtUpSince = {};
		LogF("RATE %.0f -> %.0f fps: %s", fps, next, why.c_str());
		if (notice)
			AddNotice(next < fps ? "Game speed lowered to " + std::to_string((int)next) + " fps - " + why
				: "Game speed raised to " + std::to_string((int)next) + " fps");
		const uint16_t rate = (uint16_t)next;
		AddCtrl(CtrlRate, { (uint8_t)(rate & 0xFF), (uint8_t)(rate >> 8) });
	}

	// Slows the clock when a player's computer can't keep up, and speeds it back up: ahead of
	// time from the frame costs players report, and, as a safety net, when a client's "behind"
	// keeps growing anyway (only a too-slow machine makes it grow; a network problem starves it).
	void AdaptRate(Clock::time_point now)
	{
		const double fps = g_currentFps;

		// A big game runs on without a computer that can't keep up at the floor: tell everyone when it
		// is well behind, and remove it when it is a minute behind (its orders would come that late).
		// Not this machine's own player (the sequencer would remove itself), and not a fast computer
		// behind after a network gap, which catches up by itself.
		if (BigGame() && fps > 0)
		{
			for (auto& [house, s] : g_slots)
			{
				if (!s.Active() || s.DisconnectNotified || s.Peer == V5Host::LocalPeer || CatchesUpAlone(s, fps)
					|| now - s.LastHeard > std::chrono::seconds(2))
					continue;

				const double seconds = s.Behind / fps;
				if (seconds >= BehindRemoveSeconds)
				{
					LogF("House %d is %.0f s behind - removing", s.House, seconds);
					ExitSlot(s, "was removed: their computer couldn't keep up", true, true);
				}
				else if (seconds >= BehindNoticeSeconds && !s.BehindNotified)
				{
					s.BehindNotified = true;
					LogF("House %d is %.0f s behind", s.House, seconds);
					AddNotice(s.Name + "'s computer can't keep up - " + std::to_string((int)seconds) + " s behind");
				}
				else if (seconds < 5 && s.BehindNotified)
				{
					s.BehindNotified = false;
					AddNotice(s.Name + " has caught up");
				}
			}
		}
		Slot* struggling = nullptr;
		bool allCaughtUp = true;

		for (auto& [house, s] : g_slots)
		{
			if (!s.Active() || s.DisconnectNotified)
				continue;

			const bool alone = CatchesUpAlone(s, fps) || LagsAlone(s);
			if (s.Behind > 4 && !alone)
				allCaughtUp = false;

			if (s.BehindSampledAt == Clock::time_point {} || now - s.BehindSampledAt >= std::chrono::seconds(3))
			{
				// A backlog that grows on a fast computer is frames arriving in a burst after a gap.
				const bool growing = s.BehindSampledAt != Clock::time_point {} && s.Behind - s.BehindSampled > fps / 4;
				const bool large = s.Behind > std::max(10.0, fps / 6);
				if (growing && large && !alone && (!struggling || s.Behind > struggling->Behind))
					struggling = &s;

				s.BehindSampled = s.Behind;
				s.BehindSampledAt = now;
			}
		}

		if (!allCaughtUp)
			g_allCaughtUpSince = {};
		else if (g_allCaughtUpSince == Clock::time_point {})
			g_allCaughtUpSince = now;

		Slot* limiting = nullptr;
		const double target = SustainableFps(&limiting);
		const auto sinceChange = now - g_lastRateChange;

		// Someone's frames cost more than the clock allows: slow down now, before they fall behind.
		if (target > 0 && target <= fps - 2 && sinceChange >= std::chrono::seconds(2))
		{
			char why[160];
			sprintf_s(why, "%s's computer takes %.1f ms a frame", limiting->Name.c_str(),
				(limiting->LogicX10 + limiting->RenderX10) / 10.0);
			ChangeRate(fps, target, now, why, fps - target >= 5);
			g_raiseInSteps = false;
			return;
		}

		// Someone is far behind (a slow start, a hitch): at the rate they can just keep, the backlog
		// would take ages to clear and every order waits that long. Run a clear step under their
		// pace until they're caught up; the raise below brings it back.
		Slot* farBehind = nullptr;
		for (auto& [house, s] : g_slots)
		{
			// Persistently: a burst of frames after a network hitch puts a client briefly behind and
			// clears within a second; that mustn't slow the game for everyone.
			const double far = std::max(8.0, fps / 4);
			if (!s.Active() || s.DisconnectNotified || s.Behind <= far || CatchesUpAlone(s, fps) || LagsAlone(s))
			{
				s.FarBehindSince = {};
				continue;
			}
			if (s.FarBehindSince == Clock::time_point {})
				s.FarBehindSince = now;
			if (now - s.FarBehindSince >= std::chrono::milliseconds(2000)
				&& (!farBehind || s.Behind > farBehind->Behind))
				farBehind = &s;
		}
		if (farBehind && target > 0 && sinceChange >= std::chrono::seconds(2))
		{
			const double catchUp = std::max<double>(FloorFps(), std::floor(target * 0.8));
			if (fps > catchUp + 1)
			{
				char why[160];
				sprintf_s(why, "letting %s's computer catch up (%d frames behind)", farBehind->Name.c_str(), farBehind->Behind);
				ChangeRate(fps, catchUp, now, why, false);
				return;
			}
		}

		if (sinceChange < std::chrono::seconds(3))
			return;

		if (struggling && fps > FloorFps())
		{
			double next = std::max<double>(FloorFps(), std::floor(fps * 0.85));
			if (target > 0)
				next = std::min(next, target);
			char why[160];
			sprintf_s(why, "%s's computer is %d frames behind and falling further back", struggling->Name.c_str(), struggling->Behind);
			ChangeRate(fps, next, now, why, true);
			g_raiseInSteps = true;
			return;
		}

		// Back up once everyone has kept up for a while and the costs allow it - by a clear margin:
		// a cost that wavers by a millisecond would otherwise flip the rate up and down every few
		// seconds (lowering takes 2 fps under, raising 3 over). With every player's costs known, a
		// frame costs the same at any speed, so it goes straight to what they allow; it used to
		// climb 10% every 10 s, a minute at half speed after one slow figure. Without them, in steps.
		const double ceiling = target <= 0 || target >= g_nominalFps ? (double)g_nominalFps : target - 1;
		const bool costsKnown = target > 0 && !g_raiseInSteps;
		if (fps < ceiling && (ceiling - fps >= 2 || ceiling >= g_nominalFps) && g_allCaughtUpSince != Clock::time_point {}
			&& now - g_allCaughtUpSince >= std::chrono::seconds(costsKnown ? 3 : 10))
		{
			const double next = costsKnown ? ceiling : std::min(ceiling, std::ceil(fps * 1.1));
			ChangeRate(fps, next, now, "everyone keeps up", next >= g_nominalFps);
			g_allCaughtUpSince = now;
			if (next >= ceiling)
				g_raiseInSteps = false;
		}
	}

	void AdaptCopies()
	{
		for (auto& [house, s] : g_slots)
		{
			const uint32_t recv = s.ClientDownRecv - s.WindowRecvBase;
			const uint32_t lost = s.ClientDownLost - s.WindowLostBase;
			if (recv + lost < 200)
				continue;

			s.WindowRecvBase = s.ClientDownRecv;
			s.WindowLostBase = s.ClientDownLost;

			const double loss = lost / (double)(recv + lost);
			const int copies = loss < 0.03 ? MinCopies : MaxCopies;
			if (copies != s.Copies)
			{
				LogF("House %d downlink loss %.1f%% -> %d copies", s.House, loss * 100, copies);
				s.Copies = copies;
			}
		}
	}

	std::vector<uint8_t> BuildStatus(Clock::time_point now)
	{
		std::vector<uint8_t> buf(1 + g_slots.size() * 10);
		Writer w { buf.data(), (int)buf.size() };
		w.U8((uint8_t)g_slots.size());
		for (auto& [house, s] : g_slots)
		{
			const uint8_t state = s.Exited ? SlotExited
				: s.DisconnectNotified ? SlotDisconnected
				: s.UnstableNotified ? SlotUnstable
				: SlotOk;
			const long long silentMs = s.LastHeard == Clock::time_point {} ? 0
				: std::chrono::duration_cast<Ms>(now - s.LastHeard).count();
			w.U8((uint8_t)s.House);
			w.U8((uint8_t)s.House);
			w.U8(state);
			w.U16((uint16_t)std::clamp(s.RttMs, 0, 65535));
			w.U16((uint16_t)std::clamp(s.Behind, 0, 65535));
			w.U16((uint16_t)std::clamp<long long>(silentMs, 0, 65535));
			w.U8((uint8_t)s.Copies);
		}
		return buf;
	}

	void WriteSummary(bool final)
	{
		LogF("%s closed=%d blobs=%lld eventFrames=%d desyncs=%d firstDesync=%d fps=%.0f hostDelay=%dms",
			final ? "FINAL" : "SUMMARY", g_closedThrough, g_totalBlobs, (int)g_eventFrames.size(), g_desyncCount,
			g_firstDesyncFrame, g_currentFps, HostDelayMs());

		for (auto& [house, s] : g_slots)
		{
			const double upLoss = s.UpReceived + s.UpLost == 0 ? 0 : 100.0 * s.UpLost / (s.UpReceived + s.UpLost);
			const double downLoss = s.ClientDownRecv + s.ClientDownLost == 0 ? 0
				: 100.0 * s.ClientDownLost / (s.ClientDownRecv + s.ClientDownLost);
			LogF("  house %d '%s' peer=%d joined=%d exited=%d rtt=%dms upLoss=%.2f%% downLoss=%.2f%% copies=%d exec=%d "
				"recv=%d behind=%d cmds=%lld catchup=%d stalls=%d", house, s.Name.c_str(), s.Peer, s.Joined, s.Exited,
				s.RttMs, upLoss, downLoss, s.Copies, s.ExecFrame, s.RecvWatermark, s.Behind, s.CommandsAssigned,
				s.CatchUpReports, s.StallReports);
		}
	}

	int Bits(uint32_t mask)
	{
		int n = 0;
		for (; mask; mask &= mask - 1)
			++n;
		return n;
	}

	// The clock goes on from now after a pause, rather than closing every frame it would have closed
	// meanwhile at once.
	void ResumeClock(Clock::time_point now, const char* why)
	{
		if (!g_paused)
			return;

		g_paused = false;
		g_pauseLoadChosen = false;
		g_rateBaseFrame = g_closedThrough + 1;
		g_rateBaseTime = now;
		g_lastRateChange = now;
		g_allCaughtUpSince = {};
		for (auto& [house, s] : g_slots)
			s.BehindSampledAt = {};
		LogF("RESUME after %.1f s paused (pause %u, frame %d): %s", Seconds(now - g_pausedAt), g_pauseId, g_closedThrough + 1, why);
	}

	void RemoveForDesync(Slot& slot, uint8_t kind)
	{
		if (!slot.Active())
			return;

		LogF("Removing house %d '%s': out of sync since frame %d%s", slot.House, slot.Name.c_str(), g_pauseFrame,
			kind ? " (its side of an even split plays on alone)" : "");
		AddCtrl(CtrlRemoved, { (uint8_t)slot.House, kind }, 240);
		ExitSlot(slot, "went out of sync and was removed", true);
		slot.FarewellUntil = Clock::now() + std::chrono::seconds(4);
	}

	// Nobody resolved the pause in time: what the sequencer did before there were desync panels.
	void DesyncFallback(Clock::time_point now)
	{
		size_t total = 0;
		const std::pair<uint32_t, uint32_t>* pLargest = nullptr;
		for (auto& group : g_pauseGroups)
		{
			const size_t n = (size_t)Bits(group.second);
			total += n;
			if (!pLargest || n > (size_t)Bits(pLargest->second))
				pLargest = &group;
		}

		// With three or more players and a clear majority, the majority's game is the real one: the
		// players who left it are removed, so everyone else can keep playing.
		if (pLargest && total >= 3 && (size_t)Bits(pLargest->second) * 2 > total)
		{
			LogF("No desync decision after %d s: removing the players outside the majority", DesyncPauseSeconds);
			for (auto& group : g_pauseGroups)
			{
				if (&group == pLargest)
					continue;
				for (int h = 0; h < 32; ++h)
				{
					if ((group.second >> h) & 1)
					{
						auto it = g_slots.find(h);
						if (it != g_slots.end())
							RemoveForDesync(it->second, 0);
					}
				}
			}
		}
		else if (!g_desyncEnded)
		{
			// No game is the real one, and the players' orders would go on into games that differ: it
			// ends for everyone, as the lockstep's out-of-sync message ends it.
			g_desyncEnded = true;
			LogF("No desync decision after %d s: ending the game, out of sync at frame %d with no majority",
				DesyncPauseSeconds, g_pauseFrame);
			AddCtrl(CtrlDesyncEnd, { }, 240);
		}

		ResumeClock(now, "no decision in time");
	}

	void CheckSilence(Clock::time_point now, bool deaf)
	{
		for (auto& [house, s] : g_slots)
		{
			if (!s.Active())
				continue;

			if (deaf && s.Peer != V5Host::LocalPeer)
			{
				s.LastHeard = std::max(s.LastHeard, now - std::chrono::seconds(1));
				continue;
			}

			const double silent = Seconds(now - s.LastHeard);
			if (silent > DisconnectSeconds)
			{
				LogF("House %d silent for %.1f s - removing", house, silent);
				ExitSlot(s, "lost connection", true, true);
			}
			else if (silent > 5 && !s.DisconnectNotified)
			{
				s.DisconnectNotified = true;
				AddNotice(s.Name + " is not responding (" + std::to_string(DisconnectSeconds) + " s until removal)");
			}
			else if (silent > 1.5 && !s.UnstableNotified)
			{
				s.UnstableNotified = true;
				LogF("House %d silent for %.1f s", house, silent);
			}
		}
	}

	// The others' datagrams reach this sequencer only when the host's game reads its socket. With the
	// host's own client silent too, its game is stuck (a hang, a window that doesn't pump): the
	// others' silence says nothing about them, until a few seconds after it runs again.
	bool Deaf(Clock::time_point now)
	{
		static Clock::time_point deafUntil {};
		if (Slot* pLocal = SlotOfPeer(V5Host::LocalPeer); pLocal && pLocal->Active()
			&& Seconds(now - pLocal->LastHeard) > 3)
		{
			deafUntil = now + std::chrono::seconds(5);
		}
		return now < deafUntil;
	}

	// The clock is stopped for the desync panels: players are still heard and told how things stand.
	void PausedHousekeeping(Clock::time_point now)
	{
		CheckSilence(now, Deaf(now));

		if (now - g_lastStatus >= std::chrono::seconds(1))
		{
			g_lastStatus = now;
			AddCtrl(CtrlStatus, BuildStatus(now), 8);
		}

		int active = 0;
		for (auto& [house, s] : g_slots)
			active += s.Active() ? 1 : 0;

		if (active < 2)
			ResumeClock(now, "fewer than two players left");
		else if (!g_pauseLoadChosen && now - g_pausedAt >= std::chrono::seconds(DesyncPauseSeconds))
		{
			// A player's panel is still open: the lockstep's panel waits for the game master however
			// long, so this does too (up to a limit), instead of deciding from under it.
			bool panelOpen = false;
			for (auto& [house, s] : g_slots)
				panelOpen |= s.Active() && (s.UpFlags & UpFlagPanelOpen) != 0;
			if (!panelOpen || now - g_pausedAt >= std::chrono::seconds(DesyncPanelMaxSeconds))
				DesyncFallback(now);
		}
	}

	// A takeover's hold: the clock starts once a quorum of the players has heard this sequencer.
	void TakeoverHoldHousekeeping(Clock::time_point now)
	{
		CheckSilence(now, Deaf(now));

		if (now - g_lastStatus >= std::chrono::seconds(1))
		{
			g_lastStatus = now;
			AddCtrl(CtrlStatus, BuildStatus(now), 8);
		}

		int heard = 0, staying = 0;
		for (auto& [house, s] : g_slots)
		{
			if (!s.Active())
				continue;
			++staying;
			heard += s.Peer == V5Host::LocalPeer || s.EchoSeen ? 1 : 0;
		}

		if (heard >= g_holdQuorum || (staying > 0 && heard == staying))
		{
			g_takeoverHold = false;
			g_rateBaseFrame = g_closedThrough + 1;
			g_rateBaseTime = now;
			g_lastRateChange = now;
			g_allCaughtUpSince = {};
			for (auto& [house, s] : g_slots)
				s.BehindSampledAt = {};
			LogF("TAKEOVER: %d of %d players hear this sequencer after %.1f s; the clock goes on from frame %d%s", heard, staying,
				Seconds(now - g_holdSince), g_closedThrough + 1, g_paused ? " once the desync panels decide" : "");
			if (const Slot* pLocal = SlotOfPeer(V5Host::LocalPeer))
				AddNotice(pLocal->Name + " took over as the host");
			return;
		}

		if (now - g_holdSince >= std::chrono::seconds(TakeoverHoldSeconds))
		{
			// Too few hear it to be sure no other successor goes on: nobody goes on with this one.
			LogF("TAKEOVER: only %d of the %d players needed heard this sequencer in %d s; it gives up", heard, g_holdQuorum,
				TakeoverHoldSeconds);
			g_takeoverHold = false;
			AddNotice("couldn't take over as the host: too few players could be reached");
			EndGame("takeover: too few players heard the new sequencer");
			for (int i = 0; i < 3; ++i)
			{
				for (auto& [house, s] : g_slots)
				{
					if (s.Peer != -2 && s.Active())
						SendDown(s);
				}
			}
		}
	}

	// Frames are waiting for this player, and for a second it hasn't had one more of them.
	bool NotGettingFrames(const Slot& s, Clock::time_point now, int ms)
	{
		const int lead = std::max(6, (int)(g_currentFps / 2));
		return g_closedThrough - s.RecvWatermark >= lead && s.RecvAdvancedAt != Clock::time_point {}
			&& now - s.RecvAdvancedAt >= Ms(ms);
	}

	// Most of the other players aren't getting this sequencer's frames: what they say they have hasn't
	// moved for a second although frames are waiting for them. The host's own connection has failed,
	// one way or both (or theirs all have at once); the game would go on for the host alone while they
	// wait, its orders carried out with nobody able to answer. The clock stops, as the lockstep stops
	// for everyone, until most of them have the frames again. One player cut off in a bigger game is
	// that player's connection: the others go on.
	void UpdateUnheard(Clock::time_point now)
	{
		int others = 0, stuck = 0;
		for (auto& [house, s] : g_slots)
		{
			if (!s.Active() || s.Peer == V5Host::LocalPeer)
				continue;
			++others;
			stuck += NotGettingFrames(s, now, UnheardMs) ? 1 : 0;
		}
		const bool unheard = g_config.PauseWhenUnheard && others > 0 && stuck * 2 > others;
		if (unheard == g_unheard)
			return;

		g_unheard = unheard;
		if (unheard)
		{
			g_unheardSince = now;
			LogF("UNHEARD: %d of %d players haven't had a frame for %d ms; the clock stops at frame %d", stuck, others,
				UnheardMs, g_closedThrough);
			AddNotice("Waiting - the other players aren't getting the host's game");
			return;
		}

		// On from here, not with every frame the stop has made due.
		g_rateBaseFrame = g_closedThrough + 1;
		g_rateBaseTime = now;
		g_lastRateChange = now;
		g_allCaughtUpSince = {};
		for (auto& [house, s] : g_slots)
			s.BehindSampledAt = {};
		LogF("UNHEARD: the players have the frames again after %.1f s; the clock goes on from frame %d",
			Seconds(now - g_unheardSince), g_closedThrough + 1);
	}

	void RunningHousekeeping(Clock::time_point now)
	{
		CheckSilence(now, Deaf(now));

		CompareCrcs();
		UpdateUnheard(now);
		if (!g_unheard)
			AdaptRate(now);

		if (now - g_lastStatus >= std::chrono::seconds(1))
		{
			g_lastStatus = now;
			AddCtrl(CtrlStatus, BuildStatus(now), 8);
			AdaptCopies();
		}

		if (now - g_lastSummary >= std::chrono::seconds(10))
		{
			g_lastSummary = now;
			WriteSummary(false);
		}

		// Frames every client has confirmed are not needed any more.
		int confirmed = INT32_MAX;
		for (auto& [house, s] : g_slots)
		{
			if (s.Active())
				confirmed = std::min(confirmed, s.RecvWatermark);
		}
		if (confirmed != INT32_MAX && !g_eventFrames.empty() && g_eventFrames.front().Frame < confirmed - 600)
			g_eventFrames.erase(g_eventFrames.begin(), g_eventFrames.begin() + FirstEventFrameAfter(confirmed - 600));

		bool anyActive = false;
		for (auto& [house, s] : g_slots)
			anyActive |= s.Active();
		if (!anyActive)
			EndGame("all players left");
	}

	void Housekeeping(Clock::time_point now)
	{
		if (g_state == GameState::Waiting)
		{
			// Resend WELCOME so a client whose first one was lost learns the state.
			for (auto& [house, s] : g_slots)
			{
				if (s.Joined && now - s.LastHeard < std::chrono::seconds(10))
					SendWelcome(s);
			}

			if (g_firstHello != Clock::time_point {} && now - g_firstHello > std::chrono::seconds(g_config.StartBarrierSeconds))
			{
				LogF("Start barrier timed out");
				TryStart(true);
			}
		}
		else if (g_state == GameState::Running && !g_frozen && g_takeoverHold)
		{
			TakeoverHoldHousekeeping(now);
		}
		else if (g_state == GameState::Running && !g_frozen && g_paused)
		{
			PausedHousekeeping(now);
		}
		else if (g_state == GameState::Running && !g_frozen)
		{
			RunningHousekeeping(now);
		}
	}

	// ---------------------------------------------------------------- handover

	struct Bytes
	{
		std::vector<uint8_t> v;
		void U8(uint8_t x) { v.push_back(x); }
		void U16(uint16_t x) { U8((uint8_t)x); U8((uint8_t)(x >> 8)); }
		void U32(uint32_t x) { U16((uint16_t)x); U16((uint16_t)(x >> 16)); }
		void Raw(const void* p, size_t n) { auto b = (const uint8_t*)p; v.insert(v.end(), b, b + n); }
	};

	// The game as the successor needs it: the frames someone may not have yet, through the open
	// one, each player's command count and where its client is, and the clock's rate.
	std::vector<uint8_t> BuildSnapshot()
	{
		int oldest = g_closedThrough;
		for (auto& [house, s] : g_slots)
		{
			// Moving: this player's own client follows the successor too, and may lack frames as well.
			if ((s.Peer != V5Host::LocalPeer || g_moving) && s.Active())
				oldest = std::min(oldest, s.RecvWatermark);
		}

		Bytes b;
		b.U32((uint32_t)g_closedThrough);
		b.U32((uint32_t)g_baseFrame);
		b.U16((uint16_t)g_fps);
		b.U16((uint16_t)g_nominalFps);
		b.U16((uint16_t)std::lround(g_currentFps));
		b.U32((uint32_t)g_lastComparedFrame);
		// The clients drop control entries whose ids they have seen, and count DOWNs by sequence: the
		// successor goes on numbering both where this host left off - past the one id this host still
		// uses after the snapshot, for the NEWHOST entry.
		const uint16_t nextCtrl = (uint16_t)(g_nextCtrlId + 1);
		b.U16(nextCtrl ? nextCtrl : 1);

		b.U8((uint8_t)g_slots.size());
		for (auto& [house, s] : g_slots)
		{
			b.U8((uint8_t)house);
			b.U8((uint8_t)((s.Joined ? 1 : 0) | (s.Ready ? 2 : 0) | (s.Exited ? 4 : 0)));
			b.U32(s.NextCmdSeq);
			b.U32((uint32_t)s.RecvWatermark);
			b.U32(s.DownSeq);
			b.U16((uint16_t)std::clamp(s.RttMs, 0, 65535));
			const uint8_t n = (uint8_t)std::min<size_t>(s.Name.size(), 60);
			b.U8(n);
			b.Raw(s.Name.data(), n);
		}

		const size_t first = FirstEventFrameAfter(oldest);
		b.U16((uint16_t)(g_eventFrames.size() - first));
		for (size_t i = first; i < g_eventFrames.size(); ++i)
		{
			auto& f = g_eventFrames[i];
			b.U32((uint32_t)f.Frame);
			b.U8((uint8_t)f.Blobs.size());
			for (auto& [house, blob] : f.Blobs)
			{
				b.U8(house);
				b.U16((uint16_t)blob.size());
				b.Raw(blob.data(), blob.size());
			}
		}

		// A host leaving while the clock is stopped for the desync panels: the successor keeps it
		// stopped, and the panels' decision goes to it.
		b.U8(g_paused ? 1 : 0);
		b.U8(g_pauseId);
		b.U8(g_pauseLoadChosen ? 1 : 0);
		b.U32((uint32_t)g_pauseFrame);
		b.U8((uint8_t)std::min<size_t>(g_pauseGroups.size(), 32));
		for (size_t i = 0; i < g_pauseGroups.size() && i < 32; ++i)
		{
			b.U32(g_pauseGroups[i].first);
			b.U32(g_pauseGroups[i].second);
		}
		return b.v;
	}

	bool LoadSnapshot(const std::vector<uint8_t>& data, int localHouse)
	{
		Reader r { data.data(), (int)data.size() };
		const int closed = (int)r.U32();
		const int base = (int)r.U32();
		const int fps = r.U16();
		const int nominal = r.U16();
		const int current = r.U16();
		const int compared = (int)r.U32();
		const uint16_t nextCtrlId = r.U16();

		std::map<int, Slot> slots;
		const uint8_t slotCount = r.U8();
		for (int i = 0; i < slotCount && r.ok; ++i)
		{
			Slot s;
			s.House = r.U8();
			const uint8_t flags = r.U8();
			s.Joined = flags & 1;
			s.Ready = (flags & 2) != 0;
			s.Exited = (flags & 4) != 0;
			s.NextCmdSeq = r.U32();
			s.RecvWatermark = (int)r.U32();
			s.RecvAdvancedAt = Clock::now();
			s.DownSeq = r.U32();
			s.RttMs = r.U16();
			const uint8_t n = r.U8();
			const uint8_t* name = r.Bytes(n);
			if (!r.ok)
				break;
			s.Name.assign((const char*)name, n);
			// Who the others are on this machine's connections: from the houses the game thread gave,
			// so that the frames go to everyone at once, even those who missed the new host's house;
			// otherwise from their HELLOs.
			s.Peer = s.House == localHouse ? V5Host::LocalPeer : -2;
			for (int peer = 0; peer < Limits::MaxPeers && s.Peer == -2 && g_peerHousesKnown; ++peer)
			{
				if (g_peerHouses[peer] == s.House)
					s.Peer = peer;
			}
			s.LastHeard = Clock::now();
			slots[s.House] = std::move(s);
		}

		std::vector<EventFrame> frames;
		const uint16_t frameCount = r.U16();
		for (int i = 0; i < frameCount && r.ok; ++i)
		{
			EventFrame f { (int)r.U32(), {}, 0 };
			const uint8_t blobs = r.U8();
			for (int k = 0; k < blobs && r.ok; ++k)
			{
				const uint8_t house = r.U8();
				const uint16_t len = r.U16();
				const uint8_t* p = r.Bytes(len);
				if (!r.ok)
					break;
				f.Blobs.emplace_back(house, std::vector<uint8_t>(p, p + len));
				f.Bytes += 3 + len;
			}
			frames.push_back(std::move(f));
		}

		if (!r.ok)
			return false;

		bool paused = false;
		uint8_t pauseId = 0;
		bool loadChosen = false;
		int pauseFrame = -1;
		std::vector<std::pair<uint32_t, uint32_t>> pauseGroups;
		if (r.Remaining() > 0)
		{
			paused = r.U8() != 0;
			pauseId = r.U8();
			loadChosen = r.U8() != 0;
			pauseFrame = (int)r.U32();
			const uint8_t groupCount = r.U8();
			for (int i = 0; i < groupCount && r.ok; ++i)
			{
				const uint32_t crc = r.U32();
				const uint32_t mask = r.U32();
				pauseGroups.emplace_back(crc, mask);
			}
			if (!r.ok)
				return false;
		}

		g_slots = std::move(slots);
		g_eventFrames = std::move(frames);
		g_closedThrough = closed;
		g_baseFrame = base;
		g_fps = fps;
		g_nominalFps = nominal;
		g_currentFps = current > 0 ? current : fps;
		g_lastComparedFrame = compared;
		g_nextCtrlId = nextCtrlId ? nextCtrlId : 1;
		g_state = GameState::Running;

		// The clock goes on from the frame after the last closed one.
		g_rateBaseFrame = closed + 1;
		g_rateBaseTime = Clock::now() + Ms(16);

		g_paused = paused;
		g_pauseId = pauseId;
		g_pauseLoadChosen = loadChosen;
		g_pauseFrame = pauseFrame;
		g_pauseGroups = std::move(pauseGroups);
		g_pausedAt = Clock::now();
		return true;
	}

	// The remaining player this host has the best round trip to, of those not tried yet.
	Slot* PickSuccessor()
	{
		Slot* pNext = nullptr;
		for (auto& [house, s] : g_slots)
		{
			if (s.Peer == V5Host::LocalPeer || s.Peer == -2 || !s.Active() || s.DisconnectNotified
				|| std::find(g_triedSuccessors.begin(), g_triedSuccessors.end(), house) != g_triedSuccessors.end())
				continue;
			if (!pNext || (s.RttMs >= 0 && (pNext->RttMs < 0 || s.RttMs < pNext->RttMs)))
				pNext = &s;
		}
		return pNext;
	}

	// The snapshot in parts that fit a datagram, for the successor offered the game now.
	void BuildParts()
	{
		const auto& snapshot = g_handoverSnapshot;
		const int chunk = g_config.MaxDatagram - 32;
		const int parts = (int)((snapshot.size() + chunk - 1) / chunk);
		g_handoverParts.clear();
		for (int i = 0; i < parts; ++i)
		{
			Bytes b;
			b.U32(Magic);
			b.U8(MsgHandoverState);
			b.U32(g_config.GameId);
			b.U32(g_handoverTerm);
			b.U16((uint16_t)i);
			b.U16((uint16_t)parts);
			const size_t from = (size_t)i * chunk;
			b.Raw(snapshot.data() + from, std::min<size_t>(chunk, snapshot.size() - from));
			g_handoverParts.push_back(std::move(b.v));
		}
	}

	// ---------------------------------------------------------------- the clock

	void TickLoop()
	{
		auto lastHousekeeping = Clock::now();

		while (g_running.load())
		{
			if (g_config.PollInput)
				g_config.PollInput();

			std::deque<std::pair<int, std::vector<uint8_t>>> inbound;
			{
				std::lock_guard<std::mutex> in(g_inLock);
				inbound.swap(g_inbound);
			}

			{
				std::lock_guard<std::mutex> lock(g_lock);
				// Stopped while waiting for the lock (AbandonTakeoverHold): not one more frame.
				if (!g_running.load())
					break;
				const auto now = Clock::now();

				for (auto& [peer, data] : inbound)
					HandleDatagram(peer, data.data(), (int)data.size());

				if (g_state == GameState::Running && g_frozen)
				{
					// Handing over: the successor gets the game until it says it has it, and the
					// clients keep getting the closed frames (and, once it has, the new host's house).
					if (!g_handoverAcked)
					{
						// A successor that doesn't take over in time: the next best one.
						if (now - g_successorSince > std::chrono::seconds(4))
						{
							g_triedSuccessors.push_back(g_successor);
							if (Slot* pNext = PickSuccessor())
							{
								LogF("HANDOVER: house %d didn't take over; trying house %d", g_successor, pNext->House);
								g_successor = pNext->House;
								g_successorPeer = pNext->Peer;
								++g_handoverTerm;
								BuildParts();
							}
							g_successorSince = now;
							g_partCursor = 0;
							g_lastPartsSent = {};
						}

						// The parts go out a few at a time, so a big one doesn't overrun the successor's
						// socket, and again every 100 ms until it says it has them.
						if (g_partCursor >= g_handoverParts.size() && now - g_lastPartsSent >= Ms(100))
							g_partCursor = 0;
						if (g_partCursor == 0)
							g_lastPartsSent = now;
						for (int sent = 0; sent < 4 && g_partCursor < g_handoverParts.size(); ++sent, ++g_partCursor)
						{
							auto& part = g_handoverParts[g_partCursor];
							Send(g_successorPeer, part.data(), (int)part.size());
						}
					}

					if (now - g_lastFrozenDown >= Ms(16))
					{
						g_lastFrozenDown = now;
						for (auto& [house, slot] : g_slots)
						{
							if (slot.Peer != -2 && slot.Peer != V5Host::LocalPeer && slot.Active())
								SendDown(slot);
						}
						if (g_handoverAcked)
						{
							for (auto it = g_ctrls.begin(); it != g_ctrls.end();)
								it = --it->SendsLeft <= 0 ? g_ctrls.erase(it) : it + 1;
						}
					}
				}
				else if (g_state == GameState::Running && (g_paused || g_takeoverHold || g_unheard))
				{
					// Stopped for the desync panels: no frame closes, but the players keep getting the
					// closed ones and the control entries (the DESYNC that stopped it, and what follows).
					// Commands that arrive go into the open frame as usual. The same in a takeover's hold,
					// a little more often: hearing it is what the clock waits for.
					if (now - g_lastPausedDown >= Ms(g_takeoverHold ? 16 : 33))
					{
						g_lastPausedDown = now;
						for (auto& [house, slot] : g_slots)
						{
							if (slot.Peer != -2 && (slot.Active() || now < slot.FarewellUntil))
								SendDown(slot);
						}
						for (auto it = g_ctrls.begin(); it != g_ctrls.end();)
							it = --it->SendsLeft <= 0 ? g_ctrls.erase(it) : it + 1;
					}
				}
				else if (g_state == GameState::Running)
				{
					// Held commands (the host's own; everyone's with EqualDelay), once they have waited
					// as long as the farthest player's.
					for (auto it = g_held.begin(); it != g_held.end();)
					{
						if (now >= it->Due)
						{
							auto s = g_slots.find(it->House);
							if (s != g_slots.end() && s->second.Active())
							{
								Assign((uint8_t)it->House, std::move(it->Blob));
								++s->second.CommandsAssigned;
							}
							it = g_held.erase(it);
						}
						else
						{
							++it;
						}
					}

					auto due = Due(g_closedThrough + 1);
					if (now >= due)
					{
						// Close every frame that is due: normally one, more only if this thread was
						// starved, in which case one datagram covers them all.
						int closed = 0;
						while (now >= due && closed < 30)
						{
							++g_closedThrough;
							++closed;
							due = Due(g_closedThrough + 1);
						}

						if (closed > 3)
							LogF("Tick thread late: closed %d frames at once", closed);

						for (auto& [house, slot] : g_slots)
						{
							if (slot.Peer != -2 && (slot.Active() || now < slot.FarewellUntil))
								SendDown(slot);
						}

						for (auto it = g_ctrls.begin(); it != g_ctrls.end();)
						{
							if (--it->SendsLeft <= 0)
								it = g_ctrls.erase(it);
							else
								++it;
						}
					}
				}

				for (auto it = g_delayed.begin(); it != g_delayed.end();)
				{
					if (now >= it->Due)
					{
						Send(it->Peer, it->Data.data(), (int)it->Data.size());
						it = g_delayed.erase(it);
					}
					else
					{
						++it;
					}
				}

				if (now - lastHousekeeping >= Ms(100))
				{
					lastHousekeeping = now;
					Housekeeping(now);
				}
			}

			std::this_thread::sleep_for(Ms(1));
		}
	}
}

namespace
{
	void ResetState()
	{
		g_state = GameState::Waiting;
		g_slots.clear();
		g_eventFrames.clear();
		g_crcs.clear();
		g_ctrls.clear();
		g_delayed.clear();
		g_held.clear();
		g_closedThrough = -1;
		g_lastComparedFrame = -1;
		g_desyncCount = 0;
		g_firstDesyncFrame = -1;
		g_desyncEnded = false;
		g_firstHello = {};
		g_frozen = false;
		g_successor = -1;
		g_successorPeer = -2;
		g_handoverParts.clear();
		g_handoverSnapshot.clear();
		g_handoverTerm = 0;
		g_handoverAcked = false;
		g_partCursor = 0;
		g_triedSuccessors.clear();
		g_moving = false;
		g_paused = false;
		g_pauseId = 0;
		g_pauseFrame = -1;
		g_pauseLoadChosen = false;
		g_pauseGroups.clear();
		g_takeoverHold = false;
		g_holdQuorum = 1;
		g_holdSince = {};
		g_baseFrame = 0;
		g_fps = 60;
		g_nominalFps = 60;
		g_currentFps = 60;
		g_rateBaseFrame = 0;
		g_rateBaseTime = {};
		g_lastRateChange = {};
		g_allCaughtUpSince = {};
		g_raiseInSteps = false;
		g_unheard = false;
		g_unheardSince = {};
		g_totalBlobs = 0;
		g_nextCtrlId = 1;
		g_lastStatus = {};
		g_lastSummary = {};
	}
}

namespace
{
	int StartHandover(bool crashed, int preferred, bool stay);
}

int V5Host::BeginHandover(bool crashed)
{
	return StartHandover(crashed, -1, false);
}

int V5Host::BeginMove(int house)
{
	return StartHandover(false, house, true);
}

namespace
{
int StartHandover(bool crashed, int preferred, bool stay)
{
	std::lock_guard<std::mutex> lock(g_lock);
	if (g_state != GameState::Running || g_frozen)
		return g_frozen ? g_successor : -1;

	// Orders still held (the host's own; everyone's with EqualDelay) go into the open frame now: the
	// snapshot has the open frame and each player's count of orders taken, not what is held, and an
	// order counted but in no frame would be lost - and put the clients' count of their own orders in
	// the stream (a crash takeover's) out of step.
	for (auto& held : g_held)
	{
		auto s = g_slots.find(held.House);
		if (s != g_slots.end() && s->second.Active())
		{
			Assign((uint8_t)held.House, std::move(held.Blob));
			++s->second.CommandsAssigned;
		}
	}
	g_held.clear();

	// The host's own player leaves: its EXIT goes in now, so the successor has it. Moving, it plays on.
	if (Slot* pLocal = SlotOfPeer(V5Host::LocalPeer); pLocal && !stay)
		ExitSlot(*pLocal, crashed ? "crashed" : "left the game", true, crashed);

	g_triedSuccessors.clear();
	Slot* pNext = nullptr;
	if (auto it = g_slots.find(preferred); preferred >= 0 && it != g_slots.end() && it->second.Peer != V5Host::LocalPeer
		&& it->second.Peer != -2 && it->second.Active() && !it->second.DisconnectNotified)
		pNext = &it->second;
	if (!pNext)
		pNext = PickSuccessor();
	if (!pNext)
		return -1;
	g_moving = stay;

	g_frozen = true;
	g_successor = pNext->House;
	g_successorPeer = pNext->Peer;
	g_successorSince = Clock::now();
	g_partCursor = 0;

	g_handoverSnapshot = BuildSnapshot();
	g_handoverTerm = g_term.load() + 1;
	BuildParts();
	g_lastPartsSent = {};

	LogF("HANDOVER%s to house %d '%s' (peer %d, rtt %d ms, term %u) at frame %d: %d bytes in %d parts", stay ? " (moving)" : "", g_successor,
		pNext->Name.c_str(), g_successorPeer, pNext->RttMs, g_handoverTerm, g_closedThrough,
		(int)g_handoverSnapshot.size(), (int)g_handoverParts.size());
	return g_successor;
}
}

bool V5Host::HandoverDone()
{
	std::lock_guard<std::mutex> lock(g_lock);
	// Once the successor has it, the new host's house goes out with a second of DOWNs.
	return g_handoverAcked && Clock::now() - g_handoverAckedAt >= std::chrono::seconds(1);
}

bool V5Host::IsHandoverPart(const uint8_t* data, int len)
{
	uint32_t magic;
	if (len < 17)
		return false;
	memcpy(&magic, data, 4);
	return magic == Magic && data[4] == MsgHandoverState;
}

uint32_t V5Host::HandoverPartTerm(const uint8_t* data, int len)
{
	if (!IsHandoverPart(data, len))
		return 0;
	uint32_t term;
	memcpy(&term, data + 9, 4);
	return term;
}

bool V5Host::ResumeFromHandover(int fromPeer, const uint8_t* data, int len, int localHouse, const Config& config, SendFn send)
{
	if (g_running.load())
		return true;

	Reader r { data, len };
	r.U32();
	r.U8();
	const uint32_t gameId = r.U32();
	const uint32_t term = r.U32();
	const int part = r.U16();
	const int parts = r.U16();
	if (!r.ok || gameId != config.GameId || parts <= 0 || parts > 256 || part >= parts)
		return false;

	std::vector<uint8_t> snapshot;
	{
		std::lock_guard<std::mutex> resume(g_resumeLock);
		if (g_resumeFrom != fromPeer || g_resumeTotal != parts || g_resumeTerm != term)
		{
			g_resumeParts.clear();
			g_resumeFrom = fromPeer;
			g_resumeTotal = parts;
			g_resumeTerm = term;
		}
		g_resumeParts[part].assign(data + r.pos, data + len);
		if ((int)g_resumeParts.size() < parts)
			return false;

		for (auto& [i, bytes] : g_resumeParts)
			snapshot.insert(snapshot.end(), bytes.begin(), bytes.end());
		g_resumeParts.clear();
	}

	std::lock_guard<std::mutex> lock(g_lock);
	g_config = config;
	g_send = send;
	g_epoch = Clock::now();
	ResetState();
	if (!LoadSnapshot(snapshot, localHouse))
	{
		LogF("HANDOVER: the game from peer %d didn't load", fromPeer);
		return false;
	}

	g_term = term;
	g_running = true;
	g_thread = std::thread(TickLoop);
	LogF("HANDOVER: took over from peer %d at frame %d with %d frames to give out, as house %d (term %u)", fromPeer,
		g_closedThrough, (int)g_eventFrames.size(), localHouse, term);

	uint8_t ack[16];
	Writer w { ack, sizeof(ack) };
	w.Header(MsgHandoverAck);
	w.U32(g_config.GameId);
	w.U32(term);
	Send(fromPeer, ack, w.len);
	return true;
}

bool V5Host::StartFromTakeover(const TakeoverState& state, int localHouse, const Config& config, SendFn send)
{
	if (g_running.load())
		return false;

	{
		std::lock_guard<std::mutex> in(g_inLock);
		g_inbound.clear();
	}

	std::lock_guard<std::mutex> lock(g_lock);
	g_config = config;
	g_send = send;
	g_epoch = Clock::now();
	ResetState();

	const auto now = Clock::now();
	const int fps = state.Fps >= 10 && state.Fps <= 60 ? state.Fps : 60;
	g_fps = fps;
	g_nominalFps = fps;
	g_currentFps = state.CurrentFps > 0 ? std::min(std::max(state.CurrentFps, std::min(MinFps, fps)), fps) : fps;
	g_closedThrough = state.ClosedThrough;
	g_baseFrame = state.ClosedThrough + 1;
	g_lastComparedFrame = state.ClosedThrough;
	g_rateBaseFrame = state.ClosedThrough + 1;
	g_rateBaseTime = now;
	g_lastRateChange = now;
	// The clients forgot the old sequencer's control ids when they followed this one.
	g_nextCtrlId = 1;

	for (auto& f : state.Frames)
	{
		if (f.Frame > state.ClosedThrough)
			continue;
		EventFrame frame { f.Frame, {}, 0 };
		for (auto& [house, blob] : f.Blobs)
		{
			frame.Bytes += 3 + (int)blob.size();
			frame.Blobs.emplace_back(house, blob);
			++g_totalBlobs;
		}
		g_eventFrames.push_back(std::move(frame));
	}
	std::sort(g_eventFrames.begin(), g_eventFrames.end(), [](const EventFrame& a, const EventFrame& b) { return a.Frame < b.Frame; });

	for (auto& t : state.Slots)
	{
		if (t.House < 0)
			continue;
		Slot& s = g_slots[t.House];
		s.House = t.House;
		s.Name = t.Name.empty() ? "house " + std::to_string(t.House) : t.Name;
		s.Joined = true;
		s.Ready = true;
		s.LastHeard = now;
		s.NextCmdSeq = t.NextCmdSeq;
		s.RecvWatermark = t.ClosedThrough;
		s.SentThrough = -1;
		s.RecvAdvancedAt = Clock::now();
		s.Peer = t.House == localHouse ? V5Host::LocalPeer : -2;
		for (int peer = 0; peer < Limits::MaxPeers && s.Peer == -2 && g_peerHousesKnown; ++peer)
		{
			if (g_peerHouses[peer] == t.House)
				s.Peer = peer;
		}
	}

	g_state = GameState::Running;
	g_takeoverHold = true;
	g_holdQuorum = std::max(1, state.Quorum);
	g_holdSince = now;

	// The old host's house and anyone who didn't take part leave the game in frame T+1, which every
	// player that goes on executes.
	for (auto& t : state.Slots)
	{
		auto it = g_slots.find(t.House);
		if (t.Staying || it == g_slots.end())
			continue;
		if (t.AlreadyExited)
		{
			it->second.Exited = true;
			it->second.ExitReason = "left the game";
		}
		else
		{
			ExitSlot(it->second, "lost connection", true, true);
		}
	}

	if (state.Paused)
	{
		// Stopped for the desync panels when the old host went: it stays stopped, and the panels'
		// decision comes here.
		g_paused = true;
		g_pauseId = state.PauseId;
		g_pauseFrame = state.PauseFrame;
		g_pauseGroups = state.PauseGroups;
		g_pausedAt = now;
		g_lastComparedFrame = std::max(g_lastComparedFrame, state.PauseFrame);
	}

	g_term = state.Term;
	g_running = true;
	g_thread = std::thread(TickLoop);

	std::string staying;
	for (auto& [house, s] : g_slots)
	{
		if (s.Active())
		{
			char part[48];
			sprintf_s(part, " %d(next order #%u, has %d)", house, s.NextCmdSeq, s.RecvWatermark);
			staying += part;
		}
	}
	LogF("TAKEOVER: sequencing from frame %d as house %d (term %u, %d frames to give out, %d fps, quorum %d%s); staying:%s",
		g_closedThrough, localHouse, state.Term, (int)g_eventFrames.size(), (int)std::lround(g_currentFps), g_holdQuorum,
		g_paused ? ", stopped for the desync panels" : "", staying.c_str());
	return true;
}

bool V5Host::Start(const Config& config, SendFn send)
{
	if (g_running.load())
		return true;

	std::lock_guard<std::mutex> lock(g_lock);
	g_config = config;
	g_send = send;
	g_epoch = Clock::now();
	ResetState();
	g_term = 1;
	g_state = GameState::Waiting;
	g_slots.clear();
	g_eventFrames.clear();
	g_crcs.clear();
	g_ctrls.clear();
	g_delayed.clear();
	g_held.clear();
	g_closedThrough = -1;
	g_lastComparedFrame = -1;
	g_desyncCount = 0;
	g_firstDesyncFrame = -1;
	g_desyncEnded = false;
	g_firstHello = {};
	{
		// A sequencer started again in the same game (after a desync's save was loaded) starts clean.
		std::lock_guard<std::mutex> in(g_inLock);
		g_inbound.clear();
	}
	{
		std::lock_guard<std::mutex> resume(g_resumeLock);
		g_resumeParts.clear();
		g_resumeTotal = -1;
		g_resumeFrom = -2;
		g_resumeTerm = 0;
	}

	g_running = true;
	g_thread = std::thread(TickLoop);
	LogF("sequencer started: game %08X, %d players, host delay %s", config.GameId, config.ExpectedPlayers,
		config.HostDelayMs < 0 ? "auto" : std::to_string(config.HostDelayMs).c_str());
	return true;
}

void V5Host::Stop()
{
	if (!g_running.load())
		return;

	{
		std::lock_guard<std::mutex> lock(g_lock);
		WriteSummary(true);
		EndGame("host stopped");
	}

	g_running = false;
	if (g_thread.joinable())
		g_thread.join();
}

bool V5Host::IsRunning()
{
	return g_running.load();
}

uint32_t V5Host::Term()
{
	return g_term.load();
}

bool V5Host::IsHandingOver()
{
	std::lock_guard<std::mutex> lock(g_lock);
	return g_frozen;
}

void V5Host::Abandon()
{
	if (!g_running.load())
		return;

	// Not EndGame: the clients carry on with the sequencer that replaced this one.
	{
		std::lock_guard<std::mutex> lock(g_lock);
		LogF("a later sequencer took over; this one (term %u) stops at frame %d", g_term.load(), g_closedThrough);
	}
	g_running = false;
	if (g_thread.joinable())
		g_thread.join();
}

bool V5Host::ResolveDesyncContinue(uint32_t removedHouses)
{
	if (!g_running.load())
		return false;

	std::lock_guard<std::mutex> lock(g_lock);
	if (!g_paused || g_state != GameState::Running)
		return false;

	// Those on a side as big as the one going on carry on alone, as in the lockstep's even split.
	int largest = 0;
	for (auto& group : g_pauseGroups)
		largest = std::max(largest, Bits(group.second));

	LogF("DESYNC decided: the game goes on without the houses %08X", removedHouses);
	for (int h = 0; h < 32; ++h)
	{
		if (!((removedHouses >> h) & 1))
			continue;
		auto it = g_slots.find(h);
		if (it == g_slots.end())
			continue;

		uint8_t kind = 0;
		for (auto& group : g_pauseGroups)
		{
			if ((group.second >> h) & 1)
				kind = Bits(group.second) >= largest ? 1 : 0;
		}
		RemoveForDesync(it->second, kind);
	}

	ResumeClock(Clock::now(), "the desync panel chose to continue");
	return true;
}

bool V5Host::ResolveDesyncLoad()
{
	if (!g_running.load())
		return false;

	std::lock_guard<std::mutex> lock(g_lock);
	if (!g_paused)
		return false;

	g_pauseLoadChosen = true;
	LogF("DESYNC decided: everyone goes back to a save; the clock stays stopped until this sequencer stops");
	return true;
}

bool V5Host::IsTakeoverHold()
{
	std::lock_guard<std::mutex> lock(g_lock);
	return g_running.load() && g_takeoverHold;
}

bool V5Host::AbandonTakeoverHold()
{
	{
		std::lock_guard<std::mutex> lock(g_lock);
		if (!g_running.load() || !g_takeoverHold)
			return false;
		// Under the lock, so the clock can't start in between: the tick loop stops at its next pass.
		LogF("TAKEOVER called off (term %u): nothing was closed after frame %d", g_term.load(), g_closedThrough);
		g_running = false;
	}
	if (g_thread.joinable())
		g_thread.join();
	return true;
}

bool V5Host::AdmitDuringTakeoverHold(const TakeoverSlot& t, const std::vector<TakeoverFrame>& frames)
{
	std::lock_guard<std::mutex> lock(g_lock);
	if (!g_running.load() || !g_takeoverHold || g_state != GameState::Running)
		return false;

	auto it = g_slots.find(t.House);
	if (it == g_slots.end() || !it->second.Exited || t.ClosedThrough > g_closedThrough)
		return false;

	// Its EXIT, still in the open frame, comes out again - with the DESTRUCT before it, if it had one.
	bool removed = false;
	for (auto f = g_eventFrames.begin(); f != g_eventFrames.end();)
	{
		if (f->Frame > g_closedThrough)
		{
			for (auto b = f->Blobs.begin(); b != f->Blobs.end();)
			{
				if (b->first == t.House && (b->second == ExitBlob || b->second == DestructBlob))
				{
					removed |= b->second == ExitBlob;
					f->Bytes -= 3 + (int)b->second.size();
					b = f->Blobs.erase(b);
				}
				else
				{
					++b;
				}
			}
			if (f->Blobs.empty())
			{
				f = g_eventFrames.erase(f);
				continue;
			}
		}
		++f;
	}
	if (!removed)
		return false;

	// The closed frames it lacks that this sequencer had no player needing.
	for (auto& f : frames)
	{
		if (f.Frame <= t.ClosedThrough || f.Frame > g_closedThrough)
			continue;
		auto at = std::lower_bound(g_eventFrames.begin(), g_eventFrames.end(), f.Frame,
			[](const EventFrame& e, int frame) { return e.Frame < frame; });
		if (at != g_eventFrames.end() && at->Frame == f.Frame)
			continue;
		EventFrame frame { f.Frame, {}, 0 };
		for (auto& [house, blob] : f.Blobs)
		{
			frame.Bytes += 3 + (int)blob.size();
			frame.Blobs.emplace_back(house, blob);
		}
		g_eventFrames.insert(at, std::move(frame));
	}

	Slot& s = it->second;
	s.Exited = false;
	s.ExitReason.clear();
	s.Joined = true;
	s.Ready = true;
	s.LastHeard = Clock::now();
	s.NextCmdSeq = t.NextCmdSeq;
	s.RecvWatermark = t.ClosedThrough;
	s.SentThrough = -1;
	s.RecvAdvancedAt = Clock::now();
	s.UnstableNotified = false;
	s.DisconnectNotified = false;
	s.EchoSeen = false;
	LogF("TAKEOVER: house %d joins late (frames through %d, next order #%u)", t.House, t.ClosedThrough, t.NextCmdSeq);
	AddNotice(s.Name + " is back");
	return true;
}

void V5Host::SendDownNow(int peer)
{
	std::lock_guard<std::mutex> lock(g_lock);
	if (!g_running.load() || g_state != GameState::Running || g_frozen)
		return;
	if (Slot* pSlot = SlotOfPeer(peer); pSlot && pSlot->Active())
		SendDown(*pSlot);
}

bool V5Host::MostPlayersSilent(int ms)
{
	std::lock_guard<std::mutex> lock(g_lock);
	const auto now = Clock::now();
	int active = 0, silent = 0;
	for (auto& [house, s] : g_slots)
	{
		if (s.Peer == V5Host::LocalPeer || !s.Active())
			continue;
		++active;
		silent += now - s.LastHeard >= Ms(ms) || NotGettingFrames(s, now, ms) ? 1 : 0;
	}
	return active > 0 && silent * 2 > active;
}

void V5Host::GetFrameCosts(int (&ms)[Limits::MaxHouses])
{
	std::fill(std::begin(ms), std::end(ms), -1);
	std::lock_guard<std::mutex> lock(g_lock);
	if (!g_running.load())
		return;
	for (auto& [house, s] : g_slots)
	{
		if (house >= 0 && house < Limits::MaxHouses && s.Active() && s.LogicX10 + s.RenderX10 > 0)
			ms[house] = (s.LogicX10 + s.RenderX10 + 5) / 10;
	}
}

bool V5Host::IsDesyncPaused()
{
	std::lock_guard<std::mutex> lock(g_lock);
	return g_running.load() && g_paused;
}

void V5Host::Deliver(int peer, const uint8_t* data, int len)
{
	if (!g_running.load() || len <= 0 || len > 2048)
		return;

	std::lock_guard<std::mutex> in(g_inLock);
	if (g_inbound.size() < 4096)
		g_inbound.emplace_back(peer, std::vector<uint8_t>(data, data + len));
}

void V5Host::SetPeerHouses(const int (&houses)[Limits::MaxPeers])
{
	std::lock_guard<std::mutex> lock(g_lock);
	std::copy(std::begin(houses), std::end(houses), std::begin(g_peerHouses));
	g_peerHousesKnown = true;
}

bool V5Host::OthersStillPlaying()
{
	std::lock_guard<std::mutex> lock(g_lock);
	if (g_state != GameState::Running)
		return false;

	const auto now = Clock::now();
	for (auto& [house, slot] : g_slots)
	{
		if (slot.Peer != V5Host::LocalPeer && slot.Active() && now - slot.LastHeard < std::chrono::seconds(5))
			return true;
	}
	return false;
}

bool V5Host::PopLogLine(std::string& out)
{
	std::lock_guard<std::mutex> lock(g_lock);
	if (g_logLines.empty())
		return false;
	out = std::move(g_logLines.front());
	g_logLines.pop_front();
	return true;
}
