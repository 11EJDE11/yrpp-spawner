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
#include <TechnoClass.h>

// Enemy Mirage Tanks disguised as trees show their veterancy insignia, giving them away.
// https://github.com/CnCNet/cncnet-yr-client-package/issues/777
//
// Phobos takes over the insignia drawing in TechnoClass::DrawExtras at 0x6F534E. In 0.4.0.2, when a
// disguised techno isn't clearly visible to the player, it swaps in the disguise's type and house only
// when the disguise is a TechnoType. A tree disguise (TerrainType) keeps the real unit's type and
// house, so with EnemyInsignia on the real veterancy is drawn over the tree.
//
// Fix, as Phobos 693339c6 ("Fix insignia display on units disguised as trees"): skip the insignia for
// a techno disguised as terrain that the player can't see through, unless the player is an observer or
// allied with the owner. This hook runs ahead of Phobos's at the same address (Syringe is given Ares,
// CnCNet-Spawner, Phobos in that order) and jumps past the drawing, so Phobos never draws it.
//
// Phobos also lets DisguiseBlinkingVisibility reveal the disguise. Its default, Owner, can't reach a
// house that isn't allied, and the CnCNet rules don't change it, so it isn't read here.
//
// Drawing only, nothing that is synced.
// TODO: Remove when Phobos Release is greater than 0.4.0.2, as that has the same fix.
DEFINE_HOOK(0x6F534E, TechnoClass_DrawExtras_MirageInsignia, 0x5)
{
	enum { SkipInsignia = 0x6F5388 };

	GET(TechnoClass*, pThis, EBP);

	if (!pThis->IsDisguised())
		return 0;

	const auto pDisguise = pThis->Disguise;
	if (!pDisguise || pDisguise->WhatAmI() != AbstractType::TerrainType)
		return 0;

	if (HouseClass::IsCurrentPlayerObserver())
		return 0;

	const auto pPlayer = HouseClass::CurrentPlayer;
	if (pThis->IsClearlyVisibleTo(pPlayer))
		return 0;

	const auto pOwner = pThis->Owner;
	if (pOwner && pOwner->IsAlliedWith(pPlayer))
		return 0;

	return SkipInsignia;
}
