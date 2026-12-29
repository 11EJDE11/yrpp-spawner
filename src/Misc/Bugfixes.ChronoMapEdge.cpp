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
#include <CellClass.h>
#include <FootClass.h>
#include <GadgetClass.h>
#include <LocomotionClass.h>
#include <MapClass.h>
#include <SuperWeaponTypeClass.h>
#include <TechnoTypeClass.h>

// Tanks sent to the edge of the map by a Chronosphere are not fired at, and some ignore their orders.
//
// The Chronosphere puts each unit at the target plus the unit's place in the group, and nothing checks that
// the cell is in the playable area (the map's LocalSize). The ground around that area is real, so a unit can
// stand there, but on arrival the teleport locomotor clears its IsInPlayfield (0x719A99), and only driving
// into the playable area sets it again. Until then nothing targets the unit by itself
// (TechnoClass::Evaluate_Object, 0x6F7DF1), and it will not fire from where it stands
// (FootClass::Approach_Target, 0x4D5A32).
//
// Fix, in two parts:
// - When a unit is about to land outside the playable area, land it on the nearest free cell inside.
//   Changes synced simulation: everyone needs this build, and replays recorded with an older build where this
//   happened will not play back the same.
// - Show the "can't move there" cursor when the target itself is outside the playable area, as for a move
//   order, and ignore the click. This is only the local player's cursor and click, nothing synced.
namespace ChronoMapEdge
{
	// Rings of cells searched around the landing cell. If there is no free cell this near, the unit lands
	// where it would have.
	constexpr int MaxRing = 16;

	// Walls count as blocked, also for units that can shoot them down. TeleportLocomotionClass::MakeRoom
	// (0x718505) does the same when it looks for a free cell.
	MovementZone GetLandingZone(const TechnoTypeClass* pType)
	{
		switch (pType->MovementZone)
		{
		case MovementZone::Destroyer:
		case MovementZone::InfantryDestroyer:
			return MovementZone::Normal;
		case MovementZone::AmphibiousDestroyer:
			return MovementZone::Amphibious;
		default:
			return pType->MovementZone;
		}
	}

	// The units of a group are all moved in the same frame and none of them is in its new cell yet, and
	// arriving on top of another unit kills it.
	bool IsTakenByOtherShift(const FootClass* pFoot, const CellStruct& cell)
	{
		for (const auto pOther : FootClass::Array)
		{
			if (pOther != pFoot
				&& (pOther->IsImmobilized || pOther->WarpingOut)
				&& CellClass::Coord2Cell(pOther->ChronoDestCoords) == cell)
			{
				return true;
			}
		}

		return false;
	}

	bool FindCell(const FootClass* pFoot, const CellStruct& landing, CellStruct& result)
	{
		const auto pType = pFoot->GetTechnoType();
		const auto speedType = pType->SpeedType;
		const auto movementZone = GetLandingZone(pType);
		const auto pLandingCell = MapClass::Instance.GetCellAt(landing);

		// A unit sent onto ground it cannot stand on is destroyed. That stays so.
		if (!pLandingCell->IsClearToMove(speedType, true, true, -1, movementZone, -1, false))
			return false;

		const bool onWater = pLandingCell->LandType == LandType::Water;
		int bestDistance = INT_MAX;

		// Every cell of a ring is at least the ring's number away, so stop once no ring can be nearer.
		for (int ring = 1; ring <= MaxRing && ring * ring < bestDistance; ++ring)
		{
			for (int dy = -ring; dy <= ring; ++dy)
			{
				const bool wholeRow = dy == -ring || dy == ring;

				for (int dx = -ring; dx <= ring; dx += wholeRow ? 1 : 2 * ring)
				{
					const int distance = dx * dx + dy * dy;
					if (distance >= bestDistance)
						continue;

					const CellStruct cell { static_cast<short>(landing.X + dx), static_cast<short>(landing.Y + dy) };
					const auto pCell = MapClass::Instance.TryGetCellAt(cell);

					if (!pCell || !MapClass::Instance.IsWithinUsableArea(cell, true))
						continue;

					// A unit that is driving away is still in its cell, but the cell no longer counts as
					// occupied. Landing there would crush it, so ask for an empty cell as well.
					if (pCell->FirstObject || pCell->ContainsBridge()
						|| (pCell->LandType == LandType::Water) != onWater
						|| !pCell->IsClearToMove(speedType, false, false, -1, movementZone, -1, false)
						|| IsTakenByOtherShift(pFoot, cell))
					{
						continue;
					}

					bestDistance = distance;
					result = cell;
				}
			}
		}

		return bestDistance != INT_MAX;
	}

	// Whether the player is choosing where a Chronosphere sends its units, and this cell is not allowed.
	// Choosing the units (SuperWeaponType::ChronoSphere) is allowed everywhere, so that units which are
	// outside the playable area can still be fetched.
	bool IsBlockedTarget(const CellStruct& cell)
	{
		const auto pType = SuperWeaponTypeClass::Array.GetItemOrDefault(Unsorted::CurrentSWType);

		return pType && pType->Type == SuperWeaponType::ChronoWarp
			&& !MapClass::Instance.IsWithinUsableArea(cell, true);
	}
}

// Start of TeleportLocomotionClass::MakeRoom, which clears the landing cell or looks for another one. Only a
// Chronosphere shift gets here. Ares replaces the part from 0x718275 and reads the same coords argument.
DEFINE_HOOK(0x718260, TeleportLocomotionClass_MakeRoom_StayInPlayfield, 0x7)
{
	GET(const LocomotionClass* const, pLoco, ECX);
	REF_STACK(CoordStruct, coords, STACK_OFFSET(0x0, 0x4));
	GET_STACK(const bool, isArriving, STACK_OFFSET(0x0, 0x10));

	// The second call for a unit only takes over the cell that the first one settled on.
	if (isArriving)
		return 0;

	const auto pFoot = pLoco->LinkedTo;
	const auto landing = CellClass::Coord2Cell(coords);
	CellStruct cell;

	if (MapClass::Instance.IsWithinUsableArea(landing, true) || !ChronoMapEdge::FindCell(pFoot, landing, cell))
		return 0;

	// Keep the place within the cell. The height is worked out again on arrival (0x7186D9).
	coords.X += (cell.X - landing.X) * Unsorted::LeptonsPerCell;
	coords.Y += (cell.Y - landing.Y) * Unsorted::LeptonsPerCell;
	coords.Z = MapClass::Instance.GetCellFloorHeight(coords);
	pFoot->ChronoDestCoords = coords;

	return 0;
}

// The next two hooks choose the action for the cell under the mouse, before Ares does so for the super weapon
// (0x6CEF84 and 0x653B3A). A click with Action::NoMove does nothing (0x4ABEE1), so the Chronosphere stays
// selected and the player can click somewhere else.

// ScrollClass::DecideAction, for the main view.
DEFINE_HOOK(0x692B06, ScrollClass_DecideAction_ChronoMapEdge, 0x5)
{
	enum { ActionChosen = 0x692B28 };

	GET(const CellStruct* const, pCell, EBP);
	REF_STACK(Action, action, STACK_OFFSET(0x20, -0x10));

	if (!ChronoMapEdge::IsBlockedTarget(*pCell))
		return 0;

	action = Action::NoMove;

	return ActionChosen;
}

// RadarClass::RTacticalClass::Action, for the minimap.
DEFINE_HOOK(0x653B10, RadarClass_RTacticalClass_Action_ChronoMapEdge, 0x8)
{
	enum { ActionChosen = 0x653CA3 };

	REF_STACK(const CellStruct, cell, STACK_OFFSET(0x54, -0x3C));
	REF_STACK(bool, isShrouded, STACK_OFFSET(0x54, -0x34));
	GET_STACK(const int, flags, STACK_OFFSET(0x54, 0x4));

	// A right click cancels the super weapon, as usual.
	constexpr int rightClick = static_cast<int>(GadgetFlag::RightPress) | static_cast<int>(GadgetFlag::RightRelease);

	if ((flags & rightClick) || !ChronoMapEdge::IsBlockedTarget(cell))
		return 0;

	isShrouded = false;
	R->ESI(Action::NoMove);

	return ActionChosen;
}

// DisplayClass::Mouse_Left_Up sets the cursor for the action. Under the shroud it shows Action::NoMove as the
// move cursor if a unit is selected (MoveToShroud), because a unit may be sent there. A Chronosphere may not.
DEFINE_HOOK(0x4AAE90, DisplayClass_MouseLeftUp_ChronoMapEdge, 0x8)
{
	GET_STACK(const CellStruct* const, pCell, STACK_OFFSET(0x0, 0x4));
	REF_STACK(bool, isShrouded, STACK_OFFSET(0x0, 0x8));
	GET_STACK(const Action, action, STACK_OFFSET(0x0, 0x10));

	if (action == Action::NoMove && ChronoMapEdge::IsBlockedTarget(*pCell))
		isShrouded = false;

	return 0;
}
