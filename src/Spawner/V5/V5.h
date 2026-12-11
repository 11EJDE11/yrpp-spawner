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

/**
*  V5 - server-clocked lockstep.
*
*  In V5 mode the engine's peer lockstep is replaced wholesale. Queue_AI_Multiplayer is
*  swapped for V5::QueueAI, which:
*    - packs this player's new commands with the engine's own codec and sends them to the
*      V5 server only (they are NOT put in our own DoList),
*    - waits until the server has closed the current frame, then unpacks every closed frame's
*      commands (ours included) into the DoList with the frame the server assigned,
*    - executes the DoList as usual.
*  Nobody waits for anybody else: the server's clock decides when a frame closes. A client that
*  falls behind catches up by skipping renders and frame waits.
*
*  The engine's other peer traffic (chat, beacons, taunts) keeps using the engine socket and
*  is relayed by the server; see V5Relay.cpp.
*/

#pragma once

class V5
{
public:
	// Set from spawn.ini [V5] Enabled.
	static bool Enabled;

	// Transport started for this game; cleared when the game ends.
	static bool Active;

	// The engine socket's chat relay is set up. Unlike Active it stays set after the game
	// ends: the engine still talks to its peers on the way out, and with no V2/V3 tunnel
	// configured those packets have nowhere else to go.
	static bool RelayActive;

	// Spawn-time settings.
	static char ServerIp[64];
	static int ServerPort;
	static unsigned int GameId;
	static int Slot;
	static unsigned long long Token;
	static int BufferFrames;

	// The frame V5 takes over at: 0 for a game that is V5 from the start; later for one that
	// starts in the engine's lockstep and switches (host-clocked games).
	static int StartFrame;

	// Switching from the lockstep: every player says it is ready ahead of the switch frame, the
	// sequencer starts its clock for when the host reaches that frame, and each player stretches its
	// last lockstep frames by its one-way trip to the host, so it gets there as the first host-clocked
	// frame does. Without it everyone waits at the switch frame for the slowest round trip.
	static bool SmoothSwitch;
	// A player a few frames behind for a while draws at most every 33 ms until it has caught up:
	// drawing every frame, a PC slow at drawing never gains on the host's clock.
	static bool TrimBacklog;

	// V5, not the engine's lockstep, is running this frame.
	static bool Running();

	// V5 ran this game (it has passed its start barrier), even if it has stopped since.
	static bool HasRun;

	// The engine settings V5 runs with in place of the lockstep's latency machinery: at the start,
	// or at the switch.
	static void ApplyEngineSettings();
	// The lockstep's settings, as they were before ApplyEngineSettings, for a game handed back to it.
	static void RestoreEngineSettings();

	// Going back to a save after a desync in a host-clocked game (DesyncDialog's reload). Before the
	// load V5 stops on every machine and the lockstep's settings come back, so the loaded game starts
	// in the lockstep through the engine's handshake for a loaded game; once it is set up, V5 is set to
	// take over again a few seconds in, with the same host, as a game switching from the lockstep does.
	static void StopForReload();
	static void AfterReload();

	static void Init();
	static void QueueAI();

	// Each frame before the switch, while the lockstep still runs: orders that it could no longer
	// deliver before the switch are kept for V5 instead.
	static void BeforeSwitch();
	static void OnAfterMainLoop();
	static void Shutdown(int reason);

	// This player's game has crashed (the top-level exception handler): tell the host this player has
	// gone, or as the host hand the sequencer over now, rather than leave the others to find out from
	// the silence. False if V5 isn't running (the lockstep's removal applies instead).
	static bool OnCrash();

	// Pacing: frames available but not yet executed beyond the playout buffer.
	static bool SkipFrameWait();
	// SmoothSwitch: the frame wait, done here and longer, in the last frames before the switch.
	static bool StretchFrameWait();
	static bool SkipRender();
	// This player's frame cost (ms) as last reported to the sequencer, 0 before the first report.
	static int OwnFrameCostMs();
	// MPDEBUG's Process for a house (NodeNameType::Time).
	static void SetProcessFigure(int house, int ms);
	static void NoteRenderCost(int microseconds);
};
