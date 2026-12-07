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
*  V5Host - the V5 sequencer, run by the host's spawner instead of a V5 server.
*
*  A port of the game logic of cncnet-server Tunnels/V5 (TunnelV5.cs, V5Game.cs) for one game:
*  it puts every player's commands into the frame that is open when they arrive, closes frames
*  on its own clock, and sends each player the closed frames it hasn't confirmed. The players'
*  V5 clients are unchanged; their datagrams reach it through the game's own connections (the
*  tunnel), and the host's own client through Deliver with peer LocalPeer.
*
*  Slots are houses: every player reports its house in HELLO, and every machine numbers the
*  houses the same way.
*
*  Knows nothing of the engine. Deliver may be called from any thread; everything else runs on
*  its own thread.
*/

#pragma once

#include <Spawner/Limits.h>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace V5Host
{
	// The host's own client.
	constexpr int LocalPeer = -1;

	// Sends a datagram to a peer (an index into the game's player addresses, or LocalPeer).
	using SendFn = void(*)(int peer, const uint8_t* data, int len);

	struct Config
	{
		uint32_t GameId = 0;
		int ExpectedPlayers = 0;  // the host and every peer
		int HostDelayMs = -1;     // the host's own commands are held this long; -1 = the best other player's RTT
		bool EqualDelay = false;  // every player's commands are held so all wait as long as the farthest player's
		int EqualDelayPercent = 100; // ... or this share of the way from their own round trip to it
		// The clock stops while most of the other players aren't getting the frames: the host's own
		// connection has failed, and it would otherwise play on alone while they wait.
		bool PauseWhenUnheard = true;
		// With a switch from the lockstep, START is timed for when this machine's own game reaches the
		// start frame (not now): the host's current frame, or nullptr.
		int (*LocalFrame)() = nullptr;
		int MaxDatagram = 1000;   // what fits in the game's connection (the tunnel) with its header
		int StartBarrierSeconds = 120; // how long to wait for everyone's HELLO before starting without them
		// Called on the sequencer's thread before each pass: takes waiting datagrams for it (Deliver).
		void (*PollInput)() = nullptr;
		// A game of more than 8 human players: one slow computer doesn't take the speed below 45 fps.
		bool BigGame = false;
	};

	bool Start(const Config& config, SendFn send);
	void Stop();
	bool IsRunning();

	// Which sequencer this is (see g_term): 1 for the first host, more for each successor.
	uint32_t Term();
	// A sequencer with a higher term has taken over from this one: it stops without ending the game.
	void Abandon();
	// The host has frozen its clock to hand over.
	bool IsHandingOver();

	void Deliver(int peer, const uint8_t* data, int len);

	// Desyncs. Once every active player has reported a frame and they disagree, the sequencer stops
	// closing frames and tells the players in a DESYNC control entry with a trailer: the flag 1, the
	// pause's id, the houses (bit mask) whose game goes on in the stream, this sequencer's house and
	// the last frame closed. Their desync panels decide, and the host machine's says here what they
	// decided. With no decision in 180 s the sequencer decides as before there were panels.
	//
	// Continue without these houses (bit mask): their EXITs go into the open frame, so every player
	// left executes them on the same frame, and the clock goes on from now.
	bool ResolveDesyncContinue(uint32_t removedHouses);
	// Everyone goes back to a save: the clock stays stopped until the sequencer is stopped for the load.
	bool ResolveDesyncLoad();
	bool IsDesyncPaused();

	// Whether a player other than the host is still in the game: hasn't left, and was heard from
	// in the last few seconds. The host's game may end before theirs do.
	bool OthersStillPlaying();

	// Handing the sequencer over, when the host leaves a game the others go on with.
	//
	// The host freezes its clock and sends its successor (the remaining player it has the best
	// round trip to) the frames someone may not have yet, through the open one, and every player's
	// command count. Once the successor has started from them, the host tells everyone the new
	// host's house, and they carry on with it.

	// The host: starts handing over. The successor's house, or -1 if there is nobody to hand to.
	int BeginHandover(bool crashed = false); // crashed: the host's own house is destroyed, as a lost player's is
	// Moving the sequencer while this player plays on: to that house (or the next best if it can't be),
	// with this player's house left in; it follows the new host as a client.
	int BeginMove(int house);
	// The host: the successor has taken over and everyone has been told.
	bool HandoverDone();

	// A datagram that is part of a handover, to a player that isn't the host (yet).
	bool IsHandoverPart(const uint8_t* data, int len);
	// The term the successor of that handover would have; 0 if it isn't a part.
	uint32_t HandoverPartTerm(const uint8_t* data, int len);
	// The successor: takes a part of the handover; once it has all of them it starts the
	// sequencer from that state, as house localHouse. True once started.
	bool ResumeFromHandover(int fromPeer, const uint8_t* data, int len, int localHouse, const Config& config, SendFn send);

	// Taking over from a sequencer whose machine went silent (a crash, a kill): the remaining players
	// agreed on this machine and on the last frame closed, T, and gave it every closed frame it lacked
	// (V5HostClocked). The sequencer starts from T: the houses leaving (the old host's, and any player
	// that didn't take part) get an EXIT in frame T+1, and the clock stays stopped until a quorum of
	// the players has heard it, so that only one successor can ever go on.
	struct TakeoverSlot
	{
		int House = -1;
		std::string Name;
		bool Staying = false;      // took part; the others leave the game at T+1
		bool AlreadyExited = false; // leaving, and its EXIT is in the stream already: none is added
		int ClosedThrough = -1;    // the last closed frame its client has
		uint32_t NextCmdSeq = 1;   // its first order no closed frame holds
	};

	struct TakeoverFrame
	{
		int Frame = 0;
		std::vector<std::pair<uint8_t, std::vector<uint8_t>>> Blobs;
	};

	struct TakeoverState
	{
		uint32_t Term = 0;
		int ClosedThrough = -1;   // T
		int Fps = 60;             // the game's frame rate
		int CurrentFps = 0;       // the rate the old sequencer last ran at; 0 = the game's
		int Quorum = 1;           // players (this one included) that must hear it before the clock starts
		std::vector<TakeoverSlot> Slots;
		std::vector<TakeoverFrame> Frames; // the event-bearing closed frames some player still lacks
		// The old sequencer had stopped its clock for the desync panels.
		bool Paused = false;
		uint8_t PauseId = 0;
		int PauseFrame = -1;
		std::vector<std::pair<uint32_t, uint32_t>> PauseGroups; // crc -> houses (bit mask)
	};

	bool StartFromTakeover(const TakeoverState& state, int localHouse, const Config& config, SendFn send);
	// Its clock hasn't started yet: frame T+1 hasn't closed, so the takeover can still be undone.
	bool IsTakeoverHold();
	// Undoes it: stops this sequencer if, and only if, its clock hasn't started. True if it stopped.
	bool AbandonTakeoverHold();
	// A player that left the game at T+1 turned up during the hold with frames through closedThrough
	// (no later than T): it stays after all. frames: the closed frames after closedThrough it lacks.
	bool AdmitDuringTakeoverHold(const TakeoverSlot& slot, const std::vector<TakeoverFrame>& frames);

	// A DOWN to that peer now (it has asked whether this sequencer is still there).
	void SendDownNow(int peer);
	// Most of the other players still in the game haven't been heard from for ms or more, or haven't
	// got a frame from this sequencer for that long although some are waiting for them.
	bool MostPlayersSilent(int ms);

	// Each house's reported frame cost (logic + drawing), in ms; -1 for one not playing or not reported.
	void GetFrameCosts(int (&ms)[Limits::MaxHouses]);

	// Which house plays on each of the game's connections (peer index -> house), from the game thread
	// once the houses exist. A HELLO is accepted only for the house of the connection it came on.
	void SetPeerHouses(const int (&houses)[Limits::MaxPeers]);

	// Messages for the debug log, drained by the game thread.
	bool PopLogLine(std::string& out);
}
