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

#pragma once

class HouseClass;

// Team colours: the player's team keeps its colours, each enemy team shows in one colour.
namespace TeamColors
{
	// Every half second, and when toggled: applies or takes away the team colours.
	void Update();

	// ScenarioClass::SaveGame: the real colours while the game is saved, then back.
	void BeforeSave();
	void AfterSave();

	// A saved game (or replay checkpoint) has been loaded.
	void AfterLoad();

	// The statistics are sent: the real colours stay from here on.
	void GameOver();

	// A house's real colour, for whatever records it (replays): its ColorSchemeIndex may hold a team colour.
	int RealColor(const HouseClass* pHouse);

	void RegisterCommand();
}
