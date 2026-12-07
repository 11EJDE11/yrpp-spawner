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
#include <Unsorted.h>
#include <Surface.h>
#include <ColorScheme.h>
#include <IPXManagerClass.h>
#include <algorithm>
#include <Windows.h>

// The panel has one 100-pixel column per remote player after a column of general statistics. With more
// players than fit across the screen (a game of more than 8), the columns are shown a page at a time,
// turning every 4 seconds; the stall bars under them follow the same columns.
namespace MPDebugPages
{
	int PerPage()
	{
		const int width = DSurface::Composite ? DSurface::Composite->GetWidth() : 800;
		return std::max(1, width / 100 - 1);
	}

	// The page, read once per drawing of the panel (Turn), so a drawing never mixes two pages.
	DWORD Tick = 0;

	void Turn()
	{
		Tick = GetTickCount();
	}

	int First()
	{
		const int count = static_cast<int>(IPXManagerClass::Instance().NumConnections);
		const int perPage = PerPage();
		if (count <= perPage)
			return 0;

		const int pages = (count + perPage - 1) / perPage;
		return static_cast<int>((Tick / 4000) % pages) * perPage;
	}

	// The x of a connection's column, or -1 if it is not on the page shown.
	int ColumnX(int connection)
	{
		const int first = First();
		if (connection < first || connection >= first + PerPage())
			return -1;
		return 100 * (connection - first + 1);
	}

	int Shown()
	{
		return std::min(static_cast<int>(IPXManagerClass::Instance().NumConnections) - First(), PerPage());
	}
}

// Fixes text layout in the MPDebug panel
DEFINE_PATCH_TYPED(DWORD, 0x542A19, 312 /* 311 */); // average response time
DEFINE_PATCH_TYPED(DWORD, 0x542AA6, 322 /* 319 */); // maximum response time
DEFINE_PATCH_TYPED(DWORD, 0x542B08, 332 /* 327 */); // packet resend count
DEFINE_PATCH_TYPED(DWORD, 0x542B72, 342 /* 335 */); // lost packet count
DEFINE_PATCH_TYPED(DWORD, 0x542BD4, 352 /* 343 */); // packet loss percentage
DEFINE_PATCH_TYPED(DWORD, 0x542C94, 362 /* 351 */); // player processing time
DEFINE_PATCH_TYPED(DWORD, 0x542CF7, 372 /* 359 */); // player frame number
DEFINE_PATCH_TYPED(DWORD, 0x542D5E, 382 /* 367 */); // send/receive queue lengths
DEFINE_PATCH_TYPED(DWORD, 0x542DC2, 392 /* 375 */); // missed overall/magic packets
DEFINE_PATCH_TYPED(DWORD, 0x542E52, 402 /* 383 */); // routed response time (WOL)

DEFINE_PATCH_TYPED(DWORD, 0x649699, 420 /* 400 */); // frame stall (yellow)
DEFINE_PATCH_TYPED(DWORD, 0x64975D, 420 /* 400 */); // command count stall (red)

DEFINE_PATCH_TYPED(DWORD, 0x54267C, 432 /* 402 */); // retry delta
DEFINE_PATCH_TYPED(DWORD, 0x5426F2, 442 /* 412 */); // retry timeout
DEFINE_PATCH_TYPED(DWORD, 0x542754, 452 /* 422 */); // latency fudge
DEFINE_PATCH_TYPED(DWORD, 0x542810, 462 /* 432 */); // frame sync packets per second


DEFINE_HOOK(0x55F667, MPDebugPrint_DrawEventQueueDelay, 0x5)
{
	enum { AfterLoadIpx = 0x55F66C };

	// This hook covers "mov ecx, offset Ipx" (5 bytes), which a 30-player game moves: load it here.
	R->ECX(&IPXManagerClass::Instance());
	MPDebugPages::Turn();

	const auto delay = *reinterpret_cast<const int*>(0x8373A0);
	if (delay == -1)
		return AfterLoadIpx;

	Point2D result;
	const Point2D location { 0, 392 };
	const auto bounds = DSurface::Composite->GetRect();
	Fancy_Text_Print_Wide(result, L"Queue delay: %.2f", DSurface::Composite, bounds,
		location, ColorScheme::Array[ColorScheme::Grey], nullptr,
		TextPrintType::Efnt | TextPrintType::NoShadow, delay / 1000.0);

	const int count = static_cast<int>(IPXManagerClass::Instance().NumConnections);
	if (count > MPDebugPages::PerPage())
	{
		const int first = MPDebugPages::First();
		Fancy_Text_Print_Wide(result, L"Players %d-%d of %d", DSurface::Composite, bounds,
			Point2D { 0, 472 }, ColorScheme::Array[ColorScheme::Grey], nullptr,
			TextPrintType::Efnt | TextPrintType::NoShadow, first + 1, first + MPDebugPages::Shown(), count);
	}

	return AfterLoadIpx;
}
DEFINE_JUMP(LJMP, 0x55F1F8, 0x55F280); // Draw the event queue delay inside the panel, after its background and LNFT.

// Blend the panel background with the map at 80% opacity.
DEFINE_HOOK(0x55F2E5, MPDebugPrint_TranslucentBackground, 0x6)
{
	GET(DSurface*, pSurface, ESI);
	LEA_STACK(RectangleStruct*, pRect, STACK_OFFSET(0x230, -0x218));

	// A general statistics column and the remote players' columns shown, 100 pixels each.
	const int columnCount = 1 + MPDebugPages::Shown();
	pRect->Width = std::min(pSurface->GetWidth(), 100 * std::max(2, columnCount));

	ColorStruct color { 0, 0, 0 };
	pSurface->FillRectTrans(pRect, &color, 80);

	return 0;
}
DEFINE_PATCH(0x55F2E2, 0x83, 0xC4, 0x08) // Replace the original FillRect call with ADD ESP, 8 to discard its two arguments.

// Restore the stall indicator area from the composite instead of filling it black.
DEFINE_HOOK(0x649C43, MPDebug_RestoreStallIndicatorBackground, 0x7)
{
	GET(DSurface*, pSurface, ECX);
	// Every column a page can have: bars drawn on a fuller page stay otherwise.
	RectangleStruct rect { 100, 420 /* 400 */, 100 * MPDebugPages::PerPage(), 4 };
	pSurface->CopyFromPart(&rect, DSurface::Composite, &rect, false, true);

	return 0x649C7D;
}

// IPXManagerClass::Debug_Print: place each remote player's column on its page, or skip it.
DEFINE_HOOK(0x54293E, MPDebugPrint_PlayerColumnPage, 0x8)
{
	enum { SkipColumn = 0x542E90 };

	const int x = MPDebugPages::ColumnX(R->Stack<int>(0x2C));
	if (x < 0)
		return SkipColumn;

	R->EBP(x);
	return 0;
}

// Wait_For_Players: the yellow (frame) and red (command count) stall bars under a player's column.
DEFINE_HOOK(0x6496A8, MPDebug_FrameStallBarPage, 0x7)
{
	enum { NoBar = 0x649714 };

	GET(int, connection, EBP);
	const int x = MPDebugPages::ColumnX(connection);
	if (x < 0)
		return NoBar;

	R->Stack<int>(0x138, x);
	return 0x6496AF;
}

DEFINE_HOOK(0x649786, MPDebug_CommandStallBarPage, 0x7)
{
	enum { NoBar = 0x6497D4 };

	GET(int, originalX, ECX); // 100 * connection + 140
	const int x = MPDebugPages::ColumnX((originalX - 140) / 100);
	if (x < 0)
		return NoBar;

	R->Stack<int>(0x84, x + 40);
	return 0x64978D;
}
