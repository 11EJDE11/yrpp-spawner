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

#include <cstdint>
#include <string>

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
		bool EqualDelay = false;
		// With a switch from the lockstep, START is timed for when this machine's own game reaches the
		// start frame (not now): the host's current frame, or nullptr.
		int (*LocalFrame)() = nullptr;  // every player's commands are held so all wait as long as the farthest player's
		int MaxDatagram = 1000;   // what fits in the game's connection (the tunnel) with its header
		int StartBarrierSeconds = 120; // how long to wait for everyone's HELLO before starting without them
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
	int BeginHandover();
	// The host: the successor has taken over and everyone has been told.
	bool HandoverDone();

	// A datagram that is part of a handover, to a player that isn't the host (yet).
	bool IsHandoverPart(const uint8_t* data, int len);
	// The term the successor of that handover would have; 0 if it isn't a part.
	uint32_t HandoverPartTerm(const uint8_t* data, int len);
	// The successor: takes a part of the handover; once it has all of them it starts the
	// sequencer from that state, as house localHouse. True once started.
	bool ResumeFromHandover(int fromPeer, const uint8_t* data, int len, int localHouse, const Config& config, SendFn send);

	// Which house plays on each of the game's connections (peer index -> house), from the game thread
	// once the houses exist. A HELLO is accepted only for the house of the connection it came on.
	void SetPeerHouses(const int (&houses)[8]);

	// Messages for the debug log, drained by the game thread.
	bool PopLogLine(std::string& out);
}
