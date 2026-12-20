/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  The fix in this file is based on Phobos (https://github.com/Phobos-developers/Phobos),
*  Copyright(C) Phobos developers, by NetsuNegi (Phobos PR #2080).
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
#include <LocomotionClass.h>
#include <FootClass.h>
#include <MapClass.h>

// A unit chronoshifted onto an occupied spot is moved to a free cell nearby. If MapClass::Nearby_Location
// finds none, it returns cell 0,0 and the unit was warped to the corner of the map. As Phobos develop
// (TeleportLocomotionClass_MakeRoom_GetMovement_CellFix and _DestFix). Changes synced simulation.
// TODO: Remove when the CnCNet YR client package ships Phobos 0.5 or later (in 0.5-alpha1 onwards), which has the same fix.

// TeleportLocomotionClass::MakeRoom takes the zone to search in from the cell the unit is leaving, so a
// shift to another landmass searched the wrong zone and found nothing. Use the destination cell (the
// coords argument) instead.
// Phobos reads the coords at STACK_OFFSET(0x5C, 0x4), but this function's frame is 0x38 bytes here
// (sub esp, 28h and four pushes; it reads the same argument as [esp+3Ch] at 0x71843A), so 0x5C would read
// the caller's stack. The argument is read where the function itself reads it.
DEFINE_HOOK(0x7184CE, TeleportLocomotionClass_MakeRoom_DestinationZone, 0x7)
{
	REF_STACK(const CoordStruct, coords, STACK_OFFSET(0x38, 0x4));

	R->Stack(STACK_OFFSET(0x38, -0x18), MapClass::Instance.GetCellAt(coords));
	return 0;
}

// If no free cell was found, leave the unit where it is.
DEFINE_HOOK(0x7185DA, TeleportLocomotionClass_MakeRoom_NoRoom, 0x6)
{
	enum { ReturnTrue = 0x71878F };

	GET(const CellStruct*, pCell, EAX);

	if (*pCell != CellStruct::Empty)
		return 0;

	GET(const LocomotionClass* const, pLoco, EBP);

	pLoco->LinkedTo->ChronoDestCoords = pLoco->LinkedTo->Location;
	return ReturnTrue;
}
