/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  The fix in this file is based on Phobos (https://github.com/Phobos-developers/Phobos),
*  Copyright(C) Phobos developers, by FridgeRr (Phobos PR #1758).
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

// The mouse thread redraws the cursor every 16 ms, so it moves at most about 60 times a second whatever
// the frame rate. Use 1 ms, as Phobos develop does (StartMouseThread_AdjustMouseInterval). The immediate
// of `mov Game::MouseThread.Interval, 16` at 0x7B8536 is patched instead of hooking. Local input only.
// TODO: Remove when the CnCNet YR client package ships Phobos 0.5 or later (in 0.5-alpha1 onwards), which has the same fix.
DEFINE_PATCH(0x7B853C, 0x01, 0x00, 0x00, 0x00);
