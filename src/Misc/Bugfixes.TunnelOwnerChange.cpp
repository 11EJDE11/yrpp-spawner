/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  The fix in this file is copied from Phobos (https://github.com/Phobos-developers/Phobos),
*  Copyright(C) Phobos developers, by NetsuNegi (Phobos PR #2238).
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
#include <FootClass.h>

// TechnoClass::SetOwningHouse takes an object off the map and puts it back unless it is in limbo. A unit
// travelling through a tunnel (tube) is not in limbo but is not on the map either, so a change of owner
// there (mind control ending, Psychic Dominator) did the map bookkeeping on an unplaced unit, which then
// got stuck. Treat a unit in a tube as in limbo at both checks. As Phobos develop's
// TechnoClass_SetOwningHouse_TunnelFix. Changes synced simulation.
// TODO: Remove when the CnCNet YR client package ships Phobos 0.5 or later (in 0.5-alpha1 onwards), which has the same fix.
DEFINE_HOOK_AGAIN(0x701681, TechnoClass_SetOwningHouse_InTube, 0x6)
DEFINE_HOOK(0x701664, TechnoClass_SetOwningHouse_InTube, 0x6)
{
	GET(TechnoClass*, pThis, ESI);

	bool inLimbo = pThis->InLimbo;

	if (!inLimbo)
	{
		if (const auto pFoot = abstract_cast<FootClass*>(pThis))
			inLimbo = pFoot->TubeIndex != -1;
	}

	R->AL(inLimbo);
	return R->Origin() + 0x6;
}
