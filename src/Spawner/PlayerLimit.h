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

#include <GeneralStructures.h>

class HouseClass;
class BeaconClass;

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
	// Marks players 8 and up as finished loading (a replay has no peers to report it: see
	// WaitForPlayers_ReplaySkipNetworkSyncDance).
	void MarkMoreLoaded(double progress);

	// Beacons (PlayerLimit.Beacons.cpp). In games of more than 8 players the beacon manager's table of
	// 8 houses is replaced by one of 32: BeaconSlot is a house's slot in whichever table is in use
	// (a null slot out of range), BeaconHouses its row count.
	bool ManyBeacons();
	BeaconClass*& BeaconSlot(int house, int slot);
	int BeaconHouses();
	// The replay hooks at Place / Delete / the beacon text call these after recording, in games of more
	// than 8 players, and return through BeaconReturn(argBytes).
	void BeaconPlace(int house, const CoordStruct& coord, int slot);
	void BeaconDelete(int house, int slot);
	void BeaconMessage(const wchar_t* pText, int house, int slot, bool broadcast);
	unsigned long BeaconReturn(int argBytes);
}
