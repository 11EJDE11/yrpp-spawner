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
#include <UnitClass.h>

// A vehicle blows itself up when a friendly unit walks at it as it stops.
//
// When a vehicle finishes moving into a cell and has stopped, UnitClass::Per_Cell_Process asks
// Can_Enter_Cell about the cell it is standing in (0x73AE7E). A "no" (MOVE_NO) there means the
// vehicle is somewhere it cannot be, and unless it is on a bridge, sinking or entering something,
// the game blows it up: an explosion and Take_Damage with its full strength, C4Warhead and no
// attacker (0x73AEC1-0x73AFB0).
//
// UnitClass::Can_Enter_Cell also answers "no" for a head-on meeting (0x73F8E0-0x73FA26): an
// allied unit in the cell that is moving, faces the opposite way, is within 511 leptons and lies
// ahead. That rule is meant for choosing a path. In the stopped-vehicle check it kills the vehicle
// whenever a friendly infantryman in its cell walks straight at it. A Slave Miner's slaves do that
// all the time, so it is the usual victim; with no attacker its slaves then go to the Civilian
// house. Ladder game 1191914 (frame 17035) lost LocalGod's Slave Miner this way at full health.
//
// Fix: in the stopped-vehicle check only, a "no" is asked again with the head-on rule left out,
// and the vehicle is blown up only if the answer is still "no". Paths are chosen as before.
//
// This changes what the game does, so every player needs it.

namespace
{
	bool AskingWithoutHeadOn = false;
}

// The stopped-vehicle check: EBP the vehicle, ESI its cell, EAX Can_Enter_Cell's answer.
DEFINE_HOOK(0x73AE84, UnitClass_PerCellProcess_StuckCheckHeadOn, 0x9)
{
	enum { Stuck = 0x73AE8D, NotStuck = 0x73AFD4 };

	GET(UnitClass* const, pThis, EBP);
	GET(CellClass* const, pCell, ESI);
	GET(Move const, result, EAX);

	if (result != Move::No)
		return NotStuck;

	AskingWithoutHeadOn = true;
	const Move withoutHeadOn = pThis->IsCellOccupied(pCell, static_cast<FacingType>(-1), -1, nullptr, true);
	AskingWithoutHeadOn = false;

	return withoutHeadOn == Move::No ? Stuck : NotStuck;
}

// The head-on rule in UnitClass::Can_Enter_Cell, reached for an allied unit that is moving.
DEFINE_HOOK(0x73F8E0, UnitClass_CanEnterCell_StuckCheckHeadOn, 0xA)
{
	enum { SkipHeadOn = 0x73FA2C };

	return AskingWithoutHeadOn ? SkipHeadOn : 0;
}
