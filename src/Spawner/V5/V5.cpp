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
#include "V5Host.h"
#include "V5.h"

void SendStatisticsOnNetworkAbort(); // Spawner/Statistics.cpp
#include "V5Net.h"
#include "V5HostClocked.h"

#include <Spawner/Spawner.h>
#include <Spawner/ProtocolZero.h>
#include <Spawner/RenderSkip.h>
#include <Ext/Session/Body.h>
#include <Misc/Bugfixes.OrderLimit.h>
#include <UI/DesyncDialog.h>
#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <EventClass.h>
#include <HouseClass.h>
#include <IPXManagerClass.h>
#include <MapClass.h>
#include <MessageListClass.h>
#include <ScenarioClass.h>
#include <SessionClass.h>
#include <TheirSync.h>
#include <TacticalClass.h>
#include <Timer.h>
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
void EventVerification_SetPacketSender(int house);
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
bool V5::SmoothSwitch = false;
bool V5::TrimBacklog = true;
bool V5::HasRun = false;

namespace
{
	// ------------------------------------------------------------- engine bindings

	constexpr int EventSize = 0x6F;
	constexpr uint8_t ByeCrashed = 9; // the BYE's reason when this player's game crashed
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

	// EventClass::DoList with its Head and Tail writable (QueueClass keeps them private).
	RawQueue& DoListRaw() { return *reinterpret_cast<RawQueue*>(&EventClass::DoList); }
	constexpr int DoListMask = 0x3FFF;
	// Room kept in the DoList (16384 events) while unpacking frames ahead of the game, more than any one
	// frame can hold: a full DoList drops events, and the player that dropped them desyncs (tun53: a
	// player 734 frames behind after a takeover unpacked them all).
	constexpr int DoListReserve = 2048;
	bool DoListNearlyFull() { return DoListRaw().Count > DoListMask + 1 - DoListReserve; }

	EventClass* DoListEntry(int index)
	{
		return reinterpret_cast<EventClass*>(&DoListRaw().Array[0] + (size_t)(index & DoListMask) * EventSize);
	}

	static_assert(offsetof(SessionClass, MPlayerMax) == 0x310); // Session_MPlayerMax, 0xA8B548
	int& Session_MPlayerMax() { return SessionClass::Instance.MPlayerMax; }
	unsigned int& ScenarioCRC() { return Game::ScenarioCRC; }
	void* TheirSyncs() { return TheirSync::Array; }

	bool PlayerWins() { return Game::PlayerWins != 0; }
	bool PlayerLoses() { return Game::PlayerLoses; }
	bool PlayerAborts() { return Game::PlayerAborts; }
	bool PlayerRestarts() { return Game::PlayerRestarts != 0; }

	void Compute_Game_CRC() { Game::ComputeFrameCRC(); }

	int Add_Compressed_Events(void* buf, int metasize, int maxahead, int startOffset, int breakWhen, int* outCount)
	{
		return EventClass::AddCompressedEvents(buf, metasize, maxahead, startOffset, breakWhen, outCount);
	}

	int Breakup_Receive_Packet(void* buf, int size)
	{
		return EventClass::BreakupReceivePacket(buf, size);
	}

	int Execute_DoList(int mplayerMax, int house, void* net, void* skipCrc, void* their)
	{
		return EventClass::ExecuteDoList(mplayerMax, house, net, skipCrc, their);
	}

	// ------------------------------------------------------------- state

	bool g_barrierDone = false;
	bool g_failed = false;
	int g_lastInjected = -1;
	int g_nextLogFrame = 0;
	int g_lastExecuted = -1;
	int g_behind = 0;
	bool g_catchingUp = false;
	int g_behindRun = 0; // frames in a row with a closed frame already waiting
	int g_lagRun = 0;    // frames in a row 2+ behind
	bool g_trimming = false; // TrimBacklog: drawing less until caught up
	int g_trims = 0;
	int g_catchUpFrames = 0;
	int g_skippedRenders = 0;
	int g_renderCounter = 0;
	DWORD g_lastRenderAt = 0;
	long long g_renderUsSum = 0;
	int g_renderCount = 0;
	int g_windowCatchUpSkips = 0; // renders SkipRender dropped in UpdatePerf's window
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

	// How many commands this player had sent after its last batch of waiting orders (OrderLimit).
	uint32_t g_waitingSentThrough = 0;
	int g_waitingSentAt = 0;

	// After the switch, the lockstep's FRAMESYNC keeps going out for a while, as Wait_To_Exit sends it at
	// the end of a game: a player still a frame or two short of the switch needs one more from each of the
	// others, and the lockstep never resends one (switch18: a lagging player lost RU -> BR's last four at
	// 12% loss and waited at frame 1044 until the 22 s kick, then left).
	constexpr DWORD LockstepTailMs = 10000;
	constexpr DWORD LockstepTailEveryMs = 250;
	DWORD g_tailUntil = 0;
	DWORD g_tailLast = 0;
	int g_tailSent = 0;

	// The lockstep's settings while V5's are in force (ApplyEngineSettings).
	struct LockstepSettings
	{
		bool Saved = false;
		bool ProtocolZero = false;
		int FrameSendRate = 0;
		int MaxAhead = 0;
		int RequestedFPS = 0;
	};
	LockstepSettings g_lockstep;

	// Desyncs in a host-clocked game. The sequencer stops its clock and says so in a DESYNC entry
	// (see V5Host::ResolveDesync*); this player's desync panel opens once for each such pause.
	bool g_dumped = false;
	int g_handledPauseId = -1;
	int g_perfReports = 0; // UpdatePerf's windows grow from 16 frames to 128 with each report
	int g_perfWarmupFrames = 30;   // frames left out before the first window
	int g_perfLastTicks = 0;       // ProcessingTicks/Frames last frame, for each frame's own cost
	int g_perfLastFrames = 0;
	int g_perfWorstFrame[2] {};    // the window's two costliest frames, ms
	int g_perfWorstRender[2] {};   // and draws, us
	bool g_desyncPaused = false;   // the clock is stopped for the panels, as far as this player knows
	int g_pauseClosed = -1;        // the last frame closed before it stopped
	int g_pauseSeqHouse = -1;      // the house sequencing then
	constexpr DWORD DesyncWaitMs = 200000; // a little over the sequencer's own 180 s

	// Going host-clocked again after a desync's save was loaded.
	constexpr int RestartDelayFrames = 300;
	bool g_restartPending = false;
	int g_restartHost = -1;
	int g_restartNotBefore = 0;
	int g_restartCount = 0;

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
		std::vector<EventClass> resent;
		const int myHouse = HouseClass::CurrentPlayer ? HouseClass::CurrentPlayer->ArrayIndex : -1;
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
			// Only the lockstep's bookkeeping should be left: an order this late was sent after BeforeSwitch
			// stopped holding, with a bigger MaxAhead (worst17: the lockstep went 20 -> 36 frames at frame 980,
			// the switch at 1031, an order for 1044). Every player drops it from the lockstep; the one who
			// gave it sends it again through V5, so it runs once, everywhere, a little late.
			if (IsLockstepBookkeeping(event))
				continue;
			const bool mine = (int)event.HouseIndex == myHouse;
			if (mine)
				resent.push_back(event);
			if (++droppedOrders <= 10)
			{
				Debug::Log("[V5] an order past the switch: type %d from house %d for frame %u - %s\n",
					(int)event.Type, (int)event.HouseIndex, event.Frame, mine ? "sending it again through V5" : "its player sends it again");
			}
		}
		doList.Init();
		for (auto& event : keep)
			doList.Add(event);

		// The order codec reuses unit lists it has sent before. In the lockstep this player never
		// decoded its own; in V5 it does, so start from no reused lists, as a new game does.
		std::memset(Game::Network::SendPacketTheirFrames, 0, sizeof(Game::Network::SendPacketTheirFrames));
		std::memset(Game::Network::SendPacketMyFrames, 0, sizeof(Game::Network::SendPacketMyFrames));

		V5::ApplyEngineSettings();

		// The held orders were given before anything now in the OutList: they go first.
		auto& outList = EventClass::OutList;
		std::vector<EventClass> newer;
		OrderLimit::TakeWaiting(newer);
		for (int i = 0; i < outList.Count; ++i)
			newer.push_back(outList[i]);
		outList.Init();
		for (auto& event : resent)
			OrderLimit::Add(event);
		for (auto& event : g_heldForSwitch)
			OrderLimit::Add(event);
		for (auto& event : newer)
			OrderLimit::Add(event);

		Debug::Log("[V5] switched from the lockstep at frame %d: dropped %d of its queued events, %d orders kept for V5, %d sent again\n",
			frame, dropped, (int)g_heldForSwitch.size(), (int)resent.size());
		g_heldForSwitch.clear();
		g_switched = true;
		g_tailUntil = timeGetTime() + LockstepTailMs;
		g_tailLast = 0;
		g_tailSent = 0;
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

	// The lockstep's FRAMESYNC for a while after the switch (see g_tailUntil). With V5's settings in force
	// (MaxAhead 2, send rate 1) it says "this player's frame, and every command it sent": true, as it
	// sends the lockstep nothing more. A player still in the lockstep can then run up to the switch, and
	// still waits for any command packet it hasn't had (the count is in it).
	void SendLockstepTail()
	{
		if (!g_tailUntil)
			return;
		const DWORD now = timeGetTime();
		if ((int)(now - g_tailUntil) >= 0)
		{
			Debug::Log("[V5] stopped sending the lockstep's FRAMESYNC after the switch (%d sent)\n", g_tailSent);
			g_tailUntil = 0;
			return;
		}
		if (g_tailLast && now - g_tailLast < LockstepTailEveryMs)
			return;
		g_tailLast = now;
		IPXManagerClass::SendFrameSync(&IPXManagerClass::Instance, (short)Game::Network::QueueAIMySent);
		++g_tailSent;
	}

	// The lockstep's input passes (mouse, keys, scroll, draw) while a frame is waited for. The lockstep
	// spends a frame's spare time in Sync_Delay, running passes for as long as more than 10 ms of it
	// is left (0x55E23D), and a frame that isn't there in time stops it in Wait_For_Players, which runs
	// them back to back. The edge and right-drag scroll move a set amount each pass, so a V5 game, whose
	// frames spend that time waiting here instead, scrolled at about one pass a frame - a third of the
	// lockstep's speed on a PC drawing in 1-3 ms (147-185 passes a second at 60 fps) - and stopped while
	// a frame was late. The frame timer Main_Loop starts each frame says how far the frame is from due.
	constexpr int PassSpareMs = 10; // Sync_Delay's: a pass only with more than this left
	constexpr int PassLateMs = 10;  // a frame this late is a stall: passes back to back

	bool FramePassDue()
	{
		const auto& timer = GameTimers::NetFrameTimer;
		const int left = timer.TimeLeft - (int)(MSTimer::GetTime() - timer.StartTime);
		if (left > PassSpareMs)
			return !RenderSkip::ThrottleActive(); // as Sync_Delay's spare pass (RenderSkip.cpp)
		return -left > PassLateMs;
	}

	// Keeps the window and the battlefield responsive while we wait on the network. Waiting for a
	// frame, it runs the lockstep's input passes (above); otherwise (the start barrier, or no frame
	// timer running) it draws every 16 ms once the wait has gone on a while.
	void PumpWhileWaiting(DWORD waitedMs, bool forFrame)
	{
		static DWORD lastUi = 0;

		SendLockstepTail();

		// A host-clocked game's V5 datagrams arrive on the engine socket, which is read only when
		// its window messages are handled - as WWKeyboardClass::Check (0x54F000) has them handled.
		if (V5HostClocked::Enabled)
			Game::WindowsMessageHandler();

		Game::CallBack();

		const DWORD now = timeGetTime();
		const bool frameTimed = forFrame && GameTimers::NetFrameTimer.IsTicking();
		const bool pass = Game::SpecialDialog == 0 && Game::IsFocused
			&& (frameTimed ? FramePassDue() : waitedMs > 50 && now - lastUi >= 16);
		if (pass)
		{
			lastUi = now;
			DWORD key = 0;
			int x = 0, y = 0;
			MapClass::Instance.GetInputAndUpdate(key, x, y);
			Game::KeyboardProcess(key);
			if (TacticalClass::Instance)
				TacticalClass::Instance->Update();
			MapClass::Instance.Render();
			return;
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

			if ((packed <= 0 || size <= HeaderSize) && DoListNearlyFull())
			{
				// The codec queues what it packs into this DoList first: there is no room until the game
				// has run some of what it holds. The orders go out next frame.
				Debug::Log("[V5] DoList nearly full (%d): %d orders wait a frame\n", DoListRaw().Count, EventClass::OutList.Count);
				break;
			}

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

	// The next batch of waiting orders goes out once the last one is in closed frames. Sent sooner, the
	// batches would fill the frames ahead and delay everyone's orders, a stop could land in the same frame
	// as the move before it, and a house loses the orders past 256 in a frame.
	void PackOutListAndWaiting()
	{
		// In case the count of closed orders is out of step with the stream: no batch waits for more frames than this.
		constexpr int LongestWaitFrames = 60;

		const auto sent = V5Net::GetStats();
		const bool isAcked = sent.CommandsQueued - sent.Unacked >= g_waitingSentThrough;
		const bool isClosed = sent.OwnClosed >= g_waitingSentThrough;
		bool isMoreWaiting = false;

		if (isClosed || (isAcked && sent.ClosedThrough - g_waitingSentAt >= LongestWaitFrames))
			isMoreWaiting = OrderLimit::FillBatch(EventClass::MAX_EVENTS);
		else
			OrderLimit::HoldBack();

		PackOutList();
		OrderLimit::ReturnUnsent();

		if (isMoreWaiting)
		{
			g_waitingSentThrough = V5Net::GetStats().CommandsQueued;
			g_waitingSentAt = sent.ClosedThrough;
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
		EventVerification_SetPacketSender(house);
#endif

		auto& doList = DoListRaw();
		const int headerIndex = doList.Tail;
		const int countBefore = doList.Count;

		const int added = Breakup_Receive_Packet(buf.data(), (int)buf.size());

		// The first entry is the FRAMEINFO header itself. It carries no CRC in V5 (the server
		// compares CRCs), so mark it done before Execute_DoList can compare it - also when the
		// unpacking failed part way, or the engine compares an empty CRC and shows its own desync
		// box (final65).
		if (doList.Count > countBefore)
		{
			auto* header = DoListEntry(headerIndex);
			if (header->Type == EventType::FrameInfo)
				header->IsExecuted = true;
		}

		if (added < 0)
		{
			Debug::Log("[V5] DoList full while unpacking frame %d house %d\n", frame, house);
			return false;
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
			// Every frame up to the one the game runs next is in and the DoList is nearly full: the rest
			// wait until the game has run some. Checked before taking a frame, as this runs again while
			// the game waits (final65: checked only after one, a player 900 frames behind still filled it).
			if (g_lastInjected >= (int)Unsorted::CurrentFrame && DoListNearlyFull())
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

	// Ends this player's game: stats are sent, and with box the player is told why.
	void FailGame(const std::wstring& message, bool box = true);

	// ------------------------------------------------------------- desyncs (host-clocked)

	// The game going on in the stream after a pause is the other side's: a player that splits off keeps
	// only the frames closed before it.
	void DropFramesAfter(int frame)
	{
		auto& doList = EventClass::DoList;
		std::vector<EventClass> keep;
		int dropped = 0;
		for (int i = 0; i < doList.Count; ++i)
		{
			if ((int)doList[i].Frame <= frame)
				keep.push_back(doList[i]);
			else
				++dropped;
		}
		doList.Init();
		for (auto& event : keep)
			doList.Add(event);
		if (dropped)
			Debug::Log("[V5] dropped %d events of frames after %d, the other side's game\n", dropped, frame);
	}

	/**
	 *  An even split, and this player's side isn't the one going on in the stream: as each side of an
	 *  even split does in the lockstep, it plays on alone, and wins unless someone else is left. V5
	 *  stops here and the game goes back to the engine's frame queue with the lockstep's settings, and
	 *  every other player's connection is destroyed as for a player who left: Destroy_Connection
	 *  queues a REMOVEPLAYER for each, which with nobody left to send to the engine executes on this
	 *  machine alone. The end of the game, its score screen and stats are then the engine's own, the
	 *  same as when the other players leave a game. No EXIT of the stream is executed here: the
	 *  sequencer puts them in after the pause, and those frames are dropped.
	 */
	void SplitOff()
	{
		if (!V5::Active)
			return;

		const int frame = Unsorted::CurrentFrame;
		Debug::Log("[V5] out of sync in an even split at frame %d: this side plays on alone\n", frame);
		// Tell the others this player has gone, as the lockstep's panel does: in V5 the engine's
		// connection timeouts don't run, so they would keep this player's node (waiting for it at
		// a later panel, counting it at a restart). Their sign-off handling removes it through the
		// stream; the house has already left it by an EXIT.
		DesyncDialog.Send_Sign_Off();
		{
			char note[64];
			sprintf_s(note, "frame %d pause closed %d", frame, g_pauseClosed);
			Debug::Log("[V5] %s: %s\n", "v5_split", note);
		}

		g_endReason = "split: out of sync, the others left";
		if (g_pauseClosed >= 0)
			DropFramesAfter(g_pauseClosed);

		// This player's machine can't be the sequencer here: the side going on is the sequencer's.
		V5::Shutdown(4);
		V5::RestoreEngineSettings();

		// The order codec starts again from no reused unit lists, as a new game does.
		std::memset(Game::Network::SendPacketTheirFrames, 0, sizeof(Game::Network::SendPacketTheirFrames));
		std::memset(Game::Network::SendPacketMyFrames, 0, sizeof(Game::Network::SendPacketMyFrames));

		std::vector<int> others;
		for (int i = 1; i < NodeNameType::Array.Count; ++i)
		{
			if (NodeNameType::Array[i] && NodeNameType::Array[i]->HouseIndex >= 0)
				others.push_back(NodeNameType::Array[i]->HouseIndex);
		}
		for (const int id : others)
			SessionClass::Destroy_Connection(id, -1);
		SessionExt::Update_Master_After_Player_Removal();

		Print(L"V5: the game went out of sync with no majority. Your side plays on without the others.", 0);
	}

	// Leaving after a desync, with no message box of V5's: the desync dialog's are shown instead.
	void EndAfterDesync(const char* reason)
	{
		g_endReason = reason;
		FailGame(Widen(reason), false);
	}

	/**
	 *  The sequencer stopped its clock for a desync. This player's desync panel decides, as in the
	 *  lockstep (DesyncDialog::Handle_V5_Desync); this does what that means in V5. Anything that
	 *  changes the game goes through the stream: the houses leaving it are given EXITs by the
	 *  sequencer, on the decision of the panel of the machine running it.
	 */
	void OnDesyncPause(int frame, const std::vector<int>& houses, const std::vector<unsigned int>& crcs, uint32_t survivors)
	{
		{
			char note[96];
			sprintf_s(note, "frame %d pause %d survivors %08X at frame %d", frame, g_handledPauseId, survivors,
				(int)Unsorted::CurrentFrame);
			Debug::Log("[V5] %s: %s\n", "v5_desync_pause", note);
		}
		DrainNetLog();

		uint32_t removed = 0;
		for (const int h : houses)
		{
			if (h >= 0 && h < 32 && !((survivors >> h) & 1))
				removed |= 1u << h;
		}

		V5Net::SetPanelOpen(true);
		const auto action = DesyncDialog.Handle_V5_Desync(frame, houses.data(), crcs.data(), (int)houses.size(), survivors);
		V5Net::SetPanelOpen(false);

		static const char* const names[] = { "none", "continue", "removed", "split", "quit", "load" };
		{
			char note[96];
			sprintf_s(note, "%s frame %d removed %08X%s", names[action], (int)Unsorted::CurrentFrame, removed,
				V5HostClocked::IsSequencer() ? " sequencer" : "");
			Debug::Log("[V5] %s: %s\n", "v5_desync_outcome", note);
		}
		Debug::Log("[V5] desync panel: %s (houses leaving the stream %08X)\n", names[action], removed);

		switch (action)
		{
		case DESYNC_V5_NONE:
			// Not handled (a panel was already open): take it again when the pause is repeated,
			// rather than never.
			g_handledPauseId = -1;
			break;

		case DESYNC_V5_LOAD:
			// The clock stays stopped; V5 stops on every machine before the load (StopForReload).
			V5HostClocked::ResolveDesyncLoad();
			break;

		case DESYNC_V5_CONTINUE:
			V5HostClocked::ResolveDesyncContinue(removed);
			break;

		case DESYNC_V5_REMOVED:
			// The others go on first, if this machine sequences; it hands the sequencer over as it leaves.
			V5HostClocked::ResolveDesyncContinue(removed);
			EndAfterDesync("removed: out of sync");
			DesyncDialog.Leave_Removed();
			break;

		case DESYNC_V5_SPLIT:
			V5HostClocked::ResolveDesyncContinue(removed);
			SplitOff();
			break;

		case DESYNC_V5_QUIT:
		default:
			// Leaving the panel: the others are still deciding, and if this machine sequences, the
			// stopped clock and their decision go to the player it hands over to.
			EndAfterDesync(DesyncDialog.Is_Quit_Pending() ? "left: couldn't load the save" : "left: out of sync");
			if (DesyncDialog.Is_Quit_Pending())
				DesyncDialog.Leave_Reload_Failed();
			else
				DesyncDialog.Send_Sign_Off();
			break;
		}

		DrainNetLog();
	}

	// The others are going back to a save this player can't load.
	bool LeaveIfReloadFailed()
	{
		if (!DesyncDialog.Is_Quit_Pending() || g_failed)
			return false;

		EndAfterDesync("left: couldn't load the save");
		DesyncDialog.Leave_Reload_Failed();
		return true;
	}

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
		// Not once the game has ended here, or V5 has handed it back to the engine.
		while (V5::Active && !g_failed && V5Net::PopCtrl(ctrl))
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
				uint32_t playing = 0;
				for (int i = 0; i < n && 1 + (i + 1) * 10 <= (int)p.size(); ++i)
				{
					const uint8_t* e = &p[1 + i * 10];
					if (e[2] != 4 && e[1] < 32) // not exited
						playing |= 1u << e[1];
					uint16_t rtt, behind, silent;
					std::memcpy(&rtt, e + 3, 2);
					std::memcpy(&behind, e + 5, 2);
					std::memcpy(&silent, e + 7, 2);
					char part[96];
					sprintf_s(part, " [slot %u house %d state %u rtt %u behind %u silent %ums copies %u]",
						e[0], e[1] == 0xFF ? -1 : e[1], e[2], rtt, behind, silent, e[9]);
					line += part;
				}
				// Who takes part if the host's machine goes silent.
				if (V5HostClocked::Enabled)
					V5HostClocked::NoteStatus(playing);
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
				std::vector<int> houses;
				std::vector<unsigned int> crcs;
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
					houses.push_back(slot);
					crcs.push_back(crc);
				}

				// A host-clocked game's sequencer has stopped its clock for the desync panels: a trailer
				// of the flag 1, the pause's id, the houses going on, its house and the last frame closed.
				const size_t trailer = 5 + (size_t)n * 5;
				const bool paused = p.size() >= trailer + 11 && (p[trailer] & 1) != 0;
				if (paused)
					line += " (the clock is stopped for the desync panels)";

				Debug::Log("%s\n", line.c_str());
				if (!paused)
					Print(L"V5: out of sync detected at frame " + std::to_wstring(frame) + L" - writing sync log", 0);

				if (g_desyncFrame < 0)
					g_desyncFrame = frame;

				if (!g_dumped)
				{
					g_dumped = true;
					SyncDump(frame, mine);
				}

				if (paused && V5HostClocked::Enabled && p[trailer + 1] != g_handledPauseId)
				{
					g_handledPauseId = p[trailer + 1];
					uint32_t survivors;
					std::memcpy(&survivors, &p[trailer + 2], 4);
					g_pauseSeqHouse = p[trailer + 6] == 0xFF ? -1 : p[trailer + 6];
					std::memcpy(&g_pauseClosed, &p[trailer + 7], 4);
					g_desyncPaused = true;
					// A successor taking over from a host that went keeps the clock stopped.
					V5HostClocked::NoteDesyncPause(true, g_handledPauseId, frame, g_pauseClosed, houses.data(), crcs.data(),
						(int)houses.size());

					// A decision kept from an earlier pause doesn't belong to this one.
					V5HostClocked::ClearPendingResolve();
					OnDesyncPause(frame, houses, crcs, survivors);

					// The game ended here, or went back to the engine, or a save is loaded before the next frame.
					if (g_failed || !V5::Active || DesyncDialog.Has_Pending_Reload())
						return;
				}
				break;
			}
			case 5: // removed (out of sync with the majority)
			{
				// A host-clocked game's side of an even split that isn't going on in the stream plays
				// on alone (this player's panel normally did that already).
				if (p.size() >= 2 && p[0] == V5::Slot && p[1] == 1)
				{
					Debug::Log("[V5] the sequencer goes on without us: our side of an even split plays on alone\n");
					SplitOff();
					return;
				}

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

	void FailGame(const std::wstring& message, bool box)
	{
		if (g_failed)
			return;
		g_failed = true;
		if (g_endReason.empty())
			g_endReason = Narrow(message.c_str());
		Debug::Log("[V5] ending game: %ls\n", message.c_str());
		Debug::Log("[V5] %s: %s\n", "v5_fail", Narrow(message.c_str()).c_str());
		DrainNetLog();
		SendStatisticsOnNetworkAbort();
		if (box)
			WWMessageBox::Instance.Process(message.c_str(), L"OK", nullptr, nullptr);
		Game::IsActive = false;
		V5::Shutdown(2);
	}

	// The others took over from this machine while it couldn't reach them (it was the host, or it was
	// left out): its house has left their game, and its own can't go on with them.
	bool FailIfFenced()
	{
		if (!V5HostClocked::Fenced() || g_failed)
			return false;
		g_endReason = "left: the others took over without this player";
		FailGame(L"V5: you lost the connection to the other players for too long, and they carried on without you.");
		return true;
	}

	// This player's HELLO, ready to start at startFrame: from the barrier at that frame, or ahead
	// of it for a smooth switch from the lockstep (BeforeSwitch).
	void SendReady(uint32_t startFrame)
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
		Debug::Log("[V5] ready at frame %d for frame %u: house %d scenarioCRC %08X contentKey %08X fps %d slots:%s\n",
			(int)Unsorted::CurrentFrame, startFrame, house, ScenarioCRC(), contentKey, (int)Game::Network::RequestedFPS, mapText.c_str());

		V5Net::SetHello((uint8_t)house, startFrame, ScenarioCRC(), contentKey,
			(uint16_t)Game::Network::RequestedFPS, map,
			Narrow(Spawner::GetConfig()->Players[0].Name), true);
	}

	constexpr int SmoothReadyFrames = 90;   // ready this far ahead of the switch frame
	constexpr int SmoothStretchFrames = 60; // and the stretch spread over these last frames
	bool g_readySentEarly = false;
	double g_stretchOwedMs = 0; // SmoothSwitch: frame-wait still to add before the switch frame

	bool RunBarrier()
	{
		if (!g_readySentEarly)
			SendReady((uint32_t)Unsorted::CurrentFrame);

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

			PumpWhileWaiting(now - start, false);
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

	// Keeps the n largest of the values offered (n <= 2), largest first.
	void KeepWorst(int (&worst)[2], int n, int value)
	{
		for (int i = 0; i < n; ++i)
		{
			if (value > worst[i])
			{
				std::swap(value, worst[i]);
			}
		}
	}

	void ResetPerfWindow()
	{
		Game::Network::ProcessingTicks = 0;
		Game::Network::ProcessingFrames = 0;
		g_perfLastTicks = 0;
		g_perfLastFrames = 0;
		g_perfWorstFrame[0] = g_perfWorstFrame[1] = 0;
		g_perfWorstRender[0] = g_perfWorstRender[1] = 0;
		g_renderUsSum = 0;
		g_renderCount = 0;
		g_windowCatchUpSkips = 0;
	}

	// MPDEBUG's "Process" (and the [Audit] SUMMARY's proc_ms) is each player's NodeNameType::Time, which the
	// lockstep's timing exchange fills: host-clocked it stayed -1 all game, or frozen after the switch.
	// This player's own cost here, and on the host everyone's as they report it.
	void WriteProcessFigures()
	{
		int costs[8];
		V5Host::GetFrameCosts(costs);
		const int own = (g_logicMsX10 + g_renderMsX10 + 5) / 10;
		const int me = HouseClass::CurrentPlayer ? HouseClass::CurrentPlayer->ArrayIndex : -1;
		auto& nodes = NodeNameType::Array;
		for (int i = 0; i < nodes.Count; ++i)
		{
			NodeNameType* node = nodes[i];
			if (!node)
				continue;
			const int house = node->HouseIndex;
			if (house == me && own > 0)
				node->Time = own;
			else if (house >= 0 && house < 8 && costs[house] >= 0)
				node->Time = costs[house];
		}
	}

	void SetNodeTime(int house, int ms)
	{
		auto& nodes = NodeNameType::Array;
		for (int i = 0; i < nodes.Count; ++i)
		{
			if (nodes[i] && nodes[i]->HouseIndex == house)
				nodes[i]->Time = ms;
		}
	}

	void UpdatePerf()
	{
		auto& ticks = Game::Network::ProcessingTicks;
		auto& frames = Game::Network::ProcessingFrames;

		// The game's first frames after a load or the switch cost far more than the rest; a figure
		// taken over them once slowed a LAN game to 29 fps for a minute.
		if (g_perfWarmupFrames > 0)
		{
			if (frames > 0)
				--g_perfWarmupFrames;
			ResetPerfWindow();
			return;
		}

		// Each frame's own cost, so a window's worst frames can be left out: one hitch (an autosave,
		// a burst of loading) says nothing about the speed the computer can keep.
		if (frames < g_perfLastFrames || ticks < g_perfLastTicks)
			g_perfLastFrames = g_perfLastTicks = 0;
		if (frames > g_perfLastFrames)
			KeepWorst(g_perfWorstFrame, 2, (ticks - g_perfLastTicks) / (frames - g_perfLastFrames));
		g_perfLastTicks = ticks;
		g_perfLastFrames = frames;

		// The sequencer sets the game speed from these: the first figures come after 16 frames
		// (a slow PC used to be ~3 s behind before its first 128-frame report), then the windows
		// grow to 128 for steadier ones.
		const int window = g_perfReports == 0 ? 16 : g_perfReports == 1 ? 32 : g_perfReports == 2 ? 64 : 128;
		if (frames >= window)
		{
			// The worst two frames of the first, short window, the worst one after.
			const int trim = g_perfReports == 0 ? 2 : 1;
			++g_perfReports;
			int trimmedTicks = ticks;
			for (int i = 0; i < trim; ++i)
				trimmedTicks -= g_perfWorstFrame[i];
			const int processX10 = std::max(0, trimmedTicks) * 10 / (frames - trim);

			long long renderUs = g_renderUsSum;
			int renderCount = g_renderCount;
			for (int i = 0; i < trim && renderCount > trim; ++i)
			{
				renderUs -= g_perfWorstRender[i];
				--renderCount;
			}

			// Render: the drawing actually done, spread over the frames that would be drawn. A PC slow at
			// drawing has the render skip draw two frames in three (RenderSkip); counting a whole render for
			// each frame held everyone to the speed it could keep drawing every one (38-40 fps for a PC whose
			// frames, two in three drawn, cost 16.6 ms - enough for ~56). Renders dropped while far behind
			// (SkipRender) are no saving: counted as one, a PC reported a frame it could only keep by
			// staying 8 frames behind, and stayed there (175 ms delay, drawing in bursts).
			// Logic: Process less the drawing actually done.
			const int counted = std::max(1, frames - trim);
			const int drawable = std::max(std::min(counted, std::max(1, renderCount)), counted - g_windowCatchUpSkips);
			g_renderMsX10 = (int)(renderUs / 100 / drawable);
			g_logicMsX10 = std::max(0, processX10 - (int)(renderUs / 100 / counted));
			WriteProcessFigures();

			ResetPerfWindow();
		}
	}
}

// ================================================================= public

namespace
{
	// What a V5 session keeps on the game thread; a host-clocked game can have more than one (V5 is
	// started again after a desync's save was loaded).
	void ResetSession()
	{
		g_perfReports = 0;
		g_perfWarmupFrames = 30;
		g_perfLastTicks = 0;
		g_perfLastFrames = 0;
		g_readySentEarly = false;
		g_stretchOwedMs = 0;
		g_barrierDone = false;
		g_failed = false;
		g_lastInjected = -1;
		g_nextLogFrame = 0;
		g_lastExecuted = -1;
		g_behind = 0;
		g_behindRun = 0;
		g_catchingUp = false;
		g_lagRun = 0;
		g_trimming = false;
		g_startRefused.clear();
		g_endReason.clear();
		g_heldForSwitch.clear();
		g_switched = false;
		g_waitingSentThrough = 0;
		g_tailUntil = 0;
		g_dumped = false;
		g_handledPauseId = -1;
		g_desyncPaused = false;
		g_pauseClosed = -1;
		g_pauseSeqHouse = -1;
	}
}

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
		ResetSession();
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
	ResetSession();
	DrainNetLog();
	Debug::Log("[V5] enabled: server %s:%d game %08X slot %d buffer %d frame(s)\n", ServerIp, ServerPort, GameId, Slot, BufferFrames);
}

bool V5::Running()
{
	return Active && (int)Unsorted::CurrentFrame >= StartFrame;
}

void V5::ApplyEngineSettings()
{
	if (!g_lockstep.Saved)
	{
		g_lockstep.Saved = true;
		g_lockstep.ProtocolZero = ProtocolZero::Enable;
		g_lockstep.FrameSendRate = Game::Network::FrameSendRate;
		g_lockstep.MaxAhead = Game::Network::MaxAhead;
		g_lockstep.RequestedFPS = Game::Network::RequestedFPS;
	}

	// The whole of Queue_AI_Multiplayer is replaced, so none of the latency machinery runs. The
	// frame rate is fixed for the game: it is sync-critical and only the sequencer's clock varies
	// the pace. Set on every machine at the same frame, so the game stays in step.
	ProtocolZero::Enable = false;
	Game::Network::FrameSendRate = 1;
	Game::Network::MaxAhead = 2;
	const int speed = Spawner::GetConfig()->GameSpeed;
	Game::Network::RequestedFPS = speed <= 0 ? 60 : speed == 1 ? 45 : 60 / speed;
}

void V5::RestoreEngineSettings()
{
	if (!g_lockstep.Saved)
		return;

	// Sync-critical too, like V5's: set on every machine before the same load, or on one machine
	// that leaves the game the others go on with.
	g_lockstep.Saved = false;
	ProtocolZero::Enable = g_lockstep.ProtocolZero;
	ProtocolZero::NextSendFrame = -1;
	Game::Network::FrameSendRate = g_lockstep.FrameSendRate;
	Game::Network::MaxAhead = g_lockstep.MaxAhead;
	Game::Network::RequestedFPS = g_lockstep.RequestedFPS;
	Debug::Log("[V5] the lockstep's settings are back: protocol %s, send rate %d, MaxAhead %d, %d fps\n",
		g_lockstep.ProtocolZero ? "zero" : "2", g_lockstep.FrameSendRate, g_lockstep.MaxAhead, g_lockstep.RequestedFPS);
}

void V5::StopForReload()
{
	if (!Active)
		return;

	const bool wasRunning = Running();
	const int frame = Unsorted::CurrentFrame;
	const int host = g_pauseSeqHouse >= 0 ? g_pauseSeqHouse : V5HostClocked::CurrentHostHouse();

	Debug::Log("[V5] stopping at frame %d for the desync's load (%s); the loaded game starts in the lockstep\n", frame,
		wasRunning ? "V5 was running" : "V5 hadn't taken over yet");
	{
		char note[64];
		sprintf_s(note, "frame %d host %d", frame, host);
		Debug::Log("[V5] %s: %s\n", "v5_stop_for_load", note);
	}

	Active = false;
	HasRun = false;
	DrainNetLog();
	V5Net::Stop(3);
	if (V5HostClocked::Enabled)
		V5HostClocked::StopForReload();
	RestoreEngineSettings();
	g_heldForSwitch.clear();

	g_restartPending = V5HostClocked::Enabled && host >= 0;
	g_restartHost = host;
	g_restartNotBefore = wasRunning ? 0 : StartFrame;
}

void V5::AfterReload()
{
	if (!g_restartPending)
		return;
	g_restartPending = false;

	// Every machine has loaded the same save, so this is the same frame everywhere. The lockstep runs
	// until then, and hands over as a game switching from it does (BeforeSwitch, SwitchFromLockstep).
	const int frame = Unsorted::CurrentFrame;
	const int start = std::max(frame + RestartDelayFrames, g_restartNotBefore);

	// Who sequences from here must be the same on every machine and someone still in the game.
	// The pause's host may have left (quit the panel, failed the load) or handed over in between,
	// and machines can know different ones. The game master is agreed by everyone and kept up to
	// date as players leave (SessionExt, the sign-offs during the load are already applied), so
	// it sequences the loaded game.
	const int master = SessionClass::Instance.MasterPlayerID();
	if (master >= 0)
		g_restartHost = master;

	if (!V5HostClocked::PrepareRestart(g_restartHost))
	{
		Debug::Log("[V5] the loaded game stays in the lockstep\n");
		Debug::Log("[V5] %s: %s\n", "v5_restart_failed", "the host's player is gone");
		return;
	}

	StartFrame = start;
	++g_restartCount;
	Init();
	if (!Active)
	{
		Debug::Log("[V5] couldn't start V5 again; the loaded game stays in the lockstep\n");
		Debug::Log("[V5] %s: %s\n", "v5_restart_failed", "the transport didn't start");
		return;
	}

	Debug::Log("[V5] loaded at frame %d: host-clocked again from frame %d with house %d sequencing\n", frame, start, g_restartHost);
	char note[64];
	sprintf_s(note, "loaded %d start %d host %d", frame, start, g_restartHost);
	Debug::Log("[V5] %s: %s\n", "v5_restart_scheduled", note);
}


void V5::BeforeSwitch()
{
	// An order sent now executes MaxAhead frames on, once the next send comes round. From the point
	// where that could be the switch frame or later, orders are kept for V5; keeping one a little
	// early only costs it a few frames, the same for everyone, as no one else ever gets it.
	const int frame = Unsorted::CurrentFrame;

	// Smooth switch: ready ahead of the switch frame, so the sequencer can start for when its own
	// game gets there, and a stretch of this player's last lockstep frames by its one-way trip to
	// the host, so it gets there as the first host-clocked frame does instead of waiting for it.
	if (SmoothSwitch && V5HostClocked::Enabled && StartFrame > 0 && !g_readySentEarly
		&& StartFrame - frame <= SmoothReadyFrames && StartFrame - frame > 0)
	{
		SendReady((uint32_t)StartFrame);
		g_readySentEarly = true;

		const int host = V5HostClocked::CurrentHostHouse();
		const int myHouse = HouseClass::CurrentPlayer ? HouseClass::CurrentPlayer->ArrayIndex : -1;
		const int rtt = host >= 0 && host != myHouse ? V5HostClocked::RttMs(host) : 0;
		const double period = 1000.0 / std::max(10, (int)Game::Network::RequestedFPS);
		// Lagging the others by L, this player's lockstep orders reach them L later: that has to fit
		// within MaxAhead after the farthest one-way trip, or the others wait for it.
		const double cap = Game::Network::MaxAhead * period - std::max(0, V5HostClocked::MaxRttMs()) / 2.0 - 2 * period;
		g_stretchOwedMs = rtt > 0 ? std::clamp(rtt / 2.0, 0.0, std::max(0.0, cap)) : 0.0;
		Debug::Log("[V5] smooth switch: ready %d frames ahead, stretching the last frames by %.0f ms (host rtt %d, cap %.0f)\n",
			StartFrame - frame, g_stretchOwedMs, rtt, cap);
		char note[96];
		sprintf_s(note, "frame %d stretch %.0f ms rtt %d", frame, g_stretchOwedMs, rtt);
		Debug::Log("[V5] %s: %s\n", "v5_smooth_switch", note);
	}

	if (frame + Game::Network::MaxAhead + Game::Network::FrameSendRate + 1 < StartFrame)
		return;

	auto& outList = EventClass::OutList;
	const size_t heldBefore = g_heldForSwitch.size();
	OrderLimit::TakeWaiting(g_heldForSwitch);
	int kept = (int)(g_heldForSwitch.size() - heldBefore);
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
	SendLockstepTail();

	DrainNetLog();

	if (V5HostClocked::Enabled)
	{
		V5HostClocked::TakeoverTick();
		if (FailIfFenced())
			return;
	}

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

		if (g_restartCount > 0)
		{
			char note[64];
			sprintf_s(note, "frame %d", frame);
			Debug::Log("[V5] %s: %s\n", "v5_resumed", note);
		}
	}

	V5Net::ReportCrc(frame, EventClass::CurrentFrameCRC);

	// Our commands go to the server only.
	PackOutListAndWaiting();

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
		bool pausedWait = g_desyncPaused;
		// A desync panel opened while waiting counts as no time waited.
		DWORD timeoutFrom = start;

		while (V5Net::ClosedThrough() < frame)
		{
			// A save the game master chose after a desync is loaded before the next frame; this one
			// is thrown away with the timeline. One this player can't load means leaving.
			if (DesyncDialog.Has_Pending_Reload() || LeaveIfReloadFailed())
				return;

			const auto state = V5Net::GetState();
			if (state == V5Net::State::Ended || state == V5Net::State::Failed)
			{
				const std::string err = V5Net::GetError();
				FailGame(err.empty() ? std::wstring(L"V5: the server ended the game.") : L"V5: " + Widen(err));
				return;
			}

			const DWORD now = timeGetTime();
			const DWORD waited = now - start;

			// The host's machine has gone silent, and the others take over from it (V5HostClocked): the
			// lost-connection wait below is for that to be done, which gives up by itself in 20 s.
			bool takingOver = false;
			if (V5HostClocked::Enabled)
			{
				V5HostClocked::TakeoverTick();
				if (FailIfFenced())
					return;
				if (V5HostClocked::TakeoverExpired())
				{
					char note[64];
					sprintf_s(note, "frame %d waited %lu ms", frame, waited);
					Debug::Log("[V5] %s: %s\n", "v5_takeover_failed", note);
					FailGame(L"V5: lost connection to the server.");
					return;
				}
				takingOver = V5HostClocked::TakeoverInProgress();
				if (takingOver)
					timeoutFrom = now;
			}

			if (waited >= 1000 && now - lastNotice >= 3000)
			{
				lastNotice = now;
				noticed = true;
				const auto s = V5Net::GetStats();
				Debug::Log("[V5] stalled %lums at frame %d (closed %d, last DOWN %dms ago, rtt %d)%s\n",
					waited, frame, s.ClosedThrough, s.LastDownAgeMs, s.RttMs,
					takingOver ? " while the players take over from the host" : g_desyncPaused ? " for the desync panels" : "");
				Print(takingOver ? L"V5: the host has stopped responding; the other players are taking over..."
					: g_desyncPaused ? L"V5: the game is stopped: it went out of sync, and the players are deciding what to do..."
					: L"V5: waiting for the server (your connection)...", 0);
			}

			// A host-clocked game's host removes a player it hasn't heard for 30 s, and says so if it
			// hears it again; as long without frames means the host has gone. Its clock stops for the
			// desync panels for up to 180 s.
			if (now - timeoutFrom >= (!V5HostClocked::Enabled ? 120000u : g_desyncPaused ? DesyncWaitMs : 30000u))
			{
				FailGame(L"V5: lost connection to the server.");
				return;
			}

			V5Net::SetPacing(frame, 0, g_logicMsX10, g_renderMsX10, 2);
			PumpWhileWaiting(waited, true);
			DrainNetLog();

			// A host-clocked game's host stops closing frames when it hands over, and says who the
			// new host is in a control entry: it has to be read while waiting, too. So does the DESYNC
			// that stops its clock for the desync panels.
			if (V5HostClocked::Enabled)
			{
				const int pauseBefore = g_handledPauseId;
				HandleCtrl();
				if (g_failed || DesyncDialog.Has_Pending_Reload())
					return;
				if (g_handledPauseId != pauseBefore)
					timeoutFrom = timeGetTime();
				// This side of an even split plays on alone: the frame is the engine's.
				if (!V5::Active)
					break;
				pausedWait |= g_desyncPaused;
			}
		}

		const DWORD stalled = timeGetTime() - start;
		// Time stopped for the desync panels isn't the network's.
		if (V5::Active && !pausedWait)
		{
			g_gateWaitMs += stalled;
			if (stalled >= StallThresholdMs)
			{
				++g_stallCount;
				g_totalStallMs += stalled;
				g_windowStallMs += stalled;
			}
			if (stalled > g_longestStallMs)
				g_longestStallMs = stalled;
		}
		if (noticed || stalled >= 250)
			Debug::Log("[V5] stall ended after %lums at frame %d\n", stalled, frame);
	}

	// Frames close again after a pause (a player that was behind executes those before it first).
	if (V5::Active && g_desyncPaused && frame > g_pauseClosed)
	{
		g_desyncPaused = false;
		V5HostClocked::NoteDesyncPause(false, 0, -1, -1, nullptr, nullptr, 0);
	}

	// Unpack every closed frame we have not unpacked yet, ours included, bounded so a long
	// catch-up cannot overfill the DoList.
	if (V5::Active)
	{
		InjectFrames(frame + 900);
		HandleCtrl();
	}

	// The game ended here after a desync, or a save is loaded before the next frame.
	if (g_failed || DesyncDialog.Has_Pending_Reload() || LeaveIfReloadFailed())
		return;

	// The replay recorder's steps from Queue_AI_Multiplayer, which this replaces.
	ReplaySystem::ExternalQueue_BeforeExecute();
	if (!Execute_DoList(Session_MPlayerMax(), 0, &IPXManagerClass::Instance, nullptr, TheirSyncs()))
	{
		Debug::Log("[V5] Execute_DoList failed at frame %d\n", frame);
	}
	ReplaySystem::ExternalQueue_AfterExecute();

	// Drop executed and stale entries from the head, as Queue_AI_Multiplayer does. Only bit 0 of
	// IsExecuted means executed, as in the engine (Execute_DoList tests it at 0x64C56B): an order this
	// player made in the lockstep can carry stray bits there, and so can the waypoint orders copied from
	// it, which then looked executed and were dropped here before their frame.
	auto& doList = DoListRaw();
	while (doList.Count > 0)
	{
		auto* head = DoListEntry(doList.Head);
		const bool executed = (*reinterpret_cast<const unsigned char*>(&head->IsExecuted) & 1) != 0;
		if (!executed && frame <= (int)head->Frame)
			break;
		doList.Head = (doList.Head + 1) & DoListMask;
		--doList.Count;
	}

	g_lastExecuted = frame;
	const int closed = V5Net::ClosedThrough();
	g_behind = std::max(0, closed - frame);

	g_behindRun = g_behind > 0 ? g_behindRun + 1 : 0;

	// soak35: a PC slow at drawing sat 5-8 frames behind (its orders 116-173 ms late) for 10-40 s after
	// the switch, until the clock had come down to it: at the host's rate, drawing every frame, it never
	// gains. A second 3+ behind, it draws less until it is 1 behind.
	g_lagRun = g_behind >= 2 ? g_lagRun + 1 : 0;
	if (g_trimming && g_behind <= 1)
		g_trimming = false;
	else if (!g_trimming && TrimBacklog && g_behind >= 3 && g_lagRun >= 60)
	{
		g_trimming = true;
		if (++g_trims <= 20 || g_trims % 50 == 0)
			Debug::Log("[V5] %d frames behind for a second at frame %d: drawing less until caught up (%d times)\n",
				g_behind, frame, g_trims);
	}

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

bool V5::OnCrash()
{
	if (!Active)
		return false;

	Active = false;
	DrainNetLog();
	Debug::Log("[V5] this game crashed at frame %d; telling the others\n", (int)Unsorted::CurrentFrame);
	Debug::Log("[V5] %s: %s\n", "v5_crashed", "");
	V5Net::Stop(ByeCrashed);
	if (V5HostClocked::Enabled)
		V5HostClocked::StopAfterCrash();
	return true;
}

namespace { constexpr int BehindRunFrames = 30; }

bool V5::SkipFrameWait()
{
	// Far behind, or behind for half a second: a PC drawing slowly sat 2 frames behind all game,
	// paced by its own frame timer at the host's rate and so never gaining (its orders 87 ms late, the
	// others' 15, fix9). The others run 0 behind, paced by the frames arriving. A burst of frames
	// arriving together is still spread by the timer.
	const bool skip = Active && g_barrierDone
		&& (g_behind > BufferFrames + 1 || (g_behind > 0 && g_behindRun >= BehindRunFrames));
	return skip;
}

int V5::OwnFrameCostMs()
{
	return (g_logicMsX10 + g_renderMsX10 + 5) / 10;
}

void V5::SetProcessFigure(int house, int ms)
{
	if (house >= 0 && house < 8 && ms > 0)
		SetNodeTime(house, ms);
}

bool V5::SkipRender()
{
	const bool farBehind = g_catchingUp && g_behind > 8;
	if (!Active || (!farBehind && !g_trimming))
		return false;

	// Far behind: draw only occasionally so the screen still moves. A few behind: at ~30 fps.
	const DWORD now = timeGetTime();
	if (now - g_lastRenderAt >= (farBehind ? 100u : 33u))
	{
		g_lastRenderAt = now;
		return false;
	}

	++g_skippedRenders;
	++g_windowCatchUpSkips;
	return true;
}

void V5::NoteRenderCost(int microseconds)
{
	g_renderUsSum += microseconds;
	++g_renderCount;
	KeepWorst(g_perfWorstRender, 2, microseconds);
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

	if (V5::StretchFrameWait())
		return SkipWait;

	return 0;
}

// Smooth switch: in the last frames before the switch frame, each frame takes a period plus a share
// of the stretch. The engine re-arms its frame timer after its wait, so time added anywhere else in
// the frame is absorbed by the next wait; this does the wait itself instead.
bool V5::StretchFrameWait()
{
	if (g_stretchOwedMs <= 0.5 || g_switched || StartFrame <= 0)
		return false;

	const int toGo = StartFrame - (int)Unsorted::CurrentFrame;
	if (toGo <= 0 || toGo > SmoothStretchFrames)
	{
		if (toGo <= 0)
			g_stretchOwedMs = 0;
		return false;
	}

	LARGE_INTEGER f, c;
	QueryPerformanceFrequency(&f);
	auto nowMs = [&] { QueryPerformanceCounter(&c); return (double)c.QuadPart * 1000.0 / (double)f.QuadPart; };

	const double period = 1000.0 / std::max(10, (int)Game::Network::RequestedFPS);
	const double step = g_stretchOwedMs / toGo;
	static double last = -1;
	double now = nowMs();
	if (last < 0 || now - last > 4 * period)
		last = now - period;
	const double target = std::max(now, last + period) + step;
	while ((now = nowMs()) < target)
	{
		const double left = target - now;
		if (left > 2)
			Sleep((DWORD)(left - 1));
	}
	last = target;
	g_stretchOwedMs -= step;
	return true;
}
