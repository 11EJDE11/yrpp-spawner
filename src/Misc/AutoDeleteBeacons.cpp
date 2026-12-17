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

#include <Replay/ReplaySystem.h>
#include <Utilities/Macro.h>

#include <BeaconClass.h>
#include <BeaconManagerClass.h>
#include <HouseClass.h>
#include <MessageListClass.h>
#include <SessionClass.h>
#include <Surface.h>

#include <algorithm>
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
	// The exception is taking over a replay after a seek: the keyframe restores the beacons without
	// their order, so the one replaced may not be the oldest.
	unsigned int PlacementOrder[MaxHouses][MaxSlots] = {};
	unsigned int LastPlacement = 0;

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
}

// DisplayClass::Beacon_Mode_Control, turning the mode on, before it asks whether a slot is free.
DEFINE_HOOK(0x4AC99F, DisplayClass_BeaconModeControl_AllowAtLimit, 0x5)
{
	enum { Allowed = 0x4AC9B8 };

	const int house = HouseClass::CurrentPlayer->ArrayIndex;

	// The mode deselects every beacon, and text still being typed for one would then be sent as chat.
	// Leave the limit in place until it is finished.
	return IsActiveFor(house) && !IsTypingBeaconText(house) ? Allowed : 0;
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

	if (IsValidHouse(house) && slot >= 0 && slot < MaxSlots)
		PlacementOrder[house][slot] = ++LastPlacement;

	return 0;
}
