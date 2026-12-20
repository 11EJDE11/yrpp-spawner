/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  The fix in this file is copied from Phobos (https://github.com/Phobos-developers/Phobos),
*  Copyright(C) Phobos developers, by CnCRAZER (Phobos PR #2149).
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
#include <FlyLocomotionClass.h>
#include <JumpjetLocomotionClass.h>
#include <FootClass.h>
#include <MapClass.h>

// An aircraft or jumpjet shot down outside the playable map never finishes crashing: the locomotors do
// not move units outside it, so the unit never reaches the ground and its death (death weapon, removal)
// never runs. The wreck stays owned, keeps its airfield dock and counts towards unit limits. Treat being
// off the map as touching the ground. As Phobos develop's *_CrashDescent_OffMap hooks; its rocket version
// is left out, as Phobos disabled it for stopping missiles that cruise outside the map.
// Changes synced simulation.
// TODO: Remove when the CnCNet YR client package ships Phobos 0.5 or later (in 0.5-alpha1 onwards), which has the same fix.

// FlyLocomotionClass::Process, the height check after the crash descent. Healthy aircraft that are not
// moving get here too, so only crashing ones go to the ground-touch cleanup.
DEFINE_HOOK(0x4CD797, FlyLocomotionClass_Process_CrashOffMap, 0x5)
{
	enum { GroundTouchCleanup = 0x4CD7AA };

	GET(FlyLocomotionClass*, pThis, ESI);

	const auto pLinkedTo = pThis->LinkedTo;

	if (pLinkedTo->IsCrashing && !MapClass::Instance.IsWithinUsableArea(pLinkedTo->GetCoords()))
		return GroundTouchCleanup;

	return 0;
}

// JumpjetLocomotionClass::Process, the height check before the IsCrashing test. Off the map, go straight
// to that test; a unit that is not crashing leaves there exactly as it would have.
DEFINE_HOOK(0x54CC16, JumpjetLocomotionClass_Process_CrashOffMap, 0x8)
{
	enum { IsCrashingCheck = 0x54CC36 };

	GET(JumpjetLocomotionClass*, pThis, EDI);

	if (MapClass::Instance.IsWithinUsableArea(pThis->LinkedTo->GetCoords()))
		return 0;

	// The overwritten `mov byte ptr [esp+11h], 0` clears the "fell on something" flag the crash path reads.
	REF_STACK(BYTE, fellOnSomething, STACK_OFFSET(0x34, -0x23));
	fellOnSomething = 0;

	return IsCrashingCheck;
}
