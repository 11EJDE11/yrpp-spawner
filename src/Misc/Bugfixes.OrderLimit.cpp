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

// Let any number of selected units take orders

// Every order to a unit is an event in OutList, which holds 128 of them until the next send.
// The game silently drops the orders that don't fit, so only the first 128 selected units obey.

// Keep the orders that don't fit in a waiting list and send them in the next batches. OutList can't
// just be made bigger: a house can only execute 256 orders per frame, and the rest are lost.
// The events and packets stay the same, so players on older builds read them as usual.

#include "Bugfixes.OrderLimit.h"

#include <Replay/ReplaySystem.h>
#include <Utilities/Macro.h>
#include <HouseClass.h>
#include <IPXManagerClass.h>

#include <algorithm>
#include <deque>

namespace
{
	// Some events are added without going through the checks hooked below. Leave space for them.
	constexpr int FullCount = EventClass::MAX_EVENTS - 8;

	// Everything here is older than the unit orders in OutList, except while a batch is being sent.
	std::deque<EventClass> Waiting;

	bool IsPlannedOrder(const EventClass& event)
	{
		return event.Type == EventType::MegaMission && event.MegaMission.PlanningState != PlanningOrderState::None;
	}

	bool IsPlanningEvent(const EventClass& event)
	{
		return event.Type == EventType::PlanConnect
			|| event.Type == EventType::PlanCommit
			|| event.Type == EventType::PlanNodeDelete;
	}

	// Unit orders that the game executes before all the MegaMissions of the same frame.
	bool IsImmediateOrder(const EventClass& event)
	{
		return event.Type == EventType::Idle
			|| event.Type == EventType::Scatter
			|| event.Type == EventType::Deploy;
	}

	// The orders that have to wait for each other. All other events stay in OutList and go out with the
	// next send, where the code that looks for them (production, kicks, the menu) finds them.
	bool CanWait(const EventClass& event)
	{
		return event.Type == EventType::MegaMission || IsImmediateOrder(event) || IsPlanningEvent(event);
	}

	// Only for unit orders, which all start with Whom.
	bool IsSameUnit(const EventClass& left, const EventClass& right)
	{
		return memcmp(&left.MegaMission.Whom, &right.MegaMission.Whom, sizeof(TargetClass)) == 0;
	}

	// Giving the order again makes the earlier one pointless. Not so for Deploy, which is a toggle.
	bool IsReplaceable(const EventClass& event)
	{
		return (event.Type == EventType::MegaMission && !IsPlannedOrder(event))
			|| event.Type == EventType::Idle
			|| event.Type == EventType::Scatter;
	}

	// A newer order takes the place of the one its unit is still waiting for. Otherwise clicking
	// repeatedly with a big group would build up a long queue of outdated orders.
	bool ReplaceWaiting(const EventClass& event)
	{
		if (!IsReplaceable(event))
			return false;

		for (auto it = Waiting.rbegin(); it != Waiting.rend(); ++it)
		{
			if (IsPlanningEvent(*it))
				return false;

			if (!IsSameUnit(*it, event))
				continue;

			// A move and a stop cancel each other, but a scattering unit may still have to move after it.
			const bool isScatter = event.Type == EventType::Scatter || it->Type == EventType::Scatter;
			if (!IsReplaceable(*it) || (isScatter && it->Type != event.Type))
				return false;

			*it = event;
			return true;
		}

		return false;
	}

	// Takes the unit orders out of OutList and passes them on, oldest first.
	template <typename Function>
	void TakeOrders(Function take)
	{
		auto& outList = EventClass::OutList;

		for (int i = outList.Count; i > 0; --i)
		{
			const EventClass event(outList.First());
			outList.Next();

			if (CanWait(event))
				take(event);
			else
				outList.Add(event);
		}
	}

	void MoveToWaiting()
	{
		TakeOrders([](const EventClass& event)
		{
			if (!ReplaceWaiting(event))
				Waiting.push_back(event);
		});
	}

	void MakeRoom()
	{
		// Orders given while watching a replay are never executed.
		if (EventClass::OutList.Count >= FullCount && !ReplaySystem::IsPlaybackActive())
			MoveToWaiting();
	}

	// Within a frame, immediate orders and planning events are executed before the MegaMissions.
	// Leave them for the next batch if they came after a MegaMission they have to follow.
	bool HasToFollowBatch(const EventClass& event)
	{
		const bool isImmediate = IsImmediateOrder(event);
		const bool isPlanning = IsPlanningEvent(event);

		if (!isImmediate && !isPlanning)
			return false;

		for (int i = 0; i < EventClass::OutList.Count; ++i)
		{
			const auto& sent = EventClass::OutList[i];

			if (isPlanning ? IsPlannedOrder(sent) : (sent.Type == EventType::MegaMission && IsSameUnit(sent, event)))
				return true;
		}

		return false;
	}

	// How many orders this player has sent that no frame has executed yet.
	int CountSentOrders()
	{
		const auto pPlayer = HouseClass::CurrentPlayer;
		if (!pPlayer)
			return 0;

		int count = 0;
		for (int i = 0; i < EventClass::DoList.Count; ++i)
		{
			const auto& event = EventClass::DoList[i];

			// As in the game, only bit 0 means executed: this player's own events can carry stray bits.
			const bool isExecuted = *reinterpret_cast<const unsigned char*>(&event.IsExecuted) & 1;
			if (event.Type == EventType::MegaMission && event.HouseIndex == pPlayer->ArrayIndex && !isExecuted)
				++count;
		}

		return count;
	}

	int GetLockstepLimit()
	{
		// Send_Packets never finishes if there is no space left for the batch in DoList.
		constexpr int DoListCapacity = EventClass::MAX_EVENTS * 128;
		if (EventClass::DoList.Count > DoListCapacity / 4)
			return 0;

		// A connection holds 32 packets that aren't acknowledged yet, and PendingSends holds the ones that
		// don't fit. If one is getting full, only send what fits in the packet that is sent anyway.
		constexpr int BusyConnection = 16;
		constexpr int SinglePacket = 20;
		constexpr int AnyConnection = -1;

		const auto IPXManagerClass_Private_Num_Send = reinterpret_cast<int(__thiscall*)(IPXManagerClass*, int)>(0x542350);
		const int limit = IPXManagerClass_Private_Num_Send(&IPXManagerClass::Instance, AnyConnection) > BusyConnection
			? SinglePacket
			: EventClass::MAX_EVENTS;

		// When the latency changes, the game can move everything that is on its way to a single frame.
		constexpr int OrdersPerFrame = EventClass::MAX_EVENTS * 2;
		return std::clamp(OrdersPerFrame - CountSentOrders(), 0, limit);
	}
}

void OrderLimit::Add(const EventClass& event)
{
	MakeRoom();
	EventClass::OutList.Add(event);
}

bool OrderLimit::FillBatch(int limit)
{
	if (Waiting.empty())
		return false;

	MoveToWaiting();

	while (!Waiting.empty() && EventClass::OutList.Count < limit && !HasToFollowBatch(Waiting.front()))
	{
		EventClass::OutList.Add(Waiting.front());
		Waiting.pop_front();
	}

	return !Waiting.empty();
}

void OrderLimit::HoldBack()
{
	MoveToWaiting();
}

void OrderLimit::ReturnUnsent()
{
	if (Waiting.empty())
		return;

	std::vector<EventClass> unsent;
	TakeOrders([&unsent](const EventClass& event) { unsent.push_back(event); });
	for (auto it = unsent.rbegin(); it != unsent.rend(); ++it)
		Waiting.push_front(*it);
}

void OrderLimit::TakeWaiting(std::vector<EventClass>& events)
{
	events.insert(events.end(), Waiting.begin(), Waiting.end());
	Waiting.clear();
}

// Every place that checks if OutList is full before adding an event
DEFINE_HOOK_AGAIN(0x443499, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x4435AD, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x4437F5, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x4439D2, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x443B1C, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x48CA48, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x48CAC9, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x48CBC5, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x4ABB5A, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x4AC18C, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x4AC1B7, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x4AC23F, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x4D7633, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x4E1E59, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x55CFFE, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x5DA898, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x646EF5, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x646FD2, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x647079, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x647129, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x6471F1, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x64A306, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x6641AC, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x6A8EED, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x6AA7EC, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x6AA8D2, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x6AB02F, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x6AB130, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x6AB204, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x6AB236, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x6AB34E, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x6AB401, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x6AB516, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x6FFE55, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x730F71, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x73188F, OutList_MakeRoom, 0xA)
DEFINE_HOOK_AGAIN(0x4C7D5B, OutList_MakeRoom, 0x5)
DEFINE_HOOK_AGAIN(0x64778F, OutList_MakeRoom, 0x5)
DEFINE_HOOK_AGAIN(0x647DED, OutList_MakeRoom, 0x5)
DEFINE_HOOK_AGAIN(0x647ECE, OutList_MakeRoom, 0x5)
DEFINE_HOOK_AGAIN(0x6521C9, OutList_MakeRoom, 0x5)
DEFINE_HOOK_AGAIN(0x6AB75C, OutList_MakeRoom, 0x6) // Ares replaces the check itself at 0x6AB773
DEFINE_HOOK(0x7319A1, OutList_MakeRoom, 0xA)
{
	MakeRoom();

	return 0;
}

DEFINE_HOOK(0x4F1AA3, QueueClass_Add_MakeRoom, 0x6)
{
	GET(const void*, pQueue, EBX);

	if (pQueue == &EventClass::OutList)
		MakeRoom();

	return 0;
}

DEFINE_HOOK(0x6474DC, QueueAISingleplayer_FillBatch, 0x5)
{
	OrderLimit::FillBatch(EventClass::MAX_EVENTS);

	return 0;
}

DEFINE_HOOK(0x649CA0, SendPackets_FillBatch, 0x5)
{
	OrderLimit::FillBatch(GetLockstepLimit());

	return 0;
}

DEFINE_HOOK(0x649FF0, SendPackets_ReturnUnsent, 0x5)
{
	OrderLimit::ReturnUnsent();

	return 0;
}

DEFINE_HOOK(0x6851F0, ClearScenario_ClearWaitingOrders, 0x5)
{
	Waiting.clear();

	return 0;
}
