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

// An AI without an enemy never finding one, or picking one by house order instead of distance.
//
// While EnemyHouseIndex is -1, HouseClass::Expert_AI (0x4FD500) looks for the closest house and adds
// one point of anger at it with UpdateAngerNodes (0x504790), which then picks the enemy. Two mistakes
// in the loop at 0x4FD601:
//
// - Allies are not skipped. UpdateAngerNodes ignores them, so when the loop settles on an ally the AI
//   is left without an enemy, and settles on the same ally at the next try.
// - The distance is measured from the AI's base to the AI's base. It is always zero, so the first house
//   in the array is taken, wherever it is.
//
// Defeated and passive houses are already skipped by the game.
//
// Based on the Phobos fixes by TaranDahl (Phobos PR #1510), at the same addresses and sizes so that both
// DLLs can be loaded. EBX is the AI house, ESI the house looked at, EBP the closest one so far.
//
// This changes which enemy an AI picks, so all players in a game need it to stay in sync.

// The alliance is checked one way, as UpdateAngerNodes does.
DEFINE_HOOK(0x4FD616, HouseClass_ExpertAI_SkipAllies, 0x9)
{
	enum { SkipHouse = 0x4FD6FE };
	GET(HouseClass* const, pThis, EBX);
	GET(HouseClass* const, pTarget, ESI);

	return pThis->IsAlliedWith(pTarget) ? SkipHouse : 0;
}

DEFINE_HOOK(0x4FD635, HouseClass_ExpertAI_MeasureToTarget, 0x5)
{
	enum { SkipHouse = 0x4FD6FE, UseCell = 0x4FD657 };
	GET(HouseClass* const, pTarget, ESI);

	const CellStruct cell = pTarget->GetBaseCenter();

	// A house that has lost all its buildings but still has units has no base cell. The game would
	// measure to the map's origin, which can be closer than a real base. Take such a house only when
	// there is no other: the best distance stays untouched, so any house with a base replaces it.
	if (cell == CellStruct::Empty)
	{
		GET(HouseClass* const, pClosest, EBP);
		if (!pClosest)
			R->EBP(pTarget);

		return SkipHouse;
	}

	R->EAX(*reinterpret_cast<const int*>(&cell));
	return UseCell;
}
