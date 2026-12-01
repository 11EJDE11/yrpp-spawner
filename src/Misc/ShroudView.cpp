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

#include "ShroudView.h"
#include "ShroudTracker.h"

#include <Replay/ReplaySystem.h>

#include <CellClass.h>
#include <ColorScheme.h>
#include <HouseClass.h>
#include <HouseTypeClass.h>
#include <MapClass.h>
#include <MessageListClass.h>
#include <RadarClass.h>
#include <RulesClass.h>
#include <StringTable.h>
#include <TacticalClass.h>

#include <Utilities/Debug.h>

#include <algorithm>
#include <cwchar>
#include <vector>

namespace
{
	using namespace ShroudTracker;

	constexpr int CellCount = MapClass::MaxCells;

	struct State
	{
		// The house painted into the cells of a live spectator, or null for the observer's own.
		HouseClass* Painted = nullptr;
		std::vector<unsigned char> Dirty;
		std::vector<int> DirtyList;
		bool AllDirty = false;
		std::vector<unsigned char> ShapeDirty;
		std::vector<int> ShapeList;
		std::vector<int> RadarList;
	} View;

	bool Painting()
	{
		return View.Painted && ShroudTracker::IsActive();
	}

	CellClass* RealCell(int index)
	{
		return (index >= 0 && index < CellCount) ? MapClass::Instance.Cells[index] : nullptr;
	}

	void EnsureBuffers()
	{
		if (View.Dirty.size() != CellCount)
		{
			View.Dirty.assign(CellCount, static_cast<unsigned char>(0));
			View.ShapeDirty.assign(CellCount, static_cast<unsigned char>(0));
		}
	}

	void MarkShape(int index)
	{
		const int x = index & 511;
		const int y = index >> 9;
		for (int dy = -1; dy <= 1; ++dy)
		{
			for (int dx = -1; dx <= 1; ++dx)
			{
				const int at = (x + dx) + ((y + dy) << 9);
				if (RealCell(at) && !View.ShapeDirty[at])
				{
					View.ShapeDirty[at] = 1;
					View.ShapeList.push_back(at);
				}
			}
		}
	}

	// One cell from the copy. The regrowth marks are left out while painting: the game's own regrowth pass
	// would black out cells for the observer and announce what it finds there to the observer's house.
	void WriteCell(int index, const CellState& copy, bool withRegrowth)
	{
		CellClass* const pCell = MapClass::Instance.Cells[index];
		const unsigned int oldAlt = static_cast<unsigned int>(pCell->AltFlags);
		const unsigned int flagsMask = withRegrowth ? FlagTracked : FlagRevealed;
		const unsigned int newAlt = (oldAlt & ~static_cast<unsigned int>(AltClear)) | copy.Alt;
		const unsigned int newFlags = (static_cast<unsigned int>(pCell->Flags) & ~static_cast<unsigned int>(FlagTracked))
			| (copy.Flags & flagsMask);

		pCell->AltFlags = static_cast<AltCellFlags>(newAlt);
		pCell->Flags = static_cast<CellFlags>(newFlags);
		pCell->ShroudCounter = copy.Counter;
		pCell->GapsCoveringThisCell = static_cast<DWORD>(static_cast<int>(copy.Gaps));

		if ((oldAlt & AltClear) != (newAlt & AltClear))
		{
			MarkShape(index);
			View.RadarList.push_back(index);
		}
	}

	// The shroud edge shapes around written cells, as Map_Cell keeps them (0x4A9CA0).
	void RefreshShapes(bool radarPixels)
	{
		for (const int index : View.ShapeList)
		{
			View.ShapeDirty[index] = 0;
			CellClass* const pCell = MapClass::Instance.Cells[index];
			const char shadow = TacticalClass::Instance->GetOcclusion(pCell->MapCoords, false);
			if (pCell->Visibility != shadow)
			{
				pCell->Visibility = shadow;
				pCell->VisibilityChanged = true;
				TacticalClass::Instance->RegisterCellAsVisible(pCell);
			}
		}

		View.ShapeList.clear();

		if (radarPixels)
		{
			// RadarClass 0x6565A0 redraws the minimap pixels of one cell.
			using RadarCell = void(__thiscall*)(RadarClass*, CellStruct*);
			for (const int index : View.RadarList)
				reinterpret_cast<RadarCell>(0x6565A0)(&RadarClass::Instance, &MapClass::Instance.Cells[index]->MapCoords);
		}

		View.RadarList.clear();
	}

	void RedrawEverything()
	{
		// As playback's reveal does: every radar pixel from the cells (0x657CE0), and the whole view.
		using RadarUpdateMap = void(__thiscall*)(RadarClass*);
		reinterpret_cast<RadarUpdateMap>(0x657CE0)(&RadarClass::Instance);
		MapClass::Instance.MarkNeedsRedraw(1);
	}

	void WriteAll(const CellState* pCopy, bool withRegrowth)
	{
		EnsureBuffers();
		for (const int index : ShroudTracker::MapCells())
			WriteCell(index, pCopy[index], withRegrowth);

		// Every cell's shape, not only the written ones: Visibility may be stale from before.
		View.ShapeList.clear();
		for (const int index : ShroudTracker::MapCells())
		{
			if (!View.ShapeDirty[index])
			{
				View.ShapeDirty[index] = 1;
				View.ShapeList.push_back(index);
			}
		}

		RefreshShapes(false);
		RedrawEverything();
	}

	void PrintViewMessage(HouseClass* pHouse)
	{
		wchar_t text[160];
		if (pHouse)
		{
			swprintf_s(text, StringTable::TryFetchString("TXT_SHROUD_VIEW_PLAYER", L"Showing %ls's view."), pHouse->UIName);
		}
		else
		{
			wcscpy_s(text, StringTable::TryFetchString("TXT_SHROUD_VIEW_ALL", L"Showing the whole map."));
		}

		// In the player's colour: AI players often share a name.
		MessageListClass::Instance.PrintMessage(text, static_cast<int>(RulesClass::Instance->MessageDelay * 900),
			pHouse ? pHouse->ColorSchemeIndex : ColorScheme::White, true);
	}

	bool IsShowable(HouseClass* pHouse)
	{
		if (!pHouse || pHouse->Type->MultiplayPassive || pHouse->IsInitiallyObserver())
			return false;

		// Playback moves the seat, which only a human player's house can take: an AI house marked as the
		// local player's would be treated as human by its own AI.
		if (ReplaySystem::IsPlaybackActive())
			return pHouse->IsHumanPlayer;

		return ShroudTracker::StateOf(pHouse) != nullptr;
	}
}

bool ShroudView::IsShowingAnotherHouse()
{
	return Painting();
}

HouseClass* ShroudView::ShownHouse()
{
	if (ReplaySystem::IsPlaybackActive())
		return ReplaySystem::IsSpectatorView() ? nullptr : HouseClass::CurrentPlayer;

	return View.Painted;
}

int ShroudView::ShowableCount()
{
	int count = 0;
	for (int i = 0; i < HouseClass::Array.Count; ++i)
		count += IsShowable(HouseClass::Array.Items[i]);

	return count;
}

HouseClass* ShroudView::Showable(int index)
{
	for (int i = 0; i < HouseClass::Array.Count; ++i)
	{
		HouseClass* const pHouse = HouseClass::Array.Items[i];
		if (IsShowable(pHouse) && index-- == 0)
			return pHouse;
	}

	return nullptr;
}

bool ShroudView::Show(HouseClass* pHouse)
{
	if (ReplaySystem::IsPlaybackActive())
	{
		const bool done = pHouse ? ReplaySystem::SwitchSeat(pHouse) : ReplaySystem::SwitchToSpectatorView();
		if (done)
			PrintViewMessage(pHouse);

		return done;
	}

	if (!ShroudTracker::IsActive())
	{
		MessageListClass::Instance.PrintMessage(StringTable::TryFetchString("TXT_SHROUD_VIEW_UNAVAILABLE",
			L"Player views are only kept for spectators who watched from the start."),
			static_cast<int>(RulesClass::Instance->MessageDelay * 900), ColorScheme::White, true);
		return false;
	}

	HouseClass* const pPlayer = HouseClass::CurrentPlayer;
	if (pHouse == pPlayer)
		pHouse = nullptr;

	if (pHouse == View.Painted)
		return true;

	const CellState* const pCopy = ShroudTracker::StateOf(pHouse ? pHouse : pPlayer);
	if (!pCopy)
		return false;

	View.Painted = pHouse;
	View.AllDirty = false;
	for (const int index : View.DirtyList)
		View.Dirty[index] = 0;
	View.DirtyList.clear();

	// Back to the observer's own copy, regrowth marks and all, as the game keeps it for this machine.
	WriteAll(pCopy, !pHouse);

	Debug::Log("[ShroudView] Showing %ls on frame %d.\n", pHouse ? pHouse->UIName : L"the whole map",
		static_cast<int>(Unsorted::CurrentFrame));
	PrintViewMessage(pHouse);
	return true;
}

void ShroudView::Step(int direction)
{
	const int count = ShowableCount();
	if (!count)
		return;

	// -1 is the whole map, between the last house and the first.
	HouseClass* const pShown = ShownHouse();
	int at = -1;
	for (int i = 0; i < count; ++i)
	{
		if (Showable(i) == pShown)
			at = i;
	}

	int next = at + (direction < 0 ? -1 : 1);
	if (next >= count)
		next = -1;
	else if (next < -1)
		next = count - 1;

	Show(next < 0 ? nullptr : Showable(next));
}

void ShroudView::Touch(HouseClass* pHouse, CellStruct centre, int reach)
{
	if (!Painting() || View.AllDirty)
		return;

	// The painted copy changed, or the game wrote the cells for its own player.
	if (pHouse && pHouse != View.Painted && pHouse != HouseClass::CurrentPlayer)
		return;

	EnsureBuffers();
	for (int dy = -reach; dy <= reach; ++dy)
	{
		for (int dx = -reach; dx <= reach; ++dx)
		{
			const int index = (centre.X + dx) + ((centre.Y + dy) << 9);
			if (RealCell(index) && !View.Dirty[index])
			{
				View.Dirty[index] = 1;
				View.DirtyList.push_back(index);
			}
		}
	}
}

void ShroudView::TouchAll(HouseClass* pHouse)
{
	if (!Painting())
		return;

	if (pHouse && pHouse != View.Painted && pHouse != HouseClass::CurrentPlayer)
		return;

	View.AllDirty = true;
}

void ShroudView::Flush()
{
	if (!Painting())
	{
		View.AllDirty = false;
		for (const int index : View.DirtyList)
			View.Dirty[index] = 0;
		View.DirtyList.clear();
		return;
	}

	const CellState* const pCopy = ShroudTracker::StateOf(View.Painted);
	if (!pCopy)
		return;

	EnsureBuffers();
	if (View.AllDirty)
	{
		for (const int index : ShroudTracker::MapCells())
			WriteCell(index, pCopy[index], false);
	}
	else
	{
		for (const int index : View.DirtyList)
			WriteCell(index, pCopy[index], false);
	}

	View.AllDirty = false;
	for (const int index : View.DirtyList)
		View.Dirty[index] = 0;
	View.DirtyList.clear();

	RefreshShapes(true);
}

void ShroudView::WriteCopyToCells(HouseClass* pHouse)
{
	if (const CellState* const pCopy = ShroudTracker::StateOf(pHouse))
	{
		// The off-map cell first: the edge cells' shapes read it.
		if (const CellState* const pInvalid = ShroudTracker::InvalidStateOf(pHouse))
		{
			auto& invalid = MapClass::InvalidCell;
			invalid.AltFlags = static_cast<AltCellFlags>((static_cast<unsigned int>(invalid.AltFlags) & ~static_cast<unsigned int>(AltClear)) | pInvalid->Alt);
			invalid.Flags = static_cast<CellFlags>((static_cast<unsigned int>(invalid.Flags) & ~static_cast<unsigned int>(FlagTracked)) | pInvalid->Flags);
			invalid.ShroudCounter = pInvalid->Counter;
			invalid.GapsCoveringThisCell = static_cast<DWORD>(static_cast<int>(pInvalid->Gaps));
		}

		WriteAll(pCopy, true);
	}
}

void ShroudView::OnGameLoaded()
{
	View.Painted = nullptr;
	View.AllDirty = false;
	for (const int index : View.DirtyList)
		View.Dirty[index] = 0;
	View.DirtyList.clear();
	View.ShapeList.clear();
	View.RadarList.clear();
	std::fill(View.ShapeDirty.begin(), View.ShapeDirty.end(), static_cast<unsigned char>(0));
}
