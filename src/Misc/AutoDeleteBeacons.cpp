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

#include "AutoDeleteBeacons.h"

#include <Replay/ReplaySystem.h>
#include <Utilities/Macro.h>

#include <BeaconClass.h>
#include <BeaconManagerClass.h>
#include <GlobalPacketType.h>
#include <HouseClass.h>
#include <MessageListClass.h>
#include <SessionClass.h>
#include <StringTable.h>
#include <Surface.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <type_traits>

// Placing a fourth beacon in a multiplayer game removes the player's oldest one.
//
// A house has 3 beacon slots. With all of them taken the game would not open beacon mode, so a beacon
// had to be deleted by hand first. Now the mode opens, and the click places the new beacon in the slot
// of the oldest. BeaconManagerClass::PlaceBeacon (0x430BA0) already replaces the beacon in a slot it is
// given: the old one is freed, its text with it, and the new one starts without text.
//
// Only the usual place packet is sent. It carries the slot, so the other players' games make the same
// replacement, with or without this code. A delete packet as well would do harm: these packets can
// arrive out of order, and a late delete would remove the new beacon.
//
// Beacons are not part of the synced game state, so this is safe for sync.
namespace
{
	constexpr int MaxHouses = static_cast<int>(std::extent_v<decltype(BeaconManagerClass::Beacons), 0>);
	constexpr int MaxSlots = static_cast<int>(std::extent_v<decltype(BeaconManagerClass::Beacons), 1>);

	// The surface the radar draws its events and beacons on.
	DEFINE_REFERENCE(Surface*, RadarEventSurface, 0x880A04)

	// When each slot was last filled. A slot number says nothing about age: a deleted beacon's slot is
	// the next one used. Not reset between games, as a slot is stamped again before it is compared.
	unsigned int PlacementOrder[MaxHouses][MaxSlots] = {};
	unsigned int LastPlacement = 0;

	// The least time between replacements. Deleting a beacon by hand used to slow a player down; without
	// this they could flood their allies with radar events and announcements.
	constexpr DWORD ReplaceDelayMs = 3000;
	DWORD LastReplaceTime = 0;
	bool WaitMessageShown = false; // once per wait, so that repeated presses don't fill the screen

	// Beacon packets name only a house and a slot and can arrive out of order, so a late one could act on
	// the beacon that has since taken the slot. Each is sent with its beacon's placement number in the
	// end of Name, which a player name (20 characters at most) never reaches. Older versions ignore it.
	struct PacketTag
	{
		static constexpr unsigned int ExpectedMagic = 0x4E434542; // 'BECN'

		unsigned int Magic;
		unsigned int Number;
	};
	constexpr size_t TagOffset = sizeof(GlobalPacketType::Name) - sizeof(PacketTag);

	// The number of the latest beacon heard of in each slot, and text that came before its beacon.
	unsigned int ReceivedNumber[MaxHouses][MaxSlots] = {};
	struct
	{
		unsigned int Number;
		wchar_t Text[std::extent_v<decltype(decltype(GlobalPacketType::BeaconText)::Message)>];
	} EarlyText[MaxHouses][MaxSlots] = {};

	// Other fields follow the 8 houses' slots, so a house past them must never get this far.
	bool IsValidHouse(int house)
	{
		return house >= 0 && house < MaxHouses;
	}

	// A replay's viewer keeps the limit, so that they can't remove the recorded beacons.
	bool IsActiveFor(int house)
	{
		return IsValidHouse(house)
			&& SessionClass::IsMultiplayer()
			&& !ReplaySystem::IsPlaybackActive();
	}

	bool IsTypingBeaconText(int house)
	{
		if (!MessageListClass::Instance.IsEdit)
			return false;

		const auto& beacons = BeaconManagerClass::Instance.Beacons[house];
		return std::any_of(std::begin(beacons), std::end(beacons),
			[](const BeaconClass* pBeacon) { return pBeacon && pBeacon->IsSelected(); });
	}

	bool IsValidSlot(int house, int slot)
	{
		return IsValidHouse(house) && slot >= 0 && slot < MaxSlots;
	}

	void TagPacket(GlobalPacketType& packet, int house, int slot)
	{
		if (!IsValidSlot(house, slot))
			return;

		const PacketTag tag { PacketTag::ExpectedMagic, PlacementOrder[house][slot] };
		std::memcpy(packet.Name + TagOffset, &tag, sizeof(tag));
	}

	// Whether the engine should handle a received beacon packet.
	bool AcceptPacket(const GlobalPacketType& packet)
	{
		const bool isText = packet.Command == NetCommandType::NET_EDIT_BEACON;
		const int house = isText ? packet.BeaconText.HouseIndex : packet.Beacon.HouseIndex;
		const int slot = isText ? packet.BeaconText.BeaconIndex : packet.Beacon.BeaconIndex;

		// The engine indexes its table with these unchecked.
		if (!IsValidSlot(house, slot))
			return false;

		PacketTag tag;
		std::memcpy(&tag, packet.Name + TagOffset, sizeof(tag));
		if (tag.Magic != PacketTag::ExpectedMagic)
			return true;

		auto& received = ReceivedNumber[house][slot];
		if (isText)
		{
			if (tag.Number > received)
			{
				auto& early = EarlyText[house][slot];
				early.Number = tag.Number;
				wcsncpy_s(early.Text, std::size(early.Text), packet.BeaconText.Message, _TRUNCATE);
			}
			return tag.Number == received;
		}

		// A place packet for a beacon already heard of is late: the beacon was replaced or deleted.
		if (tag.Number < received || (tag.Number == received && packet.Command == NetCommandType::NET_PLACE_BEACON))
			return false;

		received = tag.Number;
		return true;
	}
}

unsigned int AutoDeleteBeacons::GetPlacementOrder(int house, int slot)
{
	return IsValidSlot(house, slot) ? PlacementOrder[house][slot] : 0;
}

void AutoDeleteBeacons::RestorePlacementOrder(int house, int slot, unsigned int order)
{
	if (!IsValidSlot(house, slot))
		return;

	PlacementOrder[house][slot] = order;
	LastPlacement = std::max(LastPlacement, order);
}

// DisplayClass::Beacon_Mode_Control, turning the mode on, before it asks whether a slot is free.
DEFINE_HOOK(0x4AC99F, DisplayClass_BeaconModeControl_AllowAtLimit, 0x5)
{
	enum { Allowed = 0x4AC9B8, Refused = 0x4AC9B6 };

	const int house = HouseClass::CurrentPlayer->ArrayIndex;

	if (!IsActiveFor(house))
		return 0;

	// The mode deselects every beacon, and text still being typed for one would then be sent as chat.
	if (IsTypingBeaconText(house))
		return Refused;

	if (BeaconManagerClass::Instance.CanPlaceBeacon(house) || GetTickCount() - LastReplaceTime >= ReplaceDelayMs)
		return Allowed;

	if (!WaitMessageShown)
	{
		WaitMessageShown = true;
		MessageListClass::Instance.PrintMessage(StringTable::TryFetchString("TXT_BEACON_WAIT",
			L"Wait a moment before placing another beacon."), 0x96, -1, true);
	}

	return Refused;
}

// DisplayClass::Mouse_Left_Release, the arguments of PlaceBeacon pushed: the house, the coordinates
// (Z is only written after this) and the slot, -1 for the first free one.
DEFINE_HOOK(0x4AC095, DisplayClass_MouseLeftRelease_ReplaceOldestBeacon, 0x5)
{
	GET_STACK(const int, house, 0x0);

	if (IsActiveFor(house) && !BeaconManagerClass::Instance.CanPlaceBeacon(house))
	{
		const auto& order = PlacementOrder[house];
		const auto oldest = std::min_element(std::begin(order), std::end(order));
		R->Stack<int>(0x10, static_cast<int>(std::distance(std::begin(order), oldest)));
		LastReplaceTime = GetTickCount();
		WaitMessageShown = false;
	}

	return 0;
}

// BeaconManagerClass::PlaceBeacon, the slot to fill known, before the beacon in it is freed. Take its
// blip off the radar, as DeleteBeacon does (0x4312B0); nothing else would.
DEFINE_HOOK(0x430E64, BeaconManagerClass_PlaceBeacon_EraseReplacedBlip, 0x6)
{
	GET(BeaconClass* const*, pSlots, EBP);
	GET(const int, index, ECX);

	BeaconClass* const pReplaced = pSlots[index];
	if (pReplaced && RadarEventSurface && pReplaced->VisibleToPlayer())
		pReplaced->DrawRadar(RadarEventSurface, RadarEventSurface->GetRect(), true);

	return 0;
}

// BeaconManagerClass::PlaceBeacon, the new beacon in its slot. Stamped here rather than at the click,
// so that the beacons a replay places count too once its viewer takes over.
DEFINE_HOOK(0x430CC9, BeaconManagerClass_PlaceBeacon_StampOrder, 0x7)
{
	GET(const int, house, EBX);
	GET_STACK(const int, slot, STACK_OFFSET(0x1E0, 0x14));

	if (IsValidSlot(house, slot))
		PlacementOrder[house][slot] = ++LastPlacement;

	return 0;
}

// The loops that send a place, delete or text packet to each player, the packet filled in.
DEFINE_HOOK(0x430E0C, BeaconManagerClass_PlaceBeacon_TagPacket, 0x6)
{
	REF_STACK(GlobalPacketType, packet, STACK_OFFSET(0x1E0, -0x1C8));
	TagPacket(packet, packet.Beacon.HouseIndex, packet.Beacon.BeaconIndex);
	return 0;
}

DEFINE_HOOK(0x4313B3, BeaconManagerClass_DeleteBeacon_TagPacket, 0x6)
{
	REF_STACK(GlobalPacketType, packet, STACK_OFFSET(0x1F0, -0x1C8));
	TagPacket(packet, packet.BeaconDelete.HouseIndex, packet.BeaconDelete.BeaconIndex);
	return 0;
}

DEFINE_HOOK(0x4315F9, BeaconManagerClass_EditBeaconMessage_TagPacket, 0x6)
{
	REF_STACK(GlobalPacketType, packet, STACK_OFFSET(0x1EC, -0x1C8));
	TagPacket(packet, packet.BeaconText.HouseIndex, packet.BeaconText.BeaconIndex);
	return 0;
}

// Network_Call_Back, before its switch on the command of a received packet.
DEFINE_HOOK(0x48D569, NetworkCallBack_CheckBeaconPacket, 0x6)
{
	enum { Drop = 0x48DAD3 };

	const auto& packet = SessionClass::GlobalReceivePacket;
	switch (packet.Command)
	{
	case NetCommandType::NET_PLACE_BEACON:
	case NetCommandType::NET_DELETE_BEACON:
	case NetCommandType::NET_EDIT_BEACON:
		return AcceptPacket(packet) ? 0 : Drop;

	default:
		return 0;
	}
}

// Network_Call_Back, a received beacon placed. Give it the text that arrived before it.
DEFINE_HOOK(0x48D7D0, NetworkCallBack_PlaceBeacon_EarlyText, 0x5)
{
	enum { Handled = 0x48DAD3 };

	const auto& beacon = SessionClass::GlobalReceivePacket.Beacon;
	const int house = beacon.HouseIndex;
	const int slot = beacon.BeaconIndex;
	auto& early = EarlyText[house][slot];

	if (early.Number && early.Number == ReceivedNumber[house][slot])
	{
		BeaconManagerClass::Instance.EditBeaconMessage(early.Text, house, slot, false);
		early.Number = 0;
	}

	return Handled;
}
