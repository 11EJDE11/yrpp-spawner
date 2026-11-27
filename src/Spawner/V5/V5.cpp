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

#include <Replay/ReplaySystem.h>
#include <Misc/Telemetry.h>
#include "V5.h"

void SendStatisticsOnNetworkAbort(); // Spawner/Statistics.cpp
#include "V5Net.h"
#include "V5HostClocked.h"

#include <Spawner/Spawner.h>
#include <Spawner/ProtocolZero.h>
#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <EventClass.h>
#include <HouseClass.h>
#include <IPXManagerClass.h>
#include <MapClass.h>
#include <MessageListClass.h>
#include <ScenarioClass.h>
#include <SessionClass.h>
#include <TacticalClass.h>
#include <UDPInterfaceClass.h>
#include <Unsorted.h>
#include <WWMessageBox.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef IS_HARDENED_VER
#include <SelfCRC.h>
// Private/EventVerification.cpp checks every unpacked event's house against the player the
// packet came from. V5 unpacks outside Process_Receive_Packet, so it must set that itself.
namespace NetworkEventsTemp
{
	extern int CurrentPacketPlayerId;
}
#endif

bool V5::Enabled = false;
bool V5::Active = false;
bool V5::RelayActive = false;
char V5::ServerIp[64] = "";
int V5::ServerPort = 50005;
unsigned int V5::GameId = 0;
int V5::Slot = 0;
unsigned long long V5::Token = 0;
int V5::BufferFrames = 1;
int V5::StartFrame = 0;
bool V5::HasRun = false;

namespace
{
	// ------------------------------------------------------------- engine bindings

	constexpr int EventSize = 0x6F;
	constexpr int HeaderSize = 0xE; // FRAMEINFO header the codec expects before the events
	constexpr int MaxBlobBudget = 700; // keeps a blob well inside one datagram

	// Host-clocked games go through the tunnel, whose datagrams are smaller.
	int BlobBudget() { return V5HostClocked::Enabled ? 500 : MaxBlobBudget; }

	struct RawQueue
	{
		int Count;
		int Head;
		int Tail;
		unsigned char Array[1];
	};

	RawQueue& DoListRaw() { return *reinterpret_cast<RawQueue*>(0x8B41F8); }
	constexpr int DoListMask = 0x3FFF;

	EventClass* DoListEntry(int index)
	{
		return reinterpret_cast<EventClass*>(&DoListRaw().Array[0] + (size_t)(index & DoListMask) * EventSize);
	}

	int& Session_MPlayerMax() { return *reinterpret_cast<int*>(0xA8B548); }
	unsigned int& ScenarioCRC() { return *reinterpret_cast<unsigned int*>(0xA8E7A8); }
	void* TheirSyncs() { return reinterpret_cast<void*>(0xAFA358); }

	bool PlayerWins() { return *reinterpret_cast<int*>(0xA8ECD0) != 0; }
	bool PlayerLoses() { return *reinterpret_cast<bool*>(0xA83D49); }
	bool PlayerAborts() { return *reinterpret_cast<int*>(0xA83D48) & 0xFF; }
	bool PlayerRestarts() { return *reinterpret_cast<int*>(0x8B41C0) != 0; }

	void Compute_Game_CRC() { reinterpret_cast<void(*)()>(0x64DAB0)(); }

	int Add_Compressed_Events(void* buf, int metasize, int maxahead, int startOffset, int breakWhen, int* outCount)
	{
		return reinterpret_cast<int(__fastcall*)(void*, int, int, int, int, int*)>(0x64B660)(buf, metasize, maxahead, startOffset, breakWhen, outCount);
	}

	int Breakup_Receive_Packet(void* buf, int size)
	{
		return reinterpret_cast<int(__fastcall*)(void*, int)>(0x64BDD0)(buf, size);
	}

	int Execute_DoList(int mplayerMax, int house, void* net, void* skipCrc, void* their)
	{
		return reinterpret_cast<int(__fastcall*)(int, int, void*, void*, void*)>(0x64C380)(mplayerMax, house, net, skipCrc, their);
	}

	// ------------------------------------------------------------- state

	bool g_barrierDone = false;
	bool g_failed = false;
	int g_lastInjected = -1;
	int g_nextLogFrame = 0;
	int g_lastExecuted = -1;
	int g_behind = 0;
	bool g_catchingUp = false;
	int g_catchUpFrames = 0;
	int g_skippedRenders = 0;
	int g_renderCounter = 0;
	DWORD g_lastRenderAt = 0;
	long long g_renderUsSum = 0;
	int g_renderCount = 0;
	int g_renderMsX10 = 0;
	int g_logicMsX10 = 0;

	// Stall accounting. The game paces itself slightly faster than the server's clock (whole
	// milliseconds per frame), so it routinely waits a fraction of a frame at the gate; only
	// waits of StallThresholdMs or more count as stalls.
	constexpr DWORD StallThresholdMs = 20;
	DWORD g_gateWaitMs = 0;
	DWORD g_totalStallMs = 0;
	DWORD g_windowStallMs = 0;
	int g_stallCount = 0;
	DWORD g_longestStallMs = 0;

	// Why the server refused to start the game, if it did.
	std::string g_startRefused;

	// Why this player's game ended, for the stats file the client reads afterwards.
	std::string g_endReason;
	int g_serverFps = 0;
	int g_rateChanges = 0;
	long long g_rttSum = 0;
	int g_rttSamples = 0;
	int g_rttMin = -1;
	int g_rttMax = -1;
	int g_maxBehind = 0;
	int g_desyncFrame = -1;

	int g_blobsSent = 0;
	int g_blobsReceived = 0;
	int g_eventsInjected = 0;

	// A game that switches from the lockstep: the orders kept for V5, and whether it has switched.
	std::vector<EventClass> g_heldForSwitch;
	bool g_switched = false;

	// The lockstep's own bookkeeping events, which mean nothing to V5.
	bool IsLockstepBookkeeping(const EventClass& event)
	{
		switch (static_cast<int>(event.Type))
		{
		case 0x00: // EMPTY
		case 0x19: // FRAMESYNC
		case 0x1B: // RESPONSE_TIME
		case 0x1C: // FRAMEINFO
		case 0x20: // TIMING
		case 0x21: // PROCESS_TIME
		case 0x25: // MEGAFRAMEINFO
		case 0x26: // PACKETTIMING
		case 0x30: // the spawner's ResponseTime2
			return true;
		default:
			return false;
		}
	}

	// Frame StartFrame, before anything of V5's runs: the lockstep has executed every frame
	// before it, so what is left of it goes, and V5 starts from there.
	void SwitchFromLockstep(int frame)
	{
		// What the lockstep had queued for this frame or later (FRAMEINFOs and the like).
		auto& doList = EventClass::DoList;
		std::vector<EventClass> keep;
		int dropped = 0;
		int droppedOrders = 0;
		for (int i = 0; i < doList.Count; ++i)
		{
			const auto& event = doList[i];
			if ((int)event.Frame < frame)
			{
				keep.push_back(event);
				continue;
			}

			++dropped;
			// Only the lockstep's bookkeeping should be left: an order this late means a player went
			// on sending orders through the lockstep past the point where it held them back.
			if (!IsLockstepBookkeeping(event) && ++droppedOrders <= 10)
			{
				Debug::Log("[V5] WARNING: dropped an order at the switch: type %d from house %d for frame %u\n",
					(int)event.Type, (int)event.HouseIndex, event.Frame);
			}
		}
		doList.Init();
		for (auto& event : keep)
			doList.Add(event);

		// The order codec reuses unit lists it has sent before. In the lockstep this player never
		// decoded its own; in V5 it does, so start from no reused lists, as a new game does.
		std::memset(reinterpret_cast<void*>(0xAFA338), 0, 8 * sizeof(int)); // SendPacketTheirFrames
		std::memset(reinterpret_cast<void*>(0xAFA42C), 0, 8 * sizeof(int)); // SendPacketMyFrames

		V5::ApplyEngineSettings();

		// The held orders were given before anything now in the OutList: they go first.
		auto& outList = EventClass::OutList;
		std::vector<EventClass> newer;
		for (int i = 0; i < outList.Count; ++i)
			newer.push_back(outList[i]);
		outList.Init();
		for (auto& event : g_heldForSwitch)
			outList.Add(event);
		for (auto& event : newer)
			outList.Add(event);

		Debug::Log("[V5] switched from the lockstep at frame %d: dropped %d of its queued events, %d orders kept for V5\n",
			frame, dropped, (int)g_heldForSwitch.size());
		g_heldForSwitch.clear();
		g_switched = true;
	}

	std::wstring Widen(const std::string& s)
	{
		std::wstring out;
		if (s.empty())
			return out;
		const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
		out.resize(n);
		MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n);
		return out;
	}

	std::string Narrow(const wchar_t* s)
	{
		if (!s || !*s)
			return {};
		const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
		std::string out(n > 0 ? n - 1 : 0, '\0');
		if (n > 1)
			WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n, nullptr, nullptr);
		return out;
	}

	void Print(const std::wstring& text, int colorScheme = -1)
	{
		MessageListClass::Instance.PrintMessage(text.c_str(), 0x96 * 3, colorScheme, true);
	}

	void DrainNetLog()
	{
		std::string line;
		while (V5Net::PopLogLine(line))
			Debug::Log("%s (frame %d)\n", line.c_str(), (int)Unsorted::CurrentFrame);
		V5HostClocked::DrainLog();
	}

	// Keeps the window and the battlefield responsive while we wait on the network, the way
	// Wait_For_Players does.
	void PumpWhileWaiting(DWORD waitedMs)
	{
		static DWORD lastUi = 0;

		// A host-clocked game's V5 datagrams arrive on the engine socket, which is read only when
		// its window messages are handled - as WWKeyboardClass::Check (0x54F000) has them handled.
		if (V5HostClocked::Enabled)
			reinterpret_cast<void(__fastcall*)()>(0x5D4D50)(); // Windows_Message_Handler

		Game::CallBack();

		const DWORD now = timeGetTime();
		if (waitedMs > 50 && now - lastUi >= 16 && Game::SpecialDialog == 0 && Game::IsFocused)
		{
			lastUi = now;
			DWORD key = 0;
			int x = 0, y = 0;
			MapClass::Instance.GetInputAndUpdate(key, x, y);
			Game::KeyboardProcess(key);
			if (TacticalClass::Instance)
				TacticalClass::Instance->Update();
			MapClass::Instance.Render();
		}

		Sleep(waitedMs > 50 ? 1 : 0);
	}

	// ------------------------------------------------------------- uplink

	void PackOutList()
	{
		auto& doList = DoListRaw();

		for (int guard = 0; guard < 16 && EventClass::OutList.Count > 0; ++guard)
		{
			unsigned char buf[MaxBlobBudget + 64];
			std::memset(buf, 0, sizeof(buf));

			// The codec also queues the events into our own DoList, stamped MaxAhead ahead.
			// In V5 our commands only execute when the server's closure brings them back, so
			// take those entries straight back out.
			const int savedCount = doList.Count;
			const int savedTail = doList.Tail;

			int packed = 0;
			const int size = Add_Compressed_Events(buf, BlobBudget(), Game::Network::MaxAhead, HeaderSize,
				EventClass::OutList.Count, &packed);

			doList.Count = savedCount;
			doList.Tail = savedTail;

			if (packed <= 0 || size <= HeaderSize)
			{
				Debug::Log("[V5] packer produced nothing (size %d, packed %d, outlist %d) - dropping %d events\n",
					size, packed, EventClass::OutList.Count, EventClass::OutList.Count);
				EventClass::OutList.Init();
				break;
			}

			std::vector<uint8_t> blob(buf + HeaderSize, buf + size);
			Debug::Log("[V5] sent blob: %d events, %d bytes, frame %d\n", packed, (int)blob.size(), (int)Unsorted::CurrentFrame);
			V5Net::QueueCommand(std::move(blob));
			++g_blobsSent;
		}
	}

	// ------------------------------------------------------------- downlink

	bool InjectBlob(int frame, uint8_t house, const std::vector<uint8_t>& blob)
	{
		std::vector<unsigned char> buf(HeaderSize + blob.size());
		buf[0] = static_cast<unsigned char>(EventType::FrameInfo);
		buf[1] = 0;
		buf[2] = house;
		std::memcpy(&buf[3], &frame, 4);
		std::memcpy(&buf[HeaderSize], blob.data(), blob.size());

#ifdef IS_HARDENED_VER
		NetworkEventsTemp::CurrentPacketPlayerId = house;
#endif

		auto& doList = DoListRaw();
		const int headerIndex = doList.Tail;
		const int countBefore = doList.Count;

		const int added = Breakup_Receive_Packet(buf.data(), (int)buf.size());
		if (added < 0)
		{
			Debug::Log("[V5] DoList full while unpacking frame %d house %d\n", frame, house);
			return false;
		}

		// The first entry is the FRAMEINFO header itself. It carries no CRC in V5 (the server
		// compares CRCs), so mark it done before Execute_DoList can compare it.
		if (doList.Count > countBefore)
		{
			auto* header = DoListEntry(headerIndex);
			if (header->Type == EventType::FrameInfo)
				header->IsExecuted = true;
		}

		if (added - 1 > 0)
			g_eventsInjected += added - 1;
		return true;
	}

	void InjectFrames(int upTo)
	{
		V5Net::Frame frame;
		while (true)
		{
			// Peek-by-pop: frames come out in order and only once closed.
			if (V5Net::ClosedThrough() < 0)
				return;
			if (!V5Net::PopFrame(frame))
				break;

			for (auto& blob : frame.Blobs)
			{
				++g_blobsReceived;
				InjectBlob(frame.Number, blob.House, blob.Data);
			}

			g_lastInjected = frame.Number;
			if (frame.Number >= upTo)
				break;
		}
	}

	void FailGame(const std::wstring& message);

	// ------------------------------------------------------------- control messages

	void SyncDump(int frame, uint32_t crc)
	{
		// Ares's SYNC writer draws a random number; keep the dump from touching the simulation.
		Randomizer saved;
		std::memcpy(&saved, &ScenarioClass::Instance->Random, sizeof(saved));

		alignas(EventClass) unsigned char raw[sizeof(EventClass)] {};
		auto* ev = reinterpret_cast<EventClass*>(raw);
		ev->Type = EventType::FrameInfo;
		ev->HouseIndex = (char)HouseClass::CurrentPlayer->ArrayIndex;
		ev->Frame = (unsigned int)frame;
		ev->FrameInfo.CRC = crc;

		// The same dump the lockstep's desync path writes: the full one when MPDEBUG is on.
		if (Game::EnableMPSyncDebug)
			EventClass::Print_CRCs_All_Players(0, ev);
		else
			EventClass::Print_CRCs_Current_Player(ev);

		std::memcpy(&ScenarioClass::Instance->Random, &saved, sizeof(saved));
	}

	void HandleCtrl()
	{
		V5Net::Ctrl ctrl;
		while (V5Net::PopCtrl(ctrl))
		{
			const auto& p = ctrl.Payload;
			switch (ctrl.Type)
			{
			case 1: // status
			{
				if (p.empty())
					break;
				std::string line = "[V5] status:";
				const int n = p[0];
				for (int i = 0; i < n && 1 + (i + 1) * 10 <= (int)p.size(); ++i)
				{
					const uint8_t* e = &p[1 + i * 10];
					uint16_t rtt, behind, silent;
					std::memcpy(&rtt, e + 3, 2);
					std::memcpy(&behind, e + 5, 2);
					std::memcpy(&silent, e + 7, 2);
					char part[96];
					sprintf_s(part, " [slot %u house %d state %u rtt %u behind %u silent %ums copies %u]",
						e[0], e[1] == 0xFF ? -1 : e[1], e[2], rtt, behind, silent, e[9]);
					line += part;
				}
				// Status arrives every second; keep the log readable.
				static int counter = 0;
				if ((counter++ % 10) == 0)
					Debug::Log("%s\n", line.c_str());
				break;
			}
			case 2: // desync
			{
				if (p.size() < 5)
					break;
				int frame;
				std::memcpy(&frame, p.data(), 4);
				const int n = p[4];
				std::string line = "[V5] DESYNC reported by server at frame " + std::to_string(frame) + ":";
				uint32_t mine = 0;
				for (int i = 0; i < n && 5 + (i + 1) * 5 <= (int)p.size(); ++i)
				{
					const uint8_t slot = p[5 + i * 5];
					uint32_t crc;
					std::memcpy(&crc, &p[6 + i * 5], 4);
					char part[48];
					sprintf_s(part, " slot %u=%08X", slot, crc);
					line += part;
					if (slot == V5::Slot)
						mine = crc;
				}
				Debug::Log("%s\n", line.c_str());
				Print(L"V5: out of sync detected at frame " + std::to_wstring(frame) + L" - writing sync log", 0);

				if (g_desyncFrame < 0)
					g_desyncFrame = frame;
				Telemetry::OnDesync(frame, "v5", (int)mine);

				static bool dumped = false;
				if (!dumped)
				{
					dumped = true;
					SyncDump(frame, mine);
				}
				break;
			}
			case 5: // removed (out of sync with the majority)
			{
				if (!p.empty() && p[0] == V5::Slot)
				{
					Debug::Log("[V5] the server removed us: out of sync with the majority\n");
					g_endReason = "removed: out of sync";
					FailGame(L"V5: your game went out of sync with the other players, so you were removed from the match.\n\n"
						L"The others keep playing. A sync log (SYNC*.TXT) was written for the developers.");
					return;
				}
				break;
			}
			case 6: // clock rate changed
			{
				if (p.size() >= 2)
				{
					uint16_t fps;
					std::memcpy(&fps, p.data(), 2);
					++g_rateChanges;
					Debug::Log("[V5] server clock now %u fps\n", fps);
				}
				break;
			}
			case 3: // notice
			{
				const std::string text(p.begin(), p.end());
				Debug::Log("[V5] notice: %s\n", text.c_str());
				Print(L"V5: " + Widen(text));
				break;
			}
			case 4: // start refused
			{
				const std::string text(p.begin(), p.end());
				Debug::Log("[V5] start refused: %s\n", text.c_str());
				g_startRefused = text;
				break;
			}
			case 7: // a host-clocked game's host handed the sequencer over
			{
				if (p.size() >= 5 && V5HostClocked::Enabled)
				{
					uint32_t term;
					std::memcpy(&term, p.data() + 1, 4);
					V5HostClocked::OnNewHost(p[0], term);
				}
				break;
			}
			case 8: // out of sync with no majority: the game ends for everyone
			{
				Debug::Log("[V5] the server ended the game: out of sync with no majority\n");
				g_endReason = "ended: out of sync";
				FailGame(L"V5: the game went out of sync, and with no majority to keep playing it has ended.\n\n"
					L"A sync log (SYNC*.TXT) was written for the developers.");
				return;
			}
			default:
				break;
			}
		}
	}

	// ------------------------------------------------------------- barrier

	std::vector<std::pair<uint8_t, uint8_t>> BuildSlotHouseMap()
	{
		std::vector<std::pair<uint8_t, uint8_t>> map;
		const auto* config = Spawner::GetConfig();

		for (int i = 0; i < 8; ++i)
		{
			const auto& player = config->Players[i];
			if (!player.IsHuman || player.Port <= 0 || player.Port > 255)
				continue;

			for (const auto pHouse : HouseClass::Array)
			{
				if (pHouse->IsHumanPlayer && !wcscmp(pHouse->UIName, player.Name))
				{
					map.emplace_back((uint8_t)player.Port, (uint8_t)pHouse->ArrayIndex);
					break;
				}
			}
		}

		return map;
	}

	void FailGame(const std::wstring& message)
	{
		if (g_failed)
			return;
		g_failed = true;
		if (g_endReason.empty())
			g_endReason = Narrow(message.c_str());
		Debug::Log("[V5] ending game: %ls\n", message.c_str());
		Telemetry::Note("v5_fail", Narrow(message.c_str()).c_str());
		DrainNetLog();
		SendStatisticsOnNetworkAbort();
		WWMessageBox::Instance.Process(message.c_str(), L"OK", nullptr, nullptr);
		Game::IsActive = false;
		V5::Shutdown(2);
	}

	bool RunBarrier()
	{
		uint32_t contentKey = 0;
#ifdef IS_HARDENED_VER
		contentKey = SelfCRC::NetKey;
#endif
		const auto map = BuildSlotHouseMap();
		const int house = HouseClass::CurrentPlayer ? HouseClass::CurrentPlayer->ArrayIndex : 0;

		// A host-clocked game's slots are the houses, which every machine numbers the same way.
		if (V5HostClocked::Enabled)
		{
			V5::Slot = house;
			V5Net::SetSlot((uint8_t)house);
			V5HostClocked::NoteHouses();
		}

		std::string mapText;
		for (auto& [slot, h] : map)
			mapText += " " + std::to_string(slot) + "->" + std::to_string(h);
		Debug::Log("[V5] ready at frame %d: house %d scenarioCRC %08X contentKey %08X fps %d slots:%s\n",
			(int)Unsorted::CurrentFrame, house, ScenarioCRC(), contentKey, (int)Game::Network::RequestedFPS, mapText.c_str());

		V5Net::SetHello((uint8_t)house, (uint32_t)Unsorted::CurrentFrame, ScenarioCRC(), contentKey,
			(uint16_t)Game::Network::RequestedFPS, map,
			Narrow(Spawner::GetConfig()->Players[0].Name), true);

		const DWORD start = timeGetTime();
		DWORD lastLog = start;
		while (true)
		{
			DrainNetLog();
			HandleCtrl();

			const auto state = V5Net::GetState();
			if (state == V5Net::State::Failed || state == V5Net::State::Ended)
			{
				std::string err = !g_startRefused.empty() ? "The server refused to start: " + g_startRefused : V5Net::GetError();
				FailGame(L"V5: the game could not start.\n\n" + Widen(err.empty() ? std::string("The server ended the game.") : err));
				return false;
			}

			if (state == V5Net::State::Running && V5Net::ClosedThrough() >= (int)Unsorted::CurrentFrame)
				break;

			const DWORD now = timeGetTime();
			if (now - lastLog >= 2000)
			{
				lastLog = now;
				Debug::Log("[V5] waiting for game start (%lus, state %d)\n", (now - start) / 1000, (int)state);
			}

			if (now - start > 180000)
			{
				FailGame(L"V5: timed out waiting for the other players to load.");
				return false;
			}

			PumpWhileWaiting(now - start);
		}

		Debug::Log("[V5] game started at frame %d after %lums\n", (int)Unsorted::CurrentFrame, timeGetTime() - start);
		return true;
	}

	void SampleStats()
	{
		const int frame = Unsorted::CurrentFrame;
		if (g_behind > g_maxBehind)
			g_maxBehind = g_behind;
		if ((frame % 60) != 0)
			return;

		const auto s = V5Net::GetStats();
		g_serverFps = s.ServerFps;
		if (s.RttMs >= 0)
		{
			g_rttSum += s.RttMs;
			++g_rttSamples;
			if (g_rttMin < 0 || s.RttMs < g_rttMin)
				g_rttMin = s.RttMs;
			if (s.RttMs > g_rttMax)
				g_rttMax = s.RttMs;
		}
	}

	// Written at the end of every V5 game; the client reads it to show a summary in the lobby.
	void WriteStatsFile(int reason)
	{
		FILE* f = nullptr;
		if (fopen_s(&f, "V5Stats.ini", "w") != 0 || !f)
			return;

		const auto s = V5Net::GetStats();
		const double loss = s.DownReceived + s.DownLost ? 100.0 * s.DownLost / (s.DownReceived + s.DownLost) : 0.0;
		fprintf(f, "[V5]\n");
		fprintf(f, "GameId=%08X\n", V5::GameId);
		fprintf(f, "Server=%s:%d\n", V5::ServerIp, V5::ServerPort);
		fprintf(f, "Slot=%d\n", V5::Slot);
		fprintf(f, "Frames=%d\n", (int)Unsorted::CurrentFrame);
		fprintf(f, "ShutdownReason=%d\n", reason);
		fprintf(f, "EndReason=%s\n", g_endReason.c_str());
		fprintf(f, "RttAvgMs=%d\n", g_rttSamples ? (int)(g_rttSum / g_rttSamples) : -1);
		fprintf(f, "RttMinMs=%d\n", g_rttMin);
		fprintf(f, "RttMaxMs=%d\n", g_rttMax);
		fprintf(f, "DownlinkLossPercent=%.2f\n", loss);
		fprintf(f, "Stalls=%d\n", g_stallCount);
		fprintf(f, "StallMs=%lu\n", g_totalStallMs);
		fprintf(f, "LongestStallMs=%lu\n", g_longestStallMs);
		fprintf(f, "CatchUpFrames=%d\n", g_catchUpFrames);
		fprintf(f, "MaxBehindFrames=%d\n", g_maxBehind);
		fprintf(f, "SkippedRenders=%d\n", g_skippedRenders);
		fprintf(f, "ServerFps=%d\n", g_serverFps);
		fprintf(f, "RateChanges=%d\n", g_rateChanges);
		fprintf(f, "DesyncFrame=%d\n", g_desyncFrame);
		fprintf(f, "CommandsSent=%u\n", s.CommandsQueued);
		fprintf(f, "LogicMs=%.1f\n", g_logicMsX10 / 10.0);
		fprintf(f, "RenderMs=%.1f\n", g_renderMsX10 / 10.0);
		fclose(f);
	}

	void LogPeriodic()
	{
		const int frame = Unsorted::CurrentFrame;
		if (frame < g_nextLogFrame)
			return;
		g_nextLogFrame = frame + 600;

		const auto s = V5Net::GetStats();
		const double loss = s.DownReceived + s.DownLost ? 100.0 * s.DownLost / (s.DownReceived + s.DownLost) : 0.0;
		Debug::Log("[V5] frame=%d closed=%d behind=%d rtt=%dms downRecv=%u downLost=%u(%.2f%%) dup=%u upSent=%u "
			"cmds=%u acked=%u unacked=%u blobsIn=%d events=%d stalls(>=20ms)=%d stallMs(window)=%lu stallMs(total)=%lu longest=%lums gateWaitMs=%lu "
			"catchupFrames=%d skippedRenders=%d logic=%.1fms render=%.1fms relay=%u/%u lastDown=%dms fps=%d\n",
			frame, s.ClosedThrough, g_behind, s.RttMs, s.DownReceived, s.DownLost, loss, s.DownDuplicates, s.UpSent,
			s.CommandsQueued, s.CommandsAcked, s.Unacked, g_blobsReceived, g_eventsInjected, g_stallCount,
			g_windowStallMs, g_totalStallMs, g_longestStallMs, g_gateWaitMs, g_catchUpFrames, g_skippedRenders,
			g_logicMsX10 / 10.0, g_renderMsX10 / 10.0, s.RelaySent, s.RelayReceived, s.LastDownAgeMs, s.ServerFps);
		g_windowStallMs = 0;
	}

	void UpdatePerf()
	{
		auto& ticks = Game::Network::ProcessingTicks;
		auto& frames = Game::Network::ProcessingFrames;
		if (frames >= 128)
		{
			const int processX10 = ticks * 10 / frames;
			// Render: per frame drawn. Logic: Process less the drawing actually done, spread over
			// every frame - frames skipped drew nothing, so taking a whole render off each would
			// make logic look cheaper than it is when the render skip is drawing fewer.
			g_renderMsX10 = g_renderCount ? (int)(g_renderUsSum / g_renderCount / 100) : 0;
			const int renderShareX10 = (int)(g_renderUsSum / 100 / frames);
			g_logicMsX10 = std::max(0, processX10 - renderShareX10);
			g_renderUsSum = 0;
			g_renderCount = 0;
			ticks = 0;
			frames = 0;
		}
	}
}

// ================================================================= public

void V5::Init()
{
	if (!Enabled || Active)
		return;

	if (V5HostClocked::Enabled)
	{
		if (!V5HostClocked::Start())
		{
			Debug::Log("[V5] failed to start the host-clocked transport\n");
			return;
		}

		remove("V5Stats.ini");
		Active = true;
		g_barrierDone = false;
		g_failed = false;
		g_lastInjected = -1;
		g_nextLogFrame = 0;
		DrainNetLog();
		Debug::Log("[V5] enabled: host-clocked, %s, buffer %d frame(s)\n",
			V5HostClocked::IsHost ? "this player is the host" : "through the connection to the host", BufferFrames);
		return;
	}

	V5Net::Config config;
	config.ServerIp = inet_addr(ServerIp);
	config.ServerPort = (uint16_t)ServerPort;
	config.GameId = GameId;
	config.Slot = (uint8_t)Slot;
	config.Token = Token;

	if (!V5Net::Start(config))
	{
		Debug::Log("[V5] failed to start the transport (server %s:%d)\n", ServerIp, ServerPort);
		return;
	}

	if (UDPInterfaceClass::Instance)
		V5Net::SetRelaySocket((uintptr_t)UDPInterfaceClass::Instance->Socket);

	remove("V5Stats.ini");

	Active = true;
	RelayActive = true;
	g_barrierDone = false;
	g_failed = false;
	g_lastInjected = -1;
	g_nextLogFrame = 0;
	DrainNetLog();
	Debug::Log("[V5] enabled: server %s:%d game %08X slot %d buffer %d frame(s)\n", ServerIp, ServerPort, GameId, Slot, BufferFrames);
}

bool V5::Running()
{
	return Active && (int)Unsorted::CurrentFrame >= StartFrame;
}

void V5::ApplyEngineSettings()
{
	// The whole of Queue_AI_Multiplayer is replaced, so none of the latency machinery runs. The
	// frame rate is fixed for the game: it is sync-critical and only the sequencer's clock varies
	// the pace. Set on every machine at the same frame, so the game stays in step.
	ProtocolZero::Enable = false;
	Game::Network::FrameSendRate = 1;
	Game::Network::MaxAhead = 2;
	const int speed = Spawner::GetConfig()->GameSpeed;
	Game::Network::RequestedFPS = speed <= 0 ? 60 : speed == 1 ? 45 : 60 / speed;
}

void V5::BeforeSwitch()
{
	// An order sent now executes MaxAhead frames on, once the next send comes round. From the point
	// where that could be the switch frame or later, orders are kept for V5; keeping one a little
	// early only costs it a few frames, the same for everyone, as no one else ever gets it.
	const int frame = Unsorted::CurrentFrame;
	if (frame + Game::Network::MaxAhead + Game::Network::FrameSendRate + 1 < StartFrame)
		return;

	auto& outList = EventClass::OutList;
	int kept = 0;
	for (int i = 0; i < outList.Count; ++i)
	{
		if (!IsLockstepBookkeeping(outList[i]))
		{
			g_heldForSwitch.push_back(outList[i]);
			++kept;
		}
	}
	outList.Init();

	if (kept)
		Debug::Log("[V5] frame %d: kept %d orders for V5, which takes over at frame %d\n", frame, kept, StartFrame);
}

void V5::QueueAI()
{
	if (g_failed)
		return;

	if (StartFrame > 0 && !g_switched)
		SwitchFromLockstep(Unsorted::CurrentFrame);

	DrainNetLog();

	// The sync CRC for this frame, at the same point the engine takes it.
	Compute_Game_CRC();
	const int frame = Unsorted::CurrentFrame;
	EventClass::LatestFramesCRC[frame & 0xFF] = EventClass::CurrentFrameCRC;
	ReplaySystem::ExternalQueue_CaptureCRC();

	if (!g_barrierDone)
	{
		if (!RunBarrier())
			return;
		g_barrierDone = true;
		V5::HasRun = true;
		g_lastExecuted = frame - 1;
	}

	V5Net::ReportCrc(frame, EventClass::CurrentFrameCRC);

	// Our commands go to the server only.
	PackOutList();

	UpdatePerf();
	const int closedBefore = V5Net::ClosedThrough();
	g_behind = std::max(0, closedBefore - frame);
	uint8_t flags = g_catchingUp ? 1 : 0;
	V5Net::SetPacing(frame, g_behind, g_logicMsX10, g_renderMsX10, flags);
	V5Net::FlushUp();

	// Wait until the server has closed this frame.
	if (V5Net::ClosedThrough() < frame)
	{
		const DWORD start = timeGetTime();
		DWORD lastNotice = start;
		bool noticed = false;

		while (V5Net::ClosedThrough() < frame)
		{
			const auto state = V5Net::GetState();
			if (state == V5Net::State::Ended || state == V5Net::State::Failed)
			{
				const std::string err = V5Net::GetError();
				FailGame(err.empty() ? std::wstring(L"V5: the server ended the game.") : L"V5: " + Widen(err));
				return;
			}

			const DWORD now = timeGetTime();
			const DWORD waited = now - start;

			if (waited >= 1000 && now - lastNotice >= 3000)
			{
				lastNotice = now;
				noticed = true;
				const auto s = V5Net::GetStats();
				Debug::Log("[V5] stalled %lums at frame %d (closed %d, last DOWN %dms ago, rtt %d)\n",
					waited, frame, s.ClosedThrough, s.LastDownAgeMs, s.RttMs);
				Print(L"V5: waiting for the server (your connection)...", 0);
			}

			// A host-clocked game's host removes a player it hasn't heard for 30 s, and says so if it
			// hears it again; as long without frames means the host has gone.
			if (waited >= (V5HostClocked::Enabled ? 30000u : 120000u))
			{
				FailGame(L"V5: lost connection to the server.");
				return;
			}

			V5Net::SetPacing(frame, 0, g_logicMsX10, g_renderMsX10, 2);
			PumpWhileWaiting(waited);
			DrainNetLog();

			// A host-clocked game's host stops closing frames when it hands over, and says who the
			// new host is in a control entry: it has to be read while waiting, too.
			if (V5HostClocked::Enabled)
				HandleCtrl();
		}

		const DWORD stalled = timeGetTime() - start;
		g_gateWaitMs += stalled;
		if (stalled >= StallThresholdMs)
		{
			++g_stallCount;
			g_totalStallMs += stalled;
			g_windowStallMs += stalled;
		}
		if (stalled > g_longestStallMs)
			g_longestStallMs = stalled;
		if (noticed || stalled >= 250)
			Debug::Log("[V5] stall ended after %lums at frame %d\n", stalled, frame);
	}

	// Unpack every closed frame we have not unpacked yet, ours included, bounded so a long
	// catch-up cannot overfill the DoList.
	InjectFrames(frame + 900);
	HandleCtrl();

	// The replay recorder's steps from Queue_AI_Multiplayer, which this replaces.
	ReplaySystem::ExternalQueue_BeforeExecute();
	if (!Execute_DoList(Session_MPlayerMax(), 0, &IPXManagerClass::Instance, nullptr, TheirSyncs()))
	{
		Debug::Log("[V5] Execute_DoList failed at frame %d\n", frame);
	}
	ReplaySystem::ExternalQueue_AfterExecute();

	// Drop executed and stale entries from the head, as Queue_AI_Multiplayer does.
	auto& doList = DoListRaw();
	while (doList.Count > 0)
	{
		auto* head = DoListEntry(doList.Head);
		if (!head->IsExecuted && frame <= (int)head->Frame)
			break;
		doList.Head = (doList.Head + 1) & DoListMask;
		--doList.Count;
	}

	g_lastExecuted = frame;
	const int closed = V5Net::ClosedThrough();
	g_behind = std::max(0, closed - frame);

	const bool wasCatchingUp = g_catchingUp;
	g_catchingUp = g_behind > BufferFrames + 2;
	if (g_catchingUp)
		++g_catchUpFrames;
	if (g_catchingUp != wasCatchingUp && (g_behind > 30 || wasCatchingUp))
		Debug::Log("[V5] catch-up %s at frame %d (behind %d)\n", g_catchingUp ? "started" : "finished", frame, g_behind);

	SampleStats();
	LogPeriodic();
}

void V5::OnAfterMainLoop()
{
	V5HostClocked::Tick();

	if (!Active)
		return;

	if (!Game::IsActive || PlayerWins() || PlayerLoses() || PlayerAborts() || PlayerRestarts())
		Shutdown(0);
}

void V5::Shutdown(int reason)
{
	if (!Active)
		return;

	Active = false;
	DrainNetLog();
	const auto s = V5Net::GetStats();
	Debug::Log("[V5] shutting down (reason %d) at frame %d: stalls=%d stallMs=%lu longest=%lums catchupFrames=%d rtt=%d downLost=%u/%u\n",
		reason, (int)Unsorted::CurrentFrame, g_stallCount, g_totalStallMs, g_longestStallMs, g_catchUpFrames,
		s.RttMs, s.DownLost, s.DownReceived + s.DownLost);
	if (g_endReason.empty())
		g_endReason = PlayerWins() ? "won" : PlayerLoses() ? "lost" : PlayerAborts() ? "left" : "ended";
	WriteStatsFile(reason);
	V5Net::Stop((uint8_t)reason);
	V5HostClocked::Stop();
}

bool V5::SkipFrameWait()
{
	return Active && g_barrierDone && g_behind > BufferFrames + 1;
}

bool V5::SkipRender()
{
	if (!Active || !g_catchingUp || g_behind <= 8)
		return false;

	// Far behind: draw only occasionally so the screen still moves.
	const DWORD now = timeGetTime();
	if (now - g_lastRenderAt >= 100)
	{
		g_lastRenderAt = now;
		return false;
	}

	++g_skippedRenders;
	return true;
}

void V5::NoteRenderCost(int microseconds)
{
	g_renderUsSum += microseconds;
	++g_renderCount;
	g_lastRenderAt = timeGetTime();
}

// ================================================================= hooks

// Queue_AI_Multiplayer: replaced outright in V5 mode. 0x648340 is a bare `retn`, so returning
// there leaves the stack exactly as the caller set it up.
DEFINE_HOOK(0x6475F0, QueueAIMultiplayer_V5, 0x5)
{
	enum { Return = 0x648340 };

	if (!V5::Active)
		return 0;

	// A host-clocked game can start in the lockstep and switch later.
	if (!V5::Running())
	{
		V5::BeforeSwitch();
		return 0;
	}

	V5::QueueAI();
	return Return;
}

// Wait_To_Exit, run once the match is over: it waits up to 600 ticks (10 s) for every peer's
// FRAMESYNC to show it reached the final frame before going to the score screen. In V5 that
// can never arrive - the lockstep never ran over the engine's connections - and it proves
// nothing anyway: the server ordered every command, so every player ends on the same frame.
DEFINE_HOOK(0x648350, WaitToExit_V5, 0x5)
{
	enum { Return = 0x648340 };

	// Only a game V5 ran: one that stayed in the lockstep (an automatic one that never switched)
	// needs the engine's wait like any other.
	if (!V5::Enabled || (!V5::RelayActive && !V5HostClocked::Enabled) || !V5::HasRun)
		return 0;

	Debug::Log("[V5] skipping the engine's end-of-game peer wait at frame %d\n", (int)Unsorted::CurrentFrame);
	return Return;
}

// Sync_Delay's multiplayer wait. While catching up, skip the wait and go straight to the
// frame-rate bookkeeping at the end.
DEFINE_HOOK(0x55E1BC, SyncDelay_V5CatchUp, 0x6)
{
	enum { SkipWait = 0x55E33B };

	if (V5::SkipFrameWait())
		return SkipWait;

	return 0;
}
