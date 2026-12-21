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
#include <BuildingClass.h>
#include <BuildingTypeClass.h>
#include <CellClass.h>
#include <MapClass.h>
#include <UnitClass.h>

// A war factory stuck for the rest of the game by a unit that was given an order while leaving it.
//
// A unit leaving a war factory is tethered to it and in radio contact with it. The factory waits in
// Mission_Unload (0x44D880, status 3 at 0x44E202) until the tether is gone. The unit lets go in
// UnitClass::Per_Cell_Process: when it reaches a cell off the factory, it sends "I'm clear"
// (RADIO_UNLOADED), which breaks the tether and the contact on both sides.
//
// That check is skipped while the unit's mission is Enter and its destination is not some other
// object (0x73A7EB-0x73A812). A MegaMission keeps a tether unless the link is a refinery. So a unit
// told to enter something while it drives out, such as a Chrono Miner sent to dock at a refinery,
// can stay in Enter with no destination or a cell as destination and never let go. The factory then
// never leaves Mission_Unload, every later unit fails to exit (refunded in the original game, held
// as Ready by the production queue), and only selling the factory clears it. Ladder game 1188772
// lost Zhasulan's war factory this way at frame 4602.
//
// Fix: for a unit in Enter whose contact is a war factory and whose destination is not an object,
// send "I'm clear" once it stands off the factory, as for any other mission. The reply's follow-up
// orders are skipped so the unit keeps the player's order.
//
// Not while the unit still has a stop queued (NavQueue): it then moves on by itself and lets go of
// the factory when it does. A Chrono Miner told to dock while driving out keeps the refinery there;
// it reaches its exit cell, and on the next frame the game takes the refinery from the queue and
// chronoshifts it there. Letting go of the factory one frame earlier lost that step, and the miner
// sat by the refinery in Move until its owner gave it a new order (ladder game 1192397, frame 4786).
//
// This changes what the game does, so every player needs it.
DEFINE_HOOK(0x73A7E0, UnitClass_PerCellProcess_UntetherFromWarFactory, 0x5)
{
	enum { SkipUntether = 0x73ABD6 };

	GET(UnitClass* const, pThis, EBP);

	if (pThis->GetCurrentMission() != Mission::Enter)
		return 0;

	auto* const pFactory = abstract_cast<BuildingClass*>(pThis->GetNthLink(0));

	if (!pFactory || !pFactory->Type->WeaponsFactory || pThis->Destination == pFactory)
		return 0;

	// With another object as its destination the game lets go itself.
	if (abstract_cast<TechnoClass*>(pThis->Destination))
		return 0;

	// With a stop still queued it moves on by itself.
	if (pThis->NavQueue.Count)
		return 0;

	if (MapClass::Instance.GetCellAt(pThis->Location)->GetBuilding() == pFactory)
		return 0;

	pThis->SendToFirstLink(RadioCommand::NotifyUnloaded);
	return SkipUntether;
}
