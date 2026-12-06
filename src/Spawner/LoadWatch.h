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
class Surface;

// The loading screen's watch on the other players: a player whose loading stops moving, or who goes
// quiet (closed the game, lost the connection), gets a countdown on everyone's loading screen, and
// when it runs out the game goes on without them. The game master decides for everyone, so all start
// with the same players.
namespace LoadWatch
{
	// A progress report from the player at this index of the loading screen (its place in Players).
	void Heard(int index);

	// Scenario_Load_Wait's loop, every pass.
	void Tick();

	// Scenario_Load_Wait has returned: the dropped players' connections go, as the engine drops
	// players who didn't load.
	void End();

	// Nobody leaves the loading screen while a player's countdown runs.
	bool Holding();

	// The countdown lines, drawn on the loading screen before it goes to the screen.
	void Draw(Surface* pSurface);

	bool HandleGlobalPacket(const ExtGlobalPacketType* packet, const IPXAddressClass* address);
}
