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

// The lifecycle, simulation, and viewer hooks. Side-channel recording taps live in ReplaySideChannels.Hook.cpp,
// and docs/replay-format.md has the detail behind the trickier hooks.

#include "ReplayControls.h"
#include "ReplayFile.h"
#include "ReplayOrderFeedback.h"
#include "ReplayOverlay.h"
#include "ReplaySeek.h"
#include "ReplayStatistics.h"
#include "ReplaySystem.h"
#include "ReplaySystem.Internal.h"

#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <EventClass.h>
#include <Helpers/Cast.h>
#include <HouseClass.h>
#include <MouseClass.h>
#include <PlanningTokenClass.h>
#include <PowerClass.h>
#include <ProgressScreenClass.h>
#include <ScenarioClass.h>
#include <SessionClass.h>
#include <SidebarClass.h>
#include <Timer.h>
#include <TechnoClass.h>
#include <WWMouseClass.h>
#include <Unsorted.h>

#include <limits>

using namespace ReplaySystem::Internal;

static const EventClass* EventFromScaledDoListSlot(unsigned int scaledSlot)
{
	static_assert(sizeof(EventClass) % 3 == 0,
		"DoList slot scaling requires EventClass to be divisible by three.");
	constexpr unsigned int ScaleFactor = sizeof(EventClass) / 3;

	return &EventClass::DoList.GetArray()[scaledSlot / ScaleFactor];
}

DEFINE_HOOK(0x6FBFD7, TechnoClass_Select_ReplaySelectionTrigger, 0x5)
{
	enum { SkipSpring = 0x6FBFE9 };

	if (ReplayState.Playback)
		return SkipSpring;

	if (ReplayState.Recording)
	{
		GET(TechnoClass* const, pThis, ESI);
		RecordSelectionTriggerSpring(pThis);
	}

	return 0;
}

// FootClass::Active_Click_With makes a move flash animation where the player clicked. There is no
// click on playback, so skip it while recording too, or the two diverge. Multiplayer does the same.
// The game loads its MoveFeedback setting into AL (0x4D7EB5) and tests it here (test al, al / je); the
// test is what is taken over, as newer Phobos builds hook the load.
DEFINE_HOOK(0x4D7EBA, FootClass_ActiveClickWith_SkipMoveFlashDuringReplay, 0x8)
{
	enum { MoveFlashBlock = 0x4D7EC2, SkipMoveFlashBlock = 0x4D8065 };

	if (ReplayState.Recording || ReplayState.Playback)
		return SkipMoveFlashBlock;

	return R->AL() ? MoveFlashBlock : SkipMoveFlashBlock;
}

// Tactical::Render draws planned routes - the nodes and the lines from the units through them - only
// while the local player is in planning mode, and keeps the answer for the rest of the frame: it also
// stands in the units' action lines and adds draw_63B2F0 at the end. Playback never is, so ask as
// well whether the watched player was, from their orders. Only render is told: InPlanningMode itself
// is left alone. The call is replaced rather than followed, as it is a relative call, and the real
// function is still asked so the viewer's own key and anything hooked on it keep working.
DEFINE_HOOK(0x6D46DD, TacticalRender_ShowWatchedPlayerPlanning, 0x5)
{
	enum { AfterCall = 0x6D46E2 };

	bool planning = PlanningNodeClass::IsPlanningModeActive();
	if (!planning && ReplayState.Playback)
		planning = ReplaySystem::OrderFeedback::IsWatchedPlayerPlanning();

	R->AL(planning);
	return AfterCall;
}

// PlanningManager_638120, which Networking_RespondTo_PlanningEvent (0x637E00) runs for an order added
// to a planned route, notes whether the order is the local player's (cmp against PlayerPtr->ID, setz).
// For the local player's it plays AddPlanningModeCommandSound (0x6385AE), and when the order is refused
// it shows the reason with ScoldSound, itself or through handletag for Main_Loop (0x637270). The
// spectator seat keeps the recording player's house as PlayerPtr, so it heard and saw all of that.
// Answer no there, as every other machine in the game does: the flag differs per machine in a live
// game, so nothing in the simulation can depend on it.
DEFINE_HOOK(0x63814C, PlanningEvent_LocalPlayerFeedback_NotForSpectator, 0x5)
{
	enum { AfterSetZ = 0x638151 };

	GET(const int, eventHouse, EAX);
	GET(const int, playerID, EBP);

	const bool isLocalPlayer = eventHouse == playerID && !ReplaySystem::IsSpectatorPlayback();
	R->Stack8(0x13, isLocalPlayer ? 1 : 0);
	return AfterSetZ;
}

// SidebarClass::StripClass::SelectClass::Action, a click on a sidebar cameo. Playback discards the
// order it sends, but the cameo still marks itself as starting and stays that way, as nothing ever
// arrives to clear it. Ignore the click, as the strip does when it has no owner.
DEFINE_HOOK(0x6AAD0D, SidebarCameoClick_IgnoreDuringPlayback, 0x5)
{
	enum { Ignored = 0x6AAD14 };

	return ReplayState.Playback ? Ignored : 0;
}

// Init_Random. Seed playback from the replay header rather than from the clock, so the simulation
// starts from the RNG state the recording started from.
DEFINE_HOOK(0x52FC42, InitRandom_CheckReplayMode, 0x7)
{
	if (ReplayState.InitRandomHandled)
	{
		if (ReplaySystem::IsPlaybackRequested() && ReplayState.HasPlaybackHeader)
		{
			ApplyPlaybackInitialState();
			R->EAX(Game::Seed);
			return 0x52FDF9;
		}

		return 0;
	}

	ReplayState.InitRandomHandled = true;
	if (!ReplaySystem::IsPlaybackRequested())
		return 0;

	const auto* pConfig = GetConfig();
	if (!pConfig)
		return 0;

	ReplayHeader header {};
	if (!Replay::ReadReplayHeaderFromPath(pConfig->ReplayFile, header))
	{
		Debug::Log("[Replay] Failed to read replay header from %s.\n", pConfig->ReplayFile);
		return 0;
	}

	ReplayState.PlaybackHeader = header;
	ReplayState.HasPlaybackHeader = true;
	ApplyPlaybackInitialState();

	R->EAX(Game::Seed);
	return 0x52FDF9;
}

DEFINE_HOOK(0x685659, ScenarioClass_Start_ReplayInit, 0xA)
{
	auto* const pScenario = R->EDX<ScenarioClass*>();
	if (pScenario)
		pScenario->UniqueID = 1000000;

	const auto* pConfig = GetConfig();
	if (!pConfig)
		return 0;

	if (ReplaySystem::Seek::IsLoadInProgress())
		return 0;

	// Once the viewer has taken over, a scenario started after it - a saved game loaded from the
	// menu - is theirs to play, so the replay is not reopened over it.
	if (ReplayState.TakenOver)
		return 0;

	if (ReplaySystem::IsPlaybackRequested())
	{
		ApplyPlaybackInitialState();
		StartReplayPlayback(pConfig->ReplayFile);
	}
	else if (pConfig->EnableReplayRecording)
	{
		StartReplayRecording();
	}
	else
	{
		StopReplaySystem();
	}

	return 0;
}

DEFINE_HOOK(0x686B6A, ReadScenarioINI_ReplayApplyState, 0x6)
{
	// A keyframe load restores the recorded state instead of re-deriving it, so re-seeding the
	// RNG and the object ID counter here would undo the load.
	if (ReplayState.Playback && !ReplaySystem::Seek::IsLoadInProgress())
		ApplyPlaybackInitialState();

	return 0;
}

// Main_Loop, ahead of the dialog handling that can skip the rest of the frame. Captures the frame's
// visible state while recording, and restores it during playback.
DEFINE_HOOK(0x55D878, MainLoop_RecordPlaybackFrameState, 0x6)
{
	if (ReplayState.Recording)
		RecordFrameState();

	ReplaySystem::Controls::ServiceFrameStart();
	ReplaySystem::Seek::ServiceFrameStart();

	// Between frames, where the viewer's own changes of view are made.
	ServiceWatchedPlayerQuit();

	// Ahead of the frame's record being read, so nothing of a frame after the take over comes out
	// of the replay.
	ServiceTakeOver();

	if (ReplayState.Playback && !ReplaySystem::Controls::IsPlaybackPaused())
		RestoreFrameState();

	// Main_Game and a load set the lock again from the scenario's flag.
	ReleaseCutsceneInputLock();

	return 0;
}

// Queue_AI_Multiplayer, once the engine has computed its own per-frame hash: take a copy for the
// divergence check.
DEFINE_HOOK(0x647689, Queue_AI_Multiplayer_ReplayGameCRC, 0x6)
{
	CaptureGameCRCForCurrentFrame();
	return 0;
}

// Queue_AI's campaign and skirmish branch, which never computes that hash - so compute it here, and
// write out the frame's events while the recorded copies are still to hand.
DEFINE_HOOK(0x6475B3, Queue_AI_Singleplayer_ReplayGameCRC, 0x8)
{
	const int executeResult = R->EAX<int>();

	if (SessionClass::IsSingleplayer() && (ReplayState.Recording || ReplayState.Playback))
	{
		ComputeAndCaptureGameCRCForCurrentFrame();
		if (ReplayState.Recording)
			RecordCapturedEventsForCurrentFrame();
	}

	R->EAX(executeResult);
	return executeResult != 0 ? 0x6474B8 : 0x6475BB;
}

// Record accepted megamissions when the game executes the DoList.
DEFINE_HOOK(0x64C75D, ExecuteDoList_RecordAcceptedMegaMission, 0x5)
{
	if (ReplayState.Recording)
		RecordExecutedEvent(EventFromScaledDoListSlot(R->EAX<unsigned int>()));

	return 0;
}

// Record non-megamission events when the game executes the DoList.
DEFINE_HOOK(0x64CAC0, ExecuteDoList_RecordConsumedEvent, 0x7)
{
	if (ReplayState.Recording)
	{
		const auto* const pEvent = EventFromScaledDoListSlot(R->EAX<unsigned int>());
		if (pEvent && pEvent->Type != EventType::MegaMission)
			RecordExecutedEvent(pEvent);
	}

	return 0;
}

// Execute_DoList, where an event of the local house's is about to go to EventClass::Execute (the house
// test at 0x64C8E0). An EXIT there sets PlayerAborts (0x4C7917) and the game ends: right for the
// viewer's own quit, and for the recording player's, which is where the recording ends. Watching from
// another player's seat makes that player's recorded quit the local house's as well, and playback
// stopped there with the rest of the game unseen. It runs as the quit of another player that every
// other machine saw (0x64C91B) instead, and the view moves on at the next frame start. EAX is the
// event's slot and ECX the slot scaled, which both branches use as they are.
DEFINE_HOOK(0x64C8E4, ExecuteDoList_ReplayWatchedPlayerExit, 0x7)
{
	enum { RunAsAnotherPlayers = 0x64C91B };

	if (!ReplayState.Playback)
		return 0;

	const EventClass& event = EventClass::DoList.GetArray()[R->EAX<unsigned int>()];
	return TakeWatchedPlayerExitAsRemote(event) ? RunAsAnotherPlayers : 0;
}

DEFINE_HOOK(0x64820E, Queue_AI_Multiplayer_RecordPlaybackEvents, 0x7)
{
	enum { SkipQueueRecord = 0x64821C };

	if (!ReplayState.Recording && !ReplayState.Playback)
		return 0;

	if (ReplayState.Recording)
		CaptureEventsForCurrentFrame();

	if (ReplayState.Playback)
	{
		RemoveReplayGameplayEventsFromDoList();
		PlaybackFrameEvents();
	}

	return SkipQueueRecord;
}

DEFINE_HOOK(0x648234, Queue_AI_Multiplayer_WriteFrameEvents, 0x8)
{
	enum { ExecuteSucceeded = 0x6482BD, ExecuteFailed = 0x64823C };

	const int executeResult = R->EAX<int>();

	if (ReplayState.Recording)
		RecordCapturedEventsForCurrentFrame();

	// This hook stands on vanilla's own test of the return value, so it does that test itself.
	R->EAX(executeResult);
	return executeResult != 0 ? ExecuteSucceeded : ExecuteFailed;
}

// The same gate in Queue_AI's own branch, where campaign and skirmish sessions run their events -
// neither of them ever reaches Queue_AI_Multiplayer.
DEFINE_HOOK(0x647586, Queue_AI_Singleplayer_RecordPlaybackEvents, 0x7)
{
	enum { SkipQueueRecord = 0x647594 };

	if (!SessionClass::IsSingleplayer())
		return 0;

	if (!ReplayState.Recording && !ReplayState.Playback)
		return 0;

	if (ReplayState.Recording)
		CaptureEventsForCurrentFrame();

	if (ReplayState.Playback)
	{
		RemoveReplayGameplayEventsFromDoList();
		PlaybackFrameEvents();
	}

	return SkipQueueRecord;
}

DEFINE_HOOK(0x55E160, SyncDelay_PaceReplayPlayback, 0x6)
{
	ReplaySystem::Controls::ApplyFramePacing();
	return 0;
}

// The hooks that stand in for the network are keyed on ReplayFile, not on playback running: a launch
// made to watch a replay never opens a session, and a multiplayer recording that has been taken over
// keeps running as a session with no peers.

// Main_Loop's network pump. There is no live session to service.
DEFINE_HOOK(0x55D8E3, MainLoop_SkipIPXPumpDuringReplayPlayback, 0x5)
{
	return ReplaySystem::IsPlaybackRequested() ? 0x55D8E8 : 0;
}

DEFINE_HOOK(0x64806E, Queue_AI_Multiplayer_ReplaySkipWaitForPlayers, 0x8)
{
	enum { WaitSucceeded = 0x64820E, WaitFailed = 0x648076 };

	if (ReplaySystem::IsPlaybackRequested())
		return WaitSucceeded;

	return R->ESI<int>() == R->EBX<int>() ? WaitSucceeded : WaitFailed;
}

#pragma region In-game menu Observe

// Special_Dialog, the Abort Mission dialog's Observe (result 4). Live, it queues a resign for the
// local house and clears the flag that lets the in-game menu open in multiplayer (0x822CFC, set by
// Main_Game at 0x48CE7E), counting on the defeat the resign brings to set it again (0x48C911).
// Playback drops the viewer's resign, so the menu stayed shut for the rest of the replay and the
// viewer had no way out. Take the spectator seat instead, and leave both alone.
DEFINE_HOOK(0x48CAB2, SpecialDialog_AbortObserve_ReplaySpectator, 0x5)
{
	enum { DialogDone = 0x48CC31 };

	if (!ReplaySystem::IsPlaybackActive())
		return 0;

	ReplaySystem::SwitchToSpectatorView();
	return DialogDone;
}

// Abort_Mission_Dialog's setup, where it offers Observe unless the local player is defeated (the
// spawner's skip of the human count, 0x4F1993, lands here too). A viewer already in the observer
// seat has nothing to switch to.
DEFINE_HOOK(0x4F19C4, AbortMissionDialog_HideObserveForReplaySpectator, 0x6)
{
	enum { HideObserve = 0x4F1A0B };

	return ReplaySystem::IsPlaybackActive() && HouseClass::IsCurrentPlayerObserver()
		? HideObserve
		: 0;
}

#pragma endregion In-game menu Observe

#pragma region Closing the replay file

// The ways a game can end, all of which close the replay file out. StopReplaySystem does nothing
// once the system is already stopped, so overlapping paths are harmless.

// Aux_Loop's abort branch: the player quit the mission from the menu.
DEFINE_HOOK(0x55D25C, AuxLoop_PlayerAborted_FlushReplayBuffers, 0x6)
{
	StopReplaySystem();
	return 0;
}

// Disconnect_Gracefully, the teardown a networked session goes through.
DEFINE_HOOK(0x55CF13, DisconnectGracefully_FlushReplayBuffers, 0x5)
{
	StopReplaySystem();
	return 0;
}

// Game_Exit, the last point before the process goes away.
DEFINE_HOOK(0x6BEC60, Game_Exit_FlushReplayBuffers, 0x5)
{
	StopReplaySystem();
	return 0;
}

DEFINE_HOOK(0x48CEAF, MainGame_GameLoopFinished_FlushReplayBuffers, 0x5)
{
	StopReplaySystem();
	return 0;
}

DEFINE_HOOK(0x685670, DoWin_FinishReplayRecording, 0x5)
{
	if (SessionClass::IsCampaign())
		FinishRecordingAtMissionEnd();

	return 0;
}

// Load_Game, once the save has opened and just before Decode_All_Pointers replaces the scenario. A
// game loaded during a recording - from a campaign mission's in-game menu - goes on from a state the
// recording's spawn.ini does not describe, and the Clear_Scenario hook would otherwise start a new
// recording over this one from it, which plays back as the mission's opening driven by events from
// somewhere else in it. Playback's own loads (seeking) happen while nothing is recording.
DEFINE_HOOK(0x67E653, LoadGame_FinishReplayRecording, 0x6)
{
	FinishRecordingAtSaveLoad();
	return 0;
}

#pragma endregion Closing the replay file

#pragma region Statistics

// Send_Statistics_Packet resets every house's built counts before packing them, so the
// end-of-game snapshot is taken on entry.
DEFINE_HOOK(0x6C6F50, SendStatisticsPacket_ReplayFinalSnapshot, 0x5)
{
	ReplaySystem::OnStatisticsPacketStarting();
	return 0;
}

// Clear_Scenario deletes every house, so close out a recording that is still open first.
DEFINE_HOOK(0x6851F0, ClearScenario_ReplayFinalSnapshot, 0x5)
{
	if (ReplaySystem::IsRecordingActive())
		ReplaySystem::Statistics::OnScenarioClearing();
	return 0;
}

// Destroy_Connection (0x5DA750) removes a player through an E_REMOVEPLAYER event, which the stream
// records - except on frame 0, a player Scenario_Load_Wait drops for not finishing loading, and a
// tournament Internet game's player leaving, where it flags the house to die itself. Both are
// `mov ecx, ebx; call Flag_To_Die` (7 bytes); the hooks make the call so as not to relocate it.
DEFINE_HOOK(0x5DA873, DestroyConnection_FlagToDieAtLoad_Replay, 0x7)
{
	GET(HouseClass*, pHouse, EBX);
	pHouse->FlagToDie();
	ReplaySystem::RecordDroppedHouse(pHouse);
	return 0x5DA87A;
}

DEFINE_HOOK(0x5DA90D, DestroyConnection_FlagToDieTournamentLeave_Replay, 0x7)
{
	GET(HouseClass*, pHouse, EBX);
	pHouse->FlagToDie();
	ReplaySystem::RecordDroppedHouse(pHouse);
	return 0x5DA914;
}

// Every kind of income goes through HouseClass::Refund_Money; the return address says which.
DEFINE_HOOK(0x4F9950, HouseClass_RefundMoney_ReplayIncome, 0xA)
{
	GET(HouseClass*, pHouse, ECX);
	GET_STACK(uintptr_t, returnAddress, 0x0);
	GET_STACK(int, amount, 0x4);

	ReplaySystem::RecordIncome(pHouse, amount, returnAddress);
	return 0;
}

// Both functions that count a house's units and buildings lost. Both also credit the killer, the
// first an object and the second a house, except for tech buildings, which the recorder counts.
DEFINE_HOOK(0x702D40, TechnoClass_RecordTheKillObject_ReplayLosses, 0x6)
{
	GET(TechnoClass*, pTechno, ECX);
	GET_STACK(ObjectClass*, pSource, 0x4);
	ReplaySystem::RecordObjectLost(pTechno, true);
	if (const auto* pKiller = abstract_cast<TechnoClass*>(pSource))
		ReplaySystem::RecordTechBuildingKilled(pTechno, pKiller->Owner);
	return 0;
}

DEFINE_HOOK(0x703230, TechnoClass_RecordTheKillHouse_ReplayLosses, 0x6)
{
	GET(TechnoClass*, pTechno, ECX);
	GET_STACK(HouseClass*, pSource, 0x4);
	ReplaySystem::RecordObjectLost(pTechno, false);
	ReplaySystem::RecordTechBuildingKilled(pTechno, pSource);
	return 0;
}

#pragma endregion Statistics

#pragma region Ending playback when the mission ends


// Skips the victory movie.
DEFINE_HOOK(0x685915, DoWin_SkipWinMovieDuringPlayback, 0x5)
{
	enum { AfterWinMovie = 0x68593A };

	return ReplaySystem::IsPlaybackRequested() ? AfterWinMovie : 0;
}

// Where the branches that showed and skipped the score screen meet again, so playback leaves either
// way. Everything past it is movies, map selection and the next mission.
DEFINE_HOOK(0x685965, DoWin_EndGameAfterScoreScreen, 0x6)
{
	enum { EndGameWithoutContinuing = 0x685B2D };

	return ReplaySystem::IsPlaybackRequested() ? EndGameWithoutContinuing : 0;
}

// Do_Lose. A campaign defeat has no score screen - what follows the movie is the "replay this
// mission?" prompt and a restart - so playback leaves at the movie.
DEFINE_HOOK(0x686060, DoLose_EndGameAfterPlayback, 0x5)
{
	enum { EndGameWithoutRestarting = 0x6863C3 };

	return ReplaySystem::IsPlaybackRequested() ? EndGameWithoutRestarting : 0;
}

#pragma endregion Ending playback when the mission ends

DEFINE_HOOK(0x70DA48, TechnoClass_RadarTrackingAI_ShowAllOnViewerRadar, 0x8)
{
	if (!PlaybackWantsFullMapReveal())
		return 0;

	GET(TechnoClass*, pTechno, ESI);
	if (!pTechno)
		return 0;

	const auto* const pType = pTechno->GetTechnoType();
	if (!pType || pType->Invisible || pType->RadarInvisible)
		return 0;

	R->AL(1);
	return 0;
}

#pragma region Viewer map reveal

// No shroud
DEFINE_HOOK(0x48022B, CellShadowUpdate_ReplaySkipShroudBlit, 0xA)
{
	enum { SkipShroudBlit = 0x480235 };

	return PlaybackWantsFullMapReveal() ? SkipShroudBlit : 0;
}

DEFINE_HOOK(0x480249, CellShadowUpdate_ReplaySkipFogBlit, 0x6)
{
	enum { SkipFogBlit = 0x480295 };

	return PlaybackWantsFullMapReveal() ? SkipFogBlit : 0;
}

// No fog
DEFINE_HOOK(0x487950, CellClass_IsShrouded_ReplayNeverShroudedForDrawing, 0x6)
{
	enum { ReturnNotShrouded = 0x4879A5 };

	if (!PlaybackWantsFullMapReveal())
		return 0;

	R->EAX(0);
	return ReturnNotShrouded;
}

// Fix radar drawing
DEFINE_HOOK(0x655D87, RadarClass_DrawPixel_ReplayRevealCell, 0x7)
{
	if (PlaybackWantsFullMapReveal())
	{
		R->Stack8(0x44, 0); // not shrouded
		R->Stack8(0x13, 0); // not covered by a gap generator
	}

	return 0;
}

// Allow clicking through the shroud (we don't blit it so it's still "there")
DEFINE_HOOK(0x6924FC, ScrollClass_ClickInfo_ReplayClickThroughShroud, 0x12)
{
	enum { HiddenCell = 0x6925F0, PickObject = 0x69250E };

	GET(bool*, pShrouded, ESI);
	GET(bool*, pFogged, EDI);

	if (PlaybackWantsFullMapReveal())
	{
		*pShrouded = false;
		*pFogged = false;
	}

	return (*pShrouded || *pFogged) ? HiddenCell : PickObject;
}

// The tooltip over a cell this player has not revealed: "Unrevealed Terrain". The whole map is on
// screen, so what is really there is named instead.
DEFINE_HOOK(0x4AE5E2, DisplayClass_HelpText_ReplayNoShroudText, 0x5)
{
	enum { NameWhatIsThere = 0x4AE600 };

	return PlaybackWantsFullMapReveal() ? NameWhatIsThere : 0;
}

// The current player's radar is decided by its own power and radar buildings
// (HouseClass_Radar_Update_CheckEligible, 0x508DF0), on the frame step, where spectator playback hides
// the observer. So a spectator's minimap stayed off until the recording player built a radar. It is
// always on, as an observer's is. Phobos' free-radar hook (0x508E17) also lands here.
DEFINE_HOOK(0x508F2F, HouseClass_UpdateRadar_ReplaySpectator, 0x5)
{
	if (ReplaySystem::IsSpectatorPlayback())
	{
		REF_STACK(bool, enableRadar, STACK_OFFSET(0x1C, -0xC));
		enableRadar = true;
	}

	return 0;
}

#pragma endregion Viewer map reveal

// Spectator playback watches from the recording player's own house, so the sidebar acts as that
// player's: new build options and finished buildings enable and flash its tabs (SidebarClass::Add,
// StripClass::AI), the power bar shows its power, and Sell and Repair work on its buildings. An
// observer's house builds nothing: its tabs stay disabled and draw blank, its power bar stays empty,
// and it has nothing to sell or repair. Spectator playback keeps the sidebar that way.
namespace
{

	void KeepSpectatorButtonsDisabled()
	{
		if (!ReplaySystem::IsSpectatorPlayback())
			return;

		for (auto& tab : SidebarClass::TabButtons)
		{
			tab.StopFlashing();
			if (!tab.Disabled)
				tab.Disable();
		}

		for (auto pButton : { &SidebarClass::SellButton, &SidebarClass::ToggleRepairButton })
		{
			if (!pButton->Disabled)
				pButton->Disable();
		}
	}
}

// After the strips have run, before the sidebar flashes the tabs.
DEFINE_HOOK(0x6A77DB, SidebarClass_AI_KeepSpectatorButtonsDisabled, 0x6)
{
	KeepSpectatorButtonsDisabled();
	return 0;
}

DEFINE_HOOK(0x6A6C30, SidebarClass_DrawIt_KeepSpectatorButtonsDisabled, 0x9)
{
	KeepSpectatorButtonsDisabled();
	return 0;
}

// PowerClass::AI recounts the bar from the current player's power. Spectator playback skips that, as
// the game does while the sidebar is closed, and empties a bar a keyframe load brought back. The
// stolen bytes are a relative jz, so both ways out are explicit.
DEFINE_HOOK(0x63FEAF, PowerClass_AI_EmptySpectatorBar, 0x6)
{
	enum { UpdateBar = 0x63FEB5, SkipBar = 0x640385 };

	GET(PowerClass* const, pThis, ESI);

	if (!R->AL())
		return SkipBar;

	if (!ReplaySystem::IsSpectatorPlayback())
		return UpdateBar;

	// Green, yellow and red bar counts, and the top bar's blink countdown.
	if (pThis->unknown_152C || pThis->unknown_1530 || pThis->unknown_1534 || pThis->unknown_151C)
	{
		pThis->unknown_152C = 0;
		pThis->unknown_1530 = 0;
		pThis->unknown_1534 = 0;
		pThis->unknown_151C = 0;
		pThis->unknown_bool_1538 = false;
		pThis->PowerNeedRedraw = true;
		pThis->MarkNeedsRedraw(0);
	}

	return SkipBar;
}

// Sell_Mode_Control and Repair_Mode_Control take -1 to toggle, 0 for off and 1 for on. Spectator
// playback always asks for off, whether from the buttons or a hotkey.
DEFINE_HOOK(0x4AC664, DisplayClass_SellModeControl_SpectatorOff, 0xA)
{
	if (ReplaySystem::IsSpectatorPlayback())
		R->Stack(0xC, 0);

	return 0;
}

DEFINE_HOOK(0x4AC8C4, DisplayClass_RepairModeControl_SpectatorOff, 0xA)
{
	if (ReplaySystem::IsSpectatorPlayback())
		R->Stack(0xC, 0);

	return 0;
}

// Queue_AI_Multiplayer, just past where it starts its own skip-CRC timer. A replay launch is not
// compared against anyone, taken over or not, so let that timer never run out.
DEFINE_HOOK(0x647866, Queue_AI_Multiplayer_OverrideDelayTime, 0x5)
{
	if (ReplaySystem::IsPlaybackRequested())
		GameTimers::QueueAIMultiplayerSkipCRC.TimeLeft = std::numeric_limits<int>::max();

	return 0;
}


DEFINE_HOOK(0x69AF0F, WaitForPlayers_ReplaySkipNetworkSyncDance, 0x7)
{
	if (ReplaySystem::IsPlaybackRequested())
	{
		// Scenario_Load_Wait waits until every slot reports complete, and a replay has no peers, so they
		// are marked finished here. Slot 0, the local player, is left alone, or the loading bar freezes.
		auto& progresses = ProgressScreenClass::Instance.PlayerProgresses;
		for (size_t i = 1; i < std::size(progresses); ++i)
			progresses[i] = 100.0;

		return 0x69B14E;
	}

	return 0;
}

#pragma region Playback controls overlay

DEFINE_HOOK(0x4F4583, GScreenClass_Render_DrawReplayOverlay, 0x6)
{
	ReplaySystem::Overlay::Draw();
	return 0;
}

// MouseClass::AI, at its call to ScrollClass::AI. While the panel has the cursor, the battlefield's
// scrolling (Scroll_AI) is left out, but not the rest of the chain: TabClass::AI and what it calls
// keep the money counter, the sidebar's strips, the power bar and the radar up to date. Skipping it
// all froze them for as long as the cursor stayed on the panel. That chain runs with no key, as
// whatever was pressed was the panel's.
DEFINE_HOOK(0x5BDF13, MouseClass_AI_ReplayOverlayInput, 0x8)
{
	enum { SkipInputChain = 0x5BDF24 };

	if (ReplayState.Playback && WWMouseClass::Instance)
	{
		const int mouseX = WWMouseClass::Instance->GetX();
		const int mouseY = WWMouseClass::Instance->GetY();

		if (ReplaySystem::Overlay::ProcessMouseInput(mouseX, mouseY))
		{
			GET(TabClass*, pThis, ESI);
			GET_STACK(Point2D*, pPosition, 0x24);

			const int noKey = 0; // KN_NONE
			pThis->TabClass::Update(noKey, *pPosition);
			return SkipInputChain;
		}
	}

	return 0;
}

// Main_Loop's per-frame render is thinned out while seeking by MainLoop_Render_RenderSkip, which owns
// that call.

#pragma endregion Playback controls overlay

#pragma region In-game options dialog game speed


// Opens the slider at the speed playback is running.
DEFINE_HOOK(0x4E209E, GameControlsDialog_ShowPlaybackSpeed, 0x6)
{
	if (ReplayState.Playback && ReplaySystem::Controls::HasPlaybackSpeed())
	{
		R->EDX(ReplaySystem::Controls::GetPlaybackGameSpeedIndex());
		return 0x4E20A4;
	}

	return 0;
}

// The apply handler does nothing when the slider matches the current speed, so compare against the
// playback speed - picking the recorded speed back would otherwise be a no-op.
DEFINE_HOOK(0x4E1E1B, GameControlsApply_ComparePlaybackSpeed, 0x5)
{
	if (ReplayState.Playback && ReplaySystem::Controls::HasPlaybackSpeed())
	{
		R->EAX(ReplaySystem::Controls::GetPlaybackGameSpeedIndex());
		return 0x4E1E20;
	}

	return 0;
}

// The branch campaign and skirmish take, which applies the new speed directly. Take the value for
// playback and skip the write, so the pinned value survives.
DEFINE_HOOK(0x4E1EBA, GameControlsApply_ApplyPlaybackSpeedDirectly, 0x6)
{
	if (ReplayState.Playback)
	{
		ReplaySystem::Controls::SetPlaybackGameSpeedIndex(R->ECX<int>());
		return 0x4E1EC0;
	}

	return 0;
}

#pragma endregion In-game options dialog game speed

#pragma region Playback pause

// Pause replay simulation without blocking input or menus. The related hooks stop event processing,
// logic and the frame counter together so the current frame remains unchanged.

// Hide the observer from the simulation while a step runs, so a spectated house is not treated as
// an observer by gameplay code the way it is by the display. Spectator playback only.
namespace
{
	HouseClass* HiddenSpectatorObserver = nullptr;

	void HideSpectatorObserverFromSimulation()
	{
		if (ReplaySystem::IsSpectatorPlayback()
			&& HouseClass::Observer
			&& HouseClass::Observer == HouseClass::CurrentPlayer)
		{
			HiddenSpectatorObserver = HouseClass::Observer;
			HouseClass::Observer = nullptr;
		}
	}

	void RestoreSpectatorObserverAfterSimulation()
	{
		if (HiddenSpectatorObserver)
		{
			HouseClass::Observer = HiddenSpectatorObserver;
			HiddenSpectatorObserver = nullptr;
		}
	}
}

// Holds the logic tick. Also where the simulation update starts: a save made from here until
// Game::MainLoop returns (a trigger's, say) is not at a frame boundary, so it cannot become a
// replay checkpoint.
DEFINE_HOOK(0x55DC99, MainLoop_ReplayPause_SkipLogicAI, 0x5)
{
	enum { SkipLogicAI = 0x55DCA3 };

	ReplaySystem::Seek::SetRecordingSimulationInProgress(true);

	if (ReplaySystem::Controls::IsPlaybackPaused())
		return SkipLogicAI;

	HideSpectatorObserverFromSimulation();
	return 0;
}

// Restore the observer after the simulation update, and undo any input lock a trigger took in it
// before Sync_Delay pumps the window messages that carry the viewer's keys and clicks.
DEFINE_HOOK(0x55DCA3, MainLoop_Spectator_RestoreObserverAfterLogicAI, 0x5)
{
	RestoreSpectatorObserverAfterSimulation();
	ReleaseCutsceneInputLock();
	return 0;
}

// Holds the event pump, and with it the recorded events for the frame.
DEFINE_HOOK(0x55DE3A, MainLoop_ReplayPause_SkipQueueAI, 0x6)
{
	enum { SkipQueueAI = 0x55DE45 };

	if (ReplaySystem::Controls::IsPlaybackPaused())
	{
		ReplaySystem::Internal::OpenLocalOptionsMenuWhilePaused();
		return SkipQueueAI;
	}

	HideSpectatorObserverFromSimulation();
	return 0;
}

// Restore the observer after the event pump.
DEFINE_HOOK(0x55DE45, MainLoop_Spectator_RestoreObserverAfterQueueAI, 0x5)
{
	RestoreSpectatorObserverAfterSimulation();
	return 0;
}

// Deleting the frame's dead objects is part of the simulation too. ~BuildingClass (0x43BEF0) updates
// the superweapons of its house when its type grants one, and Ares (0x50AF10) counts an observer as
// having none. Selling or losing such a building, or placing such an upgrade, would take away every
// superweapon the watched house has and restart their timers when the next house update gives them
// back, so a launch the recording made later would be dropped as not ready.
DEFINE_HOOK(0x55DE9F, MainLoop_Spectator_HideObserverFromRemoveAllInactive, 0x5)
{
	HideSpectatorObserverFromSimulation();
	return 0;
}

// Restore the observer after the dead objects are gone.
DEFINE_HOOK(0x55DEA4, MainLoop_Spectator_RestoreObserverAfterRemoveAllInactive, 0x5)
{
	RestoreSpectatorObserverAfterSimulation();
	return 0;
}

// Holds the frame counter, and is where a paused iteration gets its viewport committed and drawn.
DEFINE_HOOK(0x55DE73, MainLoop_ReplayPause_SkipFrameAdvance, 0x6)
{
	enum { SyncDelay = 0x55DE9A };

	if (!ReplaySystem::Controls::IsPlaybackPaused())
		return 0;

	ReplaySystem::Controls::RenderPausedFrame();
	return SyncDelay;
}

#pragma endregion Playback pause

DEFINE_HOOK(0x752480, Speak_SilenceDuringSpectatorPlayback, 0x5)
{
	if (ReplaySystem::IsSpectatorPlayback())
	{
		R->EAX(0);
		return 0x752485;
	}

	return 0;
}

// Save_Game's success path. ESP+0x2C is the wide filename it saved to.
DEFINE_HOOK(0x67D2F1, SaveGame_RecordReplayCheckpoint, 0x6)
{
	if (ReplayState.Recording && R->BL())
	{
		LEA_STACK(const wchar_t*, path, 0x2C);
		ReplaySystem::Seek::OnGameSaved(path);
	}
	return 0;
}
