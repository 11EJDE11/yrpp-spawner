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
#include <BuildingClass.h>
#include <FootClass.h>

// Overflow units come out of the war factory closest to the primary one.
//
// When a vehicle is ready while the primary war factory is still unloading the last one, the
// game hands it to another war factory (BuildingClass::Exit_Object, loop at 0x4444B3-0x44450D).
// It walks House->Buildings in order and takes the first eligible factory: idle (Guard), no
// Factory attached, and the same type (vanilla) or a type that can build the unit (Ares replaces
// the test at 0x4444E2; Phobos also sends a factory under construction here at 0x4444A0). Buildings
// join the list when built or captured, so the overflow went to the oldest idle war factory, which
// can be anywhere on the map.
//
// Fix: keep whatever test the game or Ares makes, but when a factory passes it, note it and go on
// with the loop. At the end of the loop, hand the unit to the noted factory closest to the primary.
// Ties go to the earlier one in the list, as before. The distance is integer, so every client picks
// the same factory.
//
// This changes what the game does, so every player needs it.

namespace ClosestOverflowFactory
{
	BuildingClass* Primary = nullptr;
	BuildingClass* Best = nullptr;
	long long BestDistance = 0;

	void Reset()
	{
		Primary = nullptr;
		Best = nullptr;
		BestDistance = 0;
	}

	long long DistanceSquared(const CoordStruct& a, const CoordStruct& b)
	{
		const long long dx = a.X - b.X;
		const long long dy = a.Y - b.Y;
		return dx * dx + dy * dy;
	}
}

// Reached only for a factory that passed the eligibility test. Note it and continue the loop.
DEFINE_HOOK(0x44451F, BuildingClass_ExitObject_OverflowCandidate, 0x6)
{
	enum { ContinueLoop = 0x444504 }; // reloads the loop count into EAX, then increments the index

	GET(BuildingClass* const, pThis, ESI);
	GET(BuildingClass* const, pCandidate, EBP);

	using namespace ClosestOverflowFactory;

	if (Primary != pThis)
	{
		Reset();
		Primary = pThis;
	}

	const auto distance = DistanceSquared(pThis->GetCenterCoords(), pCandidate->GetCenterCoords());

	if (!Best || distance < BestDistance)
	{
		Best = pCandidate;
		BestDistance = distance;
	}

	return ContinueLoop;
}

// The loop found no factory it took. Hand the unit to the closest noted one, if any.
DEFINE_HOOK(0x44450D, BuildingClass_ExitObject_OverflowPickClosest, 0x8)
{
	enum { HandOff = 0x444525 }; // after "mov ebx, [esi+524h]"

	GET(BuildingClass* const, pThis, ESI);

	using namespace ClosestOverflowFactory;

	BuildingClass* const pBest = Primary == pThis ? Best : nullptr;
	Reset();

	if (!pBest)
		return 0;

	R->EBP(pBest);
	R->EBX(pThis->Factory);
	return HandOff;
}
