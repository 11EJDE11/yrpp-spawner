/**
*  yrpp-spawner
*
*  Copyright(C) 2025-present CnCNet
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

#pragma once

// Parts of the interface that can be hidden, for a clean picture to stream: an observer's sidebar
// and bottom bar - the battlefield takes their place - and anyone's superweapon timers. Hotkeys
// toggle them and RA2MD.INI remembers it; a streamer's overlay can ask for it too.
namespace HideInterface
{
	enum class Part
	{
		Sidebar,   // observers only; hides the bottom bar with it
		BottomBar, // observers only
		Timers,    // the superweapon timers, for anyone; a map's mission timer stays
	};

	// Hidden by the streamer's own setting or by an overlay - unless the streamer showed it by hand.
	bool IsHidden(Part part);

	// The streamer's own setting. `remember` writes it to RA2MD.INI, for the next game too.
	void SetHidden(Part part, bool hidden, bool remember);

	// The hotkeys: toggles what the screen shows, and says so when a part cannot be hidden. A part an
	// overlay hides is shown again until the hotkey is pressed again, or the overlay asks afresh.
	void Toggle(Part part);

	// What streamers' overlays ask for, all of them together: each part hidden if any overlay asks,
	// and the top, right and bottom edges of the screen kept free as far as the furthest asks, as a
	// share of the screen's height or width, up to 0.4. Edges are kept free only while the sidebar
	// is hidden: the battlefield is drawn in what is left - showing less of the map, at the same
	// size - and the edges are black, for an overlay to sit over without covering the game. (Not the
	// left: the tactical view draws its cells as if it started at the screen's left edge.)
	struct OverlayRequest
	{
		bool Hide[3] {};
		double Top = 0.0, Right = 0.0, Bottom = 0.0;
	};

	void SetOverlayRequest(const OverlayRequest& request);
}
