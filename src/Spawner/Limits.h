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

// How many players a game can have, and what follows from it.
namespace Limits
{
	// Humans, AI and spectators: spawn.ini [Settings] + [Other1]..[Other29], Multi1..Multi30.
	constexpr int MaxPlayers = 30;

	// The other players of a game, each with an address (NetHack's ListAddress) and, for a human, a
	// connection: indexed by spawn.ini player index - 1.
	constexpr int MaxPeers = MaxPlayers - 1;

	// Houses a game can have: the players, Neutral and Special. A house's ID is its index; 32 is also
	// the most a 32-bit house mask holds.
	constexpr int MaxHouses = MaxPlayers + 2;
}
