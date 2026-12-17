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

#include <GeneralStructures.h>

#include <cstdint>
#include <vector>

class HouseClass;
class TechnoClass;

// Every player's shroud, kept while a spectator or replay viewer watches, so the view can switch to
// any of them. The game keeps only the local player's: each cell holds that player's shroud bits and
// counters, and every reveal, gap and shroud reset tests "is this the local player or an ally" before
// touching them. This keeps the same bits and counters for every house and runs the game's rules on
// each copy, so a house's copy is what its own machine's cells hold. Only the cell state the game reads
// back is kept; the shroud's edge shapes are worked out when a copy is shown.
//
// Players never run this: it starts only for a spectator seat or replay playback.
namespace ShroudTracker
{
	// The shroud state of one cell, as CellClass holds it for the local player.
	struct CellState
	{
		int16_t Counter = 1;   // CellClass::ShroudCounter
		int16_t Gaps = 0;      // CellClass::GapsCoveringThisCell
		uint8_t Alt = 0;       // AltCellFlags Mapped | NoFog
		uint8_t Flags = 0;     // CellFlags CenterRevealed | EdgeRevealed | FlagToShroud
	};

	constexpr uint8_t AltMapped = 0x8;
	constexpr uint8_t AltNoFog = 0x10;
	constexpr uint8_t AltClear = AltMapped | AltNoFog;
	constexpr uint8_t FlagCenter = 0x1;
	constexpr uint8_t FlagEdge = 0x2;
	constexpr uint8_t FlagRevealed = FlagCenter | FlagEdge;
	constexpr uint8_t FlagToShroud = 0x20;
	constexpr uint8_t FlagTracked = FlagRevealed | FlagToShroud;

	// Replaces the game's local-player shroud procedures with wrappers. After Syringe's hooks are in.
	void Apply();

	// Whether the copies are being kept this game.
	bool IsActive();

	// The copy of a house's shroud, indexed by cell (X + Y * 512), or null for a house not kept.
	const CellState* StateOf(const HouseClass* pHouse);

	// The copy of the house's InvalidCell, which lookups off the map return.
	const CellState* InvalidStateOf(const HouseClass* pHouse);

	// Whether the house's machine had its map cleared (spy satellite, defeat).
	bool IsVisionary(const HouseClass* pHouse);

	// Every cell of the map, in index order.
	const std::vector<int>& MapCells();

	// From Perf.MapRevealer, at the top of each reveal, with the original's arguments. Area 0 is
	// TechnoClass::Look's reveal (0x5673A0), area 1 Sight_From (0x5678E0).
	void OnReveal(bool area0, const CoordStruct& coords, int radius, HouseClass* pHouse, bool onlyOutline,
		bool unknown, bool fog, bool allowRevealByHeight, bool add);

	// A load replaced the cells; the copies are rebuilt from what can be known (see Rebuild).
	void OnGameLoaded();

	// The copies as bytes, for a replay keyframe, and back.
	void Serialize(std::vector<unsigned char>& out);
	bool Deserialize(const std::vector<unsigned char>& in);

	// Starts the copies, when this machine is a spectator or plays a replay back. Called once houses
	// are assigned, before anything on the map has looked around.
	void OnHousesAssigned();

	// From the gap hooks.
	void OnGapCreated(TechnoClass* pTechno);
	void OnGapDeleted(TechnoClass* pTechno);

	// From MPlayer_Defeated, for every house: what the house's own machine does to its cells (see
	// Bugfixes.DefeatedGapShroud.cpp and Clear_Shroud_0).
	void OnHouseDefeated(HouseClass* pHouse);
}
