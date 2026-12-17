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

#include <Utilities/Macro.h>
#include <SessionClass.h>
#include <Unsorted.h>
#include <Replay/ReplaySystem.h>

// Escape opens the in-game menu at once in a multiplayer game, instead of MaxAhead frames later.
//
// Queue_Options (0x647040) puts an OPTIONS event in the OutList like an order. It goes to every
// player and is scheduled MaxAhead frames ahead, but nothing in it touches the game: the other
// players skip it (Execute_DoList runs OPTIONS and EXIT only for the player who sent them), and for
// the sender EventClass::Execute (0x4C7929) only sets SpecialDialog = 1, which Main_Game's
// Special_Dialog (0x48C8B0) opens after the frame. It is a Westwood habit carried from Red Alert,
// where every command went through the queue (RA1 QUEUE.CPP: "Only execute EXIT & OPTIONS commands
// if they're from myself"). The game's own Diplomacy menu already opens by setting SpecialDialog
// directly (SidebarClass::Show_Diplomacy, 0x6ABC40). With high latency MaxAhead is large and frames
// come slowly, so the wait was several seconds.
//
// Fix: in a multiplayer game, set SpecialDialog as the event would and send nothing. The win, lose
// and dying checks before it still apply. Replay playback keeps the event, which its own code handles.
// The menu still waits while the game is stalled for another player, as Main_Loop does not return
// until that frame is done.
//
// Only the local player's menu changes, not the game, so players without this don't desync.
DEFINE_HOOK(0x64706A, QueueOptions_OpenMenuLocally, 0x5)
{
	enum { ReturnTrue = 0x6470D6 };

	if (!SessionClass::IsMultiplayer() || ReplaySystem::IsPlaybackRequested() || ReplaySystem::IsPlaybackActive())
		return 0;

	Game::SpecialDialog = 1; // SDLG_OPTIONS
	return ReturnTrue;
}
