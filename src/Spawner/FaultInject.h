/**
*  yrpp-spawner
*
*  Copyright(C) 2022-present CnCNet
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

#pragma once

#include <cstdint>
#include <string>

// Test-only network fault injection on everything this game sends (the lockstep's datagrams through
// Tunnel::SendTo, host-clocked V5's, and V5's own socket), so every netcode mode meets the same
// conditions whatever tunnel, relay or P2P path carries it. Off unless spawn.ini has
// [NetFault] Enabled=yes. Faults are applied per destination, keyed by the destination port the game
// addresses (a player's Port in tunnel games, their port in P2P games; 65535 = the V5 server):
//
//   [NetFault]
//   Enabled=yes
//   Seed=1
//   Default=delay=0                    ; every destination without its own rule
//   Port1234=delay=140,jitter=12,loss=1.5,burst=3,dup=0.2
//   Event1=60,5,outage                 ; at 60 s (after the first send in play, frame 1+) for 5 s, every destination
//   Event2=120,20,delay+250,1234       ; +250 ms to port 1234 only
//   Event3=200,30,loss=25
//
// delay/jitter in ms (jitter is uniform +-), loss in percent with mean burst length `burst` (a
// two-state Gilbert model, burst=1 is independent loss), dup in percent. Order is kept unless
// Reorder=yes. Delayed datagrams are sent from a worker thread.
namespace FaultInject
{
	constexpr uint16_t ServerKey = 0xFFFF;

	bool Enabled();

	// Send `buf` to `to` now, later, twice or not at all. `peerKey` is the host-order destination
	// port the game addressed. Returns what sendto would for a datagram that was sent.
	int SendTo(uintptr_t socket, const char* buf, int len, int flags, const void* to, int tolen, uint16_t peerKey);

	// One line of counters for the telemetry ("sent dropped delayed dup").
	std::string Summary();

	// The largest datagram handed to sendto so far (tunnel header included), whether or not faults are on.
	int MaxDatagram();
}
