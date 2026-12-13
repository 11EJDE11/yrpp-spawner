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
#include <Utilities/Debug.h>
#include <BuildingClass.h>
#include <BuildingTypeClass.h>
#include <CellClass.h>
#include <MapClass.h>
#include <UnitClass.h>
#include <UnitTypeClass.h>

#include <algorithm>
#include <vector>

// A building's free unit (the refinery's miner) lost to a unit driving past.
//
// BuildingClass::Grand_Opening (0x445F80) places FreeUnit= in three tries. The first is the cell
// south of the building's centre, which for a refinery is inside its own foundation, so it always
// fails. The other two ask MapClass::Nearby_Location for a cell (Phobos replaces both calls, at
// 0x446BF4 and 0x446D42, with the same arguments). If both fail, the unit's cost is refunded and
// the unit is deleted (0x446E71).
//
// Nearby_Location judges a cell by its occupation flags. A moving vehicle sets its flag on the cell
// it is driving into, while it is still listed in the cell it is leaving. So the search can return
// the cell a unit is leaving. ObjectClass::Unlimbo (0x5F4EC0) then asks Can_Enter_Cell, which looks
// at the objects in the cell, finds that unit and refuses. The second search returns the same cell,
// so the miner is refunded and deleted. Ladder game 1188627 lost a War Miner this way at frame 5033,
// to an enemy Terror Drone passing the refinery.
//
// Fix: before the refund, try the cells around the foundation ring by ring, nearest to the
// building's centre first, and let Unlimbo's own check decide. A cell must also pass
// Is_Clear_To_Move in the zone the building stands in, as Nearby_Location requires, so the unit
// can drive away from it.
//
// This changes what the game does, so every player needs it. It only runs where the unit would
// otherwise be deleted.
namespace FreeUnitPlacement
{
	// Rings of cells around the foundation. Nearby_Location searches further, but a unit placed
	// far from its building would be a surprise; past this, the refund stands.
	constexpr int MaxRing = 6;

	bool TryPlace(BuildingClass* pBuilding, UnitClass* pUnit)
	{
		const auto pUnitType = pUnit->Type;
		const auto origin = CellClass::Coord2Cell(pBuilding->Location);
		const auto center = CellClass::Coord2Cell(pBuilding->GetCenterCoords());
		const int width = pBuilding->Type->GetFoundationWidth();
		const int height = pBuilding->Type->GetFoundationHeight(false);
		const int zone = MapClass::Instance.GetMovementZoneType(origin, pUnitType->MovementZone, false);

		std::vector<CellStruct> ring;
		for (int distance = 1; distance <= MaxRing; ++distance)
		{
			ring.clear();
			const int left = origin.X - distance;
			const int top = origin.Y - distance;
			const int right = origin.X + width - 1 + distance;
			const int bottom = origin.Y + height - 1 + distance;

			for (int y = top; y <= bottom; ++y)
			{
				for (int x = left; x <= right; ++x)
				{
					if (x == left || x == right || y == top || y == bottom)
						ring.push_back(CellStruct { static_cast<short>(x), static_cast<short>(y) });
				}
			}

			const auto distanceToCenter = [center](const CellStruct& cell)
			{
				const int dx = cell.X - center.X;
				const int dy = cell.Y - center.Y;
				return dx * dx + dy * dy;
			};

			std::stable_sort(ring.begin(), ring.end(), [&](const CellStruct& a, const CellStruct& b)
			{
				return distanceToCenter(a) < distanceToCenter(b);
			});

			for (const auto& cell : ring)
			{
				if (!MapClass::Instance.IsWithinUsableArea(cell, true))
					continue;

				const auto pCell = MapClass::Instance.TryGetCellAt(cell);
				if (!pCell || pCell->ContainsBridge())
					continue;

				if (!pCell->IsClearToMove(pUnitType->SpeedType, false, false, zone, pUnitType->MovementZone, -1, false))
					continue;

				const CoordStruct coords { (cell.X << 8) + 128, (cell.Y << 8) + 128, 0 };
				if (pUnit->Unlimbo(coords, DirType::SouthWest))
				{
					Debug::Log("Placed %s's free %s at (%d,%d) after Nearby_Location's cell was refused.\n",
						pBuilding->Type->ID, pUnitType->ID, cell.X, cell.Y);
					return true;
				}
			}
		}

		return false;
	}
}

// All of Grand_Opening's own tries failed; EDI is the free unit, still in limbo.
DEFINE_HOOK(0x446E71, BuildingClass_GrandOpening_FreeUnitFallback, 0x6)
{
	enum { Placed = 0x446E9F };

	GET(BuildingClass*, pThis, EBP);
	GET(UnitClass*, pUnit, EDI);

	return FreeUnitPlacement::TryPlace(pThis, pUnit) ? Placed : 0;
}
