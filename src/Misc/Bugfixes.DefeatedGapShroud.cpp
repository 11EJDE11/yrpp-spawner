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

#include "ShroudTracker.h"
#include "ShroudView.h"

#include <Utilities/Macro.h>
#include <CellClass.h>
#include <HouseClass.h>
#include <MapClass.h>

// Shroud growing back in gap generator sized patches for a defeated player who watches the rest of
// the game.
//
// The cells hold the local player's shroud: GapsCoveringThisCell counts the enemy gap generators
// covering a cell, and a sight taken back (0x487690) raises ShroudCounter up to that count. When the
// counter goes above zero the cell is marked FlagToShroud, and every 120 frames 0x578100 blacks out
// every marked cell. That is how a gap closes again behind a unit that walked through it.
//
// A defeated player's map is cleared by Clear_Shroud_0 (0x577F30, from MPlayer_Defeated at 0x4FC20F),
// which only maps the cells and leaves the gap counts. From then on Create_Gap and Delete_Gap skip
// the defeated player (0x6FB2E9, 0x6FB5D3), so the counts stay for the rest of the game, even after the
// gap generator is gone. An ally's unit passing through (AllyReveal), or the defeated player's last
// units dying, then marks the cells, and the next regrowth blacks out the gap's circle again.
//
// Fix: when the local player is defeated, the cells forget the gaps and any regrowth still waiting.
// With no gap counted a sight taken back can no longer mark a cell, and nothing adds a gap again.
// A spectator never sees it: spectators are defeated before any gap exists.
//
// Only the local player's shroud changes, which no other machine reads, so this is safe for sync.
namespace
{
	void ForgetGaps(CellClass& cell)
	{
		cell.GapsCoveringThisCell = 0;
		cell.Flags = static_cast<CellFlags>(static_cast<unsigned int>(cell.Flags) & ~static_cast<unsigned int>(CellFlags::FlagToShroud));
	}
}

// MPlayer_Defeated, for every house, after the house is marked defeated and before the local player's
// map is cleared. ESI is the house. The stolen instruction is mov eax, PlayerPtr.
DEFINE_HOOK(0x4FC1B0, HouseClass_MPlayerDefeated_ForgetGaps, 0x5)
{
	GET(HouseClass* const, pHouse, ESI);

	// While a spectator is shown another house's view the cells hold that house's copy; the spectator's
	// own copy is reset by ShroudTracker and written back when the view returns.
	if (pHouse == HouseClass::CurrentPlayer && !ShroudView::IsShowingAnotherHouse())
	{
		auto& map = MapClass::Instance;
		for (int index = 0; index < MapClass::MaxCells; ++index)
		{
			if (CellClass* const pCell = map.Cells[index])
				ForgetGaps(*pCell);
		}

		// Gap loops reaching off the map edge count on the cell every such lookup returns.
		ForgetGaps(MapClass::InvalidCell);
	}

	ShroudTracker::OnHouseDefeated(pHouse);
	return 0;
}
