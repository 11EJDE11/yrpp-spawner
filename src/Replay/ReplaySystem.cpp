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

#include "ReplayControls.h"
#include "ReplayFile.h"
#include "ReplayFrameCodec.h"
#include "ReplayCanonical.h"
#include "ReplayOrderFeedback.h"
#include "ReplayOverlay.h"
#include "ReplaySeek.h"
#include "ReplaySideChannels.h"
#include "ReplayStatistics.h"
#include "ReplaySystem.h"
#include "ReplaySystem.Internal.h"

#include <Spawner/Spawner.h>
#include <Misc/Observers.Zoom.h>
#include <Misc/ShroudTracker.h>
#include <Misc/ShroudView.h>
#include <Utilities/Debug.h>
#include <Ext/Event/Body.h>

#include <ColorScheme.h>
#include <AbstractClass.h>
#include <EventClass.h>
#include <GameModeOptionsClass.h>
#include <GameOptionsClass.h>
#include <HouseClass.h>
#include <MapClass.h>
#include <MessageListClass.h>
#include <ObjectClass.h>
#include <SessionClass.h>
#include <MouseClass.h>
#include <RadarClass.h>
#include <ScenarioClass.h>
#include <SidebarClass.h>
#include <StringTable.h>
#include <TagClass.h>
#include <TechnoClass.h>
#include <TacticalClass.h>
#include <Timer.h>
#include <Unsorted.h>
#include <WWMouseClass.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ReplaySystem
{
	namespace Internal
	{
		ReplayRuntimeState ReplayState;

		void StopReplaySystem();
		void AbortReplaySystem();
		void ApplyPlaybackInitialState();

		const SpawnerConfig* GetConfig()
		{
			return Spawner::GetConfig();
		}

		void SyncFlushRecordingStream()
		{
			if (!ReplayState.File.SyncFlush())
			{
				Debug::Log("[Replay] Failed to flush the replay stream; stopping the recording.\n");
				AbortReplaySystem();
			}
		}

		void ResetRuntimeFlagsForScenario()
		{
			ReplayState.Recording = false;
			ReplayState.Playback = false;
			ReplayState.SpectatorView = false;
			ReplayState.TakeOverPending = false;
			Controls::OnPlaybackStopped();
			ReplayState.ExpectedEventsThisFrame = 0;
			ReplayState.RecordedExitHouses = 0;
			ReplayState.QuitSeatHouse = -1;
			ReplayState.LastSyncFlushFrame = 0;
			ReplayState.ExpectedGameCRC = 0;
			ReplayState.HasExpectedGameCRC = false;
			ReplayState.DivergenceReported = false;
			ReplayState.CheckedFrameCount = 0;
			ReplayState.MismatchedFrameCount = 0;
			ReplayState.LoggedMismatchCount = 0;
			ReplayState.FirstMismatchFrame = -1;
			ReplayState.LastMismatchFrame = -1;
			ReplayState.PendingFrameStates.clear();
			ReplayState.CarriedMoneyIn.clear();
			ReplayState.PendingDroppedHouses.clear();
			SideChannels::Reset();
			Statistics::Reset();
			ReplayState.Seals.Reset();
			ReplayState.CapturedFrameEventsFrame = -1;
			ReplayState.CapturedFrameEvents.clear();
			ReplayState.HasPlaybackHeader = false;
			memset(&ReplayState.PlaybackHeader, 0, sizeof(ReplayState.PlaybackHeader));
			ReplayState.HasPendingPlaybackFrame = false;
			ReplayState.PlaybackStreamEnded = false;
			ReplayState.PreparedPlaybackFrame = -1;
			ReplayState.FrameReader.Reset();
			ReplayState.HighestPlayedFrame = 0;
			ReplayState.PendingPlaybackFrame = {};
			ReplayState.LockedViewportPos = { 0, 0 };
			ReplayState.HasLockedViewportPos = false;
			ReplayState.LockedSelectionIDs.clear();
			ReplayState.HasLockedSelection = false;
			ReplayState.LockedSidebarTab = -1;
			ReplayState.FrameWriter.Reset();
			OrderFeedback::Reset();
		}

		void AbortReplaySystem()
		{
			Statistics::StopChunkSources();
			ReplaySystem::Seek::OnPlaybackStopped();
			ResetRuntimeFlagsForScenario();
			ReplayState.File.Close();
		}

		void ApplyPlaybackInitialState()
		{
			if (!ReplayState.HasPlaybackHeader)
				return;

			Game::Seed = ReplayState.PlaybackHeader.Seed;
			if (ScenarioClass::Instance)
			{
				ScenarioClass::Instance->Random.Next1 = ReplayState.PlaybackHeader.RandomNext1;
				ScenarioClass::Instance->Random.Next2 = ReplayState.PlaybackHeader.RandomNext2;
				memcpy(ScenarioClass::Instance->Random.Table, ReplayState.PlaybackHeader.RandomizerTable, sizeof(ReplayState.PlaybackHeader.RandomizerTable));
				ScenarioClass::Instance->UniqueID = ReplayState.PlaybackHeader.UniqueIDCounter;
			}
		}

		int ResolveViewPlayerIndex()
		{
			const auto* pConfig = GetConfig();
			if (!pConfig || !ReplaySystem::IsPlaybackRequested())
				return 0;

			// A campaign recording has one player slot, so there is nothing to switch to.
			if (pConfig->IsCampaign)
				return 0;

			const int requested = pConfig->ReplayViewPlayer;
			if (requested <= 0 || requested >= static_cast<int>(std::size(pConfig->Players)))
				return 0;

			// AI slots have no [OtherN] section and so never get a NodeNameType, which is what the house
			// lookup in ApplyViewPlayerToCurrentPlayer walks. Only human slots can be watched from.
			return pConfig->Players[requested].IsHuman ? requested : 0;
		}

		// StartScenario creates one NodeNameType per human spawn.ini slot, in slot order, so a slot's node
		// is preceded by exactly the human slots below it.
		int NodeIndexForPlayerSlot(int playerSlot)
		{
			const auto* pConfig = GetConfig();
			if (!pConfig)
				return -1;

			int nodeIndex = 0;
			for (int slot = 0; slot < playerSlot; ++slot)
			{
				if (pConfig->Players[slot].IsHuman)
					++nodeIndex;
			}

			return nodeIndex;
		}

		// The spawn.ini slot whose house this is, for ReplayViewPlayer; 0 is the recording player's.
		int PlayerSlotOfHouse(const HouseClass* pHouse)
		{
			const auto* pConfig = GetConfig();
			if (!pConfig || !pHouse)
				return -1;

			auto& nodes = NodeNameType::Array;
			for (int slot = 0; slot < static_cast<int>(std::size(pConfig->Players)); ++slot)
			{
				if (!pConfig->Players[slot].IsHuman)
					continue;

				const int nodeIndex = NodeIndexForPlayerSlot(slot);
				if (nodeIndex >= 0 && nodeIndex < nodes.Count && nodes.GetItem(nodeIndex)->HouseIndex == pHouse->ArrayIndex)
					return slot;
			}

			return -1;
		}

		// The house of a human spawn.ini slot, the other way round; null when the slot has none.
		HouseClass* HouseOfPlayerSlot(int playerSlot)
		{
			const auto* pConfig = GetConfig();
			if (!pConfig || playerSlot < 0 || playerSlot >= static_cast<int>(std::size(pConfig->Players))
				|| !pConfig->Players[playerSlot].IsHuman)
			{
				return nullptr;
			}

			auto& nodes = NodeNameType::Array;
			const int nodeIndex = NodeIndexForPlayerSlot(playerSlot);
			if (nodeIndex < 0 || nodeIndex >= nodes.Count)
				return nullptr;

			const auto* const pNode = nodes.GetItem(nodeIndex);
			if (!pNode || pNode->HouseIndex < 0 || pNode->HouseIndex >= HouseClass::Array.Count)
				return nullptr;

			return HouseClass::Array.GetItem(pNode->HouseIndex);
		}

		void ApplyViewPlayerToCurrentPlayer()
		{
			const auto* const pConfig = GetConfig();
			const int requested = pConfig ? pConfig->ReplayViewPlayer : -1;
			const int playerSlot = ResolveViewPlayerIndex();

			if (playerSlot <= 0)
			{
				// -1 and 0 both mean the recording player and are silent. Anything else named a slot
				// that cannot be watched from, so report it.
				if (requested > 0 && ReplaySystem::IsPlaybackRequested())
				{
					Debug::Log("[Replay] ReplayViewPlayer=%d is not a human player slot; watching from the "
						"recording player.\n", requested);
				}

				return;
			}

			auto& nodes = NodeNameType::Array;
			const int nodeIndex = NodeIndexForPlayerSlot(playerSlot);

			if (nodeIndex < 0 || nodeIndex >= nodes.Count)
			{
				Debug::Log("[Replay] ReplayViewPlayer=%d has no player node; watching from the recording player.\n",
					playerSlot);
				return;
			}

			const auto* const pNode = nodes.GetItem(nodeIndex);
			if (!pNode || pNode->HouseIndex < 0 || pNode->HouseIndex >= HouseClass::Array.Count)
			{
				Debug::Log("[Replay] ReplayViewPlayer=%d did not resolve to a house; watching from the recording player.\n",
					playerSlot);
				return;
			}

			auto* const pHouse = HouseClass::Array.GetItem(pNode->HouseIndex);
			if (!pHouse || !pHouse->IsHumanPlayer)
			{
				Debug::Log("[Replay] ReplayViewPlayer=%d resolved to a house that is not a human player; "
					"watching from the recording player.\n", playerSlot);
				return;
			}

			// Moved rather than just set: Assign_Houses gives both to the recording player's house,
			// and leaving IsInPlayerControl behind would describe a state no peer ever had.
			if (HouseClass::CurrentPlayer)
				HouseClass::CurrentPlayer->IsInPlayerControl = false;

			HouseClass::CurrentPlayer = pHouse;
			pHouse->IsInPlayerControl = true;

			Debug::Log("[Replay] Watching from spawn.ini player slot %d (%ls), house index %d.\n",
				playerSlot, pHouse->UIName, pNode->HouseIndex);
		}

		// Network/timing events are recorded for diagnostics but not replayed.
		bool IsTimingEvent(EventType eventType)
		{
			// The spawner's own events: ResponseTime2 is timing, a ChatFingerprint is part of the game.
			if (EventExt::IsValidType(static_cast<EventTypeExt>(eventType)))
				return static_cast<EventTypeExt>(eventType) != EventTypeExt::ChatFingerprint;

			switch (eventType)
			{
			case EventType::Empty:
			case EventType::ResponseTime:
			case EventType::FrameInfo:
			case EventType::Timing:
			case EventType::ProcessTime:
			case EventType::PacketTiming:
			case EventType::MegaFrameInfo:
			case EventType::FrameSync:
				return true;
			default:
				return false;
			}
		}

		bool IsReplayableGameplayEvent(const EventClass& event)
		{
			return event.Type != EventType::Options && !IsTimingEvent(event.Type);
		}
		bool IsLocalPlaybackControlEvent(const EventClass& event)
		{
			switch (event.Type)
			{
			case EventType::Options:
			case EventType::Exit:
			case EventType::SaveGame:
				return true;
			default:
				return false;
			}
		}

		template <typename Queue, typename Predicate>
		void RemoveQueuedEvents(Queue& queue, Predicate shouldRemove)
		{
			const int originalCount = queue.Count;
			if (originalCount <= 0)
				return;

			// DoList holds up to MAX_EVENTS * 128 events of 111 bytes and playback runs this every
			// frame, usually with nothing to remove, so scan first and only copy when needed.
			bool removedAny = false;
			for (int i = 0; i < originalCount; ++i)
			{
				if (shouldRemove(queue[i]))
				{
					removedAny = true;
					break;
				}
			}

			if (!removedAny)
				return;

			// Reused across frames so the copy does not reallocate on every rebuild.
			std::vector<EventClass>& preservedEvents = ReplayState.PreservedEventsScratch;
			preservedEvents.clear();
			preservedEvents.reserve(static_cast<size_t>(originalCount));

			for (int i = 0; i < originalCount; ++i)
			{
				const auto& event = queue[i];
				if (!shouldRemove(event))
					preservedEvents.push_back(event);
			}

			queue.Init();
			for (const auto& event : preservedEvents)
			{
				queue.Add(event);
			}
		}

		// Remove events the game inserted during playback.
		void RemoveReplayGameplayEventsFromDoList()
		{
			if (!ReplayState.Playback)
				return;

			const auto currentFrame = static_cast<unsigned int>(Unsorted::CurrentFrame);

			// Treat local GameSpeed events as replay playback-speed changes.
			for (int i = 0; i < EventClass::DoList.Count; ++i)
			{
				const auto& event = EventClass::DoList[i];
				if (event.Frame == currentFrame && event.Type == EventType::GameSpeed)
				{
					Controls::SetPlaybackGameSpeedIndex(event.GameSpeed.GameSpeed);
				}
			}

			RemoveQueuedEvents(EventClass::DoList, [](const EventClass& event)
			{
				return event.Frame == static_cast<unsigned int>(Unsorted::CurrentFrame)
					&& IsReplayableGameplayEvent(event)
					&& !IsLocalPlaybackControlEvent(event);
			});
		}

		// Escape queues an Options event (Queue_Options, 0x647040) that only Queue_AI moves on and runs,
		// and a paused frame skips Queue_AI, so the in-game menu would wait for playback to resume. Do
		// what EventClass::Execute does for the event (0x4C7929) here, and drop it from the queue so the
		// menu does not open a second time once playback resumes.
		void OpenLocalOptionsMenuWhilePaused()
		{
			const auto pPlayer = HouseClass::CurrentPlayer;
			if (!pPlayer)
				return;

			const auto isLocalOptions = [pPlayer](const EventClass& event)
			{
				return event.Type == EventType::Options
					&& event.HouseIndex == pPlayer->ArrayIndex
					&& (event.IsExecuted & 1) == 0;
			};

			bool pending = false;
			for (int i = 0; i < EventClass::OutList.Count && !pending; ++i)
				pending = isLocalOptions(EventClass::OutList[i]);

			if (!pending)
				return;

			RemoveQueuedEvents(EventClass::OutList, isLocalOptions);
			Game::SpecialDialog = 1; // SDLG_OPTIONS
		}

		// An order the viewer gave while watching that has not run. Playback strips these on their own
		// frame, but one queued for a later frame is still waiting when control passes.
		bool IsUnrunViewerOrder(const EventClass& event)
		{
			// Only bit 0 means executed, as in the engine: the viewer's own orders can carry stray bits.
			return (*reinterpret_cast<const unsigned char*>(&event.IsExecuted) & 1) == 0
				&& IsReplayableGameplayEvent(event)
				&& !IsLocalPlaybackControlEvent(event);
		}

		// Why the house on screen cannot be handed over right now, or null when it can.
		const wchar_t* DescribeTakeOverRefusal()
		{
			if (Seek::IsSeeking())
				return L"Wait for the seek to finish before taking over.";

			// The spectator seat is the recording player's own house made the observer and hidden from
			// the simulation only while each frame runs, so there is no ordinary house to hand over.
			if (ReplayState.SpectatorView)
				return L"Taking over is not available while watching as a spectator.";

			const HouseClass* const pPlayer = HouseClass::CurrentPlayer;
			if (!pPlayer || Game::ObserverMode || pPlayer->IsObserver())
				return L"There is no player to take over from this view.";

			if (pPlayer->Defeated)
				return L"The player being watched has been defeated.";

			return nullptr;
		}

		// Playback drew the map revealed. The radar keeps its pixels until a cell changes, so every one
		// is recomputed from the cells, as Load_Game does after a load (0x67E6BD); the tactical view is
		// flagged for a complete redraw, as Reveal_All_Map does (0x6E1330).
		void RedrawAfterPlaybackReveal()
		{
			RadarClass::Instance.UpdateMap();

			MapClass::Instance.MarkNeedsRedraw(1);
		}

		void ReleaseCutsceneInputLock()
		{
			if (!ReplayState.Playback || !Unsorted::UserInputLocked)
				return;

			// Shows the cursor the way Unlock_Input (0x684290) does, which then finds nothing to show.
			// A zoom's lock leaves the scenario's flag clear and its cursor to the zoom out.
			if (ScenarioClass::Instance->UserInputLocked && WWMouseClass::Instance)
			{
				while (WWMouseClass::Instance->GetRefCount())
					WWMouseClass::Instance->ShowCursor();
			}

			Unsorted::UserInputLocked = false;
		}

		// The viewer now plays the mission, so a cutscene still running locks them out as Lock_Input
		// (0x684240) would have.
		void RestoreCutsceneInputLock()
		{
			if (!ScenarioClass::Instance->UserInputLocked || Unsorted::UserInputLocked)
				return;

			if (WWMouseClass::Instance && !WWMouseClass::Instance->GetRefCount())
				WWMouseClass::Instance->HideCursor();

			Unsorted::UserInputLocked = true;
		}

		void ServiceTakeOver()
		{
			if (!ReplayState.TakeOverPending)
				return;

			ReplayState.TakeOverPending = false;

			if (!ReplayState.Playback)
				return;

			// Asked again: a seek or a defeat can land between the key press and this frame.
			if (const wchar_t* pRefusal = DescribeTakeOverRefusal())
			{
				Controls::PrintControlMessage(pRefusal);
				return;
			}

			const HouseClass* const pPlayer = HouseClass::CurrentPlayer;
			const int frame = static_cast<int>(Unsorted::CurrentFrame);

			RemoveQueuedEvents(EventClass::OutList, IsUnrunViewerOrder);
			RemoveQueuedEvents(EventClass::DoList, IsUnrunViewerOrder);

			// The panel goes with playback, so a press or drag begun on it means nothing now.
			Overlay::CancelInteraction();

			// Everything playback owns: the stream, keyframes, pacing, pause and the viewer toggles.
			// The hooks standing in for the network the launch never opened are keyed on ReplayFile
			// instead, so they carry on.
			StopReplaySystem();
			ReplayState.TakenOver = true;

			RedrawAfterPlaybackReveal();
			RestoreCutsceneInputLock();

			Debug::Log("[Replay] Taken over as %ls at frame %d.\n", pPlayer->UIName, frame);
			Controls::PrintControlMessage(StringTable::TryFetchString("TXT_REPLAY_TAKEN_OVER",
				L"You have taken over. Replay playback has ended."));
		}

		// The next player after this one, in the order the view steps through them, who is still in the
		// game: not defeated and not gone. Null when there is none.
		HouseClass* NextRemainingPlayer(const HouseClass* pAfter)
		{
			const int count = ShroudView::ShowableCount();
			int at = -1;
			for (int i = 0; i < count; ++i)
			{
				if (ShroudView::Showable(i) == pAfter)
					at = i;
			}

			for (int step = 1; step <= count; ++step)
			{
				HouseClass* const pHouse = ShroudView::Showable((at + step) % count);
				if (pHouse && pHouse != pAfter && !pHouse->Defeated && !pHouse->IsGiverUpper
					&& PlayerSlotOfHouse(pHouse) >= 0)
				{
					return pHouse;
				}
			}

			return nullptr;
		}

		bool TakeWatchedPlayerExitAsRemote(const EventClass& event)
		{
			if (!ReplayState.Playback || event.Type != EventType::Exit)
				return false;

			// Only an EXIT out of the recording. The viewer's own, from the in-game menu, is queued as
			// the same house and has to end the game.
			const int houseIndex = event.HouseIndex;
			const uint32_t bit = houseIndex >= 0 && houseIndex < 32 ? 1u << houseIndex : 0u;
			if ((ReplayState.RecordedExitHouses & bit) == 0)
				return false;

			ReplayState.RecordedExitHouses &= ~bit;

			// The recording player's own quit is where the recording ends.
			if (ResolveViewPlayerIndex() <= 0)
				return false;

			// The whole map needs no player to watch from.
			if (ReplayState.SpectatorView)
				return true;

			// With nobody left to watch, the game is over for its players and playback ends with it.
			if (!NextRemainingPlayer(HouseClass::CurrentPlayer))
				return false;

			ReplayState.QuitSeatHouse = houseIndex;
			return true;
		}

		void ServiceWatchedPlayerQuit()
		{
			const int houseIndex = ReplayState.QuitSeatHouse;
			if (houseIndex < 0)
				return;

			if (!ReplayState.Playback)
			{
				ReplayState.QuitSeatHouse = -1;
				return;
			}

			// The seat cannot move during a seek, so this waits for it to finish.
			if (Seek::IsSeeking())
				return;

			ReplayState.QuitSeatHouse = -1;

			// Only while the viewer is still in that seat and its player is still gone: the viewer may
			// have moved since, and a seek may have gone back to before the quit.
			HouseClass* const pQuitter = houseIndex < HouseClass::Array.Count
				? HouseClass::Array.GetItem(houseIndex) : nullptr;
			if (!pQuitter || pQuitter != HouseClass::CurrentPlayer || ReplayState.SpectatorView
				|| !pQuitter->IsGiverUpper)
			{
				return;
			}

			// Anyone still playing, or the whole map when the others went on the same frame.
			HouseClass* const pNext = NextRemainingPlayer(pQuitter);

			Debug::Log("[Replay] %ls, whose view was shown, left the game; moving to %ls on frame %d.\n",
				pQuitter->UIName, pNext ? pNext->UIName : L"the whole map", static_cast<int>(Unsorted::CurrentFrame));

			wchar_t text[160];
			swprintf_s(text, StringTable::TryFetchString("TXT_REPLAY_PLAYER_LEFT", L"%ls has left the game."),
				pQuitter->UIName);
			Controls::PrintControlMessage(text);

			ShroudView::Show(pNext);
		}

		// Fills rather than returns, so the caller's buffer is reused: this runs on every main loop
		// iteration of a recording game.
		void FillSelectedObjectIDs(std::vector<uint32_t>& ids)
		{
			auto& currentObjects = ObjectClass::CurrentObjects;
			ids.clear();
			ids.reserve(currentObjects.Count);

			for (int i = 0; i < currentObjects.Count; ++i)
			{
				ObjectClass* pObj = currentObjects.Items[i];
				if (pObj)
					ids.push_back(static_cast<uint32_t>(pObj->UniqueID));
			}
		}

		bool IsCurrentSelection(const std::vector<uint32_t>& ids)
		{
			auto& currentObjects = ObjectClass::CurrentObjects;
			size_t index = 0;

			for (int i = 0; i < currentObjects.Count; ++i)
			{
				ObjectClass* pObj = currentObjects.Items[i];
				if (!pObj)
					continue;

				if (index >= ids.size() || ids[index] != static_cast<uint32_t>(pObj->UniqueID))
					return false;

				++index;
			}

			return index == ids.size();
		}

		void FlushPendingRecordedFramesThrough(int frameNumber, int currentFrameEventCount)
		{
			while (!ReplayState.PendingFrameStates.empty())
			{
				auto& capture = ReplayState.PendingFrameStates.front();
				const int pendingFrame = capture.FrameNumber;
				if (pendingFrame > frameNumber)
					break;

				const auto& sideChannelForFrame = SideChannels::DrainThroughFrame(pendingFrame);

				const int eventCount = pendingFrame == frameNumber ? currentFrameEventCount : 0;

				// The canonical chain takes the frames with a hash or a canonical event. Only the current
				// frame ever has events.
				capture.Seals.clear();
				if (ReplayState.Seals.IsActive())
				{
					auto& canonical = ReplayState.CanonicalScratch;
					canonical.clear();
					if (Replay::AppendCanonicalFrame(canonical, pendingFrame, capture.HasGameCRC,
						static_cast<uint16_t>(capture.GameCRC & 0xFFFFu),
						eventCount > 0 ? ReplayState.CapturedFrameEvents.data() : nullptr,
						static_cast<size_t>(eventCount))
						&& !ReplayState.Seals.AddFrame(pendingFrame, canonical, capture.Seals))
					{
						Debug::Log("[Replay] The canonical hash chain failed at frame %d; no further seals.\n", pendingFrame);
					}
				}

				if (!ReplayState.FrameWriter.WriteFrame(ReplayState.File, capture, eventCount, sideChannelForFrame))
				{
					Debug::Log("[Replay] Failed to write frame capture.\n");
					AbortReplaySystem();
					return;
				}

				ReplayState.PendingFrameStates.pop_front();
			}
		}

		void RecordFrameState()
		{
			if (!ReplayState.Recording)
				return;

			const int frameNumber = Unsorted::CurrentFrame;

			// The main loop runs faster than the game frame, so the same frame is usually captured
			// several times over. Overwriting the pending entry in place reuses its buffer.
			if (ReplayState.PendingFrameStates.empty()
				|| ReplayState.PendingFrameStates.back().FrameNumber != frameNumber)
			{
				ReplayState.PendingFrameStates.emplace_back();
				ReplayState.PendingFrameStates.back().FrameNumber = frameNumber;
				ReplayState.PendingFrameStates.back().MoneyIn.swap(ReplayState.CarriedMoneyIn);
			}

			RecordedFrameCapture& capture = ReplayState.PendingFrameStates.back();

			// Flagged since the last capture, so before this frame's logic: the point playback
			// flags them at.
			if (!ReplayState.PendingDroppedHouses.empty())
			{
				capture.DroppedHouses.insert(capture.DroppedHouses.end(),
					ReplayState.PendingDroppedHouses.begin(), ReplayState.PendingDroppedHouses.end());
				ReplayState.PendingDroppedHouses.clear();
			}

			capture.TacticalPos = TacticalClass::Instance
				? TacticalClass::Instance->TacticalCoord1
				: Point2D { 0, 0 };

			FillSelectedObjectIDs(capture.SelectedObjectIDs);

			capture.GameSpeed = static_cast<int32_t>(GameOptionsClass::Instance.GameSpeed);
			capture.HasGameSpeed = capture.GameSpeed != ReplayState.FrameWriter.LastGameSpeed();

			// The writer decides whether it changed; see FrameWriter::WriteFrame.
			const int sidebarTab = SidebarClass::Instance.ActiveTabIndex;
			capture.SidebarTab = sidebarTab;
			capture.HasSidebarTab = sidebarTab >= 0 && sidebarTab < SidebarTabCount;
		}

		// The sidebar is the recording player's screen, like the camera and the selection: from
		// another seat it would show a tab of somebody else's build options, and the spectator seat
		// has the observer's sidebar. The viewer can still click a tab; the recording's next change
		// takes it back.
		void ApplyRecordedSidebarTab()
		{
			const int tab = ReplayState.LockedSidebarTab;
			if (tab < 0 || tab >= SidebarTabCount || ResolveViewPlayerIndex() > 0 || ReplayState.SpectatorView)
				return;

			auto& sidebar = SidebarClass::Instance;
			if (sidebar.ActiveTabIndex != tab)
				sidebar.SetTab(tab);
		}

		bool RepositionPlaybackStreamToFrame(int targetFrame)
		{
			if (!ReplayState.File.IsOpen())
				return false;

			if (!ReplayState.File.RestartPlaybackStream())
			{
				Debug::Log("[Replay] Failed to rewind the replay stream while seeking.\n");
				return false;
			}

			ReplayState.HasPendingPlaybackFrame = false;
			ReplayState.PlaybackStreamEnded = false;
			ReplayState.PreparedPlaybackFrame = -1;
			ReplayState.FrameReader.Reset();
			ReplayState.PendingPlaybackFrame = {};
			ReplayState.ExpectedEventsThisFrame = 0;
			ReplayState.HasExpectedGameCRC = false;

			// The events skipped below may open or close a plan, so the watched player's planning
			// mode is not known until the next one arrives.
			OrderFeedback::Reset();

			for (;;)
			{
				PlaybackFrameRecord record {};
				if (!ReplayState.FrameReader.ReadFrame(ReplayState.File, record, SideChannels::ValidateRecord))
				{
					Debug::Log("[Replay] Failed to read the replay stream while seeking to frame %d.\n",
						targetFrame);
					return false;
				}

				if (record.EndOfStream)
				{
					ReplayState.PlaybackStreamEnded = true;
					ApplyRecordedSidebarTab();
					return true;
				}

				if (record.FrameNumber >= targetFrame)
				{
					ReplayState.PendingPlaybackFrame = std::move(record);
					ReplayState.HasPendingPlaybackFrame = true;
					ApplyRecordedSidebarTab();
					return true;
				}

				if ((record.Flags & FrameRecordFlag_TacticalPos) != 0u)
				{
					ReplayState.LockedViewportPos = record.TacticalPos;
					ReplayState.HasLockedViewportPos = true;
				}

				if ((record.Flags & FrameRecordFlag_Selection) != 0u)
				{
					ReplayState.LockedSelectionIDs = record.SelectedObjectIDs;
					ReplayState.HasLockedSelection = true;
				}

				if ((record.Flags & FrameRecordFlag_GameSpeed) != 0u)
				{
					const int gameSpeed = std::clamp(static_cast<int>(record.GameSpeed), 0, MaxGameSpeedIndex);
					GameOptionsClass::Instance.GameSpeed = gameSpeed;
					GameModeOptionsClass::Instance.GameSpeed = gameSpeed;
				}

				if ((record.Flags & FrameRecordFlag_SidebarTab) != 0u)
					ReplayState.LockedSidebarTab = record.SidebarTab;

				// The frame's events sit in the stream immediately after its record.
				if (!ReplayState.FrameReader.SkipEvents(ReplayState.File, record.EventCountThisFrame))
				{
					Debug::Log("[Replay] Failed to step over frame %d's events while seeking.\n",
						record.FrameNumber);
					return false;
				}
			}
		}

		// Flags each recorded house to die as Destroy_Connection did. Flag_To_Die does nothing to a house
		// already dying, won or lost, so a drop the events have already applied is harmless. BorrowedTime
		// starts on the frame the recording flagged it on, which is the previous frame when the drop came
		// after that frame's logic.
		void ApplyDroppedHouses(const PlaybackFrameRecord& frameRecord)
		{
			for (const auto& drop : frameRecord.DroppedHouses)
			{
				if (drop.HouseIndex < 0 || drop.HouseIndex >= HouseClass::Array.Count)
				{
					Debug::Log("[Replay] Skipping a dropped house %d; there are %d houses.\n",
						drop.HouseIndex, HouseClass::Array.Count);
					continue;
				}

				HouseClass* pHouse = HouseClass::Array.Items[drop.HouseIndex];
				if (!pHouse)
					continue;

				const bool wasDying = pHouse->IsGameOver;
				pHouse->FlagToDie();
				if (!wasDying && pHouse->IsGameOver)
					pHouse->BorrowedTime.StartTime = drop.FlaggedFrame;

				Debug::Log("[Replay] %ls was dropped outside the event stream at frame %d.\n",
					pHouse->UIName, drop.FlaggedFrame);
			}
		}

		// True when it changed what is selected.
		bool ApplyPlaybackSelection(const PlaybackFrameRecord& frameRecord)
		{
			if (!ReplayState.SelectUnits)
				return false;

			const int maxSelectionCount = std::max(AbstractClass::Array.Count, 0);
			if (frameRecord.SelectedObjectCount < 0 || frameRecord.SelectedObjectCount > maxSelectionCount)
			{
				Debug::Log("[Replay] Skipping a recorded selection of %d objects; %d objects exist.\n",
					frameRecord.SelectedObjectCount, maxSelectionCount);
				return false;
			}

			if (IsCurrentSelection(frameRecord.SelectedObjectIDs))
				return false;

			const std::unordered_set<uint32_t> recordedIDs(
				frameRecord.SelectedObjectIDs.begin(), frameRecord.SelectedObjectIDs.end());

			// The object array can hold thousands of entries, so only the recorded ones are kept.
			std::unordered_map<uint32_t, ObjectClass*> objectByUniqueID;
			objectByUniqueID.reserve(recordedIDs.size());

			for (int i = 0; i < AbstractClass::Array.Count; ++i)
			{
				AbstractClass* pAbs = AbstractClass::Array.GetItem(i);
				if (!pAbs)
					continue;

				const auto uniqueID = static_cast<uint32_t>(pAbs->UniqueID);
				if (recordedIDs.find(uniqueID) == recordedIDs.end())
					continue;

				if (auto* pObject = abstract_cast<ObjectClass*>(pAbs))
					objectByUniqueID.emplace(uniqueID, pObject);
			}

			MapClass::UnselectAll();

			// Recorded order, so the selection ends up ordered the way it was.
			for (const auto uniqueID : frameRecord.SelectedObjectIDs)
			{
				const auto it = objectByUniqueID.find(uniqueID);
				if (it != objectByUniqueID.end())
					it->second->Select();
			}

			return true;
		}

		void SpringRecordedSelectionTriggers(const PlaybackFrameRecord& frameRecord)
		{
			// These are raised from the frame start, outside the steps that spectator playback hides
			// the observer from, but the actions they run - Change House, Create Team and the like -
			// are simulation. The recording ran them with no observer, so they run with none here.
			HouseClass* const pObserver = HouseClass::Observer;
			const bool hideObserver = ReplaySystem::IsSpectatorPlayback()
				&& pObserver && pObserver == HouseClass::CurrentPlayer;
			if (hideObserver)
				HouseClass::Observer = nullptr;

			for (const auto uniqueID : frameRecord.SelectionTriggerObjectIDs)
			{
				// A scan of the object array per spring, which is only ever a handful on the rare
				// frame that carries any at all.
				for (int i = 0; i < AbstractClass::Array.Count; ++i)
				{
					AbstractClass* pAbs = AbstractClass::Array.GetItem(i);
					if (!pAbs || static_cast<uint32_t>(pAbs->UniqueID) != uniqueID)
						continue;

					auto* const pTechno = abstract_cast<TechnoClass*>(pAbs);
					if (pTechno && pTechno->AttachedTag)
					{
						// The arguments TechnoClass::Select uses, CELL_NONE included: an empty cell
						// is what tells TagClass::Spring not to detach a cell tag as well.
						pTechno->AttachedTag->RaiseEvent(TriggerEvent::SelectedByPlayer, pTechno,
							CellStruct { 0, 0 }, false, nullptr);
					}
					else
					{
						Debug::Log("[Replay] Frame %d: the recording raised SelectedByPlayer on "
							"unique ID %u, which playback has no tagged techno for.\n",
							static_cast<int>(Unsorted::CurrentFrame), uniqueID);
					}

					break;
				}
			}

			if (hideObserver)
				HouseClass::Observer = pObserver;
		}

		void RecordSelectionTriggerSpring(TechnoClass* pTechno)
		{
			if (!ReplayState.Recording || !pTechno)
				return;

			const int frameNumber = Unsorted::CurrentFrame;

			// The main loop's capture for this frame has already been made by the time input runs,
			// so this appends to it. It creates the entry if input somehow got in first.
			if (ReplayState.PendingFrameStates.empty()
				|| ReplayState.PendingFrameStates.back().FrameNumber != frameNumber)
			{
				ReplayState.PendingFrameStates.emplace_back();
				ReplayState.PendingFrameStates.back().FrameNumber = frameNumber;
			}

			auto& ids = ReplayState.PendingFrameStates.back().SelectionTriggerObjectIDs;
			if (ids.size() >= static_cast<size_t>(MaxSelectionTriggersPerFrame))
				return;
			ids.push_back(static_cast<uint32_t>(pTechno->UniqueID));
		}

		void ApplyCurrentPlaybackSelection()
		{
			if (!ReplayState.HasLockedSelection)
				return;

			PlaybackFrameRecord record {};
			record.SelectedObjectIDs = ReplayState.LockedSelectionIDs;
			record.SelectedObjectCount = static_cast<int32_t>(record.SelectedObjectIDs.size());
			ApplyPlaybackSelection(record);
		}

		constexpr int DivergenceMessageDurationFrames = 1800;
		constexpr const wchar_t* DivergenceMessage = L"Replay playback has diverged from the recording.";
		constexpr int MaxLoggedDivergences = 10;
		void CaptureGameCRCForCurrentFrame()
		{
			if (!ReplayState.Recording && !ReplayState.Playback)
				return;

			const uint32_t gameCRC = static_cast<uint32_t>(EventClass::CurrentFrameCRC);
			const int frameNumber = Unsorted::CurrentFrame;

			if (ReplayState.Recording)
			{
				if (!ReplayState.PendingFrameStates.empty()
					&& ReplayState.PendingFrameStates.back().FrameNumber == frameNumber)
				{
					auto& capture = ReplayState.PendingFrameStates.back();
					capture.GameCRC = gameCRC;
					capture.HasGameCRC = true;

					Statistics::OnFrame(frameNumber);

					// Sampled here for the same reason as the hash: this site is reached on every
					// frame, after LogicClass::AI. The sample only reads engine state.
					if (frameNumber % HouseStatsIntervalFrames == 0 && !capture.HasHouseStats)
					{
						Statistics::FillHouseStats(capture.HouseStats);
						capture.HasHouseStats = !capture.HouseStats.empty();
					}
				}
				return;
			}

			if (!ReplayState.HasExpectedGameCRC)
				return;

			ReplayState.HasExpectedGameCRC = false;
			++ReplayState.CheckedFrameCount;

			// The file keeps the low 16 bits. A simulation that has come apart stays apart, so a frame
			// that matches by chance one time in 65536 does not hide it.
			const uint16_t playbackCRC = static_cast<uint16_t>(gameCRC & 0xFFFFu);
			if (ReplayState.ExpectedGameCRC == playbackCRC)
				return;

			++ReplayState.MismatchedFrameCount;
			if (ReplayState.FirstMismatchFrame < 0)
				ReplayState.FirstMismatchFrame = frameNumber;
			ReplayState.LastMismatchFrame = frameNumber;

			if (ReplayState.LoggedMismatchCount < MaxLoggedDivergences)
			{
				++ReplayState.LoggedMismatchCount;
				Debug::Log("[Replay] Playback diverged on frame %d (recorded CRC %04X, playback CRC %04X).\n",
					frameNumber, ReplayState.ExpectedGameCRC, playbackCRC);
			}

			if (!ReplayState.DivergenceReported)
			{
				ReplayState.DivergenceReported = true;
				MessageListClass::Instance.PrintMessage(
					DivergenceMessage, DivergenceMessageDurationFrames,
					ColorScheme::White, true);
			}
		}
		// Attached to the capture for the frame being simulated, or carried into the next capture when
		// that one has already been written.
		void RecordMoneyIn(int houseIndex, uintptr_t caller, int amount)
		{
			if (!ReplayState.Recording || houseIndex < 0 || houseIndex > 0xFF || amount == 0)
				return;

			const int frameNumber = Unsorted::CurrentFrame;
			auto& records = !ReplayState.PendingFrameStates.empty()
				&& ReplayState.PendingFrameStates.back().FrameNumber == frameNumber
				? ReplayState.PendingFrameStates.back().MoneyIn
				: ReplayState.CarriedMoneyIn;

			for (auto& record : records)
			{
				if (record.House == houseIndex && record.Caller == static_cast<uint32_t>(caller))
				{
					record.Amount += amount;
					return;
				}
			}

			if (records.size() < static_cast<size_t>(MaxMoneyInPerFrame))
			{
				MoneyInRecord record {};
				record.House = static_cast<uint8_t>(houseIndex);
				record.Caller = static_cast<uint32_t>(caller);
				record.Amount = amount;
				records.push_back(record);
			}
		}

		void ComputeAndCaptureGameCRCForCurrentFrame()
		{
			if (!ReplayState.Recording && !ReplayState.Playback)
				return;

			Game::ComputeFrameCRC();
			CaptureGameCRCForCurrentFrame();
		}


		void LogPlaybackDivergenceSummary()
		{

			if (!ReplayState.Playback || ReplayState.CheckedFrameCount == 0)
				return;

			if (ReplayState.MismatchedFrameCount == 0)
			{
				Debug::Log("[Replay] Playback matched the recording on all %d checked frames.\n",
					ReplayState.CheckedFrameCount);
				return;
			}

			Debug::Log("[Replay] Playback diverged on %d of %d checked frames (first frame %d, "
				"last frame %d).\n", ReplayState.MismatchedFrameCount, ReplayState.CheckedFrameCount,
				ReplayState.FirstMismatchFrame, ReplayState.LastMismatchFrame);
		}


		void StopReplaySystem()
		{
			LogPlaybackDivergenceSummary();

			if (ReplayState.Recording)
			{
				FlushPendingRecordedFramesThrough(std::numeric_limits<int>::max(), 0);
				if (ReplayState.File.IsOpen())
				{
					const bool wroteEnd = ReplayState.FrameWriter.WriteEndMarker(ReplayState.File);
					if (!wroteEnd)
						Debug::Log("[Replay] Failed to write replay end-of-stream marker.\n");

					const bool finishedStream = ReplayState.File.FinishRecording();
					if (!finishedStream)
						Debug::Log("[Replay] Failed to finish the compressed replay stream.\n");

					if (wroteEnd && finishedStream)
					{
						// The frame stream carries every full interval's seal; the last one, over whatever
						// followed, only goes into the statistics section with the rest.
						SealRecord finalSeal {};
						if (ReplayState.Seals.IsActive())
							ReplayState.Seals.Finish(ReplayState.FrameWriter.LastFrameNumber(), finalSeal);

						Seek::FinishRecordingCheckpoints();
						Statistics::WriteSection(ReplayState.File, ReplayState.Seals.Seals());
					}

					if (wroteEnd && finishedStream && !ReplayState.File.StampCleanShutdown(ReplayState.FrameWriter.LastFrameNumber()))
						Debug::Log("[Replay] Failed to mark the replay as complete.\n");
				}
			}

			AbortReplaySystem();
		}

		// Pins the camera to the last recorded viewport position.
		void ApplyLockedViewport()
		{
			if (!ReplayState.LockViewport || !ReplayState.HasLockedViewportPos || !TacticalClass::Instance)
				return;

			auto* const pTactical = TacticalClass::Instance;
			Point2D target = ReplayState.LockedViewportPos;
			ObserverZoom::KeepToMap(target);

			// Avoid forcing a full repaint when the viewport is already correct.
			if (pTactical->TacticalCoord1.X == target.X && pTactical->TacticalCoord1.Y == target.Y)
				return;

			pTactical->TacticalCoord1 = target;
			pTactical->TacticalCoord2 = target;
			pTactical->RecalculateViewport();
			pTactical->Redrawing = true;
		}

		// Whether playback should show the whole map instead of the recording player's shroud.
		bool PlaybackWantsFullMapReveal()
		{
			return ReplayState.Playback
				&& (!ReplayState.ShroudEnabled || ReplayState.SpectatorView);
		}

		void RestoreFrameState()
		{
			if (!ReplayState.Playback)
				return;

			const int currentFrame = static_cast<int>(Unsorted::CurrentFrame);
			if (ReplayState.PreparedPlaybackFrame == currentFrame)
				return;

			// Set this before reading: every successful or empty sparse frame is prepared exactly
			// once. A read failure stops playback and ResetRuntimeFlagsForScenario clears it.
			ReplayState.PreparedPlaybackFrame = currentFrame;

			ReplayState.ExpectedEventsThisFrame = 0;
			ReplayState.HasExpectedGameCRC = false;
			ReplayState.HighestPlayedFrame = std::max(ReplayState.HighestPlayedFrame,
				currentFrame);

			// Keep the viewport locked on frames without replay records.
			ApplyLockedViewport();

			if (!ReplayState.HasPendingPlaybackFrame && !ReplayState.PlaybackStreamEnded)
			{
				PlaybackFrameRecord nextRecord {};
				if (!ReplayState.FrameReader.ReadFrame(ReplayState.File, nextRecord, SideChannels::ValidateRecord))
				{
					Debug::Log("[Replay] Failed to read frame state during playback.\n");
					StopReplaySystem();
					return;
				}

				if (nextRecord.EndOfStream)
				{
					ReplayState.PlaybackStreamEnded = true;

					// A recording that stopped before the game ended (one the desync dialog ended to load
					// a save, say) has no game end to report this at.
					Debug::Log("[Replay] The recording ends before frame %d.\n", currentFrame);
					LogPlaybackDivergenceSummary();
				}
				else
				{
					ReplayState.PendingPlaybackFrame = std::move(nextRecord);
					ReplayState.HasPendingPlaybackFrame = true;
				}
			}

			if (!ReplayState.HasPendingPlaybackFrame)
				return;

			const auto& frameRecord = ReplayState.PendingPlaybackFrame;
			if (frameRecord.FrameNumber < Unsorted::CurrentFrame)
			{
				Debug::Log("[Replay] Frame mismatch during playback (expected %u got %d).\n",
					Unsorted::CurrentFrame, frameRecord.FrameNumber);
				StopReplaySystem();
				return;
			}

			if (frameRecord.FrameNumber > Unsorted::CurrentFrame)
				return;

			ReplayState.ExpectedEventsThisFrame = frameRecord.EventCountThisFrame;

			if ((frameRecord.Flags & FrameRecordFlag_TacticalPos) != 0u)
			{
				// Track this even when locking is disabled.
				ReplayState.LockedViewportPos = frameRecord.TacticalPos;
				ReplayState.HasLockedViewportPos = true;

				ApplyLockedViewport();
			}

			if ((frameRecord.Flags & FrameRecordFlag_Selection) != 0u)
			{
				ReplayState.LockedSelectionIDs = frameRecord.SelectedObjectIDs;
				ReplayState.HasLockedSelection = true;

				// A band-box or click selection restarts the action line timer (Mouse_Left_Release,
				// 0x4ABCF0 and 0x4ABE83), so the newly selected units briefly show their orders.
				if (ApplyPlaybackSelection(frameRecord) && !Seek::IsSeeking())
					TacticalClass::StartDrawActionLineTimer();
			}

			// After the selection, whose own springs are suppressed, and before this frame's
			// LogicClass::AI - which is where the recording's click sprang them too.
			if ((frameRecord.Flags & FrameRecordFlag_SelectionTriggers) != 0u)
				SpringRecordedSelectionTriggers(frameRecord);

			if ((frameRecord.Flags & FrameRecordFlag_SideChannel) != 0u)
			{
				for (const auto& sideChannelEvent : frameRecord.SideChannelEvents)
					SideChannels::ApplyRecord(sideChannelEvent,
						ReplayState.ShowChatAndBeacons, Seek::IsSeeking());
			}

			if ((frameRecord.Flags & FrameRecordFlag_GameCRC) != 0u)
			{
				ReplayState.ExpectedGameCRC = frameRecord.GameCRC;
				ReplayState.HasExpectedGameCRC = true;
			}

			// Before this frame's logic, where the recording's Destroy_Connection had flagged them.
			if ((frameRecord.Flags & FrameRecordFlag_DroppedHouses) != 0u)
				ApplyDroppedHouses(frameRecord);


			// Applied from the same point in the frame the recording read it from.
			if ((frameRecord.Flags & FrameRecordFlag_GameSpeed) != 0u)
			{
				const int gameSpeed = std::clamp(static_cast<int>(frameRecord.GameSpeed), 0, MaxGameSpeedIndex);
				GameOptionsClass::Instance.GameSpeed = gameSpeed;
				GameModeOptionsClass::Instance.GameSpeed = gameSpeed;
			}

			if ((frameRecord.Flags & FrameRecordFlag_SidebarTab) != 0u)
			{
				ReplayState.LockedSidebarTab = frameRecord.SidebarTab;
				ApplyRecordedSidebarTab();
			}

			ReplayState.HasPendingPlaybackFrame = false;
		}

		// Opens a fresh capture buffer for the frame. The events themselves are appended by
		// RecordExecutedEvent as the engine consumes them.
		void CaptureEventsForCurrentFrame()
		{
			if (!ReplayState.Recording)
				return;

			ReplayState.CapturedFrameEvents.clear();
			ReplayState.CapturedFrameEventsFrame = Unsorted::CurrentFrame;
		}

		// Record events as the game executes the DoList.
		void RecordExecutedEvent(const EventClass* pEvent)
		{
			if (!ReplayState.Recording || !pEvent)
				return;

			if (ReplayState.CapturedFrameEventsFrame != Unsorted::CurrentFrame)
			{
				ReplayState.CapturedFrameEvents.clear();
				ReplayState.CapturedFrameEventsFrame = Unsorted::CurrentFrame;
			}

			auto& recorded = ReplayState.CapturedFrameEvents.emplace_back(*pEvent);
			// Events are stored unexecuted so the same event is always the same bytes on disk.
			recorded.IsExecuted = false;

			// A peer's FRAMEINFO carries its hash of an earlier frame. The file keeps whether that matched
			// this machine's own - the check Execute_DoList makes with it (0x64C6F2) - not the hash.
			// Execute_DoList makes no check while Queue_AI_Multiplayer's skip-CRC timer still has time
			// left, as it does at the start of a game, so neither does this.
			if (recorded.Type == EventType::FrameInfo)
			{
				const int checkedFrame = static_cast<int>(recorded.Frame) - recorded.FrameInfo.Delay;
				const int age = static_cast<int>(Unsorted::CurrentFrame) - checkedFrame;
				const bool comparable = recorded.Frame == static_cast<unsigned int>(Unsorted::CurrentFrame)
					&& age >= 0 && age < static_cast<int>(std::size(EventClass::LatestFramesCRC))
					&& GameTimers::QueueAIMultiplayerSkipCRC.GetTimeLeft() == 0;

				recorded.FrameInfo.CRC = !comparable ? FrameInfoCheck_NotChecked
					: EventClass::LatestFramesCRC[checkedFrame & 0xFF] == recorded.FrameInfo.CRC
						? FrameInfoCheck_Match : FrameInfoCheck_Mismatch;
			}
		}

		void RecordCapturedEventsForCurrentFrame()
		{
			if (!ReplayState.Recording)
				return;

			const int frameNumber = Unsorted::CurrentFrame;
			auto& capturedEvents = ReplayState.CapturedFrameEvents;
			const bool hasCapturedEventsForFrame = ReplayState.CapturedFrameEventsFrame == frameNumber;
			const int eventsThisFrame = hasCapturedEventsForFrame
				? static_cast<int>(capturedEvents.size())
				: 0;

			FlushPendingRecordedFramesThrough(frameNumber, eventsThisFrame);
			if (!ReplayState.Recording)
				return;

			if (hasCapturedEventsForFrame && !capturedEvents.empty()
				&& !ReplayState.FrameWriter.WriteEvents(ReplayState.File, capturedEvents))
			{
				Debug::Log("[Replay] Failed writing events to replay stream.\n");
				StopReplaySystem();
				return;
			}

			capturedEvents.clear();
			ReplayState.CapturedFrameEventsFrame = -1;

			if (frameNumber - ReplayState.LastSyncFlushFrame >= SyncFlushFrameInterval)
			{
				ReplayState.LastSyncFlushFrame = frameNumber;
				SyncFlushRecordingStream();
			}
		}

		void PlaybackFrameEvents()
		{
			if (!ReplayState.Playback)
				return;

			const int eventsToReplay = ReplayState.ExpectedEventsThisFrame;
			ReplayState.ExpectedEventsThisFrame = 0;
			ReplayState.RecordedExitHouses = 0;

			for (int i = 0; i < eventsToReplay; ++i)
			{
				// EventClass has no default constructor, so read into raw storage.
				alignas(EventClass) char eventBuffer[sizeof(EventClass)] = { 0 };
				EventClass* replayEvent = reinterpret_cast<EventClass*>(eventBuffer);

				if (!ReplayState.FrameReader.ReadEvent(ReplayState.File, *replayEvent))
				{
					Debug::Log("[Replay] Event stream ended unexpectedly during playback.\n");
					StopReplaySystem();
					return;
				}

				if (!IsReplayableGameplayEvent(*replayEvent))
					continue;

				replayEvent->IsExecuted = false;
				if (!EventClass::DoList.Add(*replayEvent))
				{
					Debug::Log("[Replay] DoList is full while injecting replay events.\n");
					StopReplaySystem();
					return;
				}

				if (replayEvent->Type == EventType::Exit && replayEvent->HouseIndex >= 0 && replayEvent->HouseIndex < 32)
					ReplayState.RecordedExitHouses |= 1u << replayEvent->HouseIndex;

				OrderFeedback::OnEventInjected(*replayEvent);
			}

			OrderFeedback::OnFrameInjected();
		}

		void FinishRecordingAtMissionEnd()
		{
			if (!ReplayState.Recording)
				return;

			Debug::Log("[Replay] Mission over at frame %d; finishing the recording in %s. Later missions in "
				"this campaign are not recorded.\n", ReplayState.FrameWriter.LastFrameNumber(), Replay::GetRecordingOutputPath(GetConfig()));

			StopReplaySystem();
			ReplayState.RecordingFinishedForSession = true;
		}

		void FinishRecordingAtSaveLoad()
		{
			if (!ReplayState.Recording)
				return;

			Debug::Log("[Replay] A saved game is being loaded at frame %d; finishing the recording in %s. "
				"The loaded game is not recorded.\n", ReplayState.FrameWriter.LastFrameNumber(), Replay::GetRecordingOutputPath(GetConfig()));

			StopReplaySystem();
			ReplayState.RecordingFinishedForSession = true;
		}

		void StartReplayRecording()
		{
			// A recording that has been finished - a campaign mission that ended, or one a saved game
			// was loaded over - owns the output file for the rest of the launch; see
			// FinishRecordingAtMissionEnd and FinishRecordingAtSaveLoad.
			if (ReplayState.RecordingFinishedForSession)
			{
				Debug::Log("[Replay] Not recording this scenario: %s already holds this launch's "
					"recording.\n", Replay::GetRecordingOutputPath(GetConfig()));
				StopReplaySystem();
				return;
			}

			AbortReplaySystem();
			ReplayState.Recording = true;
			Statistics::StartChunkSources();

			const auto* pConfig = GetConfig();
			ReplayState.ShroudEnabled = pConfig ? pConfig->ReplayShroudEnabled : false;
			// The config's free-camera setting is the inverse of the viewport lock kept internally.
			ReplayState.LockViewport = pConfig ? !pConfig->ReplayFreeCamera : true;
			ReplayState.SelectUnits = pConfig ? pConfig->ReplayShowSelections : true;

			if (!ScenarioClass::Instance)
			{
				Debug::Log("[Replay] ScenarioClass instance unavailable at recording start.\n");
				StopReplaySystem();
				return;
			}

			std::vector<uint8_t> sealDescriptor;
			if (!Replay::WriteInitialReplayFile(pConfig, sealDescriptor))
			{
				Debug::Log("[Replay] Failed to write replay header.\n");
				StopReplaySystem();
				return;
			}

			// The recording still goes ahead without its seals if the hash is unavailable.
			if (!ReplayState.Seals.Begin(sealDescriptor))
				Debug::Log("[Replay] Could not start the canonical hash chain; this recording has no seals.\n");

			if (!ReplayState.File.OpenRecording(Replay::GetRecordingOutputPath(pConfig)))
			{
				Debug::Log("[Replay] Failed to open replay file for recording.\n");
				StopReplaySystem();
				return;
			}

			Seek::OnRecordingStarted();
		}

		void StartReplayPlayback(const char* replayPath)
		{
			AbortReplaySystem();
			ReplayState.Playback = true;

			const auto* pConfig = GetConfig();

			// ReplayPlaybackSpeed is a frame rate, one of the rungs of the viewer's speed ladder,
			// not a game speed index. Zero or less watches at the speed it was recorded at.
			const int requestedFPS = pConfig ? pConfig->ReplayPlaybackSpeed : 0;

			int recordedGameSpeed = std::clamp(GameOptionsClass::Instance.GameSpeed, 0, MaxGameSpeedIndex);
			if (!ReplayState.HasPlaybackHeader)
			{
				ReplayHeader header {};
				if (Replay::ReadReplayHeaderFromPath(replayPath, header))
				{
					ReplayState.PlaybackHeader = header;
					ReplayState.HasPlaybackHeader = true;
				}
			}

			if (ReplayState.HasPlaybackHeader)
				recordedGameSpeed = std::clamp(static_cast<int>(ReplayState.PlaybackHeader.RecordedGameSpeed), 0, MaxGameSpeedIndex);

			Controls::OnPlaybackStarted(requestedFPS > 0
				? requestedFPS
				: GetReplayFPSFromGameSpeed(recordedGameSpeed),
				pConfig && pConfig->ReplayControlBar);

			// The speed the recording started at, applied once and never re-pinned: a change the
			// player made during the game is in the event stream and is replayed like any other.
			GameOptionsClass::Instance.GameSpeed = recordedGameSpeed;
			GameModeOptionsClass::Instance.GameSpeed = recordedGameSpeed;

			ReplayState.ShroudEnabled = pConfig ? pConfig->ReplayShroudEnabled : false;
			// The config's free-camera setting is the inverse of the viewport lock kept internally.
			ReplayState.LockViewport = pConfig ? !pConfig->ReplayFreeCamera : true;
			ReplayState.SelectUnits = pConfig ? pConfig->ReplayShowSelections : true;
			ReplayState.SpectatorView = ReplaySystem::IsSpectatorPlayback();
			ReplayState.ShowChatAndBeacons = pConfig ? pConfig->ReplayShowChatAndBeacons : true;

			// Both of these reproduce the recording player's own screen, so neither means anything
			// once the viewpoint has been handed to someone else.
			if (ResolveViewPlayerIndex() > 0)
			{
				ReplayState.LockViewport = false;
				ReplayState.SelectUnits = false;
			}

			strncpy_s(ReplayState.PlaybackPath, sizeof(ReplayState.PlaybackPath), replayPath, _TRUNCATE);


			ReplayOpenFailure failure = ReplayOpenFailure::None;
			if (!ReplayState.File.OpenPlayback(ReplayState.PlaybackPath, failure))
			{
				StopReplaySystem();

				// StartScenario already skipped CreateConnections, so there is no live session to
				// fall back to. This message is all the player gets, so it names the reason.
				Debug::FatalErrorAndExit("[Replay] Cannot play %s: %s.",
					ReplayState.PlaybackPath, Replay::DescribeReplayOpenFailure(failure));
			}

			ReplaySystem::Seek::OnPlaybackStarted();
		}
	}
}

// The public API below is defined outside Internal, so pull its names in.
using namespace ReplaySystem::Internal;

bool ReplaySystem::IsPlaybackRequested()
{
	const auto* pConfig = GetConfig();
	return pConfig && pConfig->ReplayFile[0] != '\0';
}

bool ReplaySystem::IsRecordingActive()
{
	return ReplayState.Recording;
}

void ReplaySystem::ExternalQueue_CaptureCRC()
{
	if (ReplayState.Recording)
		CaptureGameCRCForCurrentFrame();
}

void ReplaySystem::ExternalQueue_BeforeExecute()
{
	if (ReplayState.Recording)
		CaptureEventsForCurrentFrame();
}

void ReplaySystem::ExternalQueue_AfterExecute()
{
	if (ReplayState.Recording)
		RecordCapturedEventsForCurrentFrame();
}

void ReplaySystem::RecordDroppedHouse(HouseClass* pHouse)
{
	if (!ReplayState.Recording || !pHouse || pHouse->ArrayIndex < 0)
		return;

	auto& pending = ReplayState.PendingDroppedHouses;
	if (pending.size() >= static_cast<size_t>(MaxDroppedHousesPerFrame))
		return;

	pending.push_back({ pHouse->ArrayIndex, static_cast<int32_t>(Unsorted::CurrentFrame) });
	Debug::Log("[Replay] Recording that %ls was dropped outside the event stream at frame %d.\n",
		pHouse->UIName, Unsorted::CurrentFrame);
}

void ReplaySystem::RecordIncome(HouseClass* pHouse, int amount, uintptr_t returnAddress)
{
	if (pHouse)
		RecordMoneyIn(pHouse->ArrayIndex, returnAddress, amount);
}

bool ReplaySystem::IsPlaybackActive()
{
	return ReplayState.Playback;
}

bool ReplaySystem::IsFollowingRecordedCamera()
{
	return ReplayState.Playback && ReplayState.LockViewport && ReplayState.HasLockedViewportPos;
}

int ReplaySystem::GetViewPlayerIndex()
{
	return ResolveViewPlayerIndex();
}

void ReplaySystem::ApplyPlaybackViewPlayer()
{
	ApplyViewPlayerToCurrentPlayer();
}

bool ReplaySystem::IsSpectatorPlayback()
{
	const auto* pConfig = GetConfig();

	return pConfig && IsPlaybackRequested() && pConfig->ReplaySpectator;
}

namespace
{
	bool TakeSpectatorSeat()
	{
		if (!ReplaySystem::IsSpectatorPlayback())
			return false;

		HouseClass* const pPlayer = HouseClass::CurrentPlayer;
		if (!pPlayer)
			return false;

		Game::ObserverMode = true;

		if (pPlayer->MakeObserver())
			TabClass::Instance.ThumbActive = false;

		return true;
	}
}

void ReplaySystem::ApplyPlaybackSpectator()
{
	if (TakeSpectatorSeat())
		Debug::Log("[Replay] Watching the replay from an observer seat.\n");
}

void ReplaySystem::ReapplyPlaybackSpectator()
{
	if (!IsSpectatorPlayback())
		return;

	if (!TakeSpectatorSeat())
		Debug::Log("[Replay] The observer seat could not be taken again after the keyframe load.\n");
}

bool ReplaySystem::SwitchToSpectatorView()
{
	if (!ReplayState.Playback)
		return false;

	if (ReplayState.SpectatorView)
		return true;

	// The spectator seat is the recording player's house made the observer, as a launch takes it. From
	// another player's seat the view goes back to that house first: stepping through the players
	// reaches the whole map from the last of them, and the seat left on that player's house would be
	// the local house of a quit only the recording player's can end the replay with. The camera and
	// selection stay as the viewer has them rather than snapping to the recording player's.
	if (ResolveViewPlayerIndex() > 0)
	{
		if (HouseClass* const pRecorder = HouseOfPlayerSlot(0))
		{
			const bool lockViewport = ReplayState.LockViewport;
			const bool selectUnits = ReplayState.SelectUnits;

			// Refused with a notice during a seek. A recording player who cannot be watched from - an
			// observer of the game - leaves the seat where it is, and that player's quit to the hook
			// at 0x64C8E4.
			if (!SwitchSeat(pRecorder) && Seek::IsSeeking())
				return false;

			ReplayState.LockViewport = lockViewport;
			ReplayState.SelectUnits = selectUnits;
		}
	}

	HouseClass* const pPlayer = HouseClass::CurrentPlayer;
	if (!pPlayer)
		return false;

	// Everything spectator playback changes reads the setting, and a keyframe load takes the seat
	// again from it.
	if (auto const pConfig = Spawner::GetConfig())
		pConfig->ReplaySpectator = true;

	ReplayState.SpectatorView = true;
	Game::ObserverMode = true;
	pPlayer->MakeObserver();

	// A launch also closes the command bar before the game starts. Mid-game it is left as the viewer
	// has it: Toggle_Thumb here would relink its buttons, the loop 0x4FC591 guards against.

	// Spectator view shows the whole map, which the radar and the tactical view have cached.
	RedrawAfterPlaybackReveal();

	auto& sidebar = SidebarClass::Instance;
	sidebar.SidebarNeedsRedraw = true;
	sidebar.SidebarBackgroundNeedsRedraw = true;
	for (auto& strip : sidebar.Tabs)
		strip.NeedsRedraw = true;

	Debug::Log("[Replay] Switched to watching from an observer seat on frame %d.\n",
		static_cast<int>(Unsorted::CurrentFrame));
	return true;
}

bool ReplaySystem::IsSpectatorView()
{
	return ReplayState.Playback && ReplayState.SpectatorView;
}

bool ReplaySystem::SwitchSeat(HouseClass* pHouse)
{
	if (!ReplayState.Playback || !pHouse)
		return false;

	if (Seek::IsSeeking())
	{
		Controls::PrintControlMessage(L"Wait for the seek to finish before changing whose view is shown.");
		return false;
	}

	// The same houses a launch can watch from: a human player's. An AI house given the seat would be
	// treated as human by its own AI.
	const int slot = PlayerSlotOfHouse(pHouse);
	if (slot < 0 || !pHouse->IsHumanPlayer || pHouse->Type->MultiplayPassive || pHouse->IsInitiallyObserver())
		return false;

	auto* const pConfig = Spawner::GetConfig();
	HouseClass* const pOld = HouseClass::CurrentPlayer;
	if (pOld == pHouse && !ReplayState.SpectatorView)
		return true;

	// Out of the spectator seat, which is only the observer pointer and the settings that read it.
	if (ReplayState.SpectatorView || (pOld && pOld->IsObserver()))
	{
		HouseClass::Observer = nullptr;
		Game::ObserverMode = false;
		ReplayState.SpectatorView = false;
		pConfig->ReplaySpectator = false;
	}

	// Moved as a launch moves it (ApplyViewPlayerToCurrentPlayer), and noted for keyframe loads, which
	// put the seat back from the settings.
	if (pOld != pHouse)
	{
		if (pOld)
			pOld->IsInPlayerControl = false;

		HouseClass::CurrentPlayer = pHouse;
		pHouse->IsInPlayerControl = true;
	}

	pConfig->ReplayViewPlayer = slot;

	// The recorded camera and selection are the recording player's own.
	const bool recordingPlayer = slot == 0;
	ReplayState.LockViewport = recordingPlayer && !pConfig->ReplayFreeCamera;
	ReplayState.SelectUnits = recordingPlayer && pConfig->ReplayShowSelections;
	if (!ReplayState.SelectUnits)
		MapClass::UnselectAll();

	// A player's view is their shroud.
	ReplayState.ShroudEnabled = true;

	// What each machine marks for its own player when objects are made or change hands.
	for (int i = 0; i < TechnoClass::Array.Count; ++i)
	{
		TechnoClass* const pTechno = TechnoClass::Array.Items[i];
		const bool own = pTechno->Owner == pHouse;
		pTechno->IsOwnedByCurrentPlayer = own;
		if (own)
			pTechno->DiscoveredByCurrentPlayer = true;
	}

	if (ShroudTracker::IsActive())
	{
		ShroudView::WriteCopyToCells(pHouse);
		pHouse->Visionary = ShroudTracker::IsVisionary(pHouse);
	}
	else
	{
		RedrawAfterPlaybackReveal();
	}

	Seek::RebuildSidebar();
	auto& sidebar = SidebarClass::Instance;
	sidebar.SidebarNeedsRedraw = true;
	sidebar.SidebarBackgroundNeedsRedraw = true;
	for (auto& strip : sidebar.Tabs)
		strip.NeedsRedraw = true;

	Debug::Log("[Replay] Watching from %ls (spawn.ini slot %d) from frame %d.\n", pHouse->UIName, slot,
		static_cast<int>(Unsorted::CurrentFrame));
	return true;
}

void ReplaySystem::RequestTakeOver()
{
	if (!ReplayState.Playback)
		return;

	if (const wchar_t* pRefusal = DescribeTakeOverRefusal())
	{
		Controls::PrintControlMessage(pRefusal);
		return;
	}

	ReplayState.TakeOverPending = true;
}

void ReplaySystem::OnGameStartReset()
{
	StopReplaySystem();
	ReplayState.InitRandomHandled = false;
	ReplayState.RecordingFinishedForSession = false;
	ReplayState.TakenOver = false;
	ReplayState.PlaybackPath[0] = '\0';
}
