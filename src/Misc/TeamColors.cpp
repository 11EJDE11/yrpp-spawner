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

// Team colours: a view of the game where the player's own team keeps its colours and every enemy
// team is one colour, that of its first player (so never one of the player's team's: every player's
// colour is its own). A spectator, or a replay viewer between players, sees every team in one colour.
// Teams are the players allied both ways, found again every half second, so a change of alliances
// shows. In a free-for-all every enemy is a team of one, and nothing changes.
//
// It only changes what this machine draws: each house's ColorSchemeIndex (0x16054) is swapped here,
// and every drawing reads it from the house (units, buildings, the radar, names, messages). The game
// never reads it to decide anything (its sync check doesn't hash it; the logic reads are message,
// animation and bullet colours), so the players' games stay the same. The real colours go back while
// a game is saved (saves and replay checkpoints keep them) and for the statistics at the end.
//
// The hotkey "Toggle Team Colours" turns it on and off. Games start with it on with RA2MD.INI [Options]
// TeamColors=Yes (the client's game options), or spawn.ini [Settings] TeamColors=Yes.

#include "TeamColors.h"

#include <Commands/Commands.h>
#include <Main.h>
#include <Spawner/Limits.h>
#include <Spawner/Spawner.h>
#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <HouseClass.h>
#include <HouseTypeClass.h>
#include <MessageListClass.h>
#include <RadarClass.h>
#include <RulesClass.h>
#include <SessionClass.h>
#include <StringTable.h>
#include <Unsorted.h>

#include <algorithm>

namespace
{
	constexpr int MaxHouses = Limits::MaxHouses;

	bool g_on = false;
	bool g_started = false;      // the setting has been read
	bool g_final = false;        // the game is over: the real colours stay
	bool g_applied = false;      // the houses hold the team colours
	int g_count = 0;
	int g_original[MaxHouses] = {};
	int g_shown[MaxHouses] = {};
	bool g_savedApplied = false;

	bool Plays(const HouseClass* pHouse)
	{
		return pHouse && pHouse->Type && !pHouse->Type->MultiplayPassive && !pHouse->IsInitiallyObserver();
	}

	bool Allies(const HouseClass* a, const HouseClass* b)
	{
		return a == b || (a->IsAlliedWith(b) && b->IsAlliedWith(a));
	}

	// The colour each house is shown in: a team's first player's, except for this player's team.
	void Targets(int (&out)[MaxHouses])
	{
		const int count = std::min(HouseClass::Array.Count, MaxHouses);
		int team[MaxHouses];
		for (int i = 0; i < count; ++i)
		{
			out[i] = g_original[i];
			team[i] = -1;
		}

		// Teams: the players allied both ways with each other, each named by its first player.
		for (int i = 0; i < count; ++i)
		{
			const HouseClass* pHouse = HouseClass::Array[i];
			if (!Plays(pHouse) || team[i] >= 0)
				continue;

			team[i] = i;
			for (int j = i + 1; j < count; ++j)
			{
				const HouseClass* pOther = HouseClass::Array[j];
				if (team[j] < 0 && Plays(pOther) && Allies(pHouse, pOther))
					team[j] = i;
			}
		}

		const HouseClass* pMe = HouseClass::CurrentPlayer;
		const int myTeam = pMe && pMe->ArrayIndex >= 0 && pMe->ArrayIndex < count ? team[pMe->ArrayIndex] : -1;

		for (int i = 0; i < count; ++i)
		{
			if (team[i] >= 0 && team[i] != myTeam)
				out[i] = g_original[team[i]];
		}
	}

	void Set(const int (&colors)[MaxHouses])
	{
		for (int i = 0; i < g_count; ++i)
		{
			HouseClass::Array[i]->ColorSchemeIndex = colors[i];
			g_shown[i] = colors[i];
		}
	}

	void Capture()
	{
		g_count = std::min(HouseClass::Array.Count, MaxHouses);
		for (int i = 0; i < g_count; ++i)
		{
			g_original[i] = HouseClass::Array[i]->ColorSchemeIndex;
			g_shown[i] = g_original[i];
		}
	}

	void PutBack()
	{
		if (!g_applied)
			return;
		Set(g_original);
		g_applied = false;
	}

	void RedrawRadar()
	{
		if (Game::IsActive)
			RadarClass::Instance.UpdateMap();
	}

	void Message(const wchar_t* text)
	{
		if (HouseClass::CurrentPlayer)
			MessageListClass::Instance.PrintMessage(text, RulesClass::Instance->MessageDelay,
				HouseClass::CurrentPlayer->ColorSchemeIndex, true);
	}

	class ToggleTeamColorsCommandClass : public CommandClass
	{
	public:
		virtual const char* GetName() const override { return "ToggleTeamColors"; }

		virtual const wchar_t* GetUIName() const override
			{ return StringTable::TryFetchString("TXT_TOGGLE_TEAM_COLORS", L"Toggle Team Colours"); }

		virtual const wchar_t* GetUICategory() const override
			{ return StringTable::TryFetchString("TXT_INTERFACE", L"Interface"); }

		virtual const wchar_t* GetUIDescription() const override
		{
			return StringTable::TryFetchString("TXT_TOGGLE_TEAM_COLORS_DESC",
				L"Shows each enemy team in one colour, while your own team keeps its colours. "
				L"Spectators see every team in one colour.");
		}

		virtual void Execute(WWKey) const override
		{
			if (!SessionClass::IsMultiplayer() && !SessionClass::IsSkirmish())
				return;

			g_on = !g_on;
			TeamColors::Update();
			Message(g_on ? StringTable::TryFetchString("TXT_TEAM_COLORS_ON", L"Team colours on")
				: StringTable::TryFetchString("TXT_TEAM_COLORS_OFF", L"Team colours off"));
		}
	};
}

void TeamColors::Update()
{
	if (!g_started)
	{
		g_started = true;
		g_on = Main::GetConfig()->TeamColors || (Spawner::Enabled && Spawner::GetConfig()->TeamColors);
	}

	if (g_final || HouseClass::Array.Count <= 0)
		return;

	if (!g_on)
	{
		if (g_applied)
		{
			PutBack();
			RedrawRadar();
		}
		return;
	}

	if (!g_applied)
		Capture();

	int colors[MaxHouses] = {};
	Targets(colors);

	bool changed = !g_applied;
	for (int i = 0; i < g_count && !changed; ++i)
		changed = colors[i] != g_shown[i];

	Set(colors);
	g_applied = true;

	if (changed)
		RedrawRadar();
}

void TeamColors::BeforeSave()
{
	g_savedApplied = g_applied;
	PutBack();
}

void TeamColors::AfterSave()
{
	if (g_savedApplied && !g_final)
		Update();
	g_savedApplied = false;
}

void TeamColors::AfterLoad()
{
	// The loaded houses hold their real colours (a save is made with them).
	g_applied = false;
	g_savedApplied = false;
	Update();
}

void TeamColors::GameOver()
{
	PutBack();
	g_final = true;
}

void TeamColors::RegisterCommand()
{
	Commands::MakeCommand<ToggleTeamColorsCommandClass>();
}

// Main_Loop, every frame: every half second the teams are found again.
DEFINE_HOOK(0x55DDAA, MainLoop_TeamColors, 0x5)
{
	if (Unsorted::CurrentFrame % 30 == 0 || !g_started)
		TeamColors::Update();
	return 0;
}

// ScenarioClass::SaveGame (0x67CEF0, `sub esp, 490h`): the real colours go into the save.
DEFINE_HOOK(0x67CEF0, ScenarioClass_SaveGame_RealColors, 0x6)
{
	TeamColors::BeforeSave();
	return 0;
}

// Send_Statistics_Packet (0x6C6F50, `mov eax, 8394h`): the game is over, and its statistics (and the
// score screen after them) have the real colours.
DEFINE_HOOK(0x6C6F50, SendStatistics_RealColors, 0x5)
{
	TeamColors::GameOver();
	return 0;
}
