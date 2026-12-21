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
#include <HouseClass.h>
#include <SlaveManagerClass.h>
#include <TechnoClass.h>
#include <UnitClass.h>

#include <cstddef>

// A destroyed Slave Miner's slaves go to the Civilian house although the game knows who
// destroyed it.
//
// SlaveManagerClass::Free_Slaves(attacker, new owner) (0x6B0AE0) gives the slaves to the
// attacker's house, else to the new owner, else to the first Civilian-side house. Three callers
// leave both out when the game does know who is responsible:
//
// 1. TechnoClass::Take_Damage frees a dying master's slaves with (the attacking unit, no new owner)
//    (0x702065), although it is also told the house the damage came from (its last argument). With
//    no attacking unit - a shell still in the air after its tank died, a warhead set off with no
//    unit behind it - the slaves go to Civilian. Ladder game 1192052 (frame 20464).
// 2. A unit a Magnetron lets fall lands in JumpjetLocomotionClass::Process_Crash (0x54CA90). When
//    the first object in the landing cell is infantry, the game squashes it - and the loop goes on
//    through every object in the cell and removes them all, buildings included (0x54CCE1-0x54CD78),
//    with no damage. The kill is credited to the Magnetron, else the house that chronoshifted the
//    falling unit, else the falling unit. Ladder game 1190024 (frame 20751) lost a deployed Slave
//    Miner this way.
// 3. A Slave Miner the Magnetron itself drops is hurt by the fall and then removed by its landing
//    handler (0x746100, removal at 0x746381), with the kill credited to the Magnetron, else the
//    house that chronoshifted it. Ladder game 1192099 (frame 13165).
//
// In 2 and 3 the slaves are only freed later, from TechnoClass's destructor, with no attacker.
//
// Fix: 1 passes the house the damage came from as the new owner when there is no attacking unit;
// 2 and 3 free the slaves to whoever the game credits with the kill just before the removal. The
// removals themselves are left as they are.
//
// This changes what the game does, so every player needs it.

static_assert(offsetof(TechnoClass, BeingManipulatedBy) == 0x428);
static_assert(offsetof(TechnoClass, ChronoWarpedByHouse) == 0x42C);

namespace
{
	void FreeSlavesBeforeRemoval(ObjectClass* pVictim, TechnoClass* pKiller, HouseClass* pKillerHouse)
	{
		auto* const pTechno = abstract_cast<TechnoClass*>(pVictim);
		if (pTechno && pTechno->SlaveManager && pTechno->SlaveManager->Owner)
			pTechno->SlaveManager->Killed(pKiller, pKillerHouse);
	}
}

// 1: ESI the dying master (its slave manager is set); the stack holds Take_Damage's arguments.
DEFINE_HOOK(0x70205C, TechnoClass_TakeDamage_FreedSlavesOwner, 0xE)
{
	enum { SlavesFreed = 0x70206A };

	GET(TechnoClass* const, pThis, ESI);
	GET_STACK(TechnoClass* const, pAttacker, 0xD4);
	GET_STACK(HouseClass* const, pAttackerHouse, 0xE0);

	pThis->SlaveManager->Killed(pAttacker, pAttacker ? nullptr : pAttackerHouse);

	return SlavesFreed;
}

// 2: ESI the object about to be removed from the landing cell, EDI the falling unit's locomotor.
DEFINE_HOOK(0x54CD55, JumpjetLocomotionClass_ProcessCrash_FreedSlavesOwner, 0x5)
{
	GET(ObjectClass* const, pVictim, ESI);
	GET(DWORD const, pLocomotor, EDI);

	auto* const pFalling = *reinterpret_cast<TechnoClass**>(pLocomotor + 0xC);
	TechnoClass* pKiller = pFalling->BeingManipulatedBy;
	HouseClass* pKillerHouse = nullptr;
	if (!pKiller)
	{
		pKillerHouse = pFalling->ChronoWarpedByHouse;
		if (!pKillerHouse)
			pKiller = pFalling;
	}

	FreeSlavesBeforeRemoval(pVictim, pKiller, pKillerHouse);
	return 0;
}

// 3: ESI the dropped unit, about to be removed (mov edx,[esi]; mov ecx,esi; call [edx+0F8h]).
DEFINE_HOOK(0x74637D, UnitClass_FallingLanded_FreedSlavesOwner, 0xA)
{
	enum { Removed = 0x746387 };

	GET(UnitClass* const, pThis, ESI);

	TechnoClass* const pKiller = pThis->BeingManipulatedBy;
	FreeSlavesBeforeRemoval(pThis, pKiller, pKiller ? nullptr : pThis->ChronoWarpedByHouse);

	// The same virtual call the game makes here (slot 0xF8).
	using RemoveFn = void(__thiscall*)(UnitClass*);
	(*reinterpret_cast<RemoveFn**>(pThis))[0xF8 / 4](pThis);
	return Removed;
}
