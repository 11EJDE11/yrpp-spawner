/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  The fix in this file is copied from Phobos (https://github.com/Phobos-developers/Phobos),
*  Copyright(C) Phobos developers, by NetsuNegi with Noble_Fish (Phobos PR #2140).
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
#include <TechnoTypeClass.h>

// Ares 3.0p1 (FootClass_SetLocation_Parasite, 0x4DB87E) moves a unit's parasite (Terror Drone, Giant
// Squid) to the victim's location every time the victim's location is set, without checking that the
// parasite is in limbo. A parasite that is on the map then gets moved without being lifted and put down,
// which Phobos notes is very likely to crash. As Phobos develop's FootClass_SetLocation_Extra: move the
// parasite only while it is in limbo, redo the overwritten OpenTopped passenger update, and skip the Ares
// hook. Changes synced simulation.
// TODO: Remove when the CnCNet YR client package ships Phobos 0.5 or later (in 0.5-alpha1 onwards), which has the same fix.
DEFINE_HOOK(0x4DB874, FootClass_SetLocation_LimboParasiteOnly, 0xA)
{
	enum { SkipAresParasite = 0x4DB88F };

	GET(FootClass*, pThis, ESI);

	const auto pParasite = pThis->ParasiteEatingMe;

	if (pParasite && pParasite->InLimbo)
		pParasite->SetLocation(pThis->Location);

	if (pThis->GetTechnoType()->OpenTopped)
		pThis->UpdatePassengerCoords();

	return SkipAresParasite;
}
