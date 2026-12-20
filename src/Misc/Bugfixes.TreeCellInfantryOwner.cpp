/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  The fix in this file is based on Phobos (https://github.com/Phobos-developers/Phobos),
*  Copyright(C) Phobos developers, by TaranDahl (Phobos PR #1885).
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

#include <Utilities/Macro.h>
#include <FootClass.h>
#include <CellClass.h>
#include <ScenarioClass.h>
#include <TerrainClass.h>
#include <TerrainTypeClass.h>

// A cell remembers which house's infantry stand in it (InfantryOwnerIndex), and infantry of other houses
// may not enter while it is set. InfantryClass::Clear_Cell_Spot resets it only when the cell's infantry
// spot bits (0x1C) are all clear, but a tree sets one or more of those bits for as long as it stands
// (TerrainClass::Set_Occupy_Bit). So once any infantry walked through a tree cell, the cell stayed owned by
// that house and other houses' infantry could no longer use it.
//
// Phobos develop (InfBlockTreeFix) counts the infantry in each cell in its cell extension. The spawner has
// none, and a count would have to be saved with the game, so this works it out from the cell instead:
// reset the owner when every spot bit still set belongs to the trees in the cell. A tree's bits are
// fixed by its type and the theater, and infantry can't stand on a spot a tree takes. Only the ground
// layer is affected; trees don't stand on bridges. Changes synced simulation.
// TODO: Remove when the CnCNet YR client package ships Phobos 0.5 or later (in 0.5-alpha1 onwards), which has the same fix.
namespace TreeCellInfantryOwner
{
	constexpr DWORD InfantrySpots = 0x1C;

	// The spot bits TerrainClass::Set_Occupy_Bit sets for the trees in a cell.
	DWORD TerrainSpots(const CellClass* pCell)
	{
		const bool snow = ScenarioClass::Instance->Theater == TheaterType::Snow;
		DWORD spots = 0;

		for (auto pObject = pCell->FirstObject; pObject; pObject = pObject->NextObject)
		{
			if (pObject->WhatAmI() != AbstractType::Terrain)
				continue;

			const auto pType = static_cast<TerrainClass*>(pObject)->Type;
			const int bits = snow ? pType->SnowOccupationBits : pType->TemperateOccupationBits;
			spots |= static_cast<DWORD>(bits & 7) << 2;
		}

		return spots;
	}
}

// InfantryClass::Clear_Cell_Spot, ground layer: `mov [esi+124h], cl` stores the cleared spot bits, then
// the owner is reset at 0x5218CC unless a spot bit is still set.
DEFINE_HOOK(0x5218C2, InfantryClass_ClearCellSpot_IgnoreTreeSpots, 0x6)
{
	enum { ResetOwner = 0x5218CC, KeepOwner = 0x5218D3 };

	GET(CellClass*, pCell, ESI);
	GET(const DWORD, newFlags, ECX);

	pCell->OccupationFlags = (pCell->OccupationFlags & ~0xFFu) | (newFlags & 0xFFu);

	const DWORD spots = newFlags & TreeCellInfantryOwner::InfantrySpots;

	if (!spots)
		return ResetOwner;

	return (spots & ~TreeCellInfantryOwner::TerrainSpots(pCell)) ? KeepOwner : ResetOwner;
}
