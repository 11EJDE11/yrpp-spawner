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

// A miner sent to a service depot while it is unloading at a refinery is never repaired.
//
// The Enter order ends the miner's radio contact with the refinery and calls the depot. While the miner
// unloads, UnitClass::Mission_Unload (0x73D630), status 3, looks up the refinery again. The game takes the
// building in the cell to the miner's west. Ares 3.0p1 (UnitClass_Mi_Unload_DockUnloadCell3, 0x73E2BF)
// takes the building the miner is in contact with, if the miner is on its DockUnloadCell. By now that is
// the depot, so it finds nothing, and the game acts as if the refinery is gone: it ends the contact with
// the depot and replaces the order with Harvest. The miner still drives to the depot, but the depot does
// not know it is there. Ordering it there again does nothing, as it already has that destination. So a
// Terror Drone in the miner destroys it on the depot.
//
// Fix: if Ares finds nothing and the miner has another order waiting, look in the cell to the west as the
// game does. The game then ends the unloading and starts the order, with the contact kept. Changes synced
// simulation: everyone needs this build, and replays recorded with an older build where this happened will
// not play back the same.
DEFINE_HOOK(0x73E30B, UnitClass_MissionUnload_KeepWaitingOrder, 0x6)
{
	enum { HasRefinery = 0x73E355, NoRefinery = 0x73E311 };

	GET(UnitClass*, pThis, ESI);
	GET(BuildingClass*, pRefinery, EAX);

	// The same test for a waiting order as the game's own at 0x73E539.
	if (!pRefinery && pThis->Destination
		&& pThis->QueuedMission != Mission::None && pThis->QueuedMission != Mission::Harvest)
	{
		auto cell = pThis->GetMapCoords();
		--cell.X;

		const auto pBuilding = MapClass::Instance.GetCellAt(cell)->GetBuilding();

		if (pBuilding && (pBuilding->Type->Refinery || pBuilding->Type->Weeder))
			pRefinery = pBuilding;
	}

	R->EDI(pRefinery);

	return pRefinery ? HasRefinery : NoRefinery;
}
