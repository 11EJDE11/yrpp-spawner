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

// The multiplayer score screen for more than 8 players.
//
// MultiplayerScore_5C98A0 fills one row of MPlayerScores (0xA8D1FC, 8 rows of 0x70 bytes, then
// Session_NumScores and MPlayerWinner) per playing house, unchecked; the dialog (264,
// MultiplayerScore_Dialog 0x5C9B10) sorts pointers to the rows into an 8-entry table (0xABF958) and
// shows them in its 8 rows. Here the engine keeps its 8 rows and its count never passes 8: the houses
// after the 8th get their rows in this file, made the same way, and in a game of more than 8 rows the
// dialog shows 8 of them at a time, all of them sorted by score, scrolled with the mouse wheel, with
// "players 9-16 of 30" in its header. Games of 8 rows or fewer are left exactly as they were.

#include "PlayerLimit.h"
#include "Spawner.h"

#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <ColorScheme.h>
#include <Drawing.h>
#include <HouseClass.h>
#include <ScenarioClass.h>
#include <SessionClass.h>
#include <StringTable.h>
#include <Unsorted.h>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace
{
	// MPlayerScoreType. Lost/Kills/Built/Score hold 4 games (the engine only writes the first).
	struct ScoreRow
	{
		wchar_t Name[20];
		int Scheme;
		int NonGameOvers;
		int Lost[4];
		int Kills[4];
		int Built[4];
		int Score[4];
	};
	static_assert(sizeof(ScoreRow) == 0x70);
	static_assert(offsetof(ScoreRow, Scheme) == 0x28);
	static_assert(offsetof(ScoreRow, Lost) == 0x30);
	static_assert(offsetof(ScoreRow, Kills) == 0x40);
	static_assert(offsetof(ScoreRow, Built) == 0x50);
	static_assert(offsetof(ScoreRow, Score) == 0x60);

	static_assert(offsetof(HouseClass, Defeated) == 0x1F5);
	static_assert(offsetof(HouseClass, TotalKilledUnits) == 0x5434);
	static_assert(offsetof(HouseClass, TotalKilledBuildings) == 0x5488);
	static_assert(offsetof(HouseClass, PointTotal) == 0x54E8);
	static_assert(offsetof(HouseClass, FactoryProducedBuildingTypes) == 0x55A0);
	static_assert(offsetof(HouseClass, FactoryProducedAircraftTypes) == 0x55DC);
	static_assert(offsetof(HouseClass, ColorSchemeIndex) == 0x16054);
	static_assert(offsetof(ColorScheme, BaseColor) == 0x308);

	constexpr int Rows = 8;  // the engine's table, the dialog's rows and its sorted-pointer table

	ScoreRow* const EngineRows = reinterpret_cast<ScoreRow*>(0xA8D1FC);
	int& NumScores = *reinterpret_cast<int*>(0xA8D580);
	int& Winner = *reinterpret_cast<int*>(0xA8D584);
	int& GamesPlayed = *reinterpret_cast<int*>(0xA8D57C);
	ScoreRow** const ShownRows = reinterpret_cast<ScoreRow**>(0xABF958);

	// The dialog's control IDs: per row name, kills, losses, built, score (0x82FD5C, 5 a row); the
	// rows' bars (0x82FE04); the header line ("Game: 1"), which also gets the scroll position.
	const int* const RowIDs = reinterpret_cast<const int*>(0x82FD5C);
	const int* const BarIDs = reinterpret_cast<const int*>(0x82FE04);
	constexpr int HeaderID = 1746;
	constexpr int TimeID = 1002;
	constexpr UINT SetTextMessage = 0x4B2;
	constexpr UINT SetColorMessage = 0x498;

	std::vector<ScoreRow> MoreRows;     // the 9th row and later, in house order
	std::vector<ScoreRow*> Sorted;      // every row by score, when there are more than 8
	int First = 0;                      // the first of Sorted shown
	int WheelRest = 0;                  // wheel movement not yet a whole row

	bool Paged()
	{
		return Sorted.size() > (size_t)Rows;
	}

	// MultiplayerScore_5C98A0 0x5C98F1-0x5C9A7E for one house, into a row of its own.
	void AddRow(HouseClass* pHouse)
	{
		ScoreRow row {};
		wcsncpy(row.Name, pHouse->UIName, std::size(row.Name) - 1);
		row.Scheme = pHouse->ColorSchemeIndex;

		const int index = Rows + (int)MoreRows.size();
		if (!pHouse->Defeated)
		{
			++row.NonGameOvers;
			Winner = index;
		}

		row.Kills[0] = PlayerLimit::TotalKilled(pHouse);
		row.Lost[0] = pHouse->TotalKilledBuildings + pHouse->TotalKilledUnits;
		row.Built[0] = pHouse->FactoryProducedBuildingTypes.GetTotal() + pHouse->FactoryProducedUnitTypes.GetTotal()
			+ pHouse->FactoryProducedInfantryTypes.GetTotal() + pHouse->FactoryProducedAircraftTypes.GetTotal();

		if (pHouse->PointTotal > 0)
			row.Score[0] += pHouse->PointTotal;

		// The winners' bonus, from the scenario's random numbers like the engine's rows.
		if (!pHouse->Defeated)
		{
			const int score = row.Score[0];
			const int half = score / 2;
			row.Score[0] = ScenarioClass::Instance->Random.RandomRanged(half, score) + half + score;
		}

		Debug::Log("%ls: %s\n Scheme: %d\n Lost = %d\n Kills = %d\n Built = %d\n Score = %d\n",
			row.Name, row.NonGameOvers > 0 ? "Winner" : "Loser", row.Scheme, row.Lost[0], row.Kills[0], row.Built[0], row.Score[0]);

		MoreRows.push_back(row);
	}

	// The engine sorts with qsort (MPScore_5C9AE0: higher score first); equal scores keep house order here.
	void SortRows()
	{
		Sorted.clear();
		for (int i = 0; i < std::min(NumScores, Rows); ++i)
			Sorted.push_back(&EngineRows[i]);
		for (auto& row : MoreRows)
			Sorted.push_back(&row);

		std::stable_sort(Sorted.begin(), Sorted.end(), [](const ScoreRow* a, const ScoreRow* b) { return a->Score[0] > b->Score[0]; });
	}

	void SetText(HWND hDlg, int id, const wchar_t* text)
	{
		if (HWND hItem = GetDlgItem(hDlg, id))
			SendMessageA(hItem, SetTextMessage, 0, reinterpret_cast<LPARAM>(text));
	}

	void SetColor(HWND hDlg, int id, COLORREF color)
	{
		if (HWND hItem = GetDlgItem(hDlg, id))
			SendMessageA(hItem, SetColorMessage, 0, static_cast<LPARAM>(color));
	}

	// The dialog's row loop (0x5C9DF0-0x5CA04A) for one row; the row's bar stays as it is.
	void FillRow(HWND hDlg, int row, const ScoreRow* pRow)
	{
		COLORREF color = RGB(255, 255, 255);
		if (pRow->Scheme >= 0 && pRow->Scheme < ColorScheme::Array.Count)
		{
			const RGBClass rgb = *reinterpret_cast<const HSVClass*>(&ColorScheme::Array.Items[pRow->Scheme]->BaseColor);
			color = RGB(rgb.Red, rgb.Green, rgb.Blue);
		}

		const int* const ids = &RowIDs[row * 5];

		wchar_t numbers[4][16];
		swprintf_s(numbers[0], L"%d", pRow->Kills[0]);
		swprintf_s(numbers[1], L"%d", pRow->Lost[0]);
		swprintf_s(numbers[2], L"%d", pRow->Built[0]);
		swprintf_s(numbers[3], L"%d", pRow->Score[0]);

		SetText(hDlg, ids[0], pRow->Name);
		SetColor(hDlg, ids[0], color);

		for (int column = 0; column < 4; ++column)
		{
			SetText(hDlg, ids[column + 1], numbers[column]);
			SetColor(hDlg, ids[column + 1], color);
		}
	}

	// "Game: 1", as the dialog writes it (0x5C9B91-0x5C9C4B), and which of the rows are shown.
	void ShowPosition(HWND hDlg)
	{
		const bool internet = SessionClass::Instance.GameMode == GameMode::Internet;
		wchar_t game[64] = {};
		swprintf_s(game, StringTable::LoadString("TXT_GAME"), internet ? (int)Game::Network::WOLGameID : GamesPlayed);

		wchar_t text[160];
		const int total = (int)Sorted.size();
		wchar_t pages[96];
		swprintf_s(pages, StringTable::TryFetchString("GUI:PlayerPageRange", L"Players %d-%d of %d, scroll for more"),
			First + 1, std::min(First + Rows, total), total);
		swprintf_s(text, L"%s      %s", game, pages);
		SetText(hDlg, HeaderID, text);
	}

	// The header line is as wide as the "Game" text needs; widen it up to the time on the right.
	void WidenHeader(HWND hDlg)
	{
		HWND hHeader = GetDlgItem(hDlg, HeaderID);
		HWND hTime = GetDlgItem(hDlg, TimeID);
		if (!hHeader || !hTime)
			return;

		RECT header {}, time {};
		GetWindowRect(hHeader, &header);
		GetWindowRect(hTime, &time);
		POINT topLeft { header.left, header.top };
		ScreenToClient(hDlg, &topLeft);

		// The time is right-aligned in its control: leave its right third to it.
		const int right = time.left + (time.right - time.left) / 3;
		if (right > header.right)
			MoveWindow(hHeader, topLeft.x, topLeft.y, right - header.left, header.bottom - header.top, FALSE);
	}

	void ShowRows(HWND hDlg)
	{
		for (int row = 0; row < Rows; ++row)
		{
			ShownRows[row] = Sorted[First + row];
			FillRow(hDlg, row, ShownRows[row]);
		}

		ShowPosition(hDlg);
		InvalidateRect(hDlg, nullptr, TRUE);
	}

	// Rows the wheel moves: the system's lines per notch, a page at most.
	int WheelRows(int delta)
	{
		UINT lines = 3;
		SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
		if (lines == 0)
			return 0;
		const int perNotch = lines == WHEEL_PAGESCROLL ? Rows : std::clamp((int)lines, 1, Rows);

		WheelRest += delta;
		const int notches = WheelRest / WHEEL_DELTA;
		WheelRest -= notches * WHEEL_DELTA;
		return -notches * perNotch;
	}

	__declspec(naked) void ReturnTrue16()
	{
		__asm
		{
			mov eax, 1
			retn 10h
		}
	}
}

// MultiplayerScore_5C98A0's start: no rows of its own yet.
DEFINE_HOOK(0x5C98A0, MultiplayerScore_Collect_Begin, 0x9)
{
	MoreRows.clear();
	Sorted.clear();
	First = 0;
	WheelRest = 0;
	return 0;
}

// Its test for a house that gets a row (edi; "cmp edi, ObserverPtr"): observers get none, and past the
// engine's 8 rows the house's row is made here.
DEFINE_HOOK(0x5C98E5, MultiplayerScore_Collect_House, 0x6)
{
	enum { Skip = 0x5C9A7E, Show = 0x5C98F1 };

	GET(HouseClass*, pHouse, EDI);

	if (pHouse->IsInitiallyObserver())
		return Skip;

	if (NumScores < Rows)
		return Show;

	if (Spawner::Enabled)
		AddRow(pHouse);

	return Skip;
}

// MultiplayerScore_Dialog after the rows were made (esi = the dialog): with more than 8, sort them all
// and give its row loop the first 8, instead of its own copy and sort of 8.
DEFINE_HOOK(0x5C9D47, MultiplayerScore_Dialog_SortAll, 0x6)
{
	if (MoreRows.empty())
		return 0;

	GET(HWND, hDlg, ESI);

	SortRows();
	First = 0;
	for (int row = 0; row < Rows; ++row)
		ShownRows[row] = Sorted[row];

	WidenHeader(hDlg);
	ShowPosition(hDlg);
	return 0x5C9D82;
}

// The dialog's message handler (stdcall hDlg, msg, wParam, lParam): the mouse wheel scrolls the rows.
DEFINE_HOOK(0x5C9B10, MultiplayerScore_Dialog_Wheel, 0xA)
{
	GET_STACK(HWND, hDlg, 0x4);
	GET_STACK(UINT, msg, 0x8);
	GET_STACK(WPARAM, wParam, 0xC);

	if (msg != WM_MOUSEWHEEL || !Paged())
		return 0;

	const int last = (int)Sorted.size() - Rows;
	const int first = std::clamp(First + WheelRows(GET_WHEEL_DELTA_WPARAM(wParam)), 0, last);
	if (first != First)
	{
		First = first;
		ShowRows(hDlg);
	}

	return reinterpret_cast<DWORD>(&ReturnTrue16); // handled: not passed on to the game window
}
