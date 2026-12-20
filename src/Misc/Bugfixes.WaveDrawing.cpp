/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  The fixes in this file are copied from Phobos (https://github.com/Phobos-developers/Phobos),
*  Copyright(C) Phobos developers, by JerryDing07 with NetsuNegi (Phobos PRs #2474 and #2476).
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
#include <GeneralStructures.h>

// Two crashes in wave drawing (Dolphin sonic waves in unmodded YR), as fixed in Phobos develop
// (src/Misc/Hooks.BugFixes.cpp). Drawing only, nothing that is synced.
// TODO: Remove when the CnCNet YR client package ships Phobos 0.6 or later (not in a tagged build yet), which has the same fixes.

// IsSonic wave drawing reads each pixel's source colour up to 3 pixels ahead in the wave direction, so its
// loops must stay 3 pixels inside the clip rectangle. The loops used when the Z-buffer wraps keep only 2,
// so a sonic wave near the top of the screen can read above the surface buffer and crash. Patch the
// displacements of those loops from 2 to 3 (and -2 to -3).

// Wrapping Z-buffer, top-down loop: row top/bottom, column right/left.
DEFINE_PATCH(0x75FD24, 0x03); // lea edx, [eax+3]
DEFINE_PATCH(0x75FD33, 0xFD); // lea edx, [eax+ecx-3]
DEFINE_PATCH(0x75FD54, 0xFD); // lea edx, [ecx+edx-3]
DEFINE_PATCH(0x75FD78, 0x03); // lea edi, [ecx+3]
// Wrapping Z-buffer, bottom-up loop: row top/bottom, column right/left.
DEFINE_PATCH(0x760035, 0x03); // lea ebp, [edx+3]
DEFINE_PATCH(0x760044, 0xFD); // lea edx, [edx+ebp-3]
DEFINE_PATCH(0x760069, 0xFD); // lea edx, [ecx+edx-3]
DEFINE_PATCH(0x76007C, 0x03); // add ecx, 3

// The wave polygon rasterizer only handles polygons that are monotone in Y: it sizes its span buffer for
// maxY - minY rows and appends one row per downward edge pixel. When a non-magnetron wave's firer is at the
// same horizontal position as its target, WaveClass::Draw_NonMagnetic divides by the zero distance, the
// polygon folds back on itself, and the walk writes past the end of the span buffer, crashing or corrupting
// the heap. Skip rasterizing such polygons; the span buffer stays null and the wave is not drawn that frame.
DEFINE_HOOK(0x63F080, WaveClass_RasterizePolygon_NonMonotone, 0x5)
{
	enum { ReturnFromFunction = 0x63F2D9 };

	GET(const int*, pPolygon, ECX); // { int Count; Point2D* Points; }

	const int count = pPolygon[0];
	const auto pPoints = reinterpret_cast<const Point2D*>(pPolygon[1]);

	if (count < 3)
		return 0;

	int minY = pPoints[0].Y;
	int maxY = pPoints[0].Y;
	long long totalDown = 0;

	for (int i = 0; i < count; ++i)
	{
		const int y = pPoints[i].Y;
		const int nextY = pPoints[(i + 1) % count].Y;

		if (y < minY)
			minY = y;
		if (y > maxY)
			maxY = y;

		if (nextY > y)
			totalDown += nextY - y;
	}

	// Each side covers maxY - minY rows exactly once only if the polygon is monotone in Y.
	if (totalDown == static_cast<long long>(maxY) - minY)
		return 0;

	return ReturnFromFunction;
}
