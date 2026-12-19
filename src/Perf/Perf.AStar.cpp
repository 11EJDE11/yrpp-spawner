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

// AStarClass::Find_Path_Regular (0x429A90) is the cell-by-cell route search every ground unit runs
// when it sets off or finds its way blocked. A column of a few hundred units heading for a far
// waypoint keeps bumping into itself and re-plans the whole route each time; on survival maps that
// is a large part of the simulation's time once a wave has arrived.
//
// This is the same search, step for step: the same cells taken in the same order, the same costs,
// the same heap operations and the same ties, written into the game's own search state (node pools,
// heap, visited stamps), so everything that reads that state afterwards finds what it always did.
// What differs is the work spent getting there:
//  - a neighbour already reached more cheaply is recognised before anything else is looked up;
//  - IsCellOccupied is not asked about cells whose answer the original throws away (a quarter of
//    its calls), and the step's cost is not worked out for cells that turn out blocked;
//  - away from bridges and moving traffic a step's cost is worked out once per search for each
//    kind of move and direction;
//  - the heap's sift down picks a child by arithmetic instead of an unpredictable branch, and the
//    zone lookup, node set-up and distance estimate are inline.
// It relies on IsCellOccupied and the step-cost function only reading the game's state, which they
// do, the hooks Ares and Phobos have in the former included.
//
// The game runs the x87 unit rounding towards zero, and path costs are sums of floats. Every sum
// here is either done by the same x87 instructions the original uses or, where that is provably the
// same number, by hand; should the unit be found rounding some other way, the original runs. Trains
// take the original.
//
// Measured. Every search run by the original and by this from the same starting state, the result and
// everything the search writes compared: 847,093 searches in 100 ladder games and 3.1 million in a
// survival game, none different, and the games' recorded checksums matched on every frame. By the
// cycles the two took, this is 1.10x faster over the ladder games' searches (1.02x to 1.27x by game;
// searches of 20 nodes or fewer 1.6% slower, 1.05x to 1.25x from there up) and 1.13x over the
// survival game's. Searching is 0.1-6% of a ladder game's simulation and far more of a survival
// game's once the waves arrive.

#include "Perf.h"

#include <Utilities/Debug.h>
#include <Utilities/Macro.h>
#include <Utilities/Patch.h>

#include <AStarClass.h>
#include <CellClass.h>
#include <FootClass.h>
#include <MapClass.h>
#include <TechnoTypeClass.h>
#include <TubeClass.h>
#include <UnitClass.h>
#include <UnitTypeClass.h>

#include <Windows.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace
{
	// The search's nodes as the game lays them out: what a node stands for, and its place in the queue.
	struct PathNode { CellClass** Cell; int Level; PathNode* Parent; };
	struct QueueNode { PathNode* Data; float Cost; float Score; int Length; };
	struct Queue { int Count; int Max; QueueNode** Elements; QueueNode* Highest; QueueNode* Lowest; };

	static_assert(sizeof(PathNode) == 12 && sizeof(QueueNode) == 16, "search node layout");
	static_assert(offsetof(AStarClass, PathCostFactor) == 0x4 && offsetof(AStarClass, StartLevel) == 0x30
		&& offsetof(AStarClass, FindMode) == 0x3C && offsetof(AStarClass, PassabilityData) == 0xBC, "AStarClass layout");
	static_assert(offsetof(CellClass, MapCoords) == 0x24 && offsetof(CellClass, Level) == 0x11B
		&& offsetof(CellClass, BlockedNeighbours) == 0x122 && offsetof(CellClass, Flags) == 0x140, "CellClass layout");
	static_assert(offsetof(TechnoTypeClass, SpeedType) == 0x67C && offsetof(TechnoTypeClass, IsTrain) == 0xC94
		&& offsetof(UnitClass, Type) == 0x6C4 && offsetof(UnitTypeClass, Passive) == 0xE0C
		&& offsetof(ObjectClass, OnBridge) == 0x8C && offsetof(TubeClass, ExitCell) == 0x28, "the object's fields the search reads");
	static_assert(offsetof(MapClass, ValidMapCellCount) == 0x6C && offsetof(MapClass, LevelAndPassabilityStruct2pointer_70) == 0x70
		&& offsetof(MapClass, MapRect) == 0xEC && offsetof(MapClass, Cells) == 0x138 && sizeof(LevelAndPassabilityStruct2) == 10, "MapClass layout");

	inline bool Has(const CellClass* pCell, CellFlags flag) { return (static_cast<DWORD>(pCell->Flags) & static_cast<DWORD>(flag)) != 0; }
	inline int LevelOf(const CellClass* pCell) { return static_cast<signed char>(pCell->Level); }

	// Where each node pool keeps its count, and whether a zone number is read signed. Other
	// extensions patch these inside the game's code (a bigger pool, zones past 32767), so they are
	// taken from the instructions the original runs: the node set-up's two count reads and the zone read.
	inline size_t QueueNodeCount() { return *reinterpret_cast<const DWORD*>(0x42A468); }
	inline size_t PathNodeCount() { return *reinterpret_cast<const DWORD*>(0x42A484); }
	inline bool ZonesAreSigned() { return *reinterpret_cast<const BYTE*>(0x429E9B) == 0xBF; }

	inline int& CountOf(void* pool, size_t offset) { return *reinterpret_cast<int*>(static_cast<BYTE*>(pool) + offset); }

	// The game's own tables: how far each neighbour's slot is from a cell's in the map's array, how far
	// its place is in the search's own arrays, the slot that stands for "no tunnel here" (it holds no
	// cell), each direction's tie-break and the square roots' mantissas.
	const int* const NeighbourSlots = reinterpret_cast<const int*>(0x7E3774);
	const int* const NeighbourIndexes = reinterpret_cast<const int*>(0x89A304);
	CellClass** const NoTunnel = reinterpret_cast<CellClass**>(0x89C2E0);
	inline int RegionSize() { return *reinterpret_cast<int*>(0x89C2DC); }

	using ProcessPathsFn = void(__thiscall*)(AStarClass*, FootClass*);
	using BuildPathFn = void*(__thiscall*)(AStarClass*, QueueNode*, int*);
	using MovesFn = void(__thiscall*)(AStarClass*, void*, FootClass*);
	const ProcessPathsFn ProcessPaths = reinterpret_cast<ProcessPathsFn>(0x42ACF0);
	const BuildPathFn BuildPath = reinterpret_cast<BuildPathFn>(0x42AA90);
	const MovesFn ProcessMoves = reinterpret_cast<MovesFn>(0x42B210);
	const MovesFn CalcMoves = reinterpret_cast<MovesFn>(0x42B7F0);

	// costs[index] < cost + 1.009, as the original's x87 computes it. Anything not within rounding
	// distance of the boundary is decided without the x87.
	__declspec(noinline) bool BelowX87(float stored, float cost)
	{
		unsigned short status = 0;
		__asm
		{
			fld cost
			mov eax, 0x7E37C0
			fadd qword ptr [eax]
			fld stored
			fcompp
			fnstsw ax
			mov status, ax
		}
		return (status & 0x100) != 0;
	}

	inline bool AlreadyCheaper(float stored, float cost)
	{
		const double sum = static_cast<double>(cost) + 1.009;
		const double margin = sum * 4e-7 + 1e-6;
		if (stored < sum - margin)
			return true;
		if (stored > sum + margin)
			return false;
		return BelowX87(stored, cost);
	}

	// The game's step cost (0x429830: from, to, bridge level, move type, object) * PathCostFactor + the
	// facing's tie-break.
	__declspec(noinline) float StepCost(AStarClass* self, CellClass** from, CellClass** to, int offGround, int moveType, FootClass* pObject, int facing)
	{
		float result = 0.0f;
		__asm
		{
			push pObject
			push moveType
			push offGround
			push to
			push from
			mov ecx, self
			mov eax, 0x429830
			call eax
			mov ecx, self
			fmul dword ptr [ecx + 4]
			mov eax, facing
			fadd dword ptr [eax * 4 + 0x81872C]
			fstp result
		}
		return result;
	}

	// node.Cost = step + parent cost (when there is a parent); node.Score = Sqrt(distance squared) + node.Cost.
	__declspec(noinline) void SetCosts(QueueNode* node, const QueueNode* parent, float step, int distanceSquared)
	{
		__asm
		{
			mov ecx, node
			mov edx, parent
			test edx, edx
			jz noParent
			fld step
			fadd dword ptr [edx + 4]
			fstp dword ptr [ecx + 4]
		noParent:
			fild distanceSquared
			sub esp, 8
			fstp qword ptr [esp]
			mov eax, 0x4CAC40
			call eax
			add esp, 8
			mov ecx, node
			fadd dword ptr [ecx + 4]
			fstp dword ptr [ecx + 8]
		}
	}

	// The game's x87 rounds towards zero, and a path cost is a float sum stored back as a float: the
	// exact sum cut down to a float's 24 bits. For two floats that are zero or between 1/16 and 2^24
	// the exact sum fits a double, so it can be had without the x87 and cut down by hand. Anything
	// outside that range goes to SetCosts, which does it the original's way.
	inline bool Exact(float value)
	{
		return value == 0.0f || (value >= 0.0625f && value < 16777216.0f);
	}

	inline float AddTowardsZero(float a, float b)
	{
		const double sum = static_cast<double>(a) + static_cast<double>(b);
		float result = static_cast<float>(sum);
		if (static_cast<double>(result) > sum)
		{
			DWORD bits;
			memcpy(&bits, &result, sizeof(bits));
			--bits;
			memcpy(&result, &bits, sizeof(bits));
		}
		return result;
	}

	// FastMath::Sqrt (0x4CAC40) of a whole number below 2^24: the float's exponent halved and its
	// mantissa looked up in the game's table.
	inline float TableSqrt(int value)
	{
		if (value == 0)
			return 0.0f;

		const float asFloat = static_cast<float>(value);
		DWORD bits;
		memcpy(&bits, &asFloat, sizeof(bits));
		DWORD mantissa = bits & 0x7FFFFF;
		const int exponent = static_cast<int>(bits >> 23) - 0x7F;
		if (exponent & 1)
			mantissa |= 0x800000;
		const DWORD result = reinterpret_cast<const DWORD*>(0x8650BC)[mantissa >> 10] + (static_cast<DWORD>((exponent >> 1) + 0x7F) << 23);
		float root;
		memcpy(&root, &result, sizeof(root));
		return root;
	}

	// The game's node set-up (0x42A460): the next node from each pool, the level it stands on, its cost
	// so far and its score.
	inline QueueNode* NewNode(AStarClass* self, QueueNode* parent, CellClass** slot, const CellStruct* destination, float step)
	{
		QueueNode* const node = reinterpret_cast<QueueNode*>(self->PathQueueBuffer) + CountOf(self->PathQueueBuffer, QueueNodeCount())++;
		PathNode* const data = reinterpret_cast<PathNode*>(self->PathNodeBuffer) + CountOf(self->PathNodeBuffer, PathNodeCount())++;

		const CellClass* const cell = *slot;
		data->Cell = slot;
		if (parent)
		{
			const PathNode* const from = parent->Data;
			data->Parent = parent->Data;
			const CellClass* const fromCell = *from->Cell;
			const int level = LevelOf(cell);
			data->Level = level;
			if (Has(cell, CellFlags::BridgeHead))
			{
				if (Has(fromCell, CellFlags::BridgeHead))
				{
					if (from->Level == LevelOf(fromCell) + 4)
						data->Level = level + 4;
				}
				else if (std::abs(level - from->Level + 3) <= 1)
				{
					data->Level = level + 4;
				}
			}

			node->Length = parent->Length + 1;
		}
		else
		{
			data->Parent = nullptr;
			data->Level = self->StartLevel;
			node->Cost = 0.0f;
			node->Length = 1;
		}

		node->Data = data;
		const int dx = std::abs(cell->MapCoords.X - destination->X);
		const int dy = std::abs(cell->MapCoords.Y - destination->Y);
		const int distanceSquared = dy * dy + dx * dx;

		// The same two sums without the x87 where that is exact.
		const float parentCost = parent ? parent->Cost : 0.0f;
		if (distanceSquared < (1 << 24) && Exact(step) && Exact(parentCost))
		{
			const float cost = parent ? AddTowardsZero(step, parentCost) : 0.0f;
			if (Exact(cost))
			{
				node->Cost = cost;
				node->Score = AddTowardsZero(TableSqrt(distanceSquared), cost);
				return node;
			}
		}

		SetCosts(node, parent, step, distanceSquared);
		return node;
	}

	// The queue's own insert: sift up from the new last place, an element moving down while it scores
	// more than the new one.
	inline void QueuePush(Queue* queue, QueueNode* node)
	{
		unsigned int place = static_cast<unsigned int>(queue->Count + 1);
		if (place >= static_cast<unsigned int>(queue->Max))
			return;

		const float score = node->Score;
		QueueNode** const elements = queue->Elements;
		unsigned int parent = place >> 1;
		while (place > 1)
		{
			QueueNode* const above = elements[parent];
			if (above->Score <= score)
				break;
			elements[place] = above;
			place = parent;
			parent >>= 1;
		}

		elements[place] = node;
		++queue->Count;
		if (node > queue->Highest)
			queue->Highest = node;
		if (node < queue->Lowest)
			queue->Lowest = node;
	}

	// The queue's own sift down from the top.
	inline void QueueSettle(Queue* queue)
	{
		QueueNode** const elements = queue->Elements;
		const int count = queue->Count;
		int at = 1;
		int pick = (count >= 2 && elements[1]->Score > elements[2]->Score) ? 2 : 1;
		if (count >= 3 && elements[pick]->Score > elements[3]->Score)
			pick = 3;
		else if (pick == 1)
			return;

		do
		{
			QueueNode* const moved = elements[at];
			elements[at] = elements[pick];
			elements[pick] = moved;
			at = pick;
			// Which child, if either, comes up next is close to a coin toss, so it is picked by
			// arithmetic rather than by a branch the processor would keep guessing wrong.
			const int left = pick * 2, right = pick * 2 + 1;
			if (left <= count)
				pick += (left - pick) & -static_cast<int>(elements[pick]->Score > elements[left]->Score);
			if (right <= count)
				pick += (right - pick) & -static_cast<int>(elements[pick]->Score > elements[right]->Score);
		}
		while (pick != at);
	}

	// The game's own, entered past the jump placed on its first instructions.
	__declspec(naked) void* __fastcall OriginalFindPathRegular(AStarClass*, void*, const CellStruct*, const CellStruct*, FootClass*, int*, int, int)
	{
		__asm
		{
			sub esp, 0x4C
			push ebx
			push ebp
			mov eax, 0x429A95
			jmp eax
		}
	}

	void* __fastcall FindPathRegular(AStarClass* self, void* edx, const CellStruct* pFrom, const CellStruct* pTo, FootClass* pObject, int* moves, int maxCount, int useZones)
	{
		// The sums done by hand above cut towards zero, which is how the game runs the x87 (control word
		// 0x0E7F). Should something have left it rounding another way, the original's own instructions
		// follow that, so the original runs.
		unsigned short control = 0;
		__asm { fnstcw control }

		if (pObject->GetTechnoType()->IsTrain || (control & 0x0C00) != 0x0C00)
			return OriginalFindPathRegular(self, edx, pFrom, pTo, pObject, moves, maxCount, useZones);

		// The hierarchical search's zones only count when the caller says so (a byte argument).
		const bool zonesOnly = static_cast<char>(useZones) != 0;

		CellClass** const cells = MapClass::Instance.Cells.Items;
		CellClass** const destinationSlot = &cells[(pTo->Y << 9) + pTo->X];
		CellClass** const startSlot = &cells[(pFrom->Y << 9) + pFrom->X];
		const CellClass* const destinationCell = *destinationSlot;
		const CellClass* const startCell = *startSlot;
		if (!startCell || !destinationCell)
			return nullptr;

		const bool isAircraft = pObject->WhatAmI() == AbstractType::Aircraft;
		int level = LevelOf(destinationCell);
		if (!isAircraft && Has(destinationCell, CellFlags::BridgeHead))
			level += 4;
		self->EndLevel = level;

		level = LevelOf(startCell);
		if (!isAircraft && pObject->OnBridge)
			level += 4;
		self->StartLevel = level;

		self->FinderSpeedType = pObject->GetTechnoType()->SpeedType;
		const int* const zoneStamps = self->LevelVisitedMarkers[0];
		self->PathLength = 0;
		self->CellStructBuffer = *pFrom;

		QueueNode* work = NewNode(self, nullptr, startSlot, pTo, 0.0f);
		if (pFrom->X == pTo->X && pFrom->Y == pTo->Y && self->StartLevel == self->EndLevel)
			return nullptr;

		if (self->FindMode)
			ProcessPaths(self, pObject);

		const int regionSize = RegionSize();
		{
			const int index = startCell->MapCoords.Y * regionSize + startCell->MapCoords.X;
			if (self->StartLevel > LevelOf(startCell))
			{
				self->AltVisitCounts[index] = self->SearchID;
				self->AltDistances[index] = 0.0f;
			}
			else
			{
				self->VisitCounts[index] = self->SearchID;
				self->Distances[index] = 0.0f;
			}
		}

		const bool passive = pObject->WhatAmI() == AbstractType::Unit && static_cast<UnitClass*>(pObject)->Type->Passive;
		if (maxCount < 0)
			maxCount = 0xFFF7;

		Queue* const queue = reinterpret_cast<Queue*>(self->PathQueue);
		int* const stampsGround = self->VisitCounts;
		int* const stampsBridge = self->AltVisitCounts;
		float* const costsGround = self->Distances;
		float* const costsBridge = self->AltDistances;
		const int stamp = self->SearchID;
		auto const& map = MapClass::Instance;
		const int zoneWidth = map.MapRect.Height + map.MapRect.Width + 1;
		const int zoneCount = map.ValidMapCellCount;
		const LevelAndPassabilityStruct2* const zones = map.LevelAndPassabilityStruct2pointer_70;
		const bool signedZones = ZonesAreSigned();
		const WORD* const zonePath = self->PassabilityData[0].Indices;

		float stepCosts[7 * 2 * 8];
		DWORD knownSteps[4] {};
		int loops = 0;
		bool arrived = false;
		do
		{
			if (loops >= maxCount)
				break;

			CellClass** const slot = work->Data->Cell;
			if (slot == destinationSlot && work->Data->Level == self->EndLevel)
				break;

			CellClass* const cell = *slot;
			QueueNode* best = nullptr;
			const int cellIndex = cell->MapCoords.Y * regionSize + cell->MapCoords.X;
			for (int facing = 0; facing <= 8; ++facing)
			{
				// The ninth neighbour is the far end of a tunnel that starts here.
				CellClass** next;
				if (facing == 8)
				{
					const int tube = cell->TubeIndex;
					if (tube == -1)
					{
						next = NoTunnel;
					}
					else
					{
						const CellStruct exit = TubeClass::Array.Items[tube]->ExitCell;
						next = &MapClass::Instance.Cells.Items[(exit.Y << 9) + exit.X];
					}
				}
				else
				{
					next = slot + NeighbourSlots[facing];
				}

				CellClass* const nextCell = *next;
				if (!nextCell)
					continue;

				const CellStruct* const position = &nextCell->MapCoords;
				const int index = facing == 8 ? position->Y * regionSize + position->X : NeighbourIndexes[facing] + cellIndex;
				const bool onGround = !Has(nextCell, CellFlags::BridgeHead) || std::abs(self->StartLevel - LevelOf(nextCell)) <= 1;

				// A cell this search has already reached more cheaply is the usual case, and the cheapest to
				// tell. The original looks at the zone first; both tests only ever skip the cell, so their
				// order changes nothing.
				int* const stamps = onGround ? stampsGround : stampsBridge;
				float* const costs = onGround ? costsGround : costsBridge;
				if (stamps[index] == stamp && AlreadyCheaper(costs[index], work->Cost))
					continue;

				int zoneAt = zoneWidth * position->Y + position->X;
				if (zoneAt < 0)
					zoneAt = 0;
				else if (zoneAt >= zoneCount)
					zoneAt = zoneCount - 1;
				const int zone = signedZones ? static_cast<int>(zones[zoneAt].word_0[0]) : static_cast<int>(static_cast<WORD>(zones[zoneAt].word_0[0]));
				if (zoneStamps[zone] != stamp && onGround && !nextCell->BlockedNeighbours && zonesOnly)
					continue;

				// A cell already reached, though not more cheaply, is never taken again: the original asks
				// whether it can be entered and then drops the answer. The one use it has for the answer is at the
				// destination, where "cannot enter" ends the search beside it. IsCellOccupied only reads, so
				// anywhere else the question is not asked - over a quarter of all the times it was.
				if (stamps[index] == stamp && (next != destinationSlot || passive))
					continue;

				const int moveType = static_cast<int>(pObject->IsCellOccupied(nextCell, static_cast<FacingType>(facing), self->StartLevel, cell, self->IsAlt));

				if (moveType >= static_cast<int>(Move::No))
				{
					if (next == destinationSlot && !passive && std::abs(self->StartLevel - self->EndLevel) <= 1)
					{
						arrived = true;
						break;
					}

					continue;
				}

				if (stamps[index] == stamp)
					continue;

				// The cost of this step. The original works it out before it knows whether the cell can be
				// entered or was reached already; it only reads, so it is left until it is needed. Away from
				// bridges and moving traffic it depends on nothing but the kind of move, the cell's slow flag
				// and the direction, and is worked out once per search for each.
				float step;
				if (facing == 8)
				{
					const int dy = std::abs(cell->MapCoords.Y - position->Y);
					const int dx = std::abs(cell->MapCoords.X - position->X);
					step = static_cast<float>(dx > dy ? dx : dy);
				}
				else if (onGround && moveType != static_cast<int>(Move::MovingBlock) && moveType >= 0)
				{
					const int key = (moveType * 2 + (Has(nextCell, CellFlags::Tube) ? 1 : 0)) * 8 + facing;
					if (!(knownSteps[key >> 5] & (1u << (key & 31))))
					{
						stepCosts[key] = StepCost(self, slot, next, 0, moveType, pObject, facing);
						knownSteps[key >> 5] |= 1u << (key & 31);
					}

					step = stepCosts[key];
				}
				else
				{
					step = StepCost(self, slot, next, onGround ? 0 : 1, moveType, pObject, facing);
				}

				QueueNode* const node = NewNode(self, work, next, pTo, step);

				if (!best)
				{
					best = node;
				}
				else if (queue->Count != -1)
				{
					// The original compares the two scores here and then loses the answer: the count's
					// increment sits between the comparison and the branch on it, so the branch only ever
					// sees whether the count was -1. The newest neighbour is always the one kept back.
					QueuePush(queue, best);
					best = node;
				}
				else
				{
					QueuePush(queue, node);
				}

				stamps[index] = stamp;
				costs[index] = node->Cost;

				// How far along the hierarchical search's chain of zones this search has got.
				const int zoneIndex = self->PathLength;
				if (zone == static_cast<int>(zonePath[zoneIndex + 1]))
				{
					self->PathLength = zoneIndex + 1;
					self->CellStructBuffer = *position;
				}
			}

			if (arrived)
				break;

			if (best)
			{
				if (queue->Count == 0 || queue->Elements[1]->Score > best->Score)
				{
					work = best;
				}
				else
				{
					QueueNode* const top = queue->Elements[1];
					queue->Elements[1] = best;
					QueueSettle(queue);
					work = top;
				}
			}
			else if (queue->Count == 0)
			{
				work = nullptr;
			}
			else
			{
				QueueNode** const elements = queue->Elements;
				QueueNode* const top = elements[1];
				elements[1] = elements[queue->Count];
				elements[queue->Count] = nullptr;
				--queue->Count;
				QueueSettle(queue);
				work = top;
			}

			if (work)
				self->StartLevel = work->Data->Level;

			++loops;
		}
		while (work);

		if (loops == 10000 || !work || loops == maxCount || work->Length < 2)
		{
			if (self->FindMode)
				ProcessPaths(self, pObject);
			return nullptr;
		}

		void* const path = BuildPath(self, work, moves);
		ProcessMoves(self, path, pObject);
		CalcMoves(self, path, pObject);
		if (self->FindMode)
			ProcessPaths(self, pObject);
		return path;
	}
}

// The search is taken over only if the game's is the one this was written against: its code as
// shipped, but for the instructions other extensions are known to change, which are read from the
// code rather than assumed - whether a zone number is read signed, and where the node pool keeps its
// count (Phobos doubles the pool). That goes for the functions whose work is done inline here or
// whose answer is kept for the rest of a search as well as for the search itself: a hook or patch
// anywhere else in them would be something this does not reproduce.
void Perf::AStar::Apply()
{
	struct Skipped { DWORD Start, End; };
	struct Checked { const char* Name; DWORD Start, End, Expected; Skipped Skip[2]; };
	static const Checked Code[] = {
		{ "the search", 0x429A95, 0x42A460, 0xB6D58AE9, { { 0x429E9B, 0x429E9C } } },
		{ "the step cost", 0x429830, 0x429A8F, 0xA7271F88, {} },
		{ "the node set-up", 0x42A460, 0x42A5A7, 0x1D9B0651, { { 0x42A468, 0x42A46C }, { 0x42A47B, 0x42A47F } } },
		{ "the zone index", 0x56D3F0, 0x56D426, 0x9F62235A, {} },
		{ "the square root", 0x4CAC40, 0x4CACAE, 0xBF56826A, {} },
	};

	for (auto const& code : Code)
	{
		// FNV-1a over the stretch, the skipped bytes counted as zero.
		DWORD hash = 0x811C9DC5;
		for (DWORD address = code.Start; address < code.End; ++address)
		{
			const bool skipped = (address >= code.Skip[0].Start && address < code.Skip[0].End) || (address >= code.Skip[1].Start && address < code.Skip[1].End);
			hash = (hash ^ (skipped ? 0 : *reinterpret_cast<const BYTE*>(address))) * 0x01000193;
		}

		if (hash != code.Expected)
		{
			Debug::Log("[Perf] AStar: %s is not as expected (%08X); leaving the route search alone.\n", code.Name, hash);
			return;
		}
	}

	// The count's offset is read from the instruction that reads it; the one that writes it back must agree.
	static const BYTE entry[] = { 0x83, 0xEC, 0x4C, 0x53, 0x55 };
	if (*reinterpret_cast<const DWORD*>(0x42A468) != *reinterpret_cast<const DWORD*>(0x42A47B)
		|| memcmp(reinterpret_cast<const void*>(0x429A90), entry, sizeof(entry)) != 0)
	{
		Debug::Log("[Perf] AStar: the search's entry or its node pool is not as expected; leaving the route search alone.\n");
		return;
	}

	Patch::Apply_LJMP(0x429A90, &FindPathRegular);
}
