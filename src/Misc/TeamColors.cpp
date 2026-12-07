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

// Team colours: a view of the game where the player's own side keeps its colours and every enemy team
// is one colour, that of its first player. The player's side is every house allied both ways with it,
// and they keep their own colours; the other players are grouped into teams by mutual alliance among
// themselves, each shown in its first player's colour - which can't be one of the player's side's, as
// every player's colour is its own. A spectator, or a replay viewer between players, sees every team in
// one colour. The teams are found again every 30 frames, so a change of alliances shows. In a
// free-for-all every enemy is a team of one, and nothing changes. Only in multiplayer and skirmish.
//
// It only changes what this machine draws: each house's ColorSchemeIndex (0x16054) is swapped here,
// and every drawing reads it from the house (units, buildings, the radar, names, messages). The game
// never reads it to decide anything (its sync check doesn't hash it; the logic reads are message,
// animation and bullet colours), so the players' games stay the same. Colours cached when the game
// starts (laser colours) keep the real ones. The real colours go back while a game is saved (saves and
// replay checkpoints keep them), while the sync logs are written (so they compare between machines),
// and from the end of the game (statistics, score screen); RealColor gives them to whatever records a
// house's colour meanwhile (replays).
//
// The hotkey "Toggle Team Colors" turns it on and off. Games start with it on with RA2MD.INI [Options]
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
	constexpr int UpdateFrames = 30;

	bool g_on = false;
	bool g_started = false;      // the setting has been read
	bool g_final = false;        // the game is over: the real colours stay
	bool g_applied = false;      // the houses hold the team colours
	int g_count = 0;
	int g_original[MaxHouses] = {};
	int g_shown[MaxHouses] = {};  // the team colours last put on the houses
	bool g_savedApplied = false;
	bool g_radarReal = true;     // the radar was last drawn with the real colours

	bool Applies()
	{
		return SessionClass::IsMultiplayer() || SessionClass::IsSkirmish();
	}

	bool Plays(const HouseClass* pHouse)
	{
		return pHouse && pHouse->Type && !pHouse->Type->MultiplayPassive && !pHouse->IsInitiallyObserver();
	}

	bool Allies(const HouseClass* a, const HouseClass* b)
	{
		return a == b || (a->IsAlliedWith(b) && b->IsAlliedWith(a));
	}

	// The colour each house is shown in.
	void Targets(int (&out)[MaxHouses])
	{
		const int count = std::min(HouseClass::Array.Count, MaxHouses);
		const HouseClass* pMe = HouseClass::CurrentPlayer;
		const bool meteams = Plays(pMe);

		int team[MaxHouses];
		for (int i = 0; i < count; ++i)
		{
			out[i] = g_original[i];
			const HouseClass* pHouse = HouseClass::Array[i];
			// This player's side keeps its colours: every house allied both ways with this player.
			team[i] = Plays(pHouse) && !(meteams && Allies(pMe, pHouse)) ? -1 : -2;
		}

		// The others in teams: allied both ways with each other, each named by its first player.
		for (int i = 0; i < count; ++i)
		{
			if (team[i] != -1)
				continue;

			team[i] = i;
			const HouseClass* pHouse = HouseClass::Array[i];
			for (int j = i + 1; j < count; ++j)
			{
				if (team[j] == -1 && Allies(pHouse, HouseClass::Array[j]))
					team[j] = i;
			}
		}

		for (int i = 0; i < count; ++i)
		{
			if (team[i] >= 0)
				out[i] = g_original[team[i]];
		}
	}

	void Write(const int (&colors)[MaxHouses])
	{
		const int count = std::min(g_count, HouseClass::Array.Count);
		for (int i = 0; i < count; ++i)
			HouseClass::Array[i]->ColorSchemeIndex = colors[i];
	}

	void Capture()
	{
		g_count = std::min(HouseClass::Array.Count, MaxHouses);
		for (int i = 0; i < g_count; ++i)
			g_original[i] = HouseClass::Array[i]->ColorSchemeIndex;
	}

	// The real colours on the houses; what was shown is kept, so putting it back draws nothing anew.
	void PutBack()
	{
		if (!g_applied)
			return;
		Write(g_original);
		g_applied = false;
	}

	void RedrawRadar()
	{
		if (Game::IsActive)
			RadarClass::Instance.UpdateMap();
	}

	void Reset()
	{
		g_final = false;
		g_applied = false;
		g_savedApplied = false;
		g_radarReal = true;
		g_count = 0;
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
			{ return StringTable::TryFetchString("TXT_TOGGLE_TEAM_COLORS", L"Toggle Team Colors"); }

		virtual const wchar_t* GetUICategory() const override
			{ return StringTable::TryFetchString("TXT_INTERFACE", L"Interface"); }

		virtual const wchar_t* GetUIDescription() const override
		{
			return StringTable::TryFetchString("TXT_TOGGLE_TEAM_COLORS_DESC",
				L"Shows each enemy team in one color, while your own team keeps its colors. "
				L"Spectators see each team in one color.");
		}

		virtual void Execute(WWKey) const override
		{
			if (!Applies() || g_final)
				return;

			g_on = !g_on;
			TeamColors::Update();
			Message(g_on ? StringTable::TryFetchString("TXT_TEAM_COLORS_ON", L"Team colors on")
				: StringTable::TryFetchString("TXT_TEAM_COLORS_OFF", L"Team colors off"));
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

	if (g_final || !Applies() || HouseClass::Array.Count <= 0)
		return;

	if (!g_on)
	{
		if (g_applied)
		{
			PutBack();
			RedrawRadar();
			g_radarReal = true;
		}
		return;
	}

	if (!g_applied)
		Capture();

	int colors[MaxHouses] = {};
	Targets(colors);

	bool changed = g_radarReal;
	for (int i = 0; i < g_count && !changed; ++i)
		changed = colors[i] != g_shown[i];

	Write(colors);
	std::copy(std::begin(colors), std::end(colors), std::begin(g_shown));
	g_applied = true;

	if (changed)
		RedrawRadar();
	g_radarReal = false;
}

int TeamColors::RealColor(const HouseClass* pHouse)
{
	if (!pHouse)
		return -1;
	const int index = pHouse->ArrayIndex;
	return g_applied && index >= 0 && index < g_count ? g_original[index] : pHouse->ColorSchemeIndex;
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
	Reset();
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

// Main_Loop, every frame: every UpdateFrames frames the teams are found again.
DEFINE_HOOK(0x55DDAA, MainLoop_TeamColors, 0x5)
{
	if (Unsorted::CurrentFrame % UpdateFrames == 0 || !g_started)
		TeamColors::Update();
	return 0;
}

// ScenarioClass::SaveGame (0x67CEF0, `sub esp, 490h`): the real colours go into the save.
DEFINE_HOOK(0x67CEF0, ScenarioClass_SaveGame_RealColors, 0x6)
{
	TeamColors::BeforeSave();
	return 0;
}

// The sync logs (Log_CRCs 0x650A90, Print_CRCs 0x64DEA0; `push ebp; mov ebp, esp; and esp, -8`) write
// each house's colour: the real ones, so they compare between machines. The next update puts the team
// colours back.
DEFINE_HOOK(0x650A90, LogCRCs_RealColors, 0x6)
{
	TeamColors::BeforeSave();
	return 0;
}

DEFINE_HOOK(0x64DEA0, PrintCRCs_RealColors, 0x6)
{
	TeamColors::BeforeSave();
	return 0;
}

// The game is over: Send_Statistics_Packet (0x6C6F50, `mov eax, 8394h`), and the score screen's
// collection (MultiplayerScore_5C98A0, `sub esp, 8; mov ecx, [Houses.Count]`) for a game that sends no
// statistics. Both have the real colours from here on.
DEFINE_HOOK(0x6C6F50, SendStatistics_RealColors, 0x5)
{
	TeamColors::GameOver();
	return 0;
}

DEFINE_HOOK(0x5C98A0, MultiplayerScore_RealColors, 0x9)
{
	TeamColors::GameOver();
	return 0;
}

// Clear_Scenario (0x6851F0, `mov eax, Scen`): a new game starts with nothing applied.
DEFINE_HOOK(0x6851F0, ClearScenario_TeamColors, 0x5)
{
	TeamColors::GameOver();
	Reset();
	return 0;
}
