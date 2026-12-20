/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  The fix in this file is based on Phobos (https://github.com/Phobos-developers/Phobos),
*  Copyright(C) Phobos developers, by TaranDahl with Noble_Fish (Phobos PR #2311).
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
#include <EventClass.h>
#include <FootClass.h>
#include <TechnoTypeClass.h>

// Carrier and destroyer spawns (Hornet, Osprey) and Slave Miner slaves can be selected, and while the
// cursor refuses most orders, keyboard and sidebar commands still reached them: stop, scatter, deploy,
// mission orders, power and sell. The owner could pull spawns off their target or stop slaves working.
// Ignore those events for spawned units, enslaved units and berserk units. As Phobos develop's
// EventClass_RespondToEvent_CheckControllability with TechnoExt::CanReceiveEvent; its owner test is left
// out, as it compares a unit's house with itself. Changes synced simulation.
// TODO: Remove when the CnCNet YR client package ships Phobos 0.5 or later (in 0.5-alpha1 onwards), which has the same fix.
DEFINE_HOOK_AGAIN(0x4C6D4D, EventClass_Execute_CheckControllability, 0x8) // PowerOff
DEFINE_HOOK_AGAIN(0x4C71CA, EventClass_Execute_CheckControllability, 0x8) // MegaMission, MegaMission_F
DEFINE_HOOK_AGAIN(0x4C74CB, EventClass_Execute_CheckControllability, 0x8) // Idle
DEFINE_HOOK_AGAIN(0x4C7859, EventClass_Execute_CheckControllability, 0x8) // Scatter
DEFINE_HOOK_AGAIN(0x4C76BC, EventClass_Execute_CheckControllability, 0x8) // Deploy
DEFINE_HOOK_AGAIN(0x4C6F12, EventClass_Execute_CheckControllability, 0x8) // Sell
DEFINE_HOOK(0x4C6CF0, EventClass_Execute_CheckControllability, 0x8) // PowerOn
{
	enum { SkipEvent = 0x4C6D42 };

	GET(EventClass* const, pThis, ESI);

	const auto pTechno = pThis->MegaMission.Whom.As_Techno();

	if (!pTechno)
		return SkipEvent;

	if (pTechno->Berzerk || pTechno->SlaveOwner || pTechno->GetTechnoType()->Spawned)
		return SkipEvent;

	return 0;
}
