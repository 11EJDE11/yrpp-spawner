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

#include "GameView.h"

#include <Drawing.h>
#include <HouseClass.h>
#include <Memory.h>
#include <SessionClass.h>
#include <Surface.h>
#include <TacticalClass.h>

namespace GameView
{
	DSurface* CreateSurface(int width, int height)
	{
		const bool systemMemory = *reinterpret_cast<int*>(0x840A6C) == 0; // VideoBackBufferAllowed
		void* const pMemory = YRMemory::Allocate(0x24);
		auto const pSurface = reinterpret_cast<DSurface*(__thiscall*)(void*, int, int, bool, bool)>(0x4BA5A0)(
			pMemory, width, height, systemMemory, true);
		pSurface->Fill(0);
		return pSurface;
	}

	void DestroySurface(DSurface*& pSurface)
	{
		if (pSurface)
		{
			// The scalar deleting destructor, as Allocate_Surfaces deletes them.
			(*reinterpret_cast<void(__thiscall***)(DSurface*, int)>(pSurface))[0](pSurface, 1);
			pSurface = nullptr;
		}
	}

	void ResizeBuffers(const RectangleStruct& view)
	{
		if (auto& pZ = ZBuffer::Instance)
		{
			reinterpret_cast<void(__thiscall*)(ZBuffer*)>(0x7BCAE0)(pZ);
			YRMemory::Deallocate(pZ);
			pZ = nullptr;
		}

		void* const pZMemory = YRMemory::Allocate(0x30);
		ZBuffer::Instance = reinterpret_cast<ZBuffer*(__thiscall*)(void*, RectangleStruct)>(0x7BC970)(pZMemory, view);
		ZBuffer::Instance->MaxValue = 0x8000;

		if (auto& pA = ABuffer::Instance)
		{
			reinterpret_cast<void(__thiscall*)(ABuffer*)>(0x410E50)(pA);
			YRMemory::Deallocate(pA);
			pA = nullptr;
		}

		void* const pAMemory = YRMemory::Allocate(0x30);
		ABuffer::Instance = reinterpret_cast<ABuffer*(__thiscall*)(void*, int, int, int, int)>(0x410CE0)(
			pAMemory, view.X, view.Y, view.Width, view.Height);
	}

	bool IsObserving()
	{
		// As the observer pages: spectator replay playback clears HouseClass::Observer while a frame's
		// logic runs, and input can arrive in there.
		static bool lastKnown = false;
		if (HouseClass::Observer || !lastKnown)
			lastKnown = HouseClass::IsCurrentPlayerObserver() && !SessionClass::IsCampaign();

		return lastKnown && TacticalClass::Instance;
	}
}
