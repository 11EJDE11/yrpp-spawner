/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  The fix in this file is based on Phobos (https://github.com/Phobos-developers/Phobos),
*  Copyright(C) Phobos developers, by CnCRAZER, Starkku and Noble_Fish (Phobos PR #2109).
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

// Players could sell vehicles, which CnCNet rules forbid (UnitsUnsellable=yes), by using the sell cursor
// on one that stands on a wall they own, and get the refund. As Phobos develop's SellUnitFix
// (ScrollClass_ChooseAction_SellWall and EventClass_Execute_Sell, first in Phobos 0.4.0.3).
//
// ScrollClass::ChooseAction offers Sell for a cell with a player-owned wall even when an object is under
// the cursor, skipping that object's own check (FootClass::CanBeSold, where Ares applies UnitsUnsellable,
// Unsellable and UnitSell). The sell event only checks that the unit is the sender's and stands on a cell
// with a building, so the event went through.
//
// The event check here asks the object's own CanBeSold, the check the cursor makes, instead of reading
// the Phobos INI keys. That way Ares's rules, including map overrides, decide. Buildings keep the vanilla
// path. Changes the synced result of a sell event.
// TODO: Remove when the CnCNet YR client package ships Phobos 0.4.0.3 or later (in 0.5-alpha1 onwards), which has the same fix.

// Offer the wall's sell action only when the cursor is over the bare cell.
DEFINE_HOOK(0x692AD6, ScrollClass_ChooseAction_SellWall, 0x6)
{
	enum { NoSell = 0x692AFE };

	GET(ObjectClass*, pObject, ESI);

	return pObject ? NoSell : 0;
}

// Sell a unit or aircraft only if it can be sold.
DEFINE_HOOK(0x4C6F55, EventClass_Execute_Sell_CanBeSold, 0x5)
{
	enum { SellBuilding = 0x4C6F9C, SkipSell = 0x4C6FA8 };

	GET(TechnoClass*, pTechno, EDI);
	GET(const AbstractType, rtti, EAX);

	if (rtti == AbstractType::Building)
		return SellBuilding;

	if ((rtti == AbstractType::Unit || rtti == AbstractType::Aircraft) && pTechno->CanBeSold())
		pTechno->Sell(-1);

	return SkipSell;
}
