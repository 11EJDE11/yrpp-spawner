/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  The fix in this file is based on Phobos (https://github.com/Phobos-developers/Phobos),
*  Copyright(C) Phobos developers, by TTopoo (Phobos PR #2529).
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
#include <Utilities/Patch.h>

// Shipped Phobos 0.4.0.2 skips InfantryClass::ReceiveDamage's "InfDeath=9 does no damage to infantry in
// the air" check with a 5-byte jump at 0x517FF5. Ares 3.0p1's deployed infantry hook
// (InfantryClass_ReceiveDamage_DeployedDamage, 0x517FC1) resumes at 0x517FF9, the last byte of that jump,
// whenever a deployed infantry (GI, Guardian GI) takes a hit. The bytes from there decode as
// `add [ebp+120h], bh` and `or [ebp+14h], esi`, writing into the warhead type, and then reach the height
// check, so a deployed infantry above ground took no damage at all.
//
// As Phobos develop: put back the original bytes at 0x517FF5 and skip the check with a short jump at
// 0x518000 instead, which leaves 0x517FF9 a real instruction. Phobos applies its patches in its own ExeRun
// hook, after the spawner's, so the bytes are put back later, while WinMain loads the settings. Only
// Phobos's jump to 0x518016 is undone; anything else at that address is left alone. Changes synced
// simulation.
// TODO: Remove when the CnCNet YR client package ships Phobos 0.6 or later (not in a tagged build yet), which has the same fix.
DEFINE_PATCH(0x518000, 0xEB); // jne 0x518016 -> jmp 0x518016

DEFINE_HOOK(0x6BC0D7, WinMain_RestoreDeployedInfantryDamage, 0x5)
{
	constexpr DWORD JumpAt = 0x517FF5;
	constexpr DWORD JumpTo = 0x518016;

	const auto pBytes = reinterpret_cast<const byte*>(JumpAt);

	if (pBytes[0] == 0xE9 && *reinterpret_cast<const DWORD*>(pBytes + 1) == JumpTo - JumpAt - 5)
		Patch::Apply_RAW(JumpAt, { 0x85, 0xED, 0x74, 0x1D, 0x83 }); // test ebp, ebp; jz 0x518016; (cmp ...)

	return 0;
}
