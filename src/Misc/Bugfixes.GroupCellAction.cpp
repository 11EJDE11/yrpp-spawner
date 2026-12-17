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
#include <ObjectClass.h>
#include <TechnoClass.h>

// A ground click does nothing for a whole group when the unit chosen to speak for it cannot act.
//
// For a click on a cell, the game asks one selected unit what the click means and uses that for
// the group (ScrollClass action at 0x69264D, radar at 0x653C88). The unit is picked at 0x5353D0:
// highest rank (armed and able to do damage beats armed, beats unarmed, beats can't move), and the
// one nearest the cell among equals. If that unit answers None, Mouse_Left_Release (0x4ABDE1) drops
// the click and no unit gets an order. A deployed Siege Chopper answers None: UnitClass::What_Action
// (0x7404B0) turns Move into None for a unit that is deployed, deploying or undeploying, and a
// deployed chopper ranks the same as one in the air. So with a mixed group the click only works
// when an airborne chopper is nearer the cursor. Phobos's immobile units (0x740709) answer None too.
//
// Fix: if the chosen unit answers None or No Move for the cell, ask the other selected units and
// use the answer of the nearest one that has a real action. Each unit then works out its own order
// as before (DisplayClass Active_Click_With, 0x4AE750), so deployed choppers stay put and the rest
// move. This only changes which cursor and click the local player gets, not the game.

namespace GroupCellAction
{
	using PickUnitFn = TechnoClass*(__fastcall*)(CellStruct const* pCell, ObjectClass const* pObject);
	PickUnitFn const PickUnit = reinterpret_cast<PickUnitFn>(0x5353D0);

	bool IsDead(Action action)
	{
		return action == Action::None || action == Action::NoMove;
	}

	Action Improve(Action action, CellStruct const* pCell, bool checkFog)
	{
		if (!IsDead(action) || !pCell)
			return action;

		auto const target = CellClass::Cell2Coord(*pCell);
		Action best = action;
		long long bestDistance = 0;
		bool found = false;

		for (auto const pObject : ObjectClass::CurrentObjects)
		{
			auto const pTechno = abstract_cast<TechnoClass*>(pObject);

			if (!pTechno)
				continue;

			auto const candidate = pTechno->MouseOverCell(pCell, checkFog, false);

			if (IsDead(candidate))
				continue;

			auto const coords = pTechno->GetCenterCoords();
			long long const dx = coords.X - target.X;
			long long const dy = coords.Y - target.Y;
			long long const distance = dx * dx + dy * dy;

			if (!found || distance < bestDistance)
			{
				found = true;
				best = candidate;
				bestDistance = distance;
			}
		}

		return best;
	}
}

// Tactical map: right after the chosen unit's What_Action(cell) returned.
DEFINE_HOOK(0x692669, ScrollClass_ChooseAction_GroupCellAction, 0x7)
{
	GET(Action const, action, EAX);
	GET(CellStruct const*, pCell, ESI);
	GET_STACK(int const, checkFog, 0x2C);

	R->EAX(GroupCellAction::Improve(action, pCell, checkFog != 0));
	return 0;
}

// Radar: replaces the cell branch, which picks the unit and asks it.
DEFINE_HOOK(0x653C88, RadarClass_Action_GroupCellAction, 0x6)
{
	enum { UseAction = 0x653CA3 }; // the action goes in ESI

	REF_STACK(CellStruct const, cell, 0x18);
	GET(int const, flag, EBP);

	Action action = Action::None;

	if (auto const pUnit = GroupCellAction::PickUnit(&cell, nullptr))
		action = pUnit->MouseOverCell(&cell, flag != 0, flag != 0);

	R->ESI(GroupCellAction::Improve(action, &cell, flag != 0));
	return UseAction;
}
