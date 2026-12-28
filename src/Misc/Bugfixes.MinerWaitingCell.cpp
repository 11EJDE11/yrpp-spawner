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

#include <Utilities/Macro.h>
#include <BuildingClass.h>
#include <CellClass.h>
#include <MapClass.h>
#include <UnitClass.h>
#include <algorithm>
#include <cstdlib>

// A full miner drives to the bottom of a cliff before it goes to a refinery at the top, or the reverse.
//
// UnitClass::Mission_Harvest (0x73E5E0), status 2, calls a free refinery only within
// HarvesterTooFarDistance of it (5 cells in CnCNet YR). From farther away the miner first drives to the
// refinery's QueueingCell, just outside the dock, or if that cell is blocked, to a clear cell near it
// (MapClass::Nearby_Location, 0x56DC20). The game asks for that cell without a height check. So when the
// dock faces a cliff edge, the closest clear cells can be at the bottom of the cliff, and the miner drives
// all the way down and back up. Phobos (0x73ED66) only makes sure that the miner can reach the cell.
//
// Fix: if the cell is not on the refinery's level, look again for one that is, starting from the cell of
// the refinery closest to its QueueingCell. If there is none, keep the game's cell. Changes synced
// simulation: everyone needs this build, and replays recorded with an older build where this happened will
// not play back the same.
DEFINE_HOOK(0x73ED7A, UnitClass_MissionHarvest_WaitOnRefineryLevel, 0x5)
{
	GET(UnitClass*, pThis, EBP);
	GET(CellStruct*, pWaitingCell, EAX);
	GET_STACK(CellStruct, refineryCell, 0x14);

	if (*pWaitingCell == CellStruct::Empty)
		return 0;

	auto& map = MapClass::Instance;
	const auto pRefineryCell = map.GetCellAt(refineryCell);
	const auto pRefinery = pRefineryCell->GetBuilding();

	// Nearby_Location's own height check allows one level of difference too.
	if (!pRefinery || std::abs(map.GetCellAt(*pWaitingCell)->Level - pRefineryCell->Level) < 2)
		return 0;

	const auto pRefineryType = pRefinery->Type;
	auto start = refineryCell;
	start.X += static_cast<short>(std::clamp<int>(pRefineryType->QueueingCell.X, 0, pRefineryType->GetFoundationWidth() - 1));
	start.Y += static_cast<short>(std::clamp<int>(pRefineryType->QueueingCell.Y, 0, pRefineryType->GetFoundationHeight(false) - 1));

	// As Phobos: a miner that drives must be able to reach the cell.
	const auto pType = pThis->Type;
	const int zone = pType->Teleporter ? -1 : map.GetMovementZoneType(pThis->GetMapCoords(), pType->MovementZone, pThis->OnBridge);
	const auto sameLevel = map.NearByLocation(start, pType->SpeedType, zone, pType->MovementZone, false,
		1, 1, false, true, false, true, CellStruct::Empty, false, false);

	if (sameLevel != CellStruct::Empty)
		*pWaitingCell = sameLevel;

	return 0;
}
