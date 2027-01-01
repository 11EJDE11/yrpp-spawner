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

// The sounds loaded last are kept in a 1 MB cache of at most 200 (AudioEventSetUp, 0x403F33), and one
// that is not in it is read from disk in the middle of a frame. A big battle needs more than that, so
// the same engines, guns and explosions are thrown away and read again: 336 reads in two minutes of a
// late Invasion game, 196 of them repeats. 16 MB of at most 3200 leaves only the first read of each.
DEFINE_PATCH(0x403F2F, 0x80, 0x0C, 0x00, 0x00); // push 200 -> 3200
DEFINE_PATCH(0x403F34, 0x00, 0x00, 0x00, 0x01); // mov edx, 1 MB -> 16 MB
