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

// How the game keeps the local player's shroud, which this copies for every house.
//
// Each cell has two flag bytes and two counters. AltFlags Mapped|NoFog (0x18) is "not black". Flags
// EdgeRevealed (2) is set whenever a reveal touches the cell, CenterRevealed (1) when all eight
// neighbours have EdgeRevealed too, and FlagToShroud (0x20) marks a cell to go black again on the next
// regrowth pass. ShroudCounter is about 1 minus the number of the player's units currently seeing the
// cell, and GapsCoveringThisCell the number of enemy gap generators covering it.
//
// What changes them, all of it reached through functions that take the house:
//   - Reveals. Ares' MapRevealer (taken over by Perf.MapRevealer) replaces 0x5673A0, which
//     TechnoClass::Look uses, and 0x5678E0 (Sight_From), which a unit's registered sight uses:
//     Reveal_In_Range (0x70AF50) sights where a unit stands and TechnoClass::Reveal (0x70B1D0) takes it
//     back (a reveal with "add", which raises the counter again, up to the gap count). Each reveal
//     only touches the cells when its house is the local player, has spied the player's radar, or is
//     an ally under AllyReveal (0x567563 in the original).
//   - Gap generators. TechnoClass::Create_Gap (0x6FB170) raises the counter and blacks out the cells for
//     a player who is not its owner's ally; Delete_Gap (0x6FB470) lowers the gap count, and maps the
//     cells again only if that player has a spy satellite.
//   - Regrowth. LogicClass::AI calls 0x578100 every 120 frames, which blacks out every FlagToShroud
//     cell. That is what puts a gap's shroud back after a spy plane or a passing unit uncovered it.
//   - Procedures run only for the local player: Clear_Shroud (0x577D90, spy satellite on), Reset_Shroud
//     (0x577AB0, spy satellite lost, darkness crate), Clear_Shroud_0 (0x577F30, defeat) - each returns
//     at once unless its house is the local player - and the two passes they use, 0x4ADEE0 (take back
//     every sight, delete every gap) and Completely_All_To_Look (0x4ADCD0, sight again, create the gaps
//     again), which Make_Ally, Make_Enemy and the scenario start also run for the local player.
//
// The reveals and gaps arrive for every house on every machine, so each copy takes the ones its house
// would have taken. The procedures run on each machine for its own player only, so they are wrapped:
// for each copy they are played out the way that house's machine runs them, and while the game's own
// run of them is under way (for the local player only) the reveals and gaps it makes are not counted
// again. The local player's copy is kept the same way as everyone else's, so it always matches what
// the cells hold for this machine's own player.

#include "ShroudTracker.h"
#include "ShroudView.h"

#include <Spawner/Spawner.h>
#include <Replay/ReplaySystem.h>
#include <Perf/Perf.h>

#include <BuildingClass.h>
#include <BuildingTypeClass.h>
#include <CellClass.h>
#include <DisplayClass.h>
#include <HouseClass.h>
#include <HouseTypeClass.h>
#include <MapClass.h>
#include <RulesClass.h>
#include <ScenarioClass.h>
#include <SuperClass.h>
#include <SessionClass.h>
#include <TacticalClass.h>
#include <TechnoClass.h>
#include <TechnoTypeClass.h>
#include <Unsorted.h>
#include <YRMath.h>
#include <Helpers/Enumerators.h>

#include <Utilities/Debug.h>
#include <Utilities/Macro.h>
#include <Utilities/Patch.h>

#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

static_assert(offsetof(CellClass, ShroudCounter) == 0x130);
static_assert(offsetof(CellClass, GapsCoveringThisCell) == 0x134);
static_assert(offsetof(HouseClass, Defeated) == 0x1F5);
static_assert(offsetof(HouseClass, Visionary) == 0x240);
static_assert(offsetof(HouseClass, SpySatActive) == 0x577A);
static_assert(offsetof(TechnoClass, unknown_bool_250) == 0x250);
static_assert(offsetof(TechnoClass, LastSightCoords) == 0x254);
static_assert(offsetof(TechnoClass, LastSightRange) == 0x260);
static_assert(offsetof(TechnoClass, GeneratingGap) == 0x269);
static_assert(offsetof(TechnoClass, GapRadius) == 0x26C);
static_assert(offsetof(TechnoClass, IsInPlayfield) == 0x3D5);

namespace
{
	using namespace ShroudTracker;

	constexpr int CellCount = MapClass::MaxCells;

	CellStruct Add(CellStruct a, CellStruct b)
	{
		return { static_cast<short>(a.X + b.X), static_cast<short>(a.Y + b.Y) };
	}

	CellStruct Sub(CellStruct a, CellStruct b)
	{
		return { static_cast<short>(a.X - b.X), static_cast<short>(a.Y - b.Y) };
	}

	int IndexOf(CellStruct cell)
	{
		return cell.X + (cell.Y << 9);
	}

	// CellSpreadEnumerator's order, ring by ring, as Perf.MapRevealer builds it: a reveal's cells are
	// taken in this order, which matters because a cell's CenterRevealed depends on its neighbours.
	class SpreadTable
	{
	public:
		const CellStruct* Begin(size_t ring) const { return Offsets.data() + RingStart[ring]; }
		const CellStruct* End(size_t ring) const { return Offsets.data() + RingStart[ring + 1]; }

		void EnsureRings(size_t radius)
		{
			for (size_t ring = RingStart.size() - 1; ring <= radius; ++ring)
			{
				for (CellSpreadEnumerator it(ring, ring); it; ++it)
					Offsets.push_back(*it);

				RingStart.push_back(Offsets.size());
			}
		}

	private:
		std::vector<CellStruct> Offsets;
		std::vector<size_t> RingStart { 0 };
	};

	SpreadTable Spread;

	// What a house's machine believes about a techno that differs from this machine, between a
	// procedure's take-back pass and its sight-again pass (see GapGensFor).
	struct Delta
	{
		bool SightTakenBack = false;
		bool GapDeleted = false;
	};

	struct Viewer
	{
		HouseClass* House = nullptr;
		int HouseIndex = -1;
		std::vector<CellState> Cells;
		bool Visionary = false;
		std::unordered_map<TechnoClass*, Delta> Deltas;
		// The game's InvalidCell, which every lookup off the map returns. Each machine's is written by
		// that machine's own player's shroud changes off the map edge (a gap's corner, a defeated
		// player's whole-map reveal), and the edge cells' shroud reads it, so it is kept per house too.
		CellState Invalid {};
	};

	struct State
	{
		bool PatchesApplied = false;
		bool Active = false;
		std::vector<Viewer> Viewers;
		std::vector<int> ViewerOfHouse;
		std::vector<int> MapCells;
		// Every cell the map has, the iterator's and the ring around them that only reveals and lookups
		// reach, in index order.
		std::vector<int> AllCells;
		// Above zero while the game runs one of the local-player procedures itself.
		int Suppress = 0;
	} Tracker;

	Viewer* ViewerOf(const HouseClass* pHouse)
	{
		if (!pHouse || pHouse->ArrayIndex < 0 || pHouse->ArrayIndex >= static_cast<int>(Tracker.ViewerOfHouse.size()))
			return nullptr;

		const int slot = Tracker.ViewerOfHouse[pHouse->ArrayIndex];
		return slot >= 0 ? &Tracker.Viewers[slot] : nullptr;
	}

	// A load makes the houses anew; the copies stay with the same house indices.
	bool RebindHouses()
	{
		for (auto& viewer : Tracker.Viewers)
		{
			viewer.Deltas.clear();
			viewer.House = viewer.HouseIndex < HouseClass::Array.Count ? HouseClass::Array.Items[viewer.HouseIndex] : nullptr;
			if (!viewer.House)
			{
				Debug::Log("[ShroudTracker] House %d is gone after a load; per-player shroud is off.\n", viewer.HouseIndex);
				Tracker.Active = false;
				return false;
			}
		}

		return true;
	}

	CellClass* RealCell(int index)
	{
		return (index >= 0 && index < CellCount) ? MapClass::Instance.Cells[index] : nullptr;
	}

	// The cells the game's own iterator (Get_Cell_From_Iterator, 0x578290) visits, in its order. Read
	// once; the iterator's state is the map's, so it is walked here on copies of its variables.
	void BuildMapCells()
	{
		auto& map = MapClass::Instance;
		Tracker.MapCells.clear();

		int nextX = 1;
		int nextY = map.MapRect.Width;
		int currentY = map.MapRect.Width - 1;
		int nextIndex = 512 * map.MapRect.Width + 1;

		for (;;)
		{
			// Each call returns the cell it was pointing at, then moves along the diagonal or, at its end,
			// to the start of the next one.
			const int index = nextIndex;
			if (currentY)
			{
				++nextX;
				--currentY;
				--nextY;
				nextIndex -= 511;
			}
			else
			{
				const int y = nextY;
				const int x = nextX;
				nextX = y;
				nextY = x;
				int remaining;
				if (((y - map.MapRect.Width + x - 1) & 1) != 0)
				{
					remaining = map.MapRect.Width - 1;
					nextY = x + 1;
				}
				else
				{
					remaining = map.MapRect.Width - 2;
					nextX = y + 1;
				}

				currentY = remaining;
				nextIndex = nextX + (nextY << 9);
			}

			if (index < 0 || index >= CellCount || !map.Cells[index])
				break;

			Tracker.MapCells.push_back(index);
		}

		Tracker.AllCells.clear();
		for (int index = 0; index < CellCount; ++index)
		{
			if (map.Cells[index])
				Tracker.AllCells.push_back(index);
		}
	}

	// The checks Clear_Shroud and the reveals make in an online game: three cells are never revealed
	// unless the game mode skips its cheat check (the spawner patches 0x5C0E30 so it does).
	struct CheatCells
	{
		bool Required = false;
		CellStruct Cells[3] {};

		CheatCells()
		{
			auto const& session = SessionClass::Instance;
			Required = SessionClass::IsMultiplayer() && session.MPGameMode && !session.MPGameMode->vt_entry_04();
			const short width = static_cast<short>(MapClass::Instance.MapRect.Width);
			const short height = static_cast<short>(MapClass::Instance.MapRect.Height);
			Cells[0] = { 7, static_cast<short>(width + 5) };
			Cells[1] = { 13, static_cast<short>(width + 11) };
			Cells[2] = { static_cast<short>(height + 13), static_cast<short>(height + width - 15) };
		}

		bool Allowed(CellStruct cell) const
		{
			return !Required || std::none_of(std::begin(Cells), std::end(Cells),
				[&cell](const CellStruct& checked) { return checked == cell; });
		}
	};

	// The house a reveal's cells count for, from the house's machine's point of view (0x567563).
	bool RevealCountsFor(const HouseClass* pRevealer, const HouseClass* pViewer)
	{
		if (pRevealer == pViewer)
			return true;

		if (!pRevealer || !pViewer)
			return false;

		return pRevealer->RadarVisibleTo.Contains(pViewer->ArrayIndex)
			|| (RulesClass::Instance->AllyReveal && pRevealer->IsAlliedWith(pViewer));
	}

	CellState StateOfRealCell(const CellClass& cell)
	{
		CellState state;
		state.Counter = static_cast<int16_t>(cell.ShroudCounter);
		state.Gaps = static_cast<int16_t>(static_cast<int>(cell.GapsCoveringThisCell));
		state.Alt = static_cast<uint8_t>(static_cast<unsigned int>(cell.AltFlags) & AltClear);
		state.Flags = static_cast<uint8_t>(static_cast<unsigned int>(cell.Flags) & FlagTracked);
		return state;
	}

	CellStruct CoordsOf(int index)
	{
		return { static_cast<short>(index & 511), static_cast<short>(index >> 9) };
	}

	// A copy's state at a cell, or its InvalidCell off the map, as MapClass::operator[] (0x5657A0) picks.
	CellState& StateAt(Viewer& viewer, CellStruct cell)
	{
		const int index = IndexOf(cell);
		return RealCell(index) ? viewer.Cells[index] : viewer.Invalid;
	}

	const CellState& StateAt(const Viewer& viewer, CellStruct cell)
	{
		const int index = IndexOf(cell);
		return RealCell(index) ? viewer.Cells[index] : viewer.Invalid;
	}

	// Tactical::Cell_Shadow (0x6D8700) on a copy.
	template <typename Read>
	int ShadowOf(CellStruct cell, Read read, int seen, int covered)
	{
		const int centre = read(cell);
		if (!(centre & seen))
			return (centre & covered) ? -1 : -2;

		int mask = 0;
		for (auto const& neighbour : TacticalClass::ShadowNeighbours)
		{
			if (!(read(CellStruct { static_cast<short>(cell.X + neighbour.X), static_cast<short>(cell.Y + neighbour.Y) }) & seen))
				mask |= neighbour.Bit;
		}

		return TacticalClass::ShadowFrames[mask];
	}

	int ShroudShadow(const Viewer& viewer, CellStruct cell)
	{
		return ShadowOf(cell, [&viewer](CellStruct at) { return static_cast<int>(StateAt(viewer, at).Alt); },
			AltMapped, AltNoFog);
	}

	int FogShadow(const Viewer& viewer, CellStruct cell)
	{
		return ShadowOf(cell, [&viewer](CellStruct at) { return static_cast<int>(StateAt(viewer, at).Flags); },
			FlagEdge, FlagRevealed);
	}

	// CellClass 0x487630: a sight lowers the counter and maps the cell once nobody's gap holds it.
	void LowerCounter(CellState& cell)
	{
		if (cell.Counter == 1)
			cell.Counter = 0;

		--cell.Counter;
		if ((cell.Alt & AltMapped) && (cell.Alt & AltNoFog))
		{
			if (cell.Counter <= 0 && (cell.Flags & FlagToShroud))
				cell.Flags &= ~FlagToShroud;
		}
		else if (cell.Counter <= 0)
		{
			cell.Alt |= AltClear;
		}
	}

	// CellClass 0x487690: a sight taken back raises it again, up to the gaps covering the cell, and marks
	// the cell for the next regrowth when that covers it again.
	void RaiseCounter(CellState& cell)
	{
		const int before = cell.Counter;
		if (cell.Counter == -1)
			cell.Counter = 0;

		++cell.Counter;
		if (cell.Counter > cell.Gaps)
			cell.Counter = cell.Gaps;

		if (before <= 0 && cell.Counter > 0)
			cell.Flags |= FlagToShroud;
	}

	// DisplayClass::Map_Cell (0x4A9CA0), the parts that write the copy.
	void MapCell(Viewer& viewer, int index, bool raise)
	{
		CellState& cell = viewer.Cells[index];
		cell.Flags |= FlagEdge;
		raise ? RaiseCounter(cell) : LowerCounter(cell);

		if (ShroudShadow(viewer, CoordsOf(index)) == -1)
			cell.Alt |= AltNoFog;

		if (FogShadow(viewer, CoordsOf(index)) == -1)
			cell.Flags |= FlagCenter;
	}

	// CellClass::Unshroud (0x4876F0).
	void Unshroud(CellState& cell)
	{
		cell.Alt |= AltClear;
		if (cell.Counter > 0)
			cell.Flags |= FlagToShroud;
	}

	// One reveal's cells, for the copies it counts for: Ares' MapRevealer loop (0x10069660/0x10069B50),
	// which is the original's cell for cell.
	void Reveal(bool area0, const CoordStruct& coords, int radius, HouseClass* pHouse, bool onlyOutline,
		bool unknown, bool fog, bool allowRevealByHeight, bool add, Viewer* pOnly)
	{
		// The fog variants only touch fog, which online games do not have; an "unknown" area-0 reveal
		// touches nothing but the plot flag.
		if (fog || (area0 && unknown))
			return;

		Viewer* targets[32];
		int targetCount = 0;
		if (pOnly)
		{
			if (RevealCountsFor(pHouse, pOnly->House))
				targets[targetCount++] = pOnly;
		}
		else
		{
			for (auto& viewer : Tracker.Viewers)
			{
				if (targetCount < static_cast<int>(std::size(targets)) && RevealCountsFor(pHouse, viewer.House))
					targets[targetCount++] = &viewer;
			}
		}

		if (!targetCount || radius <= 0)
			return;

		auto& map = MapClass::Instance;
		const int adjust = (TacticalClass::ZDepthAdjustForHeight(coords.Z) / -30) << 8;
		const CellStruct baseCell = CellClass::Coord2Cell(coords + CoordStruct { adjust, adjust, 0 });
		const CellStruct cellOffset = Sub(Sub(baseCell, CellClass::Coord2Cell(coords)), CellStruct { 2, 2 });
		const int width = map.MapRect.Width;
		const int height = map.MapRect.Height;

		auto available = [width, height](CellStruct cell)
		{
			const int sum = cell.X + cell.Y;
			return sum > width && cell.X - cell.Y < width && cell.Y - cell.X < width && sum <= width + 2 * height;
		};

		if (!available(baseCell))
			return;

		const int level = coords.Z / Unsorted::LevelHeight;
		const size_t spread = std::min(static_cast<size_t>(radius), CellSpreadEnumerator::Max);
		const size_t limit = (spread + 1) * (spread + 1);
		const bool revealByHeight = RulesClass::Instance->RevealByHeight;
		const size_t start = (!revealByHeight && onlyOutline && spread > 2) ? spread - 3 : 0u;
		const bool checkLevel = allowRevealByHeight && revealByHeight;
		const CheatCells cheat;

		Spread.EnsureRings(spread);
		for (auto pOffset = Spread.Begin(start); pOffset != Spread.End(spread); ++pOffset)
		{
			const CellStruct offset = *pOffset;
			const CellStruct cell = Add(baseCell, offset);
			if (!available(cell) || std::abs(offset.X) > static_cast<int>(spread)
				|| static_cast<size_t>(offset.MagnitudeSquared()) >= limit)
			{
				continue;
			}

			const int index = IndexOf(cell);
			if (!RealCell(index))
				continue;

			// Area 0 leaves a cell alone that is already clear and revealed. When it is for every copy
			// there is nothing to do, so the height check's cell read is skipped too.
			if (area0)
			{
				bool anyToDo = false;
				for (int i = 0; i < targetCount && !anyToDo; ++i)
				{
					const CellState& state = targets[i]->Cells[index];
					anyToDo = (state.Alt & AltClear) != AltClear || (state.Flags & FlagRevealed) != FlagRevealed;
				}

				if (!anyToDo)
					continue;
			}

			if (checkLevel)
			{
				// 0x1006A2E0: the cell one step back towards the centre must not be more than a bridge
				// above the revealer. Ares reads Level unsigned.
				const CellStruct relation { static_cast<short>(Math::sgn(-offset.X)), static_cast<short>(Math::sgn(-offset.Y)) };
				const CellStruct at = Add(Add(Sub(baseCell, cellOffset), offset), relation);
				const CellClass* const pAt = map.TryGetCellAt(at);
				const int atLevel = static_cast<unsigned char>((pAt ? pAt : &MapClass::InvalidCell)->Level);
				if (atLevel >= level + CellClass::BridgeLevels)
					continue;
			}

			if (!cheat.Allowed(cell))
				continue;

			for (int i = 0; i < targetCount; ++i)
			{
				Viewer& viewer = *targets[i];
				if (area0)
				{
					const CellState& state = viewer.Cells[index];
					if ((state.Alt & AltClear) == AltClear && (state.Flags & FlagRevealed) == FlagRevealed)
						continue;

					if (add)
						MapCell(viewer, index, false);
					else
						Unshroud(viewer.Cells[index]);
				}
				else
				{
					MapCell(viewer, index, add);
				}
			}
		}

		for (int i = 0; i < targetCount; ++i)
			ShroudView::Touch(targets[i]->House, baseCell, static_cast<int>(spread) + 2);
	}

	// The cells a gap generator covers (Create_Gap's and Delete_Gap's loops), the viewer's InvalidCell
	// once for each that is off the map.
	template <typename Each>
	void ForEachGapCell(TechnoClass* pTechno, Viewer& viewer, Each each)
	{
		const CoordStruct coords = pTechno->Location;
		const int adjust = (TacticalClass::ZDepthAdjustForHeight(coords.Z) / -30) << 8;
		const int centreX = (coords.X + adjust) / 256;
		const int centreY = (coords.Y + adjust) / 256;
		const int radius = pTechno->GapRadius;
		const int limit = (radius + 1) * (radius + 1);

		for (int x = -2 - radius; x < radius + 2; ++x)
		{
			for (int y = -2 - radius; y < radius + 2; ++y)
			{
				if (x * x + y * y >= limit)
					continue;

				each(StateAt(viewer, CellStruct { static_cast<short>(centreX + x), static_cast<short>(centreY + y) }));
			}
		}
	}

	CellStruct GapCentre(TechnoClass* pTechno)
	{
		return CellClass::Coord2Cell(pTechno->Location);
	}

	// Whether a gap's cells are shrouded for the viewer: not its owner's or an ally's, and not defeated.
	bool GapCovers(TechnoClass* pTechno, const Viewer& viewer)
	{
		HouseClass* const pOwner = pTechno->Owner;
		return pOwner != viewer.House && !pOwner->IsAlliedWith(viewer.House) && !viewer.House->Defeated;
	}

	void CreateGapFor(Viewer& viewer, TechnoClass* pTechno)
	{
		if (GapCovers(pTechno, viewer))
		{
			ForEachGapCell(pTechno, viewer, [](CellState& cell)
			{
				if (cell.Counter != 1 && cell.Counter >= 0)
					++cell.Counter;

				++cell.Gaps;
				if (cell.Counter >= 1)
					cell.Alt &= ~AltClear;
			});

			ShroudView::Touch(viewer.House, GapCentre(pTechno), pTechno->GapRadius + 3);
		}

		viewer.Visionary = false;
	}

	void DeleteGapFor(Viewer& viewer, TechnoClass* pTechno)
	{
		if (GapCovers(pTechno, viewer))
		{
			const bool spySat = viewer.House->SpySatActive;
			ForEachGapCell(pTechno, viewer, [spySat](CellState& cell)
			{
				--cell.Gaps;
				if (spySat && cell.Gaps <= 0)
				{
					--cell.Counter;
					if (cell.Counter <= 0)
						cell.Alt |= AltClear;
				}
			});

			ShroudView::Touch(viewer.House, GapCentre(pTechno), pTechno->GapRadius + 3);
		}

		viewer.Visionary = false;
	}

	bool IsBuilding(TechnoClass* pTechno)
	{
		return pTechno->WhatAmI() == AbstractType::Building;
	}

	// The procedures pass over the local player's own technos that it has not discovered. Only this
	// machine's player has the flag; a house's own technos are discovered on its machine as they appear.
	bool DiscoveredByOwner(const Viewer& viewer, TechnoClass* pTechno)
	{
		return viewer.House != HouseClass::CurrentPlayer || pTechno->DiscoveredByCurrentPlayer;
	}

	// Whether a techno's sight is registered on the viewer's machine (TechnoClass::unknown_bool_250).
	bool SightRegistered(const Viewer& viewer, TechnoClass* pTechno)
	{
		const auto it = viewer.Deltas.find(pTechno);
		const bool takenBack = it != viewer.Deltas.end() && it->second.SightTakenBack;
		return pTechno->unknown_bool_250 && !takenBack;
	}

	bool GeneratingGap(const Viewer& viewer, TechnoClass* pTechno)
	{
		const auto it = viewer.Deltas.find(pTechno);
		const bool deleted = it != viewer.Deltas.end() && it->second.GapDeleted;
		return pTechno->GeneratingGap && !deleted;
	}

	// TechnoClass::Reveal (0x70B1D0), which takes a techno's registered sight back.
	void TakeBackSightFor(Viewer& viewer, TechnoClass* pTechno, int unused)
	{
		if (!pTechno->IsInPlayfield || pTechno->Owner->Type->MultiplayPassive || !SightRegistered(viewer, pTechno))
			return;

		viewer.Deltas[pTechno].SightTakenBack = true;
		if (pTechno->LastSightRange)
		{
			Reveal(false, pTechno->LastSightCoords, pTechno->LastSightRange, pTechno->Owner, false,
				unused != 0, false, true, true, &viewer);
		}
	}

	// The range Reveal_In_Range (0x70AF50) works out, without storing SightIncrease as it does.
	int SightRangeOf(TechnoClass* pTechno)
	{
		auto const pType = pTechno->GetTechnoType();
		const int increase = 10 * (pTechno->Location.Z / RulesClass::Instance->LeptonsPerSightIncrease);
		const char sightIncrease = static_cast<char>(increase);
		int range = static_cast<int>(pType->Sight * (sightIncrease * 0.01 + 1.0));

		auto const& veterancy = pTechno->Veterancy;
		if (veterancy.IsVeteran() || veterancy.IsElite())
		{
			const bool sight = (veterancy.IsVeteran() && pType->VeteranAbilities.SIGHT)
				|| (veterancy.IsElite() && (pType->VeteranAbilities.SIGHT || pType->EliteAbilities.SIGHT));

			if (sight && RulesClass::Instance->VeteranSight != 0.0)
				range = static_cast<int>(range * RulesClass::Instance->VeteranSight);
		}

		return range;
	}

	// Reveal_In_Range on the viewer's machine: sights the techno where it stands unless its sight is still
	// registered there, or reveals for another house.
	void SightFor(Viewer& viewer, TechnoClass* pTechno, bool toOtherHouse, int unused)
	{
		if (!pTechno->IsInPlayfield || pTechno->Owner->Type->MultiplayPassive || !pTechno->GetTechnoType()->Sight)
			return;

		const int range = SightRangeOf(pTechno);
		if (!SightRegistered(viewer, pTechno))
		{
			auto it = viewer.Deltas.find(pTechno);
			if (it != viewer.Deltas.end())
				it->second.SightTakenBack = false;

			if (range)
			{
				Reveal(false, pTechno->Location, range, toOtherHouse ? viewer.House : pTechno->Owner, false,
					unused != 0, false, true, false, &viewer);
			}
		}
		else if (toOtherHouse && range)
		{
			Reveal(false, pTechno->Location, range, viewer.House, false, unused != 0, false, true, false, &viewer);
		}
	}

	// 0x4ADEE0 on the viewer's machine: its own sights and its allies' buildings' taken back, every gap
	// deleted.
	void GapGensFor(Viewer& viewer, bool unitsOnly, int unused)
	{
		auto& technos = TechnoClass::Array;
		for (int i = 0; i < technos.Count; ++i)
		{
			TechnoClass* const pTechno = technos.Items[i];
			if (!pTechno || pTechno->InLimbo || (IsBuilding(pTechno) && unitsOnly))
				continue;

			auto const pType = pTechno->GetTechnoType();
			if (pTechno->Owner == viewer.House)
			{
				if (!DiscoveredByOwner(viewer, pTechno))
					continue;

				TakeBackSightFor(viewer, pTechno, 0);
				if (pType->GapGenerator && GeneratingGap(viewer, pTechno))
				{
					viewer.Deltas[pTechno].GapDeleted = true;
					DeleteGapFor(viewer, pTechno);
				}
			}
			else if (IsBuilding(pTechno) && RulesClass::Instance->AllyReveal && pTechno->Owner->IsAlliedWith(viewer.House))
			{
				TakeBackSightFor(viewer, pTechno, unused);
			}
			else if (pType->GapGenerator && GeneratingGap(viewer, pTechno))
			{
				viewer.Deltas[pTechno].GapDeleted = true;
				DeleteGapFor(viewer, pTechno);
			}
		}
	}

	void CreateGapIfOff(Viewer& viewer, TechnoClass* pTechno)
	{
		if (GeneratingGap(viewer, pTechno) || !pTechno->IsPowerOnline())
			return;

		auto it = viewer.Deltas.find(pTechno);
		if (it != viewer.Deltas.end())
			it->second.GapDeleted = false;

		CreateGapFor(viewer, pTechno);
	}

	// Completely_All_To_Look (0x4ADCD0) on the viewer's machine.
	void LookAllFor(Viewer& viewer, bool unitsOnly, int unused)
	{
		auto& technos = TechnoClass::Array;
		for (int i = 0; i < technos.Count; ++i)
		{
			TechnoClass* const pTechno = technos.Items[i];
			if (!pTechno || pTechno->InLimbo || (IsBuilding(pTechno) && unitsOnly))
				continue;

			auto const pType = pTechno->GetTechnoType();
			if (pTechno->Owner == viewer.House)
			{
				if (!DiscoveredByOwner(viewer, pTechno))
					continue;

				SightFor(viewer, pTechno, false, 0);
				if (pType->GapGenerator)
					CreateGapIfOff(viewer, pTechno);
			}
			else if (IsBuilding(pTechno) && RulesClass::Instance->AllyReveal && pTechno->Owner->IsAlliedWith(viewer.House))
			{
				SightFor(viewer, pTechno, false, unused);
			}
			else if (IsBuilding(pTechno) && pType->RevealToAll)
			{
				SightFor(viewer, pTechno, true, 0);
			}
			else if (pType->GapGenerator)
			{
				CreateGapIfOff(viewer, pTechno);
			}
		}

		viewer.Deltas.clear();
	}

	// Clear_Shroud (0x577D90) on the viewer's machine: the spy satellite.
	void ClearShroudFor(Viewer& viewer)
	{
		if (viewer.Visionary)
			return;

		GapGensFor(viewer, false, 0);
		viewer.Visionary = true;

		const CheatCells cheat;
		for (const int index : Tracker.MapCells)
		{
			if (!cheat.Allowed(MapClass::Instance.Cells[index]->MapCoords))
				continue;

			CellState& cell = viewer.Cells[index];
			cell.Counter = 0;
			cell.Gaps = 0;
			cell.Alt |= AltClear;
			cell.Flags |= FlagRevealed;
		}

		LookAllFor(viewer, false, 0);
		ShroudView::TouchAll(viewer.House);
	}

	// Reset_Shroud (0x577AB0) on the viewer's machine: the spy satellite lost, a darkness crate.
	void ResetShroudFor(Viewer& viewer)
	{
		GapGensFor(viewer, false, 0);

		for (const int index : Tracker.MapCells)
		{
			CellState& cell = viewer.Cells[index];
			cell.Flags &= ~FlagRevealed;
			cell.Alt &= ~AltClear;
			cell.Counter = 1;
			cell.Gaps = 0;
		}

		LookAllFor(viewer, false, 0);
		viewer.Visionary = false;
		ShroudView::TouchAll(viewer.House);
	}

	// AdjacentCell (0x89F688): the order Map_Cell walks a cell's neighbours in.
	constexpr CellStruct Adjacent[] = {
		{ 0, -1 }, { 1, -1 }, { 1, 0 }, { 1, 1 }, { 0, 1 }, { -1, 1 }, { -1, 0 }, { -1, -1 },
	};

	// DisplayClass::Map_Cell (0x4AA050), Clear_Shroud_0's: maps the cell and clears its neighbours'
	// shroud edge, mapping in turn a neighbour that would otherwise show a lone shroud piece. Off the map
	// it maps the InvalidCell, as the original's lookups do. The original recurses; this keeps its frames
	// on a list, in the same order, since a chain along a map edge can run for hundreds of cells.
	void MapCellWhole(Viewer& viewer, CellStruct start)
	{
		struct Frame
		{
			CellStruct At;
			int Next;
		};

		static std::vector<Frame> frames;
		frames.clear();

		auto enter = [&viewer](CellStruct at)
		{
			CellState& cell = StateAt(viewer, at);
			cell.Alt |= AltMapped;
			if (ShroudShadow(viewer, at) == -1)
				cell.Alt |= AltNoFog;

			frames.push_back({ at, 0 });
		};

		enter(start);
		while (!frames.empty())
		{
			const size_t top = frames.size() - 1;
			if (frames[top].Next == 8)
			{
				frames.pop_back();
				continue;
			}

			const CellStruct at = frames[top].At;
			const CellStruct step = Adjacent[frames[top].Next++];
			const CellStruct nextAt { static_cast<short>(at.X + step.X), static_cast<short>(at.Y + step.Y) };
			CellState& next = StateAt(viewer, nextAt);
			if (next.Alt & AltNoFog)
				continue;

			const int shadow = ShroudShadow(viewer, nextAt);
			if (shadow == -1)
			{
				if (next.Alt & AltMapped)
					next.Alt |= AltNoFog;
				else
					enter(nextAt);
			}
			else if (shadow != -2 && !(next.Alt & AltMapped))
			{
				enter(nextAt);
			}
		}
	}

	// Clear_Shroud_0 (0x577F30) on the viewer's machine: a defeated player sees the whole map.
	void ClearShroudWholeFor(Viewer& viewer)
	{
		if (viewer.Visionary)
			return;

		viewer.Visionary = true;
		const CheatCells cheat;
		for (const int index : Tracker.MapCells)
		{
			if (cheat.Allowed(MapClass::Instance.Cells[index]->MapCoords))
				MapCellWhole(viewer, CoordsOf(index));
		}

		ShroudView::TouchAll(viewer.House);
	}

	// Bugfixes.DefeatedGapShroud.cpp's reset on the viewer's machine when its house is defeated: no gap
	// covers a cell any more and no cell waits to go black again.
	void ForgetGapsFor(Viewer& viewer)
	{
		for (const int index : Tracker.AllCells)
		{
			viewer.Cells[index].Gaps = 0;
			viewer.Cells[index].Flags &= ~FlagToShroud;
		}

		viewer.Invalid.Gaps = 0;
		viewer.Invalid.Flags &= ~FlagToShroud;
		ShroudView::TouchAll(viewer.House);
	}

	// 0x578100 on every machine, every 120 frames: cells marked to go black again do.
	void RegrowFor(Viewer& viewer)
	{
		for (const int index : Tracker.MapCells)
		{
			CellState& cell = viewer.Cells[index];
			if (cell.Flags & FlagToShroud)
			{
				cell.Alt &= ~AltClear;
				cell.Flags &= ~(FlagRevealed | FlagToShroud);
			}
		}

		ShroudView::TouchAll(viewer.House);
	}

	// The copies from the real cells for the local player and from what the technos on the map show for
	// everyone else: their registered sights and the gaps covering them. What a house saw earlier and
	// walked away from is lost; this is only used when there is no saved copy (a load from a save made
	// without them).
	void Rebuild()
	{
		for (auto& viewer : Tracker.Viewers)
		{
			viewer.Deltas.clear();
			viewer.Visionary = viewer.House->Visionary != 0;

			if (viewer.House == HouseClass::CurrentPlayer && !ShroudView::IsShowingAnotherHouse())
			{
				for (const int index : Tracker.AllCells)
					viewer.Cells[index] = StateOfRealCell(*MapClass::Instance.Cells[index]);

				viewer.Invalid = StateOfRealCell(MapClass::InvalidCell);
				continue;
			}

			for (const int index : Tracker.AllCells)
				viewer.Cells[index] = CellState {};

			viewer.Invalid = CellState {};
			if (viewer.House->SpySatActive || viewer.House->Defeated)
			{
				for (const int index : Tracker.MapCells)
				{
					CellState& cell = viewer.Cells[index];
					cell.Counter = 0;
					cell.Alt |= AltClear;
					cell.Flags |= FlagRevealed;
				}
			}

			auto& technos = TechnoClass::Array;
			for (int i = 0; i < technos.Count; ++i)
			{
				TechnoClass* const pTechno = technos.Items[i];
				if (!pTechno || pTechno->InLimbo)
					continue;

				if (pTechno->unknown_bool_250 && pTechno->LastSightRange && !pTechno->Owner->Type->MultiplayPassive)
				{
					Reveal(false, pTechno->LastSightCoords, pTechno->LastSightRange, pTechno->Owner, false, false,
						false, true, false, &viewer);
				}

				if (pTechno->GetTechnoType()->GapGenerator && pTechno->GeneratingGap)
					CreateGapFor(viewer, pTechno);
			}
		}

		Debug::Log("[ShroudTracker] Rebuilt the shroud copies on frame %d from the map's current sights.\n",
			static_cast<int>(Unsorted::CurrentFrame));
	}

	void Start()
	{
		Tracker.Active = false;
		Tracker.Viewers.clear();
		Tracker.ViewerOfHouse.clear();
		Tracker.Suppress = 0;

		if (!Tracker.PatchesApplied || !Perf::MapRevealer::IsApplied())
			return;

		const bool playback = ReplaySystem::IsPlaybackRequested();
		const bool spectator = Spawner::Enabled && HouseClass::CurrentPlayer && HouseClass::CurrentPlayer->IsObserver();
		if (!playback && !spectator)
			return;

		if (ScenarioClass::Instance->SpecialFlags.FogOfWar)
		{
			Debug::Log("[ShroudTracker] Fog of war is on; per-player shroud is not kept.\n");
			return;
		}

		// Houses can be assigned before the map is read; the start after it counts.
		BuildMapCells();
		if (Tracker.AllCells.empty())
			return;

		auto& houses = HouseClass::Array;
		Tracker.ViewerOfHouse.assign(houses.Count, -1);
		for (int i = 0; i < houses.Count; ++i)
		{
			HouseClass* const pHouse = houses.Items[i];
			if (!pHouse || pHouse->Type->MultiplayPassive)
				continue;

			Tracker.ViewerOfHouse[i] = static_cast<int>(Tracker.Viewers.size());
			Viewer& viewer = Tracker.Viewers.emplace_back();
			viewer.House = pHouse;
			viewer.HouseIndex = i;
			viewer.Cells.assign(CellCount, CellState {});
			viewer.Visionary = pHouse->Visionary != 0;
			viewer.Invalid = StateOfRealCell(MapClass::InvalidCell);
		}

		Tracker.Active = true;
		Debug::Log("[ShroudTracker] Keeping the shroud of %d houses (%d map cells) for the %s.\n",
			static_cast<int>(Tracker.Viewers.size()), static_cast<int>(Tracker.AllCells.size()),
			playback ? "replay viewer" : "spectator");
	}

	// The procedures are replaced with these, called with the original's arguments. Each plays out what
	// the procedure does on every machine it runs on, then runs the original with the reveals and gaps it
	// makes not counted again.
	void* GapGensOriginal = nullptr;
	void* LookAllOriginal = nullptr;
	void* ResetShroudOriginal = nullptr;
	void* ClearShroudOriginal = nullptr;
	void* ClearShroudWholeOriginal = nullptr;
	void* RegrowOriginal = nullptr;

	// Where HouseClass::AI runs Completely_All_To_Look for the local player alone (0x4F935A).
	constexpr DWORD HouseAILookAllReturn = 0x4F935F;

	template <typename Original, typename... Args>
	void RunOriginal(void* pOriginal, Args... args)
	{
		++Tracker.Suppress;
		reinterpret_cast<Original>(pOriginal)(args...);
		--Tracker.Suppress;
	}

	void __fastcall GapGensWrapper(DisplayClass* pThis, void*, char unitsOnly, int unused)
	{
		if (Tracker.Active && !Tracker.Suppress)
		{
			for (auto& viewer : Tracker.Viewers)
				GapGensFor(viewer, unitsOnly != 0, unused);
		}

		RunOriginal<void(__thiscall*)(DisplayClass*, char, int)>(GapGensOriginal, pThis, unitsOnly, unused);
		if (Tracker.Active && !Tracker.Suppress)
			{ ShroudView::TouchAll(nullptr); ShroudView::Flush(); }
	}

	void __fastcall LookAllWrapper(DisplayClass* pThis, void*, char unitsOnly, int unused)
	{
		const DWORD caller = reinterpret_cast<DWORD>(_ReturnAddress());
		if (Tracker.Active && !Tracker.Suppress)
		{
			if (caller == HouseAILookAllReturn)
			{
				if (Viewer* const pViewer = ViewerOf(HouseClass::CurrentPlayer))
					LookAllFor(*pViewer, unitsOnly != 0, unused);
			}
			else
			{
				for (auto& viewer : Tracker.Viewers)
					LookAllFor(viewer, unitsOnly != 0, unused);
			}
		}

		RunOriginal<void(__thiscall*)(DisplayClass*, char, int)>(LookAllOriginal, pThis, unitsOnly, unused);
		if (Tracker.Active && !Tracker.Suppress)
			{ ShroudView::TouchAll(nullptr); ShroudView::Flush(); }
	}

	// A procedure for one house, which with no house means each machine's own player.
	template <typename Emulate>
	void ForHouse(HouseClass* pHouse, Emulate emulate)
	{
		if (!Tracker.Active || Tracker.Suppress)
			return;

		if (!pHouse)
		{
			for (auto& viewer : Tracker.Viewers)
				emulate(viewer);
		}
		else if (Viewer* const pViewer = ViewerOf(pHouse))
		{
			emulate(*pViewer);
		}
	}

	void __fastcall ResetShroudWrapper(MapClass* pThis, void*, HouseClass* pHouse)
	{
		ForHouse(pHouse, ResetShroudFor);
		RunOriginal<void(__thiscall*)(MapClass*, HouseClass*)>(ResetShroudOriginal, pThis, pHouse);
		if (Tracker.Active && !Tracker.Suppress)
			{ ShroudView::TouchAll(nullptr); ShroudView::Flush(); }
	}

	void __fastcall ClearShroudWrapper(MapClass* pThis, void*, HouseClass* pHouse)
	{
		ForHouse(pHouse, ClearShroudFor);
		RunOriginal<void(__thiscall*)(MapClass*, HouseClass*)>(ClearShroudOriginal, pThis, pHouse);
		if (Tracker.Active && !Tracker.Suppress)
			{ ShroudView::TouchAll(nullptr); ShroudView::Flush(); }
	}

	void __fastcall ClearShroudWholeWrapper(MapClass* pThis, void*, HouseClass* pHouse)
	{
		ForHouse(pHouse, ClearShroudWholeFor);
		RunOriginal<void(__thiscall*)(MapClass*, HouseClass*)>(ClearShroudWholeOriginal, pThis, pHouse);
		if (Tracker.Active && !Tracker.Suppress)
			{ ShroudView::TouchAll(nullptr); ShroudView::Flush(); }
	}

	void __fastcall RegrowWrapper(MapClass* pThis, void*)
	{
		if (Tracker.Active && !Tracker.Suppress)
		{
			for (auto& viewer : Tracker.Viewers)
				RegrowFor(viewer);
		}

		// The original also recomputes every cell's shroud shape; while another house is shown that
		// must come from the shown copy, which ShroudView keeps in the cells.
		RunOriginal<void(__thiscall*)(MapClass*)>(RegrowOriginal, pThis);
		if (Tracker.Active && !Tracker.Suppress)
			{ ShroudView::TouchAll(nullptr); ShroudView::Flush(); }
	}

	// Ares' own MapRevealer::Reveal0 and Reveal1 (Ares.dll 0x10069660, 0x10069B50), which Ares calls
	// directly - its super weapons' reveals, for one - instead of through the game's functions that
	// Perf.MapRevealer takes over. Its thiscall object only holds what the coordinates give.
	void* AresReveal0Original = nullptr;
	void* AresReveal1Original = nullptr;

	void __fastcall AresReveal0Wrapper(void* pThis, void*, const CoordStruct& coords, int radius, HouseClass* pHouse,
		bool onlyOutline, bool unknown, bool fog, bool allowRevealByHeight, bool add)
	{
		ShroudTracker::OnReveal(true, coords, radius, pHouse, onlyOutline, unknown, fog, allowRevealByHeight, add);
		reinterpret_cast<void(__thiscall*)(void*, const CoordStruct&, int, HouseClass*, bool, bool, bool, bool, bool)>(
			AresReveal0Original)(pThis, coords, radius, pHouse, onlyOutline, unknown, fog, allowRevealByHeight, add);
		ShroudView::Flush();
	}

	void __fastcall AresReveal1Wrapper(void* pThis, void*, const CoordStruct& coords, int radius, HouseClass* pHouse,
		bool onlyOutline, bool fog, bool allowRevealByHeight, bool add)
	{
		ShroudTracker::OnReveal(false, coords, radius, pHouse, onlyOutline, false, fog, allowRevealByHeight, add);
		reinterpret_cast<void(__thiscall*)(void*, const CoordStruct&, int, HouseClass*, bool, bool, bool, bool)>(
			AresReveal1Original)(pThis, coords, radius, pHouse, onlyOutline, fog, allowRevealByHeight, add);
		ShroudView::Flush();
	}

	// Ares' psychic reveal (SW_PsychicReveal::Activate, Ares.dll 0x10076200) does not go through a reveal
	// function: when the launching house counts for the local player (the same test as
	// RevealCountsFor), it walks the super weapon's range itself and calls MapRevealer's per-cell step
	// (0x1006A440) on each cell, once to reveal and once to take back. The cells are found by running it
	// once more with the local player taken to be the owner and the step only noting the cell, then
	// played onto every copy the owner's reveals count for.
	struct AresCellStep
	{
		CellStruct Cell;
		bool Fog;
		bool Add;
	};

	bool RecordingAresSteps = false;
	std::vector<AresCellStep> AresSteps;
	void* AresCellStepOriginal = nullptr;
	DWORD* pPsychicRevealSlot = nullptr;
	DWORD PsychicRevealOriginal = 0;

	int __stdcall AresCellStepWrapper(CellClass* pCell, char fog, int add)
	{
		if (RecordingAresSteps)
		{
			AresSteps.push_back({ pCell->MapCoords, fog != 0, (add & 0xFF) != 0 });
			return 0;
		}

		return reinterpret_cast<int(__stdcall*)(CellClass*, char, int)>(AresCellStepOriginal)(pCell, fog, add);
	}

	using PsychicRevealActivate = char(__thiscall*)(void*, SuperClass*, int, int);

	char __fastcall PsychicRevealWrapper(void* pThis, void*, SuperClass* pSuper, int cell, int player)
	{
		auto const original = reinterpret_cast<PsychicRevealActivate>(PsychicRevealOriginal);
		HouseClass* const pOwner = pSuper ? pSuper->Owner : nullptr;
		if (Tracker.Active && !Tracker.Suppress && pOwner)
		{
			AresSteps.clear();
			HouseClass* const pPlayer = HouseClass::CurrentPlayer;
			HouseClass::CurrentPlayer = pOwner;
			RecordingAresSteps = true;
			original(pThis, pSuper, cell, player);
			RecordingAresSteps = false;
			HouseClass::CurrentPlayer = pPlayer;

			const CheatCells cheat;
			for (auto& viewer : Tracker.Viewers)
			{
				if (!RevealCountsFor(pOwner, viewer.House))
					continue;

				for (auto const& step : AresSteps)
				{
					const int index = IndexOf(step.Cell);
					if (!step.Fog && RealCell(index) && cheat.Allowed(step.Cell))
						MapCell(viewer, index, step.Add);
				}

				ShroudView::TouchAll(viewer.House);
			}
		}

		const char result = original(pThis, pSuper, cell, player);
		ShroudView::TouchAll(nullptr);
		ShroudView::Flush();
		return result;
	}

	// A copy of a function's first instructions followed by a jump to the rest, so the original can be
	// called once its entry jumps to a wrapper. Only for entries whose first instructions have no
	// relative operand, checked against the bytes expected.
	void* Reroute(DWORD address, std::initializer_list<BYTE> expected, void* pWrapper)
	{
		const size_t stolen = expected.size();
		if (memcmp(reinterpret_cast<const void*>(address), expected.begin(), stolen) != 0)
		{
			Debug::Log("[ShroudTracker] 0x%X is not the code expected (hooked by something else?).\n", address);
			return nullptr;
		}

		auto const pTrampoline = static_cast<BYTE*>(VirtualAlloc(nullptr, stolen + 5, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
		if (!pTrampoline)
			return nullptr;

		memcpy(pTrampoline, reinterpret_cast<const void*>(address), stolen);
		pTrampoline[stolen] = 0xE9;
		*reinterpret_cast<DWORD*>(pTrampoline + stolen + 1) = address + stolen - reinterpret_cast<DWORD>(pTrampoline + stolen + 5);
		FlushInstructionCache(GetCurrentProcess(), pTrampoline, stolen + 5);

		Patch::Apply_LJMP(address, pWrapper);
		return pTrampoline;
	}
}

void ShroudTracker::Apply()
{
	if (!Perf::MapRevealer::IsApplied())
	{
		Debug::Log("[ShroudTracker] The MapRevealer takeover is not in place; per-player shroud is off.\n");
		return;
	}

	struct Target
	{
		DWORD Address;
		std::initializer_list<BYTE> Expected;
		void* Wrapper;
		void** Original;
	};

	const Target targets[] = {
		// push ebx; mov ebx, TechnoVector.ActiveCount
		{ 0x4ADEE0, { 0x53, 0x8B, 0x1D, 0x88, 0xEC, 0xA8, 0x00 }, reinterpret_cast<void*>(GapGensWrapper), &GapGensOriginal },
		// sub esp, 24h; push ebx; mov ebx, TechnoVector.ActiveCount
		{ 0x4ADCD0, { 0x83, 0xEC, 0x24, 0x53, 0x8B, 0x1D, 0x88, 0xEC, 0xA8, 0x00 }, reinterpret_cast<void*>(LookAllWrapper), &LookAllOriginal },
		// mov eax, [esp+4]; push ebx
		{ 0x577AB0, { 0x8B, 0x44, 0x24, 0x04, 0x53 }, reinterpret_cast<void*>(ResetShroudWrapper), &ResetShroudOriginal },
		{ 0x577D90, { 0x8B, 0x44, 0x24, 0x04, 0x53 }, reinterpret_cast<void*>(ClearShroudWrapper), &ClearShroudOriginal },
		{ 0x577F30, { 0x8B, 0x44, 0x24, 0x04, 0x53 }, reinterpret_cast<void*>(ClearShroudWholeWrapper), &ClearShroudWholeOriginal },
		// sub esp, 14h; push ebx; push esi
		{ 0x578100, { 0x83, 0xEC, 0x14, 0x53, 0x56 }, reinterpret_cast<void*>(RegrowWrapper), &RegrowOriginal },
	};

	for (auto const& target : targets)
	{
		if (memcmp(reinterpret_cast<const void*>(target.Address), target.Expected.begin(), target.Expected.size()) != 0)
		{
			Debug::Log("[ShroudTracker] 0x%X is not the code expected (hooked by something else?); per-player shroud is off.\n",
				target.Address);
			return;
		}
	}

	for (auto const& target : targets)
		*target.Original = Reroute(target.Address, target.Expected, target.Wrapper);

	// Perf.MapRevealer has checked this is Ares 3.0p1, whose two functions start
	// push ebp; mov ebp, esp; and esp, -8.
	const DWORD ares = reinterpret_cast<DWORD>(GetModuleHandleA("Ares.dll"));
	AresReveal0Original = ares ? Reroute(ares + 0x69660, { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8 }, reinterpret_cast<void*>(AresReveal0Wrapper)) : nullptr;
	AresReveal1Original = ares ? Reroute(ares + 0x69B50, { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8 }, reinterpret_cast<void*>(AresReveal1Wrapper)) : nullptr;

	// push esi; mov esi, [esp+8]
	AresCellStepOriginal = ares ? Reroute(ares + 0x6A440, { 0x56, 0x8B, 0x74, 0x24, 0x08 }, reinterpret_cast<void*>(AresCellStepWrapper)) : nullptr;

	// The psychic reveal's Activate in SW_PsychicReveal's vtable.
	pPsychicRevealSlot = ares ? reinterpret_cast<DWORD*>(ares + 0xAA174) : nullptr;
	if (pPsychicRevealSlot && *pPsychicRevealSlot == ares + 0x76200)
	{
		DWORD protection = 0;
		VirtualProtect(pPsychicRevealSlot, sizeof(DWORD), PAGE_EXECUTE_READWRITE, &protection);
		PsychicRevealOriginal = *pPsychicRevealSlot;
		*pPsychicRevealSlot = reinterpret_cast<DWORD>(PsychicRevealWrapper);
		VirtualProtect(pPsychicRevealSlot, sizeof(DWORD), protection, &protection);
	}

	Tracker.PatchesApplied = AresReveal0Original && AresReveal1Original && AresCellStepOriginal && PsychicRevealOriginal
		&& std::all_of(std::begin(targets), std::end(targets), [](const Target& target) { return *target.Original != nullptr; });
}

bool ShroudTracker::IsActive()
{
	return Tracker.Active;
}

const CellState* ShroudTracker::StateOf(const HouseClass* pHouse)
{
	if (!Tracker.Active)
		return nullptr;

	const Viewer* const pViewer = ViewerOf(pHouse);
	return pViewer ? pViewer->Cells.data() : nullptr;
}

const CellState* ShroudTracker::InvalidStateOf(const HouseClass* pHouse)
{
	const Viewer* const pViewer = Tracker.Active ? ViewerOf(pHouse) : nullptr;
	return pViewer ? &pViewer->Invalid : nullptr;
}

bool ShroudTracker::IsVisionary(const HouseClass* pHouse)
{
	const Viewer* const pViewer = Tracker.Active ? ViewerOf(pHouse) : nullptr;
	return pViewer && pViewer->Visionary;
}

const std::vector<int>& ShroudTracker::MapCells()
{
	return Tracker.AllCells;
}

void ShroudTracker::OnReveal(bool area0, const CoordStruct& coords, int radius, HouseClass* pHouse, bool onlyOutline,
	bool unknown, bool fog, bool allowRevealByHeight, bool add)
{
	if (!Tracker.Active || Tracker.Suppress)
		return;

	Reveal(area0, coords, radius, pHouse, onlyOutline, unknown, fog, allowRevealByHeight, add, nullptr);
}

void ShroudTracker::OnGameLoaded()
{
	if (!Tracker.Active || !RebindHouses())
		return;

	BuildMapCells();
	Rebuild();
	{ ShroudView::TouchAll(nullptr); ShroudView::Flush(); }
}

void ShroudTracker::Serialize(std::vector<unsigned char>& out)
{
	out.clear();
	if (!Tracker.Active)
		return;

	auto put = [&out](const void* pData, size_t size)
	{
		auto const pBytes = static_cast<const unsigned char*>(pData);
		out.insert(out.end(), pBytes, pBytes + size);
	};

	const uint32_t viewers = static_cast<uint32_t>(Tracker.Viewers.size());
	const uint32_t cells = static_cast<uint32_t>(Tracker.AllCells.size());
	put(&viewers, sizeof(viewers));
	put(&cells, sizeof(cells));
	for (auto const& viewer : Tracker.Viewers)
	{
		const int32_t house = viewer.House->ArrayIndex;
		const uint8_t visionary = viewer.Visionary;
		put(&house, sizeof(house));
		put(&visionary, sizeof(visionary));
		put(&viewer.Invalid, sizeof(CellState));
		for (const int index : Tracker.AllCells)
			put(&viewer.Cells[index], sizeof(CellState));
	}
}

bool ShroudTracker::Deserialize(const std::vector<unsigned char>& in)
{
	if (!Tracker.Active || !RebindHouses())
		return false;

	BuildMapCells();

	size_t at = 0;
	auto get = [&in, &at](void* pData, size_t size)
	{
		if (at + size > in.size())
			return false;

		memcpy(pData, in.data() + at, size);
		at += size;
		return true;
	};

	uint32_t viewers = 0, cells = 0;
	if (!get(&viewers, sizeof(viewers)) || !get(&cells, sizeof(cells))
		|| viewers != Tracker.Viewers.size() || cells != Tracker.AllCells.size())
	{
		Rebuild();
		return false;
	}

	for (auto& viewer : Tracker.Viewers)
	{
		int32_t house = -1;
		uint8_t visionary = 0;
		if (!get(&house, sizeof(house)) || !get(&visionary, sizeof(visionary)) || house != viewer.House->ArrayIndex
			|| !get(&viewer.Invalid, sizeof(CellState)))
		{
			Rebuild();
			return false;
		}

		viewer.Visionary = visionary != 0;
		viewer.Deltas.clear();
		for (const int index : Tracker.AllCells)
		{
			if (!get(&viewer.Cells[index], sizeof(CellState)))
			{
				Rebuild();
				return false;
			}
		}
	}

	{ ShroudView::TouchAll(nullptr); ShroudView::Flush(); }
	return true;
}

namespace ShroudTracker
{
	// Called once houses are assigned, before anything on the map has looked around.
	void OnHousesAssigned()
	{
		Start();
	}

	// From the gap hooks below.
	void OnGapCreated(TechnoClass* pTechno)
	{
		if (!Tracker.Active || Tracker.Suppress)
			return;

		for (auto& viewer : Tracker.Viewers)
			CreateGapFor(viewer, pTechno);

		ShroudView::Flush();
	}

	void OnGapDeleted(TechnoClass* pTechno)
	{
		if (!Tracker.Active || Tracker.Suppress)
			return;

		for (auto& viewer : Tracker.Viewers)
			DeleteGapFor(viewer, pTechno);

		ShroudView::Flush();
	}

	void OnHouseDefeated(HouseClass* pHouse)
	{
		if (!Tracker.Active || Tracker.Suppress)
			return;

		Viewer* const pViewer = ViewerOf(pHouse);
		if (!pViewer)
			return;

		ForgetGapsFor(*pViewer);

		// The house's machine clears its map next (Clear_Shroud_0, 0x4FC20F). This machine's own run of it
		// reaches the wrapper for the local player only, so another house's copy is cleared here.
		if (pHouse != HouseClass::CurrentPlayer)
			ClearShroudWholeFor(*pViewer);

		ShroudView::Flush();
	}
}

// Create_Gap and Delete_Gap, past their cell loops, where only the calls that changed cells arrive and
// Ares has set GapRadius. ESI is the techno. The stolen instruction is mov eax, PlayerPtr.
DEFINE_HOOK(0x6FB433, TechnoClass_CreateGap_ShroudTracker, 0x5)
{
	GET(TechnoClass*, pThis, ESI);
	ShroudTracker::OnGapCreated(pThis);
	return 0;
}

DEFINE_HOOK(0x6FB710, TechnoClass_DeleteGap_ShroudTracker, 0x5)
{
	GET(TechnoClass*, pThis, ESI);
	ShroudTracker::OnGapDeleted(pThis);
	return 0;
}
