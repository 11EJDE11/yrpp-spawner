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
#include <SpawnManagerClass.h>
#include <TechnoClass.h>

// A Dreadnought or V3 fires at a target far out of its range.
//
// The launcher does not fire itself: it hands its target to its spawn manager, whose update
// (SpawnManagerClass::AI, 0x6B7230) checks the range once, then launches each missile as soon as the
// launcher stands still. A launcher that is still moving when it hands over the target can be ordered away
// before that. The order clears its own target but not the manager's (TechnoClass::Assign_Target,
// 0x6FCDB0, only clears the next one), so the missiles wait and are launched wherever it stops next, at
// wherever the target is by then. In ladder game 1192069 a Dreadnought did so 26 seconds later. The same
// happens if the target moves away while the launcher is moving.
//
// Fix: check the range again before the first missile of a salvo, and drop the target if it is out of
// range. The launcher keeps its own target, if it has one, and moves back into range as usual. Changes
// synced simulation: everyone needs this build, and replays recorded with an older build where this
// happened will not play back the same.
DEFINE_HOOK(0x6B735C, SpawnManagerClass_AI_CheckRangeBeforeLaunch, 0x5)
{
	enum { NextNode = 0x6B795A };

	GET(SpawnManagerClass*, pThis, ESI);
	GET(const int, index, EBX);

	const auto pOwner = pThis->Owner;

	if (!pOwner || !pThis->SpawnedNodes[index]->IsSpawnMissile)
		return 0;

	// The rest of a salvo goes with its first missile.
	for (const auto pNode : pThis->SpawnedNodes)
	{
		if (pNode->Status == SpawnNodeStatus::Preparing)
			return 0;
	}

	// The game launches at the next target if there is one (0x6B759B).
	const auto pTarget = pThis->NewTarget ? pThis->NewTarget : pThis->Target;

	if (pOwner->IsCloseEnoughToAttack(pTarget))
		return 0;

	pThis->ResetTarget();

	return NextNode;
}
