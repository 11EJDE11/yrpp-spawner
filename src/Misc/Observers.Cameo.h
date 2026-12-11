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

#pragma once

#include <cstdint>
#include <vector>

class TechnoTypeClass;
struct SHPStruct;

// Cameos as the build strip shows them, as pictures: for the streamer feed's /cameo/<ID>.png.
namespace ObserverCameo
{
	// A cameo in RGBA (0xAABBGGRR) with its see-through pixels clear: the type's - its Ares PCX cameo,
	// else its SHP one - or the shape given.
	bool CameoImage(const TechnoTypeClass* pType, SHPStruct* pShape, std::vector<uint32_t>& rgba, int& width, int& height);

	// A game load replaces every type: what was looked up before it is dropped.
	void Forget();
}
