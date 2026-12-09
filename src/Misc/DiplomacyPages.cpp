/**
*  yrpp-spawner
*
*  Copyright(C) 2022-present CnCNet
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

// The in-game diplomacy dialog (RadarClass::Diplomacy_Dialog, 0x657DA0) has 8 rows, and row r is
// house r (the local player's house swapped into row 0). In a game of more than 8 houses the rows are
// paged instead: row 0 is the local player, rows 1-7 the next seven other houses, and the mouse wheel
// over the dialog moves through them. Games of 8 houses or fewer are left exactly as they were.

#include <Spawner/Spawner.h>
#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <GameModeOptionsClass.h>
#include <HouseClass.h>
#include <MapClass.h>
#include <StringTable.h>
#include <Unsorted.h>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace
{
	constexpr int Rows = 8;
	constexpr UINT InitMessage = 1175;  // the dialog's set-up (buttons and checkboxes of every row)
	constexpr UINT SetTextMessage = 0x4B2;

	// The dialog's control IDs by row.
	const int* const NameIDs = reinterpret_cast<const int*>(0x8391FC);
	const int* const KillIDs = reinterpret_cast<const int*>(0x83921C);
	const int* const AllyIDs = reinterpret_cast<const int*>(0x83923C);
	const int* const ChatIDs = reinterpret_cast<const int*>(0x83925C);

	int Page = 0;

	int ChatMaskCapacity()
	{
		return Game::ChatMaskCount;
	}

	bool Listed(const HouseClass* pHouse)
	{
		return pHouse && pHouse->Type && !pHouse->Type->MultiplayPassive && pHouse->Type->Multiplay;
	}

	bool Active()
	{
		if (!Spawner::Enabled || !HouseClass::CurrentPlayer)
			return false;

		int listed = 0;
		for (const auto pHouse : HouseClass::Array)
		{
			if (Listed(pHouse))
				++listed;
		}

		return listed > Rows || HouseClass::CurrentPlayer->ArrayIndex >= Rows;
	}

	std::vector<HouseClass*> Others()
	{
		std::vector<HouseClass*> others;
		for (const auto pHouse : HouseClass::Array)
		{
			if (Listed(pHouse) && pHouse != HouseClass::CurrentPlayer)
				others.push_back(pHouse);
		}
		return others;
	}

	int PageCount(const std::vector<HouseClass*>& others)
	{
		return std::max(1, ((int)others.size() + Rows - 2) / (Rows - 1));
	}

	HouseClass* RowHouse(int row)
	{
		if (row == 0)
			return HouseClass::CurrentPlayer;

		const auto others = Others();
		Page = std::clamp(Page, 0, PageCount(others) - 1);
		const int at = Page * (Rows - 1) + row - 1;
		return row > 0 && row < Rows && at < (int)others.size() ? others[at] : nullptr;
	}

	int RowHouseIndex(int row)
	{
		const auto pHouse = RowHouse(row);
		return pHouse ? pHouse->ArrayIndex : -1;
	}

	void FillRow(HWND hDlg, int row, HouseClass* pHouse)
	{
		using FillFn = void(__thiscall*)(MapClass*, HWND, int, HouseClass*);
		reinterpret_cast<FillFn>(0x658330)(&MapClass::Instance, hDlg, row, pHouse);
	}

	int FlagID(int row)
	{
		using FlagFn = int(__fastcall*)(int);
		return reinterpret_cast<FlagFn>(0x4E3320)(row);
	}

	// The set-up hides the controls of empty rows; a row that has a house on the new page needs them back.
	void ShowAllRows(HWND hDlg)
	{
		for (int row = 1; row < Rows; ++row)
		{
			for (const int id : { NameIDs[row], KillIDs[row], AllyIDs[row], ChatIDs[row], FlagID(row) })
			{
				if (HWND hItem = GetDlgItem(hDlg, id))
				{
					EnableWindow(hItem, TRUE);
					ShowWindow(hItem, SW_SHOW);
				}
			}
		}
	}

	void ShowPageText(HWND hDlg, const std::vector<HouseClass*>& others)
	{
		static wchar_t text[160];
		const int pages = PageCount(others);
		const int first = Page * (Rows - 1) + 1;
		const int last = std::min((int)others.size(), first + Rows - 2);
		wchar_t players[96];
		swprintf_s(players, StringTable::TryFetchString("GUI:PlayerPageRange", L"Players %d-%d of %d, scroll for more"),
			first + 1, last + 1, (int)others.size() + 1);
		swprintf_s(text, L"%s   [%s]", GameModeOptionsClass::Instance.MapDescription, players);
		if (pages > 1)
		{
			if (HWND hItem = GetDlgItem(hDlg, 1819))
				SendMessageW(hItem, SetTextMessage, 0, reinterpret_cast<LPARAM>(text));
		}
	}

	__declspec(naked) void ReturnZero16()
	{
		__asm
		{
			xor eax, eax
			retn 10h
		}
	}

	__declspec(naked) void Return4()
	{
		__asm
		{
			retn 4
		}
	}
}

// The dialog's message handler: the mouse wheel turns the page. stdcall (hDlg, msg, wParam, lParam).
DEFINE_HOOK(0x657DA0, RadarClass_DiplomacyDialog_Wheel, 0x8)
{
	GET_STACK(HWND, hDlg, 0x4);
	GET_STACK(UINT, msg, 0x8);
	GET_STACK(WPARAM, wParam, 0xC);

	if (msg != WM_MOUSEWHEEL || !Active())
		return 0;

	const auto others = Others();
	const int pages = PageCount(others);
	const int step = GET_WHEEL_DELTA_WPARAM(wParam) < 0 ? 1 : -1;
	const int page = std::clamp(Page + step, 0, pages - 1);
	if (page != Page)
	{
		Page = page;
		ShowAllRows(hDlg);

		// The dialog's own set-up of the rows' buttons, called directly: this hook passes it through.
		using DialogProc = LRESULT(__stdcall*)(HWND, UINT, WPARAM, LPARAM);
		reinterpret_cast<DialogProc>(0x657DA0)(hDlg, InitMessage, 0, 0);
		InvalidateRect(hDlg, nullptr, TRUE);
	}

	return reinterpret_cast<DWORD>(&ReturnZero16);
}

// The rows' text: RadarClass_winui_658640 (thiscall Map, hDlg) fills row r with house r.
DEFINE_HOOK(0x658640, RadarClass_DiplomacyDialog_FillRows, 0x8)
{
	if (!Active())
		return 0;

	GET_STACK(HWND, hDlg, 0x4);

	for (int row = 0; row < Rows; ++row)
	{
		HouseClass* const pHouse = RowHouse(row);
		FillRow(hDlg, row, pHouse);

		// An empty row (the last page) shows nothing; its flag would otherwise keep the last one drawn.
		if (row > 0 && !pHouse)
		{
			for (const int id : { AllyIDs[row], ChatIDs[row], FlagID(row) })
			{
				if (HWND hItem = GetDlgItem(hDlg, id))
					ShowWindow(hItem, SW_HIDE);
			}
		}
	}

	ShowPageText(hDlg, Others());
	return reinterpret_cast<DWORD>(&Return4);
}

// The set-up's loop over rows 1-7 (row at [esp+0x18]), after GetDlgItem of the row's chat checkbox (eax):
// the house of the row in eax and as the chat-mask index; none sends the row down the "empty" path.
DEFINE_HOOK(0x657E7A, RadarClass_DiplomacyDialog_InitRowHouse, 0xE)
{
	if (!Active())
		return 0;

	GET_STACK(int, row, 0x18);
	R->Stack<DWORD>(0x10, R->EAX());

	const int house = RowHouseIndex(row);
	R->Stack<int>(0x14, house);
	R->EAX(house >= 0 ? house : INT_MAX);
	return 0x657E9F;
}

// An alliance button clicked: esi = its row. The original maps the local player's index to 0 (the swap).
DEFINE_HOOK(0x658238, RadarClass_DiplomacyDialog_AllyRowHouse, 0xB)
{
	GET(int, row, ESI);

	if (Active())
		R->ESI(row >= 0 ? RowHouseIndex(row) : -1);
	else if (HouseClass::CurrentPlayer && row == HouseClass::CurrentPlayer->ArrayIndex)
		R->ESI(0);

	return 0x658245;
}

// A chat checkbox clicked: edx = its row, then ChatMask[edx] is set.
DEFINE_HOOK(0x6582B5, RadarClass_DiplomacyDialog_ChatRowHouse, 0xC)
{
	GET(int, row, EDX);

	if (Active())
	{
		// Game::ChatMask has room for 8 houses until the network arrays are moved; past that the click
		// lands on the local player's own (unused) flag.
		const int house = row >= 0 ? RowHouseIndex(row) : -1;
		R->EDX(house >= 0 && house < ChatMaskCapacity() ? house : 0);
	}
	else if (HouseClass::CurrentPlayer && row == HouseClass::CurrentPlayer->ArrayIndex)
	{
		R->EDX(0);
	}

	return 0x6582C1;
}
