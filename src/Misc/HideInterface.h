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
	//
	// An overlay can also ask for the minimap, and say where it goes and how big it is; while any
	// overlay asks for it, the corner and size of the one that asked last are used.
	struct OverlayRequest
	{
		bool Hide[3] {};
		double Top = 0.0, Right = 0.0, Bottom = 0.0;
		bool Minimap = false;
		int MinimapCorner = -1;     // a Corner, or -1 for the streamer's own
		double MinimapSize = -1.0;  // as ObserverMinimapSize, or below 0 for the streamer's own
	};

	void SetOverlayRequest(const OverlayRequest& request);

	// With the sidebar hidden, the game's radar can stay on the screen as a minimap in a corner of the
	// battlefield, over it: the same picture as the sidebar's radar, at any size. A left click or drag
	// on it moves the view there, as on the radar. The streamer's own setting is in RA2MD.INI:
	// ObserverMinimap, ObserverMinimapCorner (TopLeft, TopRight, BottomLeft or BottomRight) and
	// ObserverMinimapSize, its width as a share of the screen's width (0 is the radar's own size).
	enum class Corner
	{
		TopLeft,
		TopRight,
		BottomLeft,
		BottomRight,
	};

	// Shown by the streamer's own setting or by an overlay - unless the streamer hid it by hand.
	bool IsMinimapShown();

	// The hotkey: shows or hides the minimap, as Toggle does a part.
	void ToggleMinimap();

	// A corner by name, as RA2MD.INI and the overlays give it; -1 if it is none.
	int ParseCorner(const char* name);
}
