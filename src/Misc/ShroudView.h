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

class HouseClass;

// Shows one player's shroud (ShroudTracker's copy of it) instead of the whole map.
//
// A spectator in a live game keeps the observer seat: commands must never be sent as another house, and
// the game's reveal code must not run for one (it discovers objects and changes houses' state). So the
// shown copy is only painted into this machine's cells - the bits and counters the drawing, the radar
// and object visibility read - and kept there as the copy changes. The observer's own copy, which is the
// whole map, goes back into the cells to show everything again.
//
// Replay playback has no commands to send, so it moves the seat itself (ReplaySystem::SwitchSeat): the
// sidebar, power and money become the shown player's too, and the cells take the copy once, after which
// the game keeps them as it does for any local player.
namespace ShroudView
{
	// Whether this machine's cells are painted with another house's shroud.
	bool IsShowingAnotherHouse();

	// The house whose view is on screen, or null for the whole map.
	HouseClass* ShownHouse();

	// The houses that can be shown, in the order the commands step through them.
	int ShowableCount();
	HouseClass* Showable(int index);

	// Shows a house's view, or the whole map for null. Returns false when that cannot be done now.
	bool Show(HouseClass* pHouse);

	// Steps to the next or previous house, with the whole map between the last and the first.
	void Step(int direction);

	// From ShroudTracker: a house's copy changed around a cell, or anywhere; null for "the cells may have
	// been written by the game". Painting waits for Flush, after the game's own write.
	void Touch(HouseClass* pHouse, CellStruct centre, int reach);
	void TouchAll(HouseClass* pHouse);
	void Flush();

	// Writes a house's copy into the cells, all of it (the regrowth marks too), for a replay seat change.
	void WriteCopyToCells(HouseClass* pHouse);

	// A load put back the cells as saved, with this machine's own shroud.
	void OnGameLoaded();
}
