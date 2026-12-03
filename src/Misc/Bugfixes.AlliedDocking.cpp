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

#include <CnCNetYR/Ra2Mode.h>
#include <Utilities/Macro.h>
#include <BuildingClass.h>
#include <HouseClass.h>
#include <UnitClass.h>

// Armed units docking at an ally's building.
//
// UnitClass::What_Action (0x73FD50) turns Select over an allied building into Enter when the
// building answers RADIO_CAN_LOAD (Phobos does this at 0x740134). The building's answer
// (BuildingClass::Receive_Message, 0x43C305) accepts any ally. But the Select comes from
// TechnoClass::What_Action (0x6FFEC0), which returns Select over an object owned by someone else
// only when the unit has no weapon (0x70059B). An armed unit gets None there, and UnitClass turns
// that into NoMove, the blocked cursor. So the unarmed Chrono Miner can unload at a teammate's
// refinery, and the armed War Miner can't, though nothing else in the docking or unloading checks
// the weapon. The same check stopped armed RA2 units using an allied service depot.
//
// Fix: put back Select for these buildings, and let UnitClass and Phobos check docking and pick
// Enter or Repair as they do for unarmed units.
//
// The money from ore unloaded at an ally's refinery goes to the refinery's owner (0x73E3D3), as it
// does for the Chrono Miner.
//
// Only the clicking machine runs this, before the order is sent, and the order carries the
// building, so it cannot desync, whatever build the other players have.
namespace AlliedDocking
{
	bool CanDock(UnitClass* pUnit, BuildingClass* pBuilding)
	{
		const auto pUnitType = pUnit->Type;
		const auto pBuildingType = pBuilding->Type;

		// The same pairs BuildingClass::Receive_Message accepts for RADIO_CAN_LOAD.
		if ((pUnitType->Harvester && pBuildingType->DockUnload) || (pUnitType->Weeder && pBuildingType->Weeder))
			return true;

		return pBuildingType->UnitRepair && Ra2Mode::IsEnabled();
	}
}

DEFINE_HOOK(0x73FD67, UnitClass_WhatAction_AllowAlliedDocking, 0x5)
{
	GET(Action, action, EAX);
	GET(UnitClass*, pThis, ESI);
	GET(ObjectClass*, pTargetObject, EDI);

	if (action != Action::None)
		return 0;

	const auto pBuilding = abstract_cast<BuildingClass*>(pTargetObject);
	if (!pBuilding || !AlliedDocking::CanDock(pThis, pBuilding))
		return 0;

	const auto pUnitOwner = pThis->Owner;
	const auto pBuildingOwner = pBuilding->Owner;
	const bool isPlayerControlled = pUnitOwner && pUnitOwner->IsControlledByCurrentPlayer();
	const bool isAlliedBuilding = pUnitOwner && pBuildingOwner && pUnitOwner != pBuildingOwner && pBuildingOwner->IsAlliedWith(pThis);
	if (!isPlayerControlled || !isAlliedBuilding)
		return 0;

	// Keep the base function's other selection rules, which follow its owner check.
	const bool isPlayerOwnedLoaner = pThis->IsALoaner && pThis->IsOwnedByCurrentPlayer;
	const bool canSelectBuilding = pBuilding->CanBeSelected() && !pBuilding->IsSelected && !pBuilding->IsBeingWarpedOut();
	if (!isPlayerOwnedLoaner && canSelectBuilding)
		R->EAX(Action::Select);

	return 0;
}
