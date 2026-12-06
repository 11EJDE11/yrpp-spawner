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

class HouseClass;

// Games of up to 30 players: what the engine's fixed tables can't hold.
namespace PlayerLimit
{
	// Kills by pKiller of house victim's units / buildings, for any victim (the house counts 20).
	int UnitsKilled(const HouseClass* pKiller, int victim);
	int BuildingsKilled(const HouseClass* pKiller, int victim);
	int TotalKilled(const HouseClass* pKiller);
	void ClearKills();

	// Sensor counts of houses 24-31, which CellClass has no room for.
	void ClearSensors();

	// Moves the engine's network state (the IPX manager's connections, the per-connection and
	// per-house arrays) into room for 30 players. False, and nothing changed, if the game's code isn't
	// what is expected.
	bool MoveNetArrays();
	bool NetArraysMoved();

	// Who voted to kick each house (32 a house; the engine's table holds 8): cleared when votes start over.
	void ClearKickVoters();

	// A player's loading progress (by place in the player list), the loading screen holding only 8.
	double LoadProgress(int player);

	// The beacon manager holds houses 0-7; BeaconSkip gives a hook the address that returns from a
	// beacon function taking argBytes of arguments.
	bool BeaconHouse(int house);
	unsigned long BeaconSkip(int argBytes);
}
