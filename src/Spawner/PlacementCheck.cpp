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

// Reject a blocked building placement on the click instead of after a network round trip.
//
// When the player clicks to place a building, DisplayClass::Mouse_Left_Release (0x4AB9B0) only
// checks base adjacency and the shroud locally. It never checks that the foundation cells are
// clear (units, trees, slopes, water, other buildings), so for a blocked spot it still sends a PLACE
// event and leaves placement mode. The building is refused only when that event executes MaxAhead
// frames later (HouseClass::Place_Object -> Unlimbo -> Can_Enter_Cell -> Legal_Placement fails,
// 0x4FB35F), which then says "Cannot deploy here" and puts the placement cursor back.
//
// This runs the same Legal_Placement test the game runs at execution, at the click, and takes the
// stock local rejection (0x4ABC76) when it fails. It only touches local interface state and sends no
// event, so it cannot desync. A spot that is blocked locally but clears before the order would have
// executed is now refused; a spot that is clear locally still goes through the original path.

#include <Helpers/Macro.h>
#include <Unsorted.h>
#include <DisplayClass.h>
#include <BuildingClass.h>
#include <BuildingTypeClass.h>
#include <HouseClass.h>
#include <Utilities/Debug.h>

// Mouse_Left_Release, after the adjacency and shroud flags passed and before the PLACE event is built.
// EBP = DisplayClass, EBX = clicked cell.
DEFINE_HOOK(0x4ABAC0, DisplayClass_MouseLeftRelease_PlacementCheck, 0x6)
{
	enum { RejectLocally = 0x4ABC76 };

	GET(DisplayClass* const, pDisplay, EBP);
	GET(CellStruct* const, pClickCell, EBX);

	auto const pBuilding = abstract_cast<BuildingClass*>(pDisplay->CurrentBuilding);
	if (!pBuilding || !pBuilding->Type || !pBuilding->Owner)
		return 0;

	auto const pType = pBuilding->Type;

	// Upgrades go onto an existing building; the click already checked them with Can_Upgrade.
	if (pType->PowersUpBuilding[0])
		return 0;

	// The cell the PLACE event would carry (0x4ABAF5).
	CellStruct cell = *pClickCell + pDisplay->CurrentFoundation_TopLeftOffset;

	if (pType->CanPlaceHere(&cell, pBuilding->Owner))
	{
		Debug::Log("[PlacementCheck] frame %d: %s at (%d,%d) clear, sending PLACE\n",
			Unsorted::CurrentFrame, pType->ID, cell.X, cell.Y);
		return 0;
	}

	Debug::Log("[PlacementCheck] frame %d: %s at (%d,%d) blocked, refused on the click (no PLACE sent)\n",
		Unsorted::CurrentFrame, pType->ID, cell.X, cell.Y);
	return RejectLocally;
}

// Place_Object's "cannot deploy here" branch, reached when a PLACE event executes and the building
// cannot be placed. EBP = placing house. Logged for the local player only, so a test can tell
// whether any blocked placement still goes over the network.
DEFINE_HOOK(0x4FB35F, HouseClass_PlaceObject_PlacementFailedLog, 0x5)
{
	GET(HouseClass* const, pHouse, EBP);

	if (pHouse == HouseClass::CurrentPlayer)
	{
		Debug::Log("[PlacementCheck] frame %d: a PLACE event executed and was refused (Cannot deploy here after the network delay)\n",
			Unsorted::CurrentFrame);
	}

	return 0;
}
