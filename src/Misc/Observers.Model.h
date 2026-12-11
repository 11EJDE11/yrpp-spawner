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

// What observers are shown of each player: money, income, power, army, production, superweapons,
// what they destroyed and lost. Read by the streamer feed (Streamer/StreamerFeed.cpp).

#include "Observers.Production.h"

#include <cstdint>
#include <vector>

class HouseClass;
class ObjectClass;
class SuperWeaponTypeClass;
class TechnoClass;
class TechnoTypeClass;

namespace ObserverModel
{
	using ObserverProduction::ProductionRow;
	using ObserverProduction::Slot;
	using ObserverProduction::TypeCount;

	constexpr int FramesPerSecond = 15; // game timers: Rules minutes are 900 frames

	// Seconds of the game's timers, rounded up.
	int Seconds(int frames);

	// Frames per second of the game's clock: the recording's game speed in a replay, the game's
	// otherwise. The rules' 15-a-second timers are not it - a game at 60 runs them four times over.
	int GameFramesPerSecond();

	struct SuperInfo
	{
		const SuperWeaponTypeClass* Type;
		int SecondsLeft;
		bool Ready;
		bool Paused;
	};

	struct PlayerInfo
	{
		HouseClass* House;
		int Team;
		bool Defeated;
		int Credits;
		int Income;
		int Army;
		int PowerOutput;
		int PowerDrain;
		int Harvesters;
		int Kills; // units and buildings destroyed
		int Alive; // units, buildings, infantry and aircraft owned
		int Derricks; // buildings that pay their owner (ProduceCashAmount), as Blitz's oil derricks
		int Destroyed;
		int Lost;
		bool HasRow[static_cast<int>(Slot::Count)];
		ProductionRow Rows[static_cast<int>(Slot::Count)];
		std::vector<SuperInfo> Supers;
		std::vector<TypeCount> Killed; // by type, most costly in all first
		std::vector<TypeCount> LostByType; // likewise
		std::vector<TypeCount> Units; // cheapest first
		std::vector<TypeCount> Miners; // harvesters and slave miners; not counted in the army
		std::vector<TypeCount> Buildings; // likewise
		int BuildingValue;
		int Infantry;
		int Vehicles;
		int Aircraft;
		int Ships;
	};

	// The houses in the game: not the map's neutral and special houses, nor observers.
	bool Playing(const HouseClass* pHouse);

	// The houses the observer sidebar lists, as Observers.cpp's ShowHouseOnObserverSidebar.
	bool Listed(const HouseClass* pHouse);

	// Every listed house - or every house playing - allied houses together, numbered by team in the
	// order the teams appear. True when the teams are worth showing: more than one, and not one per
	// player.
	bool Collect(std::vector<PlayerInfo>& players, bool everyone = false);

	bool IsBaseUnit(const TechnoTypeClass* pType);

	// Miners first, in the same place for every player; then the cheapest first.
	bool UnitOrder(const TypeCount& a, const TypeCount& b);

	// Buildings by their part in a build, then the defences.
	bool BuildingOrder(const TypeCount& a, const TypeCount& b);

	// A payment to a house (HouseClass::Refund_Money), by where it was made from.
	void OnPaid(const HouseClass* pHouse, int amount, uintptr_t returnAddress);

	// An object killed (TechnoClass::Record_The_Kill_Object).
	void OnKilled(TechnoClass* pVictim, ObjectClass* pSource);

	// A game load - a saved game, or a replay seek restoring a keyframe - replaces every house, type
	// and object, so nothing collected before it may be read.
	void Forget();
}
