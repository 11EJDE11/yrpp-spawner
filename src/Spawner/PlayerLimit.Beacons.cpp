/**
*  yrpp-spawner
*
*  Copyright(C) 2022-present CnCNet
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

// Beacons for every house in games of more than 8 players.
//
// BeaconManagerClass (0x89C3B0) keeps 3 beacons for each of 8 houses in Beacons[8][3] at the start of the
// object, with its count and art right behind, and indexes it by house with no check; it can't grow in
// place. In a game of more than 8 players its methods are replaced by the same steps over a table of 32
// houses here, and the engine's own table stays empty. Games of 8 players or fewer run the engine's code.
//
// The methods that place, delete or label a beacon are hooked by the replay recorder at the same
// addresses (ReplaySideChannels.Hook.cpp), which calls into this file once it has recorded.

#include "PlayerLimit.h"
#include "Limits.h"
#include "Spawner.h"

#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <BeaconClass.h>
#include <BeaconManagerClass.h>
#include <HouseClass.h>
#include <IPXManagerClass.h>
#include <MapClass.h>
#include <MessageListClass.h>
#include <RadarEventClass.h>
#include <RulesClass.h>
#include <SessionClass.h>
#include <StringTable.h>
#include <Unsorted.h>
#include <VocClass.h>
#include <VoxClass.h>

#include <cmath>
#include <cstddef>
#include <cstring>

// Place's help text uses the house's colour, which the engine reads at 0x16054.
static_assert(offsetof(HouseClass, ColorSchemeIndex) == 0x16054);

namespace
{
	constexpr int Slots = 3;
	constexpr int Houses = Limits::MaxHouses;

	BeaconClass* Table[Houses][Slots] = {};

	BeaconManagerClass& Manager()
	{
		return BeaconManagerClass::Instance;
	}

	bool ValidHouse(int house)
	{
		return house >= 0 && house < Houses;
	}

	// The engine's helper that gives the local player's name as the narrow string the beacon packets carry.
	const char* PlayerName()
	{
		using NameFn = const char* (__fastcall*)(const wchar_t*);
		const auto pNode = NodeNameType::Array.Count > 0 ? NodeNameType::Array[0] : nullptr;
		return pNode ? reinterpret_cast<NameFn>(0x7350C0)(pNode->Name) : "";
	}

	bool OnlineGame()
	{
		const auto mode = SessionClass::Instance.GameMode;
		return mode != GameMode::Campaign && mode != GameMode::Skirmish;
	}

	// The others are told, in the packets of Place (0x430BA0), Delete (0x4311C0) and Message (0x431450).
	void SendToOthers(void* pPacket, int length)
	{
		for (int i = 1; i < NodeNameType::Array.Count; ++i)
		{
			Debug::Log("Sending beacon packet to player %d\n", i);
			IPXManagerClass::Instance().Send_Global_Message(pPacket, length, 1,
				reinterpret_cast<IPXAddressClass*>(&NodeNameType::Array[i]->Address), 0, 0);
		}
	}

	void DeleteBeacon(int house, int slot);
}

// A game of more than 8 houses with players (humans or AI), as Spawner::Init counts them: houses 8 and
// up then exist. Fixed for the process once the config is read.
bool PlayerLimit::ManyBeacons()
{
	static int many = -1;
	if (many < 0)
	{
		const auto pConfig = Spawner::GetConfig();
		if (!pConfig)
			return false;

		int players = 0;
		for (const auto& player : pConfig->Players)
		{
			if (player.IsHuman || player.Country >= 0)
				++players;
		}
		many = players > 8 ? 1 : 0;
	}
	return many == 1;
}

BeaconClass*& PlayerLimit::BeaconSlot(int house, int slot)
{
	static BeaconClass* none = nullptr;
	if (house < 0 || slot < 0 || slot >= Slots)
		return none = nullptr;

	if (ManyBeacons())
		return house < Houses ? Table[house][slot] : (none = nullptr);

	return house < 8 ? Manager().Beacons[house][slot] : (none = nullptr);
}

int PlayerLimit::BeaconHouses()
{
	return ManyBeacons() ? Houses : 8;
}

#pragma region The methods, over the 32-house table

namespace
{
	// BeaconManagerClass::Reset (0x430980) and its destructor.
	void Reset()
	{
		auto& manager = Manager();
		if (!manager.AllocatedCount)
			return;

		for (auto& house : Table)
		{
			for (auto& pBeacon : house)
			{
				if (pBeacon)
				{
					GameDelete(pBeacon);
					pBeacon = nullptr;
				}
			}
		}
		manager.AllocatedCount = 0;
	}

	// BeaconManagerClass::Place (0x430BA0): slot -1 takes the house's first free slot (none: nothing).
	void Place(int house, CoordStruct coord, int slot)
	{
		if (!ValidHouse(house))
			return;

		auto& manager = Manager();
		auto& row = Table[house];

		int free = 0;
		while (free < Slots && row[free])
			++free;
		if (free >= Slots && slot == -1)
			return;

		auto* pBeacon = GameCreate<BeaconClass>();

		if (slot == -1)
		{
			slot = free;
		}
		else
		{
			if (slot < 0 || slot >= Slots)
			{
				GameDelete(pBeacon);
				return;
			}
			if (row[slot])
			{
				GameDelete(row[slot]);
				--manager.AllocatedCount;
			}
		}
		row[slot] = pBeacon;

		if (coord != *reinterpret_cast<const CoordStruct*>(0x89C430)) // COORD_NONE
			pBeacon->Coord = coord;

		pBeacon->HouseID = house;
		pBeacon->Bitfield |= static_cast<byte>(BeaconClass::Flag::Assigned);
		++manager.AllocatedCount;

		if (!OnlineGame())
			return;

		const auto pPlayer = HouseClass::CurrentPlayer;
		if (pPlayer && house == pPlayer->ArrayIndex)
		{
			MessageListClass::Instance.AddMessage(nullptr, 0, StringTable::LoadString("TXT_BEACON_HELP1"),
				pPlayer->ColorSchemeIndex, static_cast<TextPrintType>(0x4046), 225, false);
			MessageListClass::Instance.AddMessage(nullptr, 0, StringTable::LoadString("TXT_BEACON_HELP2"),
				pPlayer->ColorSchemeIndex, static_cast<TextPrintType>(0x4046), 225, false);
			VoxClass::Play("EVA_BeaconPlaced");
			VocClass::PlayGlobal(RulesClass::Instance->PlaceBeaconSound, 0x2000, 1.0f);

			unsigned char packet[61] = {};
			*reinterpret_cast<int*>(packet) = 32;
			strcpy_s(reinterpret_cast<char*>(packet + 4), 0x2F - 4, PlayerName());
			memcpy(packet + 0x2F, &coord, sizeof(coord));
			packet[0x3B] = static_cast<unsigned char>(slot);
			packet[0x3C] = static_cast<unsigned char>(house);
			SendToOthers(packet, sizeof(packet));
		}
		else if (pBeacon->VisibleToPlayer())
		{
			if (RadarEventClass::Create(RadarEventType::BeaconPlaced, CellStruct { static_cast<short>(coord.X / 256), static_cast<short>(coord.Y / 256) }))
				VoxClass::Play("EVA_BeaconDetected");
		}
	}

	// BeaconManagerClass::CanPlaceBeacon (0x430F30).
	bool CanPlace(int house)
	{
		if (!ValidHouse(house))
			return false;
		for (const auto pBeacon : Table[house])
		{
			if (!pBeacon)
				return true;
		}
		return false;
	}

	BeaconClass* At(int x, int y, int z, int* pHouse = nullptr, int* pSlot = nullptr)
	{
		if (!Manager().AllocatedCount)
			return nullptr;

		for (int house = 0; house < Houses; ++house)
		{
			for (int slot = 0; slot < Slots; ++slot)
			{
				const auto pBeacon = Table[house][slot];
				if (!pBeacon)
					continue;
				const double dx = x - pBeacon->Coord.X, dy = y - pBeacon->Coord.Y, dz = z - pBeacon->Coord.Z;
				if (static_cast<int>(std::sqrt(dx * dx + dz * dz + dy * dy)) < 128)
				{
					if (pHouse) *pHouse = house;
					if (pSlot) *pSlot = slot;
					return pBeacon;
				}
			}
		}
		return nullptr;
	}

	// BeaconManagerClass::SelectBeacon (0x430F70).
	bool Select(int x, int y, int z)
	{
		auto* pBeacon = At(x, y, z);
		if (!pBeacon)
			return false;
		MapClass::UnselectAll();
		pBeacon->Bitfield |= static_cast<byte>(BeaconClass::Flag::Selected);
		return true;
	}

	// 0x431170: the selected beacon, of the house given or of any (-1).
	BeaconClass* Selected(int house)
	{
		if (!Manager().AllocatedCount)
			return nullptr;
		for (auto& row : Table)
		{
			for (const auto pBeacon : row)
			{
				if (pBeacon && pBeacon->IsSelected() && (house == -1 || house == pBeacon->HouseID))
					return pBeacon;
			}
		}
		return nullptr;
	}

	// The first selected beacon, for -1 / -1 (Delete and Message).
	BeaconClass* FirstSelected(int& house, int& slot)
	{
		for (house = 0; house < Houses; ++house)
		{
			for (slot = 0; slot < Slots; ++slot)
			{
				const auto pBeacon = Table[house][slot];
				if (pBeacon && pBeacon->IsSelected())
					return pBeacon;
			}
		}
		return nullptr;
	}

	// BeaconManagerClass::DeleteBeacon (0x4311C0): -1 / -1 is the local player's selected one.
	void Delete(int house, int slot)
	{
		auto& manager = Manager();
		if (!manager.AllocatedCount)
			return;

		const bool selected = house == -1 && slot == -1;
		BeaconClass* pBeacon = nullptr;
		if (selected)
		{
			pBeacon = FirstSelected(house, slot);
		}
		else if (ValidHouse(house) && slot >= 0 && slot < Slots)
		{
			pBeacon = Table[house][slot];
		}

		if (!pBeacon)
			return;

		const int owner = pBeacon->HouseID;
		const auto pPlayer = HouseClass::CurrentPlayer;
		if (pPlayer && owner != pPlayer->ArrayIndex && selected)
		{
			// Someone else's: only unselected, as the engine does.
			pBeacon->Bitfield &= ~static_cast<byte>(3);
			return;
		}

		if (pBeacon->VisibleToPlayer())
		{
			// Clears its blip from the radar.
			if (auto pSurface = *reinterpret_cast<Surface**>(0x880A04)) // the radar's event surface
			{
				RectangleStruct bounds {};
				pSurface->GetRect(&bounds);
				pBeacon->DrawRadar(pSurface, bounds, true);
			}
		}

		int ownerSlot = -1;
		if (ValidHouse(owner))
		{
			for (int s = 0; s < Slots; ++s)
			{
				if (Table[owner][s] == pBeacon)
					ownerSlot = s;
			}
		}

		GameDelete(pBeacon);
		if (ownerSlot < 0)
			return;

		Table[owner][ownerSlot] = nullptr;
		--manager.AllocatedCount;

		if (OnlineGame() && pPlayer && owner == pPlayer->ArrayIndex && selected)
		{
			unsigned char packet[61] = {};
			*reinterpret_cast<int*>(packet) = 33;
			strcpy_s(reinterpret_cast<char*>(packet + 4), 0x3B - 4, PlayerName());
			packet[0x3B] = static_cast<unsigned char>(ownerSlot);
			packet[0x3C] = static_cast<unsigned char>(owner);
			SendToOthers(packet, sizeof(packet));
		}
	}

	// BeaconManagerClass::DeleteAllBeacons (0x431410).
	void DeleteAll(int house)
	{
		if (!Manager().AllocatedCount || !ValidHouse(house))
			return;
		for (int slot = 0; slot < Slots; ++slot)
		{
			if (Table[house][slot])
				Manager().DeleteBeacon(house, slot); // through the hooks, as the engine calls it
		}
	}

	// BeaconManagerClass::EditBeaconMessage (0x431450): -1 / -1 is the local player's selected one.
	void Message(const wchar_t* pText, int house, int slot, bool broadcast)
	{
		const bool selected = house == -1 && slot == -1;
		BeaconClass* pBeacon = nullptr;
		if (selected)
		{
			if (!Manager().AllocatedCount)
				return;
			pBeacon = FirstSelected(house, slot);
		}
		else if (ValidHouse(house) && slot >= 0 && slot < Slots)
		{
			pBeacon = Table[house][slot];
		}

		if (!pBeacon)
			return;

		memset(pBeacon->Text, 0, sizeof(pBeacon->Text));
		if (pText)
			wcsncpy_s(pBeacon->Text, pText, _TRUNCATE);

		if (!OnlineGame())
			return;

		const auto pPlayer = HouseClass::CurrentPlayer;
		if (selected && pPlayer && pBeacon->HouseID == pPlayer->ArrayIndex && broadcast)
		{
			const int owner = pPlayer->ArrayIndex;
			int ownerSlot = -1;
			for (int s = 0; s < Slots; ++s)
			{
				if (ValidHouse(owner) && Table[owner][s] == pBeacon)
					ownerSlot = s;
			}
			if (ownerSlot < 0)
				return;

			unsigned char packet[455] = {};
			*reinterpret_cast<int*>(packet) = 34;
			strcpy_s(reinterpret_cast<char*>(packet + 4), 0x2F - 4, PlayerName());
			packet[0x2F] = static_cast<unsigned char>(ownerSlot);
			packet[0x30] = static_cast<unsigned char>(owner);
			wcsncpy_s(reinterpret_cast<wchar_t*>(packet + 0x31), 0x80, pText ? pText : L"", _TRUNCATE);
			SendToOthers(packet, sizeof(packet));
		}
		else if (pPlayer && pBeacon->HouseID != pPlayer->ArrayIndex && pBeacon->VisibleToPlayer())
		{
			RadarEventClass::Create(RadarEventType::BeaconPlaced,
				CellStruct { static_cast<short>(pBeacon->Coord.X / 256), static_cast<short>(pBeacon->Coord.Y / 256) });
		}
	}

	// BeaconManagerClass::Draw (0x430AC0): the beacons in the tactical view.
	void Draw(Surface* pSurface, RectangleStruct bounds)
	{
		if (!Manager().AllocatedCount)
			return;
		for (auto& row : Table)
		{
			for (const auto pBeacon : row)
			{
				if (pBeacon && pBeacon->VisibleToPlayer())
					pBeacon->Draw(pSurface, bounds);
			}
		}
	}

	bool RadarBlinkOn()
	{
		const auto& manager = Manager();
		return manager.RadarBeaconAnimPeriod > 0
			&& Unsorted::CurrentFrame % manager.RadarBeaconAnimPeriod < manager.RadarBeaconFrameCount + 1;
	}

	// BeaconManagerClass::DrawRadar (0x431700).
	void DrawRadar(Surface* pSurface, RectangleStruct bounds)
	{
		if (!Manager().AllocatedCount || !RadarBlinkOn())
			return;
		for (auto& row : Table)
		{
			for (const auto pBeacon : row)
			{
				if (pBeacon && pBeacon->VisibleToPlayer())
					pBeacon->DrawRadar(pSurface, bounds, false);
			}
		}
	}

	// 0x431800: a visible beacon, and the radar blink is on.
	bool AnyOnRadar()
	{
		if (!Manager().AllocatedCount)
			return false;
		bool any = false;
		for (auto& row : Table)
		{
			for (const auto pBeacon : row)
			{
				if (pBeacon && pBeacon->VisibleToPlayer())
					any = true;
			}
		}
		return any && RadarBlinkOn();
	}

	__declspec(naked) void Return0() { __asm { retn } }
	__declspec(naked) void Return4() { __asm { retn 4 } }
	__declspec(naked) void Return8() { __asm { retn 8 } }
	__declspec(naked) void ReturnC() { __asm { retn 0Ch } }
	__declspec(naked) void Return10() { __asm { retn 10h } }
	__declspec(naked) void Return14() { __asm { retn 14h } }
}

unsigned long PlayerLimit::BeaconReturn(int argBytes)
{
	switch (argBytes)
	{
	case 0: return reinterpret_cast<DWORD>(&Return0);
	case 4: return reinterpret_cast<DWORD>(&Return4);
	case 8: return reinterpret_cast<DWORD>(&Return8);
	case 0xC: return reinterpret_cast<DWORD>(&ReturnC);
	case 0x10: return reinterpret_cast<DWORD>(&Return10);
	default: return reinterpret_cast<DWORD>(&Return14);
	}
}

void PlayerLimit::BeaconPlace(int house, const CoordStruct& coord, int slot) { Place(house, coord, slot); }
void PlayerLimit::BeaconDelete(int house, int slot) { Delete(house, slot); }
void PlayerLimit::BeaconMessage(const wchar_t* pText, int house, int slot, bool broadcast) { Message(pText, house, slot, broadcast); }

#pragma endregion

#pragma region Hooks (the methods without a replay hook)

DEFINE_HOOK(0x430980, BeaconManagerClass_Reset_ManyPlayers, 0x6)
{
	if (!PlayerLimit::ManyBeacons())
		return 0;
	Reset();
	return reinterpret_cast<DWORD>(&Return0);
}

DEFINE_HOOK(0x430930, BeaconManagerClass_DTOR_ManyPlayers, 0x6)
{
	if (!PlayerLimit::ManyBeacons())
		return 0;
	Reset();
	return reinterpret_cast<DWORD>(&Return0);
}

DEFINE_HOOK(0x430AC0, BeaconManagerClass_Draw_ManyPlayers, 0x6)
{
	if (!PlayerLimit::ManyBeacons())
		return 0;
	GET_STACK(Surface*, pSurface, 0x4);
	GET_STACK(RectangleStruct, bounds, 0x8);
	Draw(pSurface, bounds);
	R->EAX(0);
	return reinterpret_cast<DWORD>(&Return14);
}

DEFINE_HOOK(0x430F30, BeaconManagerClass_CanPlace_ManyPlayers, 0x6)
{
	if (!PlayerLimit::ManyBeacons())
		return 0;
	GET_STACK(int, house, 0x4);
	R->EAX(CanPlace(house) ? 1 : 0);
	return reinterpret_cast<DWORD>(&Return4);
}

DEFINE_HOOK(0x430F70, BeaconManagerClass_Select_ManyPlayers, 0x6)
{
	if (!PlayerLimit::ManyBeacons())
		return 0;
	GET_STACK(int, x, 0x4);
	GET_STACK(int, y, 0x8);
	GET_STACK(int, z, 0xC);
	R->EAX(Select(x, y, z) ? 1 : 0);
	return reinterpret_cast<DWORD>(&ReturnC);
}

DEFINE_HOOK(0x431090, BeaconManagerClass_At_ManyPlayers, 0x6)
{
	if (!PlayerLimit::ManyBeacons())
		return 0;
	GET_STACK(int, x, 0x4);
	GET_STACK(int, y, 0x8);
	GET_STACK(int, z, 0xC);
	R->EAX(At(x, y, z));
	return reinterpret_cast<DWORD>(&ReturnC);
}

DEFINE_HOOK(0x431170, BeaconManagerClass_Selected_ManyPlayers, 0x5)
{
	if (!PlayerLimit::ManyBeacons())
		return 0;
	GET_STACK(int, house, 0x4);
	R->EAX(Selected(house));
	return reinterpret_cast<DWORD>(&Return4);
}

DEFINE_HOOK(0x431410, BeaconManagerClass_DeleteAll_ManyPlayers, 0x6)
{
	if (!PlayerLimit::ManyBeacons())
		return 0;
	GET_STACK(int, house, 0x4);
	DeleteAll(house);
	R->EAX(0);
	return reinterpret_cast<DWORD>(&Return4);
}

DEFINE_HOOK(0x431700, BeaconManagerClass_DrawRadar_ManyPlayers, 0x6)
{
	if (!PlayerLimit::ManyBeacons())
		return 0;
	GET_STACK(Surface*, pSurface, 0x4);
	GET_STACK(RectangleStruct, bounds, 0x8);
	DrawRadar(pSurface, bounds);
	R->EAX(0);
	return reinterpret_cast<DWORD>(&Return14);
}

DEFINE_HOOK(0x431800, BeaconManagerClass_AnyOnRadar_ManyPlayers, 0x6)
{
	if (!PlayerLimit::ManyBeacons())
		return 0;
	R->EAX(AnyOnRadar() ? 1 : 0);
	return reinterpret_cast<DWORD>(&Return0);
}

#pragma endregion
