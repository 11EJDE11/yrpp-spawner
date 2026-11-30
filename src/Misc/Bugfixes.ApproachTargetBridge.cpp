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

#include <FootClass.h>

// A unit about to drive onto a bridge drops its attack target.
//
// FootClass::Approach_Target (0x4D5690) looks for a cell near the target that the unit can reach
// and fire from. Each candidate must be clear to move into from the unit's zone, which it reads
// from the cell the unit is heading into, with the unit's OnBridge byte as the deck/ground choice
// (0x4D63D0, and 0x4D669E for the neighbours it tries). When that cell is the first cell of a
// bridge, OnBridge is still false, so it reads the zone of the ground under the bridge - a river
// bed, say - and every candidate fails. The unit then gives up: it clears its target and moves to a
// nearby cell (0x4D69FB). An attack order is abandoned, and on a planned route the unit goes idle and
// skips to the next waypoint.
//
// The rest of the function asks ObjectClass::IsOnBridge - Is_Moving_Onto_Bridge, which answers for
// the cell being headed into - for the same lookup (0x4D6833, 0x4D69A8). Use it here too.
//
// This changes game logic, so every player needs it.
namespace ApproachTargetBridgeFix
{
	bool HeadingOntoBridge(FootClass* pThis)
	{
		return pThis->IsOnBridge(nullptr);
	}
}

// The candidate cell's Is_Clear_To_Move: the zone lookup's bridge flag (mov al, [ebx+8Ch]).
DEFINE_HOOK(0x4D63D0, FootClass_ApproachTarget_CandidateZoneBridge, 0x6)
{
	GET(FootClass* const, pThis, EBX);
	R->AL(ApproachTargetBridgeFix::HeadingOntoBridge(pThis));
	return 0x4D63D6;
}

// The same for the neighbouring cells tried when the candidate is not clear.
DEFINE_HOOK(0x4D669E, FootClass_ApproachTarget_NeighbourZoneBridge, 0x6)
{
	GET(FootClass* const, pThis, EBX);
	R->AL(ApproachTargetBridgeFix::HeadingOntoBridge(pThis));
	return 0x4D66A4;
}
