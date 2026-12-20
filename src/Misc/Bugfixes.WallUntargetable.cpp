/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  The fix in this file is copied from Phobos (https://github.com/Phobos-developers/Phobos),
*  Copyright(C) Phobos developers, by NetsuNegi with Noble_Fish (Phobos PR #1861).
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
#include <FootClass.h>
#include <CellClass.h>

// Units firing at a wall kept firing at the empty cell after the wall was destroyed by damage to a
// neighbouring wall, by being crushed or by a wave (Dolphin, Magnetron): only the direct MapClass::DamageArea
// path made the cell untargetable. Do it wherever a wall overlay is removed. As Phobos develop's
// CellClass_DamageWall_BecomUntargetable and Sub_480630_BecomUntargetable. Changes synced simulation.
// TODO: Remove when the CnCNet YR client package ships Phobos 0.6 or later (not in a tagged build yet), which has the same fix.

// CellClass::Reduce_Wall now does it, so skip MapClass::DamageArea's own check after calling it.
DEFINE_JUMP(LJMP, 0x4896B2, 0x4896BF);

// CellClass::Reduce_Wall, where the destroyed wall's overlay and owner are cleared.
DEFINE_HOOK(0x480EF6, CellClass_ReduceWall_BecomeUntargetable, 0x6)
{
	GET(CellClass*, pThis, EDI);

	pThis->BecomeUntargetable();

	return 0;
}

// 0x480630, which works out a wall cell's connections from its neighbours and removes the cell's wall
// when it is destroyed, at one site per wall overlay type. The game clears WallOwnerIndex at four of them
// but not at the first, so it is cleared there too.
DEFINE_HOOK_AGAIN(0x480952, CellClass_RemoveWall_BecomeUntargetable, 0xA)
DEFINE_HOOK_AGAIN(0x48092B, CellClass_RemoveWall_BecomeUntargetable, 0xA)
DEFINE_HOOK_AGAIN(0x4808FF, CellClass_RemoveWall_BecomeUntargetable, 0xA)
DEFINE_HOOK_AGAIN(0x4808D8, CellClass_RemoveWall_BecomeUntargetable, 0xA)
DEFINE_HOOK(0x4808A9, CellClass_RemoveWall_BecomeUntargetable, 0xA)
{
	GET(CellClass*, pCell, ESI);

	pCell->BecomeUntargetable();

	if (R->Origin() == 0x4808A9)
		pCell->WallOwnerIndex = -1;

	return 0;
}
