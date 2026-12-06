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

// The multiplayer loading screen for more than 8 players.
//
// ProgressScreenClass keeps the players' loading progress in a double[8] inside the object, indexed by
// the player's place in the player list, with the screen's other fields right behind it. The screen is
// given at most 8 players; the progress of players 8 and up is kept here. The load wait
// (Scenario_Load_Wait) reads all of them through Progress_Left and Get_Player_Progress, which are
// replaced, so nobody starts before the last player has loaded.
//
// The screen draws a row per player (ProgressScreenClass_643720: progress bar, side and country flag,
// name) in one column under "Loading...", at the bottom left of the background: 8 rows fill it. With
// more than 8 players the rows are drawn in two columns there instead, without the flags (which leave
// no room for the names) and closer together, every player with its own bar. A skirmish shows only the
// local player, and games of 8 players or fewer are drawn as before.

#include "PlayerLimit.h"
#include "Limits.h"
#include "Spawner.h"
#include "LoadWatch.h"

#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <ColorScheme.h>
#include <ProgressScreenClass.h>
#include <SessionClass.h>
#include <Unsorted.h>

#include <algorithm>

static_assert(offsetof(ProgressScreenClass, MainProgress) == 0x48);
static_assert(offsetof(ProgressScreenClass, someSHP) == 0x54);
static_assert(offsetof(ProgressScreenClass, field_60) == 0x60);
static_assert(offsetof(ProgressScreenClass, TotalPlayers) == 0x61);
static_assert(offsetof(ProgressScreenClass, hWnd) == 0x64);
static_assert(offsetof(ProgressScreenClass, field_68) == 0x68);
static_assert(offsetof(ProgressScreenClass, field_78) == 0x78);

namespace
{
	constexpr int EngineRows = 8;

	int ProgressPlayers = 0;               // the game's real count
	double MoreProgress[Limits::MaxPlayers] = {};

	__declspec(naked) void ProgressCallback_Return()
	{
		__asm
		{
			retn 14h
		}
	}

	double Progress(const ProgressScreenClass* pScreen, int player)
	{
		if (player < EngineRows)
			return pScreen->PlayerProgresses[player];
		return player < (int)std::size(MoreProgress) ? MoreProgress[player] : 0.0;
	}

	// More players than the engine's 8 rows: the screen of a multiplayer game (a skirmish has one row).
	bool TwoColumns()
	{
		return Spawner::Enabled && ProgressPlayers > EngineRows && NodeNameType::Array.Count > EngineRows;
	}

	int& ScreenWidth = *reinterpret_cast<int*>(0x8A00A4);

	// ProgressScreenClass_642EF0 (thiscall): a row's width and height, with or without the flags.
	void RowSize(ProgressScreenClass* pThis, int& width, int& height, bool flags)
	{
		using Fn = int* (__thiscall*)(ProgressScreenClass*, int*, int*, int, char);
		width = height = 0;
		reinterpret_cast<Fn>(0x642EF0)(pThis, &width, &height, 1, flags);
	}

	// ProgressScreenClass_642BB0 (stdcall): a row's colour. It has none for players 8 and up; the same
	// rule for them.
	ColorScheme* RowColor(int player)
	{
		if (player < EngineRows)
		{
			using Fn = ColorScheme* (__stdcall*)(unsigned int);
			return reinterpret_cast<Fn>(0x642BB0)(player);
		}

		const auto pNode = NodeNameType::Array[player];
		const bool observer = !SessionClass::IsCampaign() && pNode->SpectatorFlag == 0xFFFFFFFF; // Observers.cpp, 0x642BC3
		const int index = SessionClass::Instance.GetColorSchemeIndex(observer ? -2 : pNode->Color);
		return ColorScheme::Array.GetItemOrDefault(index);
	}

	// ProgressScreenClass_643720 (thiscall, ret 0x14): one row at point + player * row height.
	void DrawRow(ProgressScreenClass* pThis, ColorScheme* pColor, NodeNameType* pNode, int* point, int player, bool flags)
	{
		using Fn = void* (__thiscall*)(ProgressScreenClass*, ColorScheme*, void*, int*, int, char);
		reinterpret_cast<Fn>(0x643720)(pThis, pColor, pNode, point, player, flags);
	}

	// The rows in two columns, top to bottom then left to right, from where the first row goes.
	void DrawTwoColumns(ProgressScreenClass* pThis, int x, int y)
	{
		const int players = std::min(ProgressPlayers, NodeNameType::Array.Count);

		int width = 0, height = 0;
		RowSize(pThis, width, height, false);
		if (height <= 0)
			return;

		// From the first row to the bottom of the background (800x600 or 640x480; the rows start
		// 321 / 256 down it), and the width of the 8-row column plus some of the space to its right.
		const int room = ScreenWidth == 640 ? 480 - 256 - 8 : 600 - 321 - 8;
		const int columnWidth = (pThis->field_78 > 0 ? pThis->field_78 : 406) * 9 / 16;
		const int perColumn = (players + 1) / 2;
		const int step = std::min(height, std::max(1, room / std::max(1, perColumn)));

		const int savedWidth = pThis->field_78;
		pThis->field_78 = columnWidth; // the name is cut off at the column's end

		for (int player = 0; player < players; ++player)
		{
			const int column = player / perColumn;
			const int row = player % perColumn;

			// The row goes to point.y + player * height.
			int point[2] = { x + column * columnWidth, y + row * step - player * height };
			DrawRow(pThis, RowColor(player), NodeNameType::Array[player], point, player, false);
		}

		pThis->field_78 = savedWidth;
	}
}

double PlayerLimit::LoadProgress(int player)
{
	return Progress(&ProgressScreenClass::Instance, player);
}

void PlayerLimit::MarkPlayerLoaded(int player)
{
	auto& screen = ProgressScreenClass::Instance;
	if (player >= 0 && player < EngineRows)
		screen.PlayerProgresses[player] = screen.MainProgress;
	else if (player >= EngineRows && player < (int)std::size(MoreProgress))
		MoreProgress[player] = screen.MainProgress;
}

void PlayerLimit::MarkMoreLoaded(double progress)
{
	for (int player = EngineRows; player < (int)std::size(MoreProgress); ++player)
		MoreProgress[player] = progress;
}

// ProgressScreenClass::Init (thiscall; the player count is the byte argument at [esp+0xC]).
DEFINE_HOOK(0x642A60, ProgressScreenClass_Init_AtMost8, 0x5)
{
	GET_STACK(char, players, 0xC);
	ProgressPlayers = players;
	std::fill(std::begin(MoreProgress), std::end(MoreProgress), 0.0);
	if (players > EngineRows)
		R->Stack<char>(0xC, EngineRows);
	return 0;
}

// ProgressScreenClass' progress callback (thiscall: player, double percent, double where; ret 0x14):
// players 8 and up here, and their rows redrawn as the engine does for the others.
DEFINE_HOOK(0x643C50, ProgressScreenClass_Progress_AtMost8, 0x6)
{
	GET(ProgressScreenClass*, pScreen, ECX);
	GET_STACK(int, player, 0x4);
	GET_STACK(double, percent, 0x8);
	GET_STACK(double, where, 0x10);

	if (player >= 0 && player < EngineRows)
		return 0;

	if (player >= 0 && player < (int)std::size(MoreProgress))
	{
		const double progress = std::min(pScreen->MainProgress * 0.01 * percent, pScreen->MainProgress);
		if (progress != MoreProgress[player])
		{
			MoreProgress[player] = progress;

			if (pScreen->hWnd)
			{
				SendMessageA(pScreen->hWnd, WM_PAINT, 0, 0);
			}
			else if (TwoColumns())
			{
				using Fn = char (__thiscall*)(ProgressScreenClass*, double);
				reinterpret_cast<Fn>(0x643AE0)(pScreen, where);
			}
		}
	}

	return reinterpret_cast<DWORD>(&ProgressCallback_Return);
}

// ProgressScreenClass_643720, a row's progress: the engine's for players 0-7 (TotalPlayers is 8), the
// rest here. eax = player; the fraction goes to [esp+0x34].
DEFINE_HOOK(0x643735, ProgressScreenClass_Row_Progress, 0xE)
{
	GET(ProgressScreenClass*, pScreen, ESI);
	GET(int, player, EAX);

	double fraction = pScreen->MainProgress;
	if (player >= EngineRows && player < ProgressPlayers && pScreen->MainProgress != 0.0)
		fraction = Progress(pScreen, player) / pScreen->MainProgress;

	R->Stack<double>(0x34, fraction);
	return 0x643750;
}

// ProgressScreenClass_LoadTextColor2 (0x643AE0), its loop over the rows (more than one player; the
// first row's point at [esp+8]): every player, in two columns, when there are more than 8. Covers
// "xor edi, edi; test al, al; jle 0x643C38" (al = TotalPlayers), done here: the jump is relative.
DEFINE_HOOK(0x643C05, ProgressScreenClass_Rows_TwoColumns, 0x6)
{
	enum { Loop = 0x643C0B, Drawn = 0x643C38 };

	GET(ProgressScreenClass*, pScreen, ESI);

	if (!TwoColumns())
	{
		R->EDI(0);
		return static_cast<signed char>(R->AL()) > 0 ? Loop : Drawn;
	}

	const int* const point = reinterpret_cast<const int*>(R->ESP() + 0x8);
	DrawTwoColumns(pScreen, point[0], point[1]);
	return Drawn;
}

// ProgressScreenClass_Progress_Left (0x6433D0): everyone's progress, as a fraction.
static double __fastcall ProgressScreen_ProgressLeft(ProgressScreenClass* pThis, void*)
{
	const int players = std::max(ProgressPlayers, (int)pThis->TotalPlayers);
	if (players <= 0 || pThis->MainProgress == 0.0)
		return 0.0;

	double sum = 0.0;
	for (int i = 0; i < players; ++i)
		sum += Progress(pThis, i);

	// Short of done while the loading screen counts down on a player (LoadWatch): nobody leaves it
	// until the game master has dropped them or they have recovered.
	const double left = sum / players / pThis->MainProgress;
	return LoadWatch::Holding() ? std::min(left, 0.998) : left;
}
DEFINE_FUNCTION_JUMP(LJMP, 0x6433D0, ProgressScreen_ProgressLeft);

// ProgressScreenClass::Get_Player_Progress (0x643E90).
static double __fastcall ProgressScreen_PlayerProgress(ProgressScreenClass* pThis, void*, int player)
{
	const int players = std::max(ProgressPlayers, (int)pThis->TotalPlayers);
	if (player >= players || pThis->MainProgress == 0.0)
		return pThis->MainProgress;

	return Progress(pThis, player) / pThis->MainProgress;
}
DEFINE_FUNCTION_JUMP(LJMP, 0x643E90, ProgressScreen_PlayerProgress);
