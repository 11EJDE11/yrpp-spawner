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
	enum { SkipUntether = 0x73ABD6, NotInEnter = 0x73A818 };

	GET(UnitClass* const, pThis, EBP);

	if (pThis->GetCurrentMission() != Mission::Enter)
		return 0;

	auto* const pFactory = abstract_cast<BuildingClass*>(pThis->GetNthLink(0));

	if (!pFactory || !pFactory->Type->WeaponsFactory)
		return 0;

	// A later order has replaced Enter and starts once the unit stops: let go as for that mission.
	if (pThis->IsTether && pThis->QueuedMission != Mission::None && pThis->QueuedMission != Mission::Enter)
		return NotInEnter;

	if (pThis->Destination == pFactory)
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

// A unit stuck inside a war factory after an order to a service depot or tank bunker.
//
// An order given to a unit that is still in a war factory waits in NavQueue until it is out
// (UnitClass::Assign_Destination, 0x742D46). An order to a service depot or tank bunker is handled
// before that (0x742C20): the unit calls the building, which drops its contact with the factory.
// - Door still opening: the factory has no unit to send out any more, so it stays inside.
// - On its way out, and the building refuses it: its destination is cleared and it goes idle, which
//   sets its speed to 0. Nothing sets the speed again on the track out of the factory, so it stays
//   there and takes no order for the rest of the game.
//
// A depot refuses a unit that isn't damaged, so this happens to a new miner or tank that is selected
// together with a damaged one and sent to the depot. HCKiD lost a War Miner this way (ladder game
// 1196141, frame 5570).
//
// Fix: ignore the order if the building would refuse the unit. Otherwise, while the door is still
// opening, let it wait like any other order. A unit on its way out that the building accepts drives
// to it as before.
//
// This changes what the game does, so every player needs it.
DEFINE_HOOK(0x742C20, UnitClass_AssignDestination_DepotOrderInWarFactory, 0x6)
{
	enum { AddToNavQueue = 0x742DFF, IgnoreOrder = 0x74317A };
	enum { FactoryStatus_Leave = 3 }; // BuildingClass::Mission_Unload, 0x44DD4F

	GET(UnitClass* const, pThis, EBP);
	GET(BuildingClass* const, pTarget, EBX);
	GET_STACK(AbstractClass* const, pDestination, 0x94);

	const auto pTargetType = pTarget->Type;

	if (!pThis->IsTether || pThis->LocomotorSource || (!pTargetType->UnitRepair && !pTargetType->Bunker))
		return 0;

	auto* const pFactory = abstract_cast<BuildingClass*>(pThis->GetNthLink(0));

	if (!pFactory || !pFactory->Type->WeaponsFactory || MapClass::Instance.GetCellAt(pThis->Location)->GetBuilding() != pFactory)
		return 0;

	// The building's own checks (BuildingClass::Receive_Message, 0x43C7FB-0x43C86A).
	const auto NeedsRepair = [pThis, pTarget]()
	{
		using ReceiveMessage_t = RadioCommand(__thiscall*)(ObjectClass*, TechnoClass*, RadioCommand, AbstractClass**);
		AbstractClass* pParam = nullptr;
		return reinterpret_cast<ReceiveMessage_t>(0x5F5320)(pThis, pTarget, RadioCommand::QueryNeedRepair, &pParam) != RadioCommand::AnswerNegative;
	};
	const auto CanBeBunkered = [pThis]()
	{
		return reinterpret_cast<bool(__thiscall*)(TechnoClass*)>(0x70FB50)(pThis);
	};

	const bool refused = !pTarget->HasPower || (pTargetType->UnitRepair && !NeedsRepair()) || (pTargetType->Bunker && !CanBeBunkered());
	const bool leaving = pFactory->CurrentMission == Mission::Unload && pFactory->MissionStatus >= FactoryStatus_Leave;

	// A building in contact with another unit isn't called: the order waits in NavQueue already.
	if (leaving && (!refused || pTarget->HasAnyLink()))
		return 0;

	// The order has already queued Enter. The factory keeps a unit in Guard until the door is open,
	// and sends it out in Move.
	pThis->QueueMission(leaving ? Mission::Move : Mission::Guard, false);

	if (refused)
		return IgnoreOrder;

	R->EDI(pDestination);
	return AddToNavQueue;
}

// The same, when a unit on its way out was accepted and is then ordered elsewhere: leaving Enter
// makes it idle, which sets its speed to 0. Only the tracks below 64 set it again (0x4B0FA8).
// Keep the speed until it is off the track out of the factory.
DEFINE_HOOK(0x4D8530, FootClass_EnterIdleMode_KeepSpeedOutOfWarFactory, 0x6)
{
	enum { SkipSetSpeed = 0x4D853E };
	enum { Track_OutOfWarFactory = 66 };

	GET(FootClass* const, pThis, ESI);

	return pThis->WhatAmI() == AbstractType::Unit && pThis->SpeedPercentage > 0.0
		&& pThis->Locomotor->Get_Track_Number() == Track_OutOfWarFactory ? SkipSetSpeed : 0;
}

// The rule that orders wait in NavQueue until the unit is out of the war factory leaves out a unit
// in Enter. So after an order to a depot, a bunker or anything else to enter, the next order was
// carried out half way along the track out:
// - A Move to a cell the unit can't reach was given up on every frame (0x4B0A36), but the empty
//   destination was ignored (0x742E1F) as the unit was still leaving. It stood on the last cell of
//   the factory and held it for the rest of the game.
// - A second click on a busy depot made it drive onto the pad without being repaired.
//
// Fix: let the order wait if it replaces Enter, or is to a depot or bunker. Only for a unit that is
// tethered: a ship being repaired at a naval yard is in contact with a factory too.
DEFINE_HOOK(0x742D7D, UnitClass_AssignDestination_WaitWhileLeavingWarFactory, 0x7)
{
	enum { NotInEnter = 0x742D8A };

	GET(UnitClass* const, pThis, EBP);
	GET(BuildingClass* const, pTarget, EBX);

	if (!pThis->IsTether)
		return 0;

	const bool replacesEnter = pThis->QueuedMission != Mission::None && pThis->QueuedMission != Mission::Enter;

	return replacesEnter || (pTarget && (pTarget->Type->UnitRepair || pTarget->Type->Bunker)) ? NotInEnter : 0;
}

// A damaged unit left unrepaired on a service depot that was busy when it was sent there from a war
// factory.
//
// The order waits in NavQueue until the unit is out, then idle mode takes it from there, but always
// in Move (0x738A3E), and a depot only repairs a unit in Enter. A unit sent to a busy depot from
// anywhere else waits near it until it is called in (QueueUpToEnter), but that needs Enter and no
// contact with another building (0x741C4F-0x741DC7), and this unit still has the factory's.
//
// Fix: let go of the factory and take the order in Enter. The game's own code does the rest: the unit
// docks, waits its turn, or stays where it is if the depot would refuse it.
DEFINE_HOOK(0x738A2D, UnitClass_EnterIdleMode_QueuedDepotOrder, 0x7)
{
	enum { AfterNextStop = 0x738A34, Return = 0x738D21 };

	GET(UnitClass* const, pThis, ESI);

	const auto NextStopIsDepot = [pThis]()
	{
		if (pThis->Destination || !pThis->NavQueue.Count)
			return false;

		auto* const pTarget = abstract_cast<BuildingClass*>(pThis->NavQueue[0]);

		if (!pTarget || (!pTarget->Type->UnitRepair && !pTarget->Type->Bunker))
			return false;

		auto* const pLink = pThis->GetNthLink(0);

		if (!pLink)
			return true;

		auto* const pFactory = abstract_cast<BuildingClass*>(pLink);

		return pFactory && pFactory->Type->WeaponsFactory && pThis->IsTether
			&& MapClass::Instance.GetCellAt(pThis->Location)->GetBuilding() != pFactory;
	};

	const bool depot = NextStopIsDepot();

	if (depot)
	{
		if (pThis->HasAnyLink())
			pThis->SendToFirstLink(RadioCommand::NotifyUnloaded);

		pThis->QueueMission(Mission::Enter, false);
	}

	// The replaced call: take the next stop from NavQueue.
	reinterpret_cast<void(__thiscall*)(FootClass*)>(0x4DA030)(pThis);

	return depot && (pThis->Destination || pThis->QueueUpToEnter) ? Return : AfterNextStop;
}
