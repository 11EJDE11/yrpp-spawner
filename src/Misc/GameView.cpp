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
#include <Unsorted.h>
#include <TacticalClass.h>

#include <Windows.h>

namespace GameView
{
	DSurface* CreateSurface(int width, int height)
	{
		static_assert(sizeof(DSurface) == 0x24);
		auto const pSurface = GameCreate<DSurface>(width, height, Game::bVideoBackBuffer == 0, true);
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
		// The mouse cursor is drawn on a thread of its own, through the Z buffer: it is kept out, as the
		// engine keeps it out, while the buffers are replaced. Otherwise it can draw with one just freed.
		const HANDLE mouseMutex = *reinterpret_cast<HANDLE*>(0xB78168);
		const DWORD wait = WaitForSingleObject(mouseMutex, 10000);

		if (auto& pZ = ZBuffer::Instance)
		{
			pZ->ReleaseSurface();
			YRMemory::Deallocate(pZ);
			pZ = nullptr;
		}

		static_assert(sizeof(ZBuffer) == 0x30 && sizeof(ABuffer) == 0x30);
		ZBuffer::Instance = GameCreate<ZBuffer>(view);
		ZBuffer::Instance->MaxValue = 0x8000;

		if (auto& pA = ABuffer::Instance)
		{
			pA->ReleaseSurface();
			YRMemory::Deallocate(pA);
			pA = nullptr;
		}

		ABuffer::Instance = GameCreate<ABuffer>(view);

		if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED)
			ReleaseMutex(mouseMutex);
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
