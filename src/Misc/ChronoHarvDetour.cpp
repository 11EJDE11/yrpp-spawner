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

#include <Utilities/Debug.h>
#include <Utilities/Macro.h>
#include <BuildingClass.h>
#include <CCINIClass.h>
#include <UnitClass.h>
#include <Unsorted.h>

// Which refinery a full Chrono Miner goes to.
//
// UnitClass::Mission_Harvest (0x73E5E0), status 2, sends a full miner to the closest refinery that
// is free right now, if it is within HarvesterTooFarDistance of the miner (5 cells in CnCNet YR), or
// ChronoHarvTooFarDistance for a Teleporter (50). Otherwise the miner heads for the closest
// refinery, free or not, and looks again when it gets there. So a War Miner nearly always queues
// at the nearest refinery, while a Chrono Miner teleports to any free refinery on its side of the
// map, then drives all the way back to the ore it came from.
//
// [General] ChronoHarvDetourDistance= (cells, default -1 = vanilla) limits that: a Chrono Miner
// takes a free refinery only if it is at most this much farther away than the nearest refinery.
// Otherwise it drives towards the nearest refinery and waits by it, as a War Miner does, and
// teleports in as soon as it is free. Driving while it waits costs nothing: it drives back from
// that refinery after unloading either way, and the teleport gets shorter.
//
// The key is read from rulesmd.ini and then from the map, so game options merged into the map can
// set it. A loaded saved game keeps the rulesmd.ini value only: the map is not read again, and
// the client replaces spawnmap.ini with a stub when loading a multiplayer save.
//
// This changes the simulation: everyone in a game that sets the key needs this build.
// Mission_Harvest reads the Teleporter flag at 0x73E6DE.
static_assert(offsetof(TechnoTypeClass, Teleporter) == 0xCD4);

namespace ChronoHarvDetour
{
	int DistanceInCells = -1;

	// Whether pThis may use pFree, the closest refinery that is free right now.
	bool Accept(UnitClass* pThis, BuildingClass* pFree)
	{
		if (!pFree)
			return false;

		if (DistanceInCells < 0 || !pThis->Type->Teleporter)
			return true;

		// The closest refinery, free or not: what vanilla moves next to when nothing suitable is free.
		++Unsorted::ScenarioInit;
		auto const pNearest = pThis->TryNearestDockBuilding(&pThis->Type->Dock, 0, 1);
		--Unsorted::ScenarioInit;

		if (!pNearest || pNearest == pFree)
			return true;

		return pThis->DistanceFrom(pFree) - pThis->DistanceFrom(pNearest) <= DistanceInCells * 256;
	}
}

DEFINE_HOOK(0x66FFF6, RulesClass_General_ChronoHarvDetourDistance, 0x6)
{
	GET(CCINIClass*, pINI, EDI);

	ChronoHarvDetour::DistanceInCells = pINI->ReadInteger("General", "ChronoHarvDetourDistance", ChronoHarvDetour::DistanceInCells);
	Debug::Log("ChronoHarvDetourDistance = %d\n", ChronoHarvDetour::DistanceInCells);

	return 0;
}

// A Chrono Miner on its way to a refinery stops and goes to the free one it finds, if it may.
DEFINE_HOOK(0x73EB4F, UnitClass_MissionHarvest_ChronoHarvDetour_OnTheWay, 0x6)
{
	enum { GoToFreeRefinery = 0x73EB55, KeepGoing = 0x73EB5A };

	GET(UnitClass*, pThis, EBP);
	GET(BuildingClass*, pFree, EAX);

	if (!ChronoHarvDetour::Accept(pThis, pFree))
		return KeepGoing;

	R->ECX(pThis);
	return GoToFreeRefinery;
}

// The refinery a full miner picks. Turning it down sends a Chrono Miner to the nearest one.
DEFINE_HOOK(0x73EB84, UnitClass_MissionHarvest_ChronoHarvDetour_Pick, 0xA)
{
	enum { Teleporter = 0x73EDC0, NotTeleporter = 0x73EB8E };

	GET(UnitClass*, pThis, EBP);
	GET(BuildingClass*, pFree, EAX);

	const bool isTeleporter = (R->EBX() & 0xFF) != 0;

	if (!isTeleporter)
	{
		R->ESI(pFree);
		return NotTeleporter;
	}

	R->ESI(ChronoHarvDetour::Accept(pThis, pFree) ? pFree : nullptr);
	return Teleporter;
}

// Within 3 cells of the nearest refinery a War Miner waits, but vanilla moves a Chrono Miner to a
// cell next to it again on every update. When the key is set, a Chrono Miner waits too.
DEFINE_HOOK(0x73ECD0, UnitClass_MissionHarvest_ChronoHarvDetour_Wait, 0x7)
{
	enum { MoveNextToRefinery = 0x73ECDF, Wait = 0x73EF77 };

	GET(int, distance, EAX);

	if (distance > 0x300)
		return MoveNextToRefinery;

	const bool isTeleporter = (R->EBX() & 0xFF) != 0;

	return isTeleporter && ChronoHarvDetour::DistanceInCells < 0 ? MoveNextToRefinery : Wait;
}
