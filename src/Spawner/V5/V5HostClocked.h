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
*  Host-clocked games: V5 with the host's spawner as the sequencer (V5Host) instead of a V5
*  server, its datagrams carried by the game's own connections - whatever tunnel the game uses.
*  This is the glue between those and the engine's socket.
*/

#pragma once

#include <cstdint>

struct ExtGlobalPacketType;
class IPXAddressClass;

namespace V5HostClocked
{
	extern bool Enabled;
	extern bool IsHost;
	extern int HostPeer;      // the host's index in the player addresses (ListAddress), when not the host
	extern int Players;       // the host and every peer
	extern int HostDelayMs;   // -1 = the best other player's round trip
	extern bool EqualDelay;     // hold every player's orders towards the farthest round trip
	extern int EqualDelayPercent; // how far towards it: 100 = all as long as the farthest, 50 = halfway
	extern int AutoGainPercent; // Auto switches when host-clocked gains at least 20 ms and this much of the lockstep's delay
	extern bool PauseWhenUnheard; // the host's clock stops while most players aren't getting its frames

	// The socket the engine sends and receives on, as its socket calls pass it (V5Relay).
	extern volatile int EngineSocket;

	// Spawner::InitNetwork, once the player addresses are known: finds the host by name.
	void Configure(const wchar_t* hostName, int hostDelayMs);

	// Starts the sequencer (on the host) and this player's V5 client.
	bool Start();
	void Stop();

	// A datagram arrived from a peer. True if it was a V5 one, which is then not the engine's.
	bool Divert(int peer, const char* datagram, int len);

	// Datagrams Divert has taken (V5Relay::RecvFrom reads on past them in the same call).
	extern unsigned int Diverted;

	// The sequencer announced that house is the host now (it handed over).
	void OnNewHost(int house, uint32_t term);

	// Automatic: the game starts in the engine's lockstep. The players report their round trips to
	// each other, and the game master switches the game to host-clocked - with the player who
	// makes it best for everyone sequencing - when that is clearly better than the lockstep.
	extern bool Auto;
	void ConfigureAuto();

	// Each main loop pass: reports and, on the game master, the decision.
	void Tick();
	bool HandleGlobalPacket(const ExtGlobalPacketType* packet, IPXAddressClass* address = nullptr);

	// Host-clocked, on the host: the sequencer moves to another player when its own links have become
	// clearly worse than that player's would be (beta26: the host's line +200 ms -> everyone +200 for good).
	extern bool MoveHost;

	// The host's sequencer reads the players' orders off the engine socket itself, every 1 ms, instead
	// of waiting for the game thread's next read (once a main loop pass: a host slow at drawing held
	// everyone's orders back by up to a frame).
	extern bool SequencerReads;

	// A datagram the sequencer may take straight off the socket: a client's message for it.
	bool ForSequencer(const char* datagram, int len);

	// The decision, executed on every machine on the same frame (EventTypeExt::HostClockedSwitch).
	void OnSwitchEvent(int startFrame, int hostHouse);

	// At the start barrier, once the houses exist: tells the sequencer (if this machine runs one) which
	// house plays on each connection.
	void NoteHouses();

	void DrainLog();

	// Desyncs (see V5Host::ResolveDesync*): this machine runs the sequencer, and its desync panel's
	// decision, which the sequencer waits for with its clock stopped.
	bool IsSequencer();
	bool ResolveDesyncContinue(uint32_t removedHouses);
	bool ResolveDesyncLoad();
	// Forgets a decision kept for a handover (a new pause has begun).
	void ClearPendingResolve();

	// The house sequencing now, as this machine follows it; -1 if none.
	int CurrentHostHouse();
	// Round trips between this player and a house (ms, -1 unknown; 0 for this player's own), from the
	// players' reports (the engine's connections); and the worst of this player's.
	int RttMs(int house);
	int MaxRttMs();

	// Going back to a save after a desync: every machine stops V5 (the sequencer without handing it
	// over, as everyone stops) before the load, and the loaded game starts in the lockstep. V5 is
	// started again a few seconds into it, with hostHouse sequencing, as a game switching from the
	// lockstep does. False if it can't be (that house's player is gone).
	void StopForReload();

	// The host's game crashed: hand the sequencer over at once, waiting at most a few seconds, and
	// reading only the socket meanwhile - none of the engine's code, in a game that has just crashed.
	void StopAfterCrash();
	bool PrepareRestart(int hostHouse);

	// Crash takeover: the sequencer's machine has gone silent with no handover (a crash, a kill). The
	// players left agree on a successor and on the last frame closed that any of them has, and the
	// successor sequences on from there (see the takeover section of V5HostClocked.cpp).
	//
	// How long without a DOWN means the host is gone (8 s), with another player to agree with, and
	// alone (0 by default = never: a lone player can't tell its own cable going from the host going, and
	// would win a game the host still plays). 0 = never take over.
	extern int TakeoverSilenceMs;
	extern int TakeoverSoloSilenceMs;
	// On the game thread, as often as it can: the stall loop, each frame, the desync panel's loop and
	// every datagram the engine reads (Divert).
	void TakeoverTick();
	// A takeover is under way: no frames come until it is done.
	bool TakeoverInProgress();
	// It didn't complete in time: the game ends as when the host is lost.
	bool TakeoverExpired();
	// The others took over from this machine (it was the host, or left out): its game can't go on.
	bool Fenced();
	// What the sequencer last said: the houses still in the game (bit mask), and a desync pause (the
	// frame out of sync, the last frame closed before it stopped, each house's CRC).
	void NoteStatus(uint32_t activeHouses);
	void NoteDesyncPause(bool paused, int pauseId, int frame, int closed, const int* houses, const unsigned int* crcs, int count);
}
