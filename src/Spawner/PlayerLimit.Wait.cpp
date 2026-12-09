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

// The wait-for-players dialog (234, kickplayer_64AE50) in a game of more than 8 players, and the kick
// votes cast from it.
//
// The dialog has 8 rows, each a name button (a click proposes to kick that player) and a sync bar, and
// row r is player r of the player list (row 0 is the local player). With more than 8 players the rows
// are paged: row 0 stays the local player, rows 1-7 show the next seven other players, the mouse wheel
// over the dialog turns the page, and the time line under the rows says which players are shown. The
// name buttons, the bars (dialog_64A7B0) and the kick proposals (Queue::Propose_Kick_Player) all go
// through the same row-to-player map. Games of 8 players or fewer keep row r = player r, as before.
//
// Kick votes: the engine lists who voted against each house in voters[house][8] (0xA8BB60), only to
// ignore a second vote from the same player; with more than 9 players a house can get more than 8
// votes. They are listed here, 32 a house.

#include "PlayerLimit.h"
#include "Limits.h"
#include "Spawner.h"

#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <SessionClass.h>
#include <StringTable.h>
#include <Unsorted.h>

#include <algorithm>
#include <cstdio>

namespace
{
	constexpr int Rows = 8;
	constexpr int OthersPerPage = Rows - 1;
	constexpr UINT InitMessage = 1175;
	constexpr UINT SetTextMessage = 0x4B2;
	constexpr int TimeID = 1616;

	// The dialog's control IDs by row: the name buttons (also the kick buttons) and the sync bars.
	const int* const NameIDs = reinterpret_cast<const int*>(0x837300);
	const int* const BarIDs = reinterpret_cast<const int*>(0x837320);

	HWND Dialog = nullptr;
	bool Paged = false;        // decided when the dialog opens: more than 8 players
	int Page = 0;
	int FilledCount = -1;      // the player count the rows were filled for
	int WheelRest = 0;
	wchar_t TimeText[256] = {};
	wchar_t RowNames[Rows][32] = {};

	int PlayerCount()
	{
		return NodeNameType::Array.Count;
	}

	int PageCount()
	{
		return std::max(1, (PlayerCount() - 1 + OthersPerPage - 1) / OthersPerPage);
	}

	// The player (place in the player list) a row shows, or -1 for an empty row.
	int RowPlayer(int row)
	{
		if (!Paged)
			return row;

		if (row == 0)
			return 0;

		const int player = 1 + Page * OthersPerPage + row - 1;
		return row > 0 && row < Rows && player < PlayerCount() ? player : -1;
	}

	// Rows 0..n-1 have a player (the bar loop draws that many).
	int RowsShown()
	{
		if (!Paged)
			return std::min(PlayerCount(), Rows);

		int rows = 0;
		while (rows < Rows && RowPlayer(rows) >= 0)
			++rows;
		return rows;
	}

	const wchar_t* PlayerName(int player)
	{
		if (Spawner::Enabled && Spawner::GetConfig()->QuickMatch)
			return L"Player"; // QuickMatch.cpp, ModeLessDialog_64AE50_HideName
		const auto pNode = NodeNameType::Array.GetItem(player);
		return pNode ? pNode->Name : L"";
	}

	void SetText(HWND hDlg, int id, const wchar_t* text)
	{
		if (HWND hItem = GetDlgItem(hDlg, id))
			SendMessageA(hItem, SetTextMessage, 0, reinterpret_cast<LPARAM>(text));
	}

	// The time line as the dialog last wrote it, and which players the rows show (numbered from 1, the
	// local player first).
	void TimeLine(wchar_t* text, size_t size)
	{
		const int first = 1 + Page * OthersPerPage;
		const int last = std::min(PlayerCount() - 1, first + OthersPerPage - 1);
		wchar_t pages[96];
		if (first == last)
			swprintf_s(pages, StringTable::TryFetchString("GUI:PlayerPageOne", L"Player %d of %d, scroll for more"),
				first + 1, PlayerCount());
		else
			swprintf_s(pages, StringTable::TryFetchString("GUI:PlayerPageRange", L"Players %d-%d of %d, scroll for more"),
				first + 1, last + 1, PlayerCount());
		swprintf_s(text, size, L"%s      %s", TimeText, pages);
	}

	void ShowTime(HWND hDlg)
	{
		static wchar_t text[512];
		if (!Paged)
			return;

		TimeLine(text, std::size(text));
		SetText(hDlg, TimeID, text);
	}

	// Rows 1-7 for the page: the name buttons and bars of players on it shown, the rest hidden.
	void FillRows(HWND hDlg)
	{
		Page = std::clamp(Page, 0, PageCount() - 1);
		FilledCount = PlayerCount();

		for (int row = 1; row < Rows; ++row)
		{
			HWND hName = GetDlgItem(hDlg, NameIDs[row]);
			HWND hBar = GetDlgItem(hDlg, BarIDs[row]);
			const int player = RowPlayer(row);

			if (player >= 0)
			{
				wcsncpy_s(RowNames[row], PlayerName(player), _TRUNCATE);
				if (hName)
				{
					SendMessageA(hName, SetTextMessage, 0, reinterpret_cast<LPARAM>(RowNames[row]));
					EnableWindow(hName, TRUE);
					ShowWindow(hName, SW_SHOW);
				}
				if (hBar)
				{
					EnableWindow(hBar, TRUE);
					ShowWindow(hBar, SW_SHOW);
				}
			}
			else
			{
				for (HWND hItem : { hName, hBar })
				{
					if (hItem)
					{
						EnableWindow(hItem, FALSE);
						ShowWindow(hItem, SW_HIDE);
					}
				}
			}
		}

		ShowTime(hDlg);
		InvalidateRect(hDlg, nullptr, FALSE);
		PostMessageA(hDlg, WM_PAINT, 0, 0);
	}

	void Wheel(HWND hDlg, WPARAM wParam)
	{
		WheelRest += GET_WHEEL_DELTA_WPARAM(wParam);
		const int notches = WheelRest / WHEEL_DELTA;
		WheelRest -= notches * WHEEL_DELTA;

		const int page = std::clamp(Page - notches, 0, PageCount() - 1);
		if (page != Page)
		{
			Page = page;
			FillRows(hDlg);
		}
	}

	bool CursorOver(HWND hWnd)
	{
		POINT cursor {};
		RECT rect {};
		return GetCursorPos(&cursor) && GetWindowRect(hWnd, &rect) && PtInRect(&rect, cursor);
	}

	__declspec(naked) void ReturnTrue16()
	{
		__asm
		{
			mov eax, 1
			retn 10h
		}
	}

	// Kick votes: Voters[house][k], who voted against the house, -1 for none.
	int Voters[Limits::MaxHouses][Limits::MaxHouses];
	const bool VotersCleared = [] { PlayerLimit::ClearKickVoters(); return true; }();
}

void PlayerLimit::ClearKickVoters()
{
	for (auto& row : Voters)
		std::fill(std::begin(row), std::end(row), -1);
}

#pragma region Dialog

// The dialog's message handler (stdcall hDlg, msg, wParam, lParam).
DEFINE_HOOK(0x64AE50, WaitDialog_Messages, 0x5)
{
	GET_STACK(HWND, hDlg, 0x4);
	GET_STACK(UINT, msg, 0x8);
	GET_STACK(WPARAM, wParam, 0xC);


	switch (msg)
	{
	case InitMessage:
		// The dialog's own set-up names rows 0-7 after players 0-7: the first page.
		Dialog = hDlg;
		Paged = Spawner::Enabled && PlayerCount() > Rows;
		Page = 0;
		WheelRest = 0;
		FilledCount = PlayerCount();
		return 0;

	case WM_DESTROY:
		if (hDlg == Dialog)
			Dialog = nullptr;
		return 0;

	case WM_MOUSEWHEEL:
		if (!Paged || hDlg != Dialog)
			return 0;
		Wheel(hDlg, wParam);
		return reinterpret_cast<DWORD>(&ReturnTrue16); // handled: not passed on to the game window

	default:
		return 0;
	}
}

// The wheel goes to the window under the cursor, or (as Windows is set) to the one with the focus:
// the game window, since nothing in the dialog keeps it (Bugfixes.cpp, 0x648CCC). Over the dialog it
// turns the page there too, instead of scrolling the sidebar. [esp+0x1C] is wParam.
DEFINE_HOOK(0x777985, MainWindowProc_WaitDialogWheel, 0x6)
{
	enum { Done = 0x7779B5 };

	GET_STACK(WPARAM, wParam, 0x1C);

	if (Paged && Dialog && IsWindow(Dialog) && IsWindowVisible(Dialog) && CursorOver(Dialog))
	{
		Wheel(Dialog, wParam);
		return Done;
	}

	return 0;
}

// Queue::Propose_Kick_Player (fastcall hDlg, row), from the name buttons: the row's player.
DEFINE_HOOK(0x64AAE0, WaitDialog_ProposeKick_RowPlayer, 0x6)
{
	GET(int, row, EDX);

	if (Paged)
	{
		const int player = RowPlayer(row);
		const auto pNode = player >= 0 ? NodeNameType::Array.GetItem(player) : nullptr;
		Debug::Log("[PlayerLimit] Wait dialog: row %d of page %d is player %d (%ls, house %d)\n",
			row, Page + 1, player, pNode ? pNode->Name : L"none", pNode ? pNode->HouseIndex : -1);
		R->EDX(player);
	}

	return 0;
}

// dialog_64A7B0 draws the rows' sync bars; both reads of the player count in its loop
// ("mov eax, Players.ActiveCount") give the rows that have a player.
DEFINE_HOOK(0x64A7B3, WaitDialog_Bars_Count, 0x5)
{
	GET(HWND, hDlg, ECX);

	// A player left since the rows were filled: the list moved up.
	if (Paged && hDlg == Dialog && FilledCount != PlayerCount())
		FillRows(hDlg);

	R->EAX(RowsShown());
	return 0x64A7B8;
}

DEFINE_HOOK(0x64AA7B, WaitDialog_Bars_CountAgain, 0x5)
{
	R->EAX(RowsShown());
	return 0x64AA80;
}

// The bar of row ebx is that of the row's player: "mov eax, [Players + ebx*4]; cmp Session.Type, 1;
// mov eax, [eax+HouseIndex]", then its connection (modem games have one).
DEFINE_HOOK(0x64A82C, WaitDialog_Bars_RowPlayer, 0x9)
{
	enum { Connection = 0x64A83C, Modem = 0x64A84D };

	GET(int, row, EBX);

	int player = RowPlayer(row);
	if (player < 0 || player >= PlayerCount())
		player = row;

	R->EAX(NodeNameType::Array[player]->HouseIndex);

	const auto type = static_cast<int>(SessionClass::Instance.GameMode);
	return type == 1 || type == 2 ? Modem : Connection;
}

// Wait_For_Players writes the time left into the line under the rows ("lea ecx, [esp+168h]", the
// text, before SendMessage): it also says which players the rows show.
DEFINE_HOOK(0x648D86, WaitForPlayers_TimeText, 0x7)
{
	wchar_t* const text = reinterpret_cast<wchar_t*>(R->ESP() + 0x168); // wchar_t[512]

	wcsncpy_s(TimeText, text, _TRUNCATE);

	if (Paged)
		TimeLine(text, 512);

	R->ECX(text);
	return 0x648D8D;
}

#pragma endregion

#pragma region Kick votes

// Wait_For_Players clears the votes when the dialog opens (KickVotes, then the engine's voters table):
// "mov edx, hDlg" just before.
DEFINE_HOOK(0x648DEE, WaitForPlayers_ClearKickVoters, 0x6)
{
	PlayerLimit::ClearKickVoters();
	return 0;
}

// Packet_64AD10 (fastcall voter, target; esi = target, ecx = voter): a vote against the target, once
// per voter, then the dialog's "voted to kick" line (0x64AD5A on).
DEFINE_HOOK(0x64AD1D, KickVote_Record, 0x7)
{
	enum { Recorded = 0x64AD5A, Ignored = 0x64AE23 };

	GET(int, target, ESI);
	GET(int, voter, ECX);

	int* const votes = SessionClass::KickVotes();
	if (target < 0 || target >= SessionClass::KickVotesCount || target >= Limits::MaxHouses)
		return Ignored;

	const int count = votes[target];
	for (int k = 0; k < std::min(count, Limits::MaxHouses); ++k)
	{
		if (Voters[target][k] == voter)
			return Ignored;
	}

	if (count >= 0 && count < Limits::MaxHouses)
		Voters[target][count] = voter;

	votes[target] = count + 1;
	R->EDI(count + 1);
	Debug::Log("[PlayerLimit] Kick vote by house %d against house %d: %d votes\n", voter, target, count + 1);
	return Recorded;
}

#pragma endregion
