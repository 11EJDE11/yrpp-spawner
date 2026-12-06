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

#include <Replay/ReplaySystem.h>
#include <Misc/ShroudTracker.h>
#include <Misc/ShroudView.h>
#include <Spawner/Spawner.h>
#include <Spawner/PlayerLimit.h>
#include <Utilities/Debug.h>
#include <ColorScheme.h>
#include <iterator>
#include <Utilities/Macro.h>
#include <HouseClass.h>
#include <Unsorted.h>

#pragma region HouseClass is Observer

// Skip set spawn point for all observers
DEFINE_HOOK(0x5D69BF, MPGameMode__AssignStartingPositions_SetObserverSpawn, 0x5)
{
	return Spawner::Enabled
		? 0x5D69D1
		: 0;
}

// Skip score field for all observers, and the houses past the score table's 8 rows (MPlayerScores at
// 0xA8D1FC, 0x70 bytes a row, Session_NumScores right behind it): a game of more than 8 players shows
// its first 8, the humans first.
DEFINE_HOOK(0x5C98E5, MultiplayerScore__5C98A0_SkipObserverScore, 0x6)
{
	enum { Skip = 0x5C9A7E, Show = 0x5C98F1 };

	GET(HouseClass*, pHouse, EDI);
	const int scores = *reinterpret_cast<const int*>(0xA8D580);
	return pHouse->IsInitiallyObserver() || scores >= 8
		? Skip
		: Show;
}

// Reserve LightGrey for players who started as observers.
DEFINE_HOOK(0x65838B, RadarClass_Diplomacy_SetObserverColorScheme, 0x5)
{
	if (!Spawner::Enabled)
		return 0;

	enum { ContinueColorSelection = 0x658390 };
	GET(HouseClass*, pHouse, EBX);

	// The original comparison selects LightGrey when EAX matches the row's house.
	R->EAX(pHouse->IsInitiallyObserver() ? pHouse : nullptr);
	return ContinueColorSelection;
}

// Use correct flag icon in diplomacy menu for all observers
DEFINE_HOOK(0x658473, RadarClass__658330_SetObserverFlag, 0x5)
{
	if (!Spawner::Enabled)
		return 0;

	GET(HouseClass*, pHouse, EBX);
	if (pHouse->IsHumanPlayer && pHouse->Defeated && pHouse->IsInitiallyObserver())
		R->ECX(HouseTypeClass::TempObserverID);

	return 0x658485;
}

#pragma endregion HouseClass is Observer

#pragma region Curent player is Observer

// For initial observers, finish activation on the next animation tick.
// The game already holds the final frame in EDI, so no frame count is hardcoded here.
DEFINE_HOOK(0x653282, RadarClass_DrawIt_SkipInitialObserverActivation, 0x6)
{
	if (!Spawner::Enabled || !HouseClass::IsCurrentPlayerObserver())
		return 0;

	enum { CompleteActivation = 0x65328C };
	if (HouseClass::CurrentPlayer->IsInitiallyObserver())
		return CompleteActivation;

	return 0;
}

// Skip the RadarOn sound for initial observers while keeping the normal activation logic.
DEFINE_HOOK(0x656C1B, RadarClass_ChangeState_SkipInitialObserverActivationSound, 0x5)
{
	if (!Spawner::Enabled || !HouseClass::IsCurrentPlayerObserver())
		return 0;

	enum { SkipActivationSound = 0x656C37 };
	if (HouseClass::CurrentPlayer->IsInitiallyObserver())
		return SkipActivationSound;

	return 0;
}

DEFINE_HOOK(0x5533E0, LoadProgressMgr__Draw_SetBackground, 0x5)
{
	enum { UseObserverScreen = 0x5533FD };

	return Game::ObserverMode
		? UseObserverScreen
		: 0;
}

DEFINE_HOOK(0x5539E4, LoadProgressMgr__Draw_LoadBriefing, 0x5)
{
	return Game::ObserverMode
		? 0x5539F3
		: 0;
}

DEFINE_HOOK(0x5536A0, LoadProgressMgr__Draw_CountryName, 0x5)
{
	return Game::ObserverMode
		? 0x5536AF
		: 0;
}

#pragma endregion Curent player is Observer

#pragma region Observer in Skirmish

// Use correct flag icon for observer on loading screen in skirmish
DEFINE_HOOK(0x6439F4, ProgressScreenClass__643720, 0x6)
{
	enum { AllowObserver = 0x643A04, NotAllowObserver = 0x643A18 };

	return !SessionClass::IsCampaign()
		? AllowObserver
		: NotAllowObserver;
}

// Use correct loading screen colors for observer in skirmish
DEFINE_HOOK(0x642B60, ProgressScreenClass__LoadTextColor3, 0x5)
{
	enum { AllowObserver = 0x642B6F, NotAllowObserver = 0x642B8B };

	return !SessionClass::IsCampaign()
		? AllowObserver
		: NotAllowObserver;
}

// Use correct observer player color on loading screen in skirmish
DEFINE_HOOK(0x642BC3, ProgressScreenClass__GetPlayerColorSchemes, 0x5)
{
	enum { AllowObserver = 0x642BCD, NotAllowObserver = 0x642BF3 };

	return !SessionClass::IsCampaign()
		? AllowObserver
		: NotAllowObserver;
}

namespace ObserverList
{
	void Fill();
}

// Enable observer sidebar in skirmish, and when a campaign replay is watched as a spectator
DEFINE_HOOK(0x6A557A, SidebarClass__InitIO, 0x5)
{
	enum { AllowObserver = 0x6A558D, NotAllowObserver = 0x6A5830, Filled = 0x6A5830 }; // 0x6A5830: pop esi, then the end

	if (SessionClass::IsCampaign() && !ReplaySystem::IsSpectatorPlayback())
		return NotAllowObserver;

	// More than 8 players: the list is filled here, for all of them (ObserverList below).
	if (PlayerLimit::ManyBeacons())
	{
		ObserverList::Fill();
		return Filled;
	}

	return AllowObserver;
}

#pragma endregion Curent player is Observer

#pragma region Show house on Observer sidebar
bool inline ShowHouseOnObserverSidebar(HouseClass* pHouse)
{
	if (pHouse->Type->MultiplayPassive)
		return false;

	// A campaign has no human house but the recording player's, so a spectated campaign replay
	// would otherwise show an empty sidebar
	const bool bShowAI = (Spawner::Enabled && Spawner::GetConfig()->Observer_ShowAIOnSidebar)
		|| (SessionClass::IsCampaign() && ReplaySystem::IsSpectatorPlayback());

	if (!bShowAI && !pHouse->IsHumanPlayer)
		return false;

	if (pHouse->IsInitiallyObserver())
		return false;

	return true;
}

DEFINE_HOOK(0x6A55AB, SidebarClass__InitIO_ShowHouseOnObserverSidebar1, 0xA)
{
	enum { Draw = 0x6A55C8, DontDraw = 0x6A55CF };
	GET(HouseClass*, pHouse, EAX);

	return ShowHouseOnObserverSidebar(pHouse)
		? Draw
		: DontDraw;
}

DEFINE_HOOK(0x6A57E2, SidebarClass__InitIO_ShowHouseOnObserverSidebar2, 0xA)
{
	enum { Draw = 0x6A57FF, DontDraw = 0x6A580E };
	GET(HouseClass*, pHouse, EAX);

	return ShowHouseOnObserverSidebar(pHouse)
		? Draw
		: DontDraw;
}

// A listed house that is the observer - a defeated player who became one, or the player a spectator
// replay is watched from - is coloured like the others: Grey once defeated, otherwise its own colour,
// not the observer's LightGrey. Both the colour StripClass::AI compares against and the one it stores
// change, or the two would differ and the list would redraw every frame.
DEFINE_JUMP(LJMP, 0x6A5694, 0x6A56AD); // SidebarClass::Init_IO
DEFINE_JUMP(LJMP, 0x6A9142, 0x6A915B); // SidebarClass::StripClass::AI, the compare
DEFINE_JUMP(LJMP, 0x6A91EE, 0x6A9208); // SidebarClass::StripClass::AI, the update

#pragma endregion Show house on Observer sidebar

#pragma region Observer sidebar of up to 30 players

// The observer sidebar's player list keeps 8 houses in SidebarClass (Houses, Kills, Units, Credits, Colors
// and Ranks at Map+0x53AC.., 8 each, the count at 0x884CF8): SidebarClass::Init_IO fills at most 8 (and
// then writes a 9th house over Kills[0]). In a game of more than 8 players the list lives here, 32 each:
// Init_IO's fill (above) and StripClass::AI's per-frame refresh (0x6A904B) are done here, and the strip's
// drawing (StripClass::Draw_It) reads these arrays, its seven array operands pointed at them. The count
// stays the engine's, so the strip's own scrolling (it bounds every scroll by the count) reaches everyone.
namespace ObserverList
{
	constexpr int Capacity = 32;

	HouseClass* Houses[Capacity];
	int Kills[Capacity];
	int Units[Capacity];
	int Credits[Capacity];
	ColorScheme* Colors[Capacity];
	int Ranks[Capacity];

	int& ListCount = *reinterpret_cast<int*>(0x884CF8);
	bool Patched = false;

	// The engine's colour for a listed house (with the jumps above: the observer's own house too).
	ColorScheme* ColorOf(HouseClass* pHouse)
	{
		if (pHouse->Defeated)
			return reinterpret_cast<ColorScheme* (__fastcall*)(const char*, int)>(0x68CA50)("Grey", 1);
		return ColorScheme::Array.GetItem(pHouse->ColorSchemeIndex);
	}

	// What StripClass::AI and Init_IO count: UnitCount + BuildingCount + InfantryCount + AircraftCount.
	int UnitsOf(const HouseClass* pHouse)
	{
		const auto* p = reinterpret_cast<const char*>(pHouse);
		return *reinterpret_cast<const int*>(p + 0x2E8) + *reinterpret_cast<const int*>(p + 0x2F0)
			+ *reinterpret_cast<const int*>(p + 0x2F4) + *reinterpret_cast<const int*>(p + 0x2F8);
	}

	int CreditsOf(HouseClass* pHouse)
	{
		const int money = pHouse->Available_Money();
		return money < 0 ? 0 : money;
	}

	// StripClass::Draw_It's reads of the arrays: each a disp32 operand holding the engine array's address.
	struct Site { DWORD Address; DWORD Old; void* New; };

	void PatchDraw()
	{
		if (Patched)
			return;
		Patched = true;

		const Site sites[] = {
			{ 0x6AA0AA, 0x884B94, Houses },
			{ 0x6AA30A, 0x884BB4, Kills },
			{ 0x6AA321, 0x884BD4, Units },
			{ 0x6AA338, 0x884BF4, Credits },
			{ 0x6AA353, 0x884C14, Colors },
			{ 0x6AA2F0, 0x884C34, Ranks },
			{ 0x6AA3C3, 0x884C34, Ranks },
		};

		// All checked before any is written.
		DWORD at[std::size(sites)] = {};
		for (size_t i = 0; i < std::size(sites); ++i)
		{
			const auto* code = reinterpret_cast<const BYTE*>(sites[i].Address);
			for (int k = 2; k <= 4 && !at[i]; ++k)
			{
				if (*reinterpret_cast<const DWORD*>(code + k) == sites[i].Old)
					at[i] = sites[i].Address + k;
			}
			if (!at[i])
			{
				Debug::Log("[PlayerLimit] observer sidebar: unexpected code at 0x%X, its list stays at 8\n", sites[i].Address);
				return;
			}
		}

		for (size_t i = 0; i < std::size(sites); ++i)
		{
			const DWORD value = reinterpret_cast<DWORD>(sites[i].New);
			DWORD protect = 0;
			VirtualProtect(reinterpret_cast<void*>(at[i]), 4, PAGE_EXECUTE_READWRITE, &protect);
			*reinterpret_cast<DWORD*>(at[i]) = value;
			VirtualProtect(reinterpret_cast<void*>(at[i]), 4, protect, &protect);
		}
		FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(0x6AA000), 0x400);
	}

	void Fill()
	{
		PatchDraw();

		int count = 0;
		for (auto pHouse : HouseClass::Array)
		{
			if (count >= Capacity)
				break;
			if (!pHouse || !ShowHouseOnObserverSidebar(pHouse))
				continue;

			Houses[count] = pHouse;
			Kills[count] = PlayerLimit::TotalKilled(pHouse);
			Units[count] = UnitsOf(pHouse);
			Credits[count] = CreditsOf(pHouse);
			Colors[count] = ColorOf(pHouse);
			Ranks[count] = 0; // set only for Westwood Online games
			++count;
		}
		for (int i = count; i < Capacity; ++i)
			Houses[i] = nullptr;

		ListCount = count;
	}
}

// StripClass::AI, the observer list's refresh (the observer's own strip, at the count's read): the same
// checks over the 32-entry list, setting AI's redraw flag ([esp+0x13]) on a change. Only once Fill has run.
DEFINE_HOOK(0x6A904B, StripClass_AI_ObserverList, 0x5)
{
	using namespace ObserverList;

	if (!PlayerLimit::ManyBeacons() || !Patched)
		return 0;

	bool changed = false;
	for (int i = 0; i < ListCount && i < Capacity; ++i)
	{
		HouseClass* pHouse = Houses[i];
		if (!pHouse)
			continue;

		const int kills = PlayerLimit::TotalKilled(pHouse);
		const int units = UnitsOf(pHouse);
		const int credits = CreditsOf(pHouse);
		ColorScheme* const pColor = ColorOf(pHouse);
		if (kills != Kills[i] || units != Units[i] || credits != Credits[i] || pColor != Colors[i])
		{
			Kills[i] = kills;
			Units[i] = units;
			Credits[i] = credits;
			Colors[i] = pColor;
			changed = true;
		}
	}

	if (changed)
		R->Stack8(0x13, 1);

	R->EBX(0);
	return 0x6A9251; // clears the rank refresh flag, then the redraw
}

#pragma endregion

// Set observer mode after game load
DEFINE_HOOK(0x67E720, LoadGame_After, 0x5)
{
	ShroudView::OnGameLoaded();
	ShroudTracker::OnGameLoaded();

	if (!Spawner::Enabled || SessionClass::IsCampaign())
		return 0;

	HouseClass* pCurrentPlayer = HouseClass::CurrentPlayer;
	if (pCurrentPlayer->Defeated)
	{
		if (pCurrentPlayer->IsInitiallyObserver())
			HouseClass::Observer = pCurrentPlayer;

		pCurrentPlayer->AcceptDefeat();
	}

	return 0;
}
