/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  The fixes in this file are copied from Phobos (https://github.com/Phobos-developers/Phobos),
*  Copyright(C) Phobos developers, by TaranDahl (Phobos PRs #2156 and #2157).
*  Reported and tested by CCCP84 (Phobos issue #1783).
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
#include <MapClass.h>
#include <UnitClass.h>

// Miners whose ore runs out never go back to work when it grows back, unless they are Chrono Miners.
//
// UnitClass::Mission_Harvest (0x73E5E0), status 4, is reached when the ore scan finds nothing: it moves
// a miner standing on a refinery off it and sends it to Guard. In UnitClass::Mission_Guard (0x740810), a
// human player's miner next to one of its own refineries goes back to Harvest, but only if its type is a
// Teleporter. So a War Miner or Ore Truck whose field ran dry stopped for good, and when two miners went
// for the last ore cell, the one that lost the race stopped too. As Phobos develop's 0x740943 jump and
// UnitClass_MissionHarvest_AllOreGathered.
//
// Now a miner stays in Harvest and looks for ore again every 100 frames, and a human player's miner on
// Guard next to its own refinery goes back to Harvest whatever its type, as Chrono Miners already did.
// This includes one the player stopped there. Changes synced simulation: everyone needs this build, and
// replays recorded with an older build will not play back the same.
//
// TODO: Remove when the CnCNet YR client package ships Phobos 0.5 or later (in 0.5-alpha1 onwards), which has the same fixes.
// Phobos release/0.4.0.3 has #2157 in source but does not compile Hooks.Harvester.cpp and lacks #2156, so 0.4.0.3 is not enough.
// Leaving these in after the upgrade would duplicate Phobos's hook at 0x73EEA6.

// Mission_Guard: skip the Teleporter-only gate on the "next to own refinery -> back to Harvest" check (#2156).
DEFINE_JUMP(LJMP, 0x740943, 0x740957);

// Mission_Harvest status 4: stay in Harvest and retry instead of dropping to Guard (#2157).
DEFINE_HOOK(0x73EEA6, UnitClass_MissionHarvest_AllOreGathered, 0x6)
{
	enum { SkipGameCode = 0x73EFA4 };

	GET(UnitClass*, pThis, EBP);

	const auto pBuilding = MapClass::Instance.GetCellAt(pThis->GetCoords())->GetBuilding();

	if (pBuilding && (pBuilding->Type->Refinery || pBuilding->Type->Weeder))
	{
		CellStruct buffer = CellStruct::Empty;
		pThis->NearbyLocation(&buffer, pBuilding);
		const auto pDest = MapClass::Instance.GetCellAt(buffer);
		pThis->SetDestination(pDest, false);
		R->EAX(15);
	}
	else
	{
		pThis->MissionStatus = 0;
		R->EAX(100);
	}

	return SkipGameCode;
}
