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

	bool IsHidden(Part part);

	// `remember` writes it to RA2MD.INI, for the next game too.
	void SetHidden(Part part, bool hidden, bool remember);

	// The hotkeys: toggles a part, and says so when it cannot be hidden.
	void Toggle(Part part);
}
