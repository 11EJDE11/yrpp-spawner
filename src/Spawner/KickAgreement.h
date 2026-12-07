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

#pragma once

struct ExtGlobalPacketType;
class IPXAddressClass;

// When a wait for a player times out, the engine removes the player that machine heard from last,
// each machine by itself. If only two players lose each other while both still reach the rest,
// each removes the other and the rest keep both: the game desyncs. Instead the game master decides
// who goes, everyone agrees on the frame up to which that player's orders count, and whoever is
// missing some of those orders is sent them by a player who has them.
namespace KickAgreement
{
	// What the timed-out wait should do (the hook at 0x64B472 in network_64B410).
	enum class TimeoutAction
	{
		Vanilla,     // remove the player, as the engine does
		KeepWaiting, // a removal is being agreed on; wait on
		GiveUp,      // this player is the one being removed
	};

	TimeoutAction On_Timeout(int connection_index);

	// One of our global packets arrived, from that address. Returns whether it was a kick agreement one.
	bool Handle_Global_Packet(const ExtGlobalPacketType* packet, const IPXAddressClass& address);

	// Each pass of Call_Back, which the wait for players runs too.
	void Update();

	// Whether the next frame waits: this player has said how far it got for a removal not yet settled.
	bool Hold_Frames();

	// Whether the first wait of a game removes a player who can't be heard by agreement (three
	// players or more, and this one hears someone) instead of ending the game.
	bool Applies_At_First_Wait();

	// At the start of Execute_DoList: keep a copy of the orders executed this frame, and drop the
	// orders of removed players after their cutoff.
	void Before_Execute_DoList();

	// Forgets everything: after a save is loaded mid-game, the frames it knows are of another timeline.
	void Reset();

	// This player's game has crashed (the top-level exception handler): ask for this player's removal
	// now, so the others don't wait out the timeout for a game that will never send again.
	void On_Crash();

	// This player is leaving from the wait for players (Quit, or the wait gave up): it sent nothing, so the
	// others waited out a whole timeout more for it. Asks for this player's removal now, as On_Crash does.
	void On_Leave(int retcode);

	// The wait dialog's kick votes (Wait_For_Players, 0x649148). Returns false when the engine should count
	// them itself (two players), true when a player voted out is removed by agreement here instead.
	bool Handle_Votes();
}
