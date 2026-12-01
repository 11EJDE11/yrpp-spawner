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

#include <GeneralStructures.h>

class DSurface;

// What the observer zoom and the hidden interface share: the battlefield's surfaces and buffers made
// at another size, and whether the local player is watching.
namespace GameView
{
	// A surface as Allocate_Surfaces makes the composite and tile surfaces.
	DSurface* CreateSurface(int width, int height);
	void DestroySurface(DSurface*& pSurface);

	// The Z and A buffers for a view, as DisplayClass::Set_View_Dimensions makes them.
	void ResizeBuffers(const RectangleStruct& view);

	// The local player observes a multiplayer game, or a replay, and the battlefield is up.
	bool IsObserving();
}
