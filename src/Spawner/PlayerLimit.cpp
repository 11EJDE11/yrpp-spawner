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

// Games of up to SpawnerConfig::MaxPlayers (30) players: making the houses and giving them start spots.
//
// The engine makes the houses in Assign_Houses (0x687F10): the humans in ascending colour order, then
// the AI from GameOptions.AISlots, which holds 8, then Neutral and Special. Its "already made" flags for
// the humans are 8 bytes on the stack, so a ninth human overwrites the name buffer after them. Both
// loops are replaced here with the same steps, the AI read from the spawner's config instead.
//
// Start spots: the engine's spot table (Scen->HouseIndices) and its "spot taken" arrays hold 16, and
// the spot list stops at 8 waypoints (Phobos hooks that count and keeps the 8). A map that declares
// more than 8 players, or a game with more than 8 houses to place, is placed here instead.

#include "PlayerLimit.h"
#include "Spawner.h"

#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <CCINIClass.h>
#include <CellClass.h>
#include <GameModeOptionsClass.h>
#include <HouseClass.h>
#include <HouseTypeClass.h>
#include <MapClass.h>
#include <RulesClass.h>
#include <ScenarioClass.h>
#include <SessionClass.h>
#include <StringTable.h>
#include <Unsorted.h>

#include <algorithm>
#include <unordered_map>
#include <cmath>
#include <vector>

static_assert(offsetof(HouseClass, TechLevel) == 0x1D4);
static_assert(offsetof(HouseClass, IsHumanPlayer) == 0x1EC);
static_assert(offsetof(HouseClass, IsInPlayerControl) == 0x1ED);
static_assert(offsetof(HouseClass, IQLevel2) == 0x24C);
static_assert(offsetof(HouseClass, PlainName) == 0x15FF4);
static_assert(offsetof(HouseClass, UIName) == 0x1602A);
static_assert(offsetof(HouseClass, ColorSchemeIndex) == 0x16054);
static_assert(offsetof(HouseClass, StartingPoint) == 0x16058);
static_assert(offsetof(HouseClass, StartingAllies) == 0x1605C);
static_assert(offsetof(ScenarioClass, TeamsPresent) == 0x11E0);
static_assert(offsetof(HouseClass, KilledUnitsOfHouses) == 0x53E4);
static_assert(offsetof(HouseClass, KilledBuildingsOfHouses) == 0x5438);
static_assert(offsetof(NodeNameType, Country) == 0x4B);
static_assert(offsetof(NodeNameType, Color) == 0x53);
static_assert(offsetof(NodeNameType, Team) == 0x63);
static_assert(offsetof(NodeNameType, SpectatorFlag) == 0x6B);
static_assert(offsetof(NodeNameType, HouseIndex) == 0x6F);

namespace
{
	void SetPlainName(HouseClass* pHouse, const char* name)
	{
		strncpy(pHouse->PlainName, name, 20);
		pHouse->PlainName[20] = '\0';
	}

	void SetRawAllies(HouseClass* pHouse, int value)
	{
		*reinterpret_cast<int*>(&pHouse->StartingAllies) = value;
	}

	// operator new(sizeof(HouseClass)) and the constructor (0x4F54A0), as Assign_Houses does: through the
	// game's allocator and the hooked constructor, so the other DLLs' extensions are made too.
	HouseClass* NewHouse(int country)
	{
		using Constructor = HouseClass* (__thiscall*)(void*, HouseTypeClass*);
		void* const pMemory = YRMemory::AllocateChecked(sizeof(HouseClass));
		return reinterpret_cast<Constructor>(0x4F54A0)(pMemory, HouseTypeClass::Array.GetItem(country));
	}

	// Assign_Houses 0x687F59-0x688146.
	void MakeHumanHouses()
	{
		auto& nodes = NodeNameType::Array;
		const int count = nodes.Count;
		std::vector<bool> made(count, false);

		for (int n = 0; n < count; ++n)
		{
			// The lowest colour first; the first of equal colours.
			int pick = -1;
			int pickColor = -1;
			for (int i = 0; i < count; ++i)
			{
				if (!made[i] && (pickColor == -1 || nodes[i]->Color < pickColor))
				{
					pick = i;
					pickColor = nodes[i]->Color;
				}
			}

			const auto pNode = nodes[pick];
			made[pick] = true;

			const auto pHouse = NewHouse(pNode->Country);

			if (SessionClass::Instance.GameMode == GameMode::Internet)
			{
				char name[21] = {};
				WideCharToMultiByte(CP_ACP, 0, pNode->Name, (int)std::size(pNode->Name), name, 20, nullptr, nullptr);
				SetPlainName(pHouse, name);
			}
			else
			{
				SetPlainName(pHouse, "<human player>");
			}

			wcsncpy(pHouse->UIName, pNode->Name, std::size(pNode->Name));
			pHouse->UIName[20] = L'\0';
			pHouse->IsHumanPlayer = true;
			pHouse->InitData(pNode->Color, pNode->Country, GameModeOptionsClass::Instance.Money);
			pHouse->ColorSchemeIndex = SessionClass::Instance.GetColorSchemeIndex(pNode->Color);
			pHouse->HandleInitialization();
			pHouse->InitLaserColor();
			pHouse->StartingPoint = pNode->GetStartPoint();
			SetRawAllies(pHouse, pNode->Team);

			if (pick == 0)
			{
				HouseClass::CurrentPlayer = pHouse;
				pHouse->IsInPlayerControl = true;
			}

			if (pNode->SpectatorFlag == 0xFFFFFFFF)
				HouseClass::Observer = pHouse;

			pHouse->TechLevel = Game::TechLevel;
			pHouse->AssignHandicap(1);
			pNode->HouseIndex = pHouse->ArrayIndex;
		}
	}

	// Assign_Houses 0x68814C-0x6882CB, with the AI from the spawner's config: up to 29, not 8.
	void MakeAIHouses()
	{
		const auto pConfig = Spawner::GetConfig();
		const int wanted = GameModeOptionsClass::Instance.AIPlayers;
		int made = 0;

		for (int slot = 0; slot < (int)std::size(pConfig->Players) && made < wanted; ++slot)
		{
			const auto& ai = pConfig->Players[slot];
			if (ai.IsHuman || ai.Country == -1 || ai.Country == -3)
				continue;

			++made;
			const auto pHouse = NewHouse(ai.Country);
			pHouse->IsHumanPlayer = false;
			pHouse->TechLevel = Game::TechLevel;
			pHouse->InitData(ai.Color, ai.Country, GameModeOptionsClass::Instance.Money);
			pHouse->ColorSchemeIndex = SessionClass::Instance.GetColorSchemeIndex(ai.Color);
			pHouse->HandleInitialization();
			pHouse->InitLaserColor();
			pHouse->StartingPoint = -2; // Spawner::AssignHouses sets the spot from [SpawnLocations]
			SetRawAllies(pHouse, -1);   // alliances come from [MultiN_Alliances]

			SetPlainName(pHouse, "Computer");
			wcscpy_s(pHouse->UIName, StringTable::LoadString("TXT_COMPUTER"));

			if (SessionClass::Instance.GameMode != GameMode::Campaign)
				pHouse->IQLevel2 = RulesClass::Instance->MaxIQLevels;

			int difficulty = ai.Difficulty;
			if (NodeNameType::Array.Count > 1 && RulesClass::Instance->CompEasyBonus && difficulty > 0)
				--difficulty;

			pHouse->AssignHandicap(difficulty);
		}
	}
}

// Assign_Houses, after its NodeNameType::Set_Country pass and with ebx/ebp saved: the humans.
DEFINE_HOOK(0x687F59, Assign_Houses_Humans, 0xA)
{
	if (!Spawner::Enabled)
		return 0;

	MakeHumanHouses();
	return 0x68814C;
}

// Assign_Houses' AI loop (also reached directly when there are no humans): the AI, then on to
// Neutral and Special at 0x6882D1, with the stack as the loop leaves it.
DEFINE_HOOK(0x68814C, Assign_Houses_AI, 0x6)
{
	if (!Spawner::Enabled)
		return 0;

	MakeAIHouses();
	return 0x6882D1;
}

#pragma region Start spots

namespace
{
	// [Basic] MaxPlayer of the map being read; 8 when it doesn't say.
	int DeclaredSpots = 8;

	// The houses of this scenario were placed here, not by the engine: each house's cell, by house index.
	bool PlacedHere = false;
	std::vector<CellStruct> PlacedCells;
	std::vector<int> PlacedSpots; // each house's StartingPoint as placed (-1 for none)
	int PlacedTable[16];          // ScenarioClass::HouseIndices as placed

	// Spawner::AssignHouses gives every spectator StartingPoint -1 (HouseClass::Observer is only one of them).
	bool IsPlaced(const HouseClass* pHouse)
	{
		return !pHouse->Type->MultiplayPassive && !(pHouse->IsHumanPlayer && pHouse->StartingPoint == -1);
	}

	// ScenStruct::ScenStruct (0x688380): waypoints from 0 while they are defined, up to the map's
	// player count (not 8), and random cells for any shortfall, the same way the engine finds them.
	std::vector<CellStruct> SpotList(int needed)
	{
		const int limit = std::clamp(DeclaredSpots, 8, SpawnerConfig::MaxPlayers);
		std::vector<CellStruct> spots;

		for (int i = 0; i < limit && ScenarioClass::Instance->IsDefinedWaypoint(i); ++i)
		{
			spots.push_back(ScenarioClass::Instance->GetWaypointCoords(i));
			Debug::Log("Multiplayer start waypoint found at cell %d,%d\n", spots.back().X, spots.back().Y);
		}

		if ((int)spots.size() < needed)
		{
			Debug::Log("Multiplayer start waypoint deficiency - looking for more start positions\n");
			const auto& rect = MapClass::Instance.MapRect;
			auto& random = ScenarioClass::Instance->Random;
			const CellStruct none {};

			for (int tries = 0; (int)spots.size() < needed && tries < 1000; ++tries)
			{
				const short y = (short)random.RandomRanged(0, rect.Height - 10);
				const short x = (short)(rect.X + random.RandomRanged(10, rect.Width - 10));
				const CellStruct guess { x, (short)(y + rect.Y + 10) };
				const CellStruct cell = MapClass::Instance.NearByLocation(guess, SpeedType::Track, -1, MovementZone::Normal,
					false, 8, 8, false, false, false, true, none, false, false);

				if (cell != CellStruct::Empty)
				{
					spots.push_back(cell);
					Debug::Log("Random multiplayer start waypoint added at cell %d,%d\n", cell.X, cell.Y);
				}
			}
		}

		return spots;
	}

	// MultiplayerGameMode_5D6BE0 (pre-chosen spots), then _Assign_Start_Points / _place_5D6890 (the
	// rest: the first at random, each next one the free spot farthest in total from the taken ones).
	void PlaceHouses()
	{
		int needed = 0;
		for (const auto pHouse : HouseClass::Array)
		{
			if (IsPlaced(pHouse))
				++needed;
		}

		const auto spots = SpotList(needed);
		const int count = (int)spots.size();
		std::vector<int> spotHouse(count, -1);
		std::vector<int> spotOf(HouseClass::Array.Count, -1);

		auto take = [&](HouseClass* pHouse, int spot)
		{
			spotHouse[spot] = pHouse->ArrayIndex;
			spotOf[pHouse->ArrayIndex] = spot;
			pHouse->SetBaseSpawnCell(spots[spot]);
		};

		for (const auto pHouse : HouseClass::Array)
		{
			const int spot = pHouse->StartingPoint;
			if (IsPlaced(pHouse) && spot >= 0 && spot < count)
				take(pHouse, spot);
		}

		for (const auto pHouse : HouseClass::Array)
		{
			if (!IsPlaced(pHouse) || spotOf[pHouse->ArrayIndex] >= 0 || count == 0)
				continue;

			Debug::Log("Assigning Starting Points for house %d (%s)\n", pHouse->ArrayIndex, pHouse->Type->ID);

			const bool anyTaken = std::any_of(spotHouse.begin(), spotHouse.end(), [](int house) { return house >= 0; });
			int best = -1;

			if (!anyTaken)
			{
				best = ScenarioClass::Instance->Random.RandomRanged(0, count - 1);
			}
			else
			{
				int bestScore = -1;
				for (int i = 0; i < count; ++i)
				{
					if (spotHouse[i] >= 0)
						continue;

					int score = 0;
					for (int j = 0; j < count; ++j)
					{
						if (spotHouse[j] < 0)
							continue;

						const double dx = spots[i].X - spots[j].X;
						const double dy = spots[i].Y - spots[j].Y;
						score += (int)std::sqrt(dx * dx + dy * dy);
					}

					if (score > bestScore)
					{
						bestScore = score;
						best = i;
					}
				}
			}

			if (best < 0)
				continue; // more houses than spots: the list was topped up to the count, so not reached

			take(pHouse, best);
			Debug::Log("Starting cell taken: %d (%d,%d)\n", best, spots[best].X, spots[best].Y);
		}

		// Observers look at the first spot taken.
		int firstTaken = -1;
		for (int i = 0; i < count && firstTaken < 0; ++i)
		{
			if (spotHouse[i] >= 0)
				firstTaken = i;
		}

		for (const auto pHouse : HouseClass::Array)
		{
			if (!pHouse->Type->MultiplayPassive && !IsPlaced(pHouse) && count > 0)
				pHouse->SetBaseSpawnCell(spots[firstTaken >= 0 ? firstTaken : 0]);
		}

		// The engine's table keeps the first 16 (Player @ A-H, triggers, the preview); StartingPoint keeps
		// every house's spot, which HouseClass::GetSpawnPosition reads past the table.
		auto& table = ScenarioClass::Instance->HouseIndices;
		for (int i = 0; i < (int)std::size(table); ++i)
			table[i] = i < count ? spotHouse[i] : -1;

		static_assert(sizeof(PlacedTable) == sizeof(table));
		memcpy(PlacedTable, table, sizeof(PlacedTable));
		PlacedSpots.assign(HouseClass::Array.Count, -1);
		PlacedCells.assign(HouseClass::Array.Count, CellStruct::Empty);
		for (const auto pHouse : HouseClass::Array)
		{
			if (!pHouse->Type->MultiplayPassive)
			{
				pHouse->StartingPoint = spotOf[pHouse->ArrayIndex];
				PlacedCells[pHouse->ArrayIndex] = pHouse->BaseSpawnCell;
				PlacedSpots[pHouse->ArrayIndex] = pHouse->StartingPoint;
			}
		}
	}

	bool NeedsPlacing()
	{
		if (DeclaredSpots > 8)
			return true;

		int placed = 0;
		for (const auto pHouse : HouseClass::Array)
		{
			if (IsPlaced(pHouse))
				++placed;
		}

		return placed > 8;
	}
}

// Read_Scenario_INI, where it gives the houses their start spots: GameMode's pre-chosen spots
// (vtable +0x80) and the rest (+0x84, or Assign_Start_Point_For_House in one mode). ebp is the map's INI.
DEFINE_HOOK(0x68754B, Read_Scenario_INI_AssignStartSpots, 0x6)
{
	enum { Done = 0x687581 };

	GET(CCINIClass*, pINI, EBP);

	DeclaredSpots = pINI ? pINI->ReadInteger("Basic", "MaxPlayer", 8) : 8;
	PlacedHere = false;
	PlayerLimit::ClearKills();
	PlayerLimit::ClearSensors();

	if (!Spawner::Enabled || ScenarioClass::Instance->IsRandom || SessionClass::Instance.unknown_0C == 2 || !NeedsPlacing())
		return 0;

	Debug::Log("[PlayerLimit] placing %d houses on a map of %d start spots\n", HouseClass::Array.Count, DeclaredSpots);
	PlaceHouses();
	PlacedHere = true;
	return Done;
}

// split_from_Read_Scenario_INI asks GameMode to place the houses again (vtable +0x84) before it makes
// their starting units: the base cells were cleared in between (and the houses may have been made
// again, through ScenarioClass::Read_INI, with StartingPoint -2), and the engine would also move every
// house it can't find in the 16-entry table. When they were placed here, put them back where they were
// instead. ecx = GameMode; skips "mov eax, [ecx]; push ebx; call [eax+84h]".
// ScenarioClass::Read_INI has also called Spawner::AssignHouses again by now (0x68ACFF), which sets every
// StartingPoint back to [SpawnLocations] (-2 for a random spot): GetSpawnPosition reads a spot past 16
// from StartingPoint, so without the spots put back a human there counted as an observer
// (IsInitiallyObserver) and the statistics left them out. The spots and the table go back too.
DEFINE_HOOK(0x686928, Read_Scenario_INI_AssignStartSpotsAgain, 0x9)
{
	if (!PlacedHere)
		return 0;

	for (const auto pHouse : HouseClass::Array)
	{
		const int index = pHouse->ArrayIndex;
		if (index >= 0 && index < (int)PlacedCells.size() && PlacedCells[index] != CellStruct::Empty)
		{
			if (pHouse->BaseSpawnCell != PlacedCells[index])
				Debug::Log("[PlayerLimit] house %d base cell %d,%d back to %d,%d\n", index, pHouse->BaseSpawnCell.X, pHouse->BaseSpawnCell.Y, PlacedCells[index].X, PlacedCells[index].Y);
			pHouse->SetBaseSpawnCell(PlacedCells[index]);
		}
		if (index >= 0 && index < (int)PlacedSpots.size() && PlacedSpots[index] >= 0)
			pHouse->StartingPoint = PlacedSpots[index];
	}
	memcpy(ScenarioClass::Instance->HouseIndices, PlacedTable, sizeof(PlacedTable));

	return 0x686931;
}

#pragma endregion

#pragma region Kill counters

// HouseClass::KilledUnitsOfHouses / KilledBuildingsOfHouses hold 20 victims; a kill of house 20-31 went
// past them into BaseSpawnCell and BaseCenter (read by AI and superweapon targeting). Those go here.
namespace
{
	constexpr int CountedInHouse = 20;
	constexpr int MaxHouses = SpawnerConfig::MaxPlayers + 2;

	int ExtraUnitsKilled[MaxHouses][MaxHouses - CountedInHouse];
	int ExtraBuildingsKilled[MaxHouses][MaxHouses - CountedInHouse];

	int* KillCounter(int (&extra)[MaxHouses][MaxHouses - CountedInHouse], int killer, int victim)
	{
		if (killer < 0 || killer >= MaxHouses || victim < CountedInHouse || victim >= MaxHouses)
			return nullptr;
		return &extra[killer][victim - CountedInHouse];
	}
}

int PlayerLimit::UnitsKilled(const HouseClass* pKiller, int victim)
{
	if (victim >= 0 && victim < CountedInHouse)
		return pKiller->KilledUnitsOfHouses[victim];
	const int* pCount = KillCounter(ExtraUnitsKilled, pKiller->ArrayIndex, victim);
	return pCount ? *pCount : 0;
}

int PlayerLimit::BuildingsKilled(const HouseClass* pKiller, int victim)
{
	if (victim >= 0 && victim < CountedInHouse)
		return pKiller->KilledBuildingsOfHouses[victim];
	const int* pCount = KillCounter(ExtraBuildingsKilled, pKiller->ArrayIndex, victim);
	return pCount ? *pCount : 0;
}

int PlayerLimit::TotalKilled(const HouseClass* pKiller)
{
	int total = 0;
	for (int victim = 0; victim < MaxHouses; ++victim)
		total += UnitsKilled(pKiller, victim) + BuildingsKilled(pKiller, victim);
	return total;
}

void PlayerLimit::ClearKills()
{
	memset(ExtraUnitsKilled, 0, sizeof(ExtraUnitsKilled));
	memset(ExtraBuildingsKilled, 0, sizeof(ExtraBuildingsKilled));
}

// TechnoClass::Record_The_Kill_House, ++source->BuildingsKilled[victim]: eax = victim, edi = source.
DEFINE_HOOK(0x70340F, TechnoClass_RecordKill_Buildings, 0x11)
{
	GET(HouseClass*, pSource, EDI);
	GET(int, victim, EAX);

	if (victim >= 0 && victim < CountedInHouse)
		++pSource->KilledBuildingsOfHouses[victim];
	else if (int* pCount = KillCounter(ExtraBuildingsKilled, pSource->ArrayIndex, victim))
		++*pCount;

	return 0x703420;
}

// The same for ++source->UnitsKilled[victim].
DEFINE_HOOK(0x70352B, TechnoClass_RecordKill_Units, 0x11)
{
	GET(HouseClass*, pSource, EDI);
	GET(int, victim, EAX);

	if (victim >= 0 && victim < CountedInHouse)
		++pSource->KilledUnitsOfHouses[victim];
	else if (int* pCount = KillCounter(ExtraUnitsKilled, pSource->ArrayIndex, victim))
		++*pCount;

	return 0x70353C;
}

// The score screen's kills: the 20 in the house plus the rest. eax = the sum of the 20, edi = the house.
DEFINE_HOOK(0x5C9997, MultiplayerScore_AddExtraKills, 0x6)
{
	GET(HouseClass*, pHouse, EDI);
	GET(int, kills, EAX);

	for (int victim = CountedInHouse; victim < MaxHouses; ++victim)
		kills += PlayerLimit::UnitsKilled(pHouse, victim) + PlayerLimit::BuildingsKilled(pHouse, victim);

	R->EAX(kills);
	return 0;
}

#pragma endregion

#pragma region Cell sensors

// CellClass::SensorsOfHouses and DisguiseSensorsOfHouses hold 24 houses. Sensor counts of houses 24-31
// went into the disguise counters of houses 0-7, and disguise counts into the cell's object pointers.
// Every engine read and write is one of the six small functions hooked here, so houses 24-31 are kept in
// a table by cell instead. (Two Phobos AI checks and an Ares drawing check read the cell directly and
// so see no sensors for those houses: always the same on every client, so no desync.)
namespace
{
	constexpr int InCell = 24;

	struct ExtraSensors
	{
		unsigned short Sensors[MaxHouses - InCell];
		unsigned short Disguise[MaxHouses - InCell];
	};

	std::unordered_map<const CellClass*, ExtraSensors> CellSensors;

	unsigned short* ExtraCounter(const CellClass* pCell, int house, bool disguise, bool create)
	{
		if (house < InCell || house >= MaxHouses)
			return nullptr;

		auto it = CellSensors.find(pCell);
		if (it == CellSensors.end())
		{
			if (!create)
				return nullptr;
			it = CellSensors.emplace(pCell, ExtraSensors {}).first;
		}

		return disguise ? &it->second.Disguise[house - InCell] : &it->second.Sensors[house - InCell];
	}

	DWORD SensorTest(REGISTERS* R, bool disguise, DWORD ret)
	{
		GET(const CellClass*, pCell, ECX);
		GET_STACK(int, house, 0x4);

		if (house < InCell)
			return 0;

		const unsigned short* pCount = ExtraCounter(pCell, house, disguise, false);
		R->EAX(pCount && *pCount > 0 ? 1 : 0);
		return ret;
	}

	DWORD SensorChange(REGISTERS* R, bool disguise, int delta, DWORD ret)
	{
		GET(const CellClass*, pCell, ECX);
		GET_STACK(int, house, 0x4);

		if (house < InCell)
			return 0;

		if (unsigned short* pCount = ExtraCounter(pCell, house, disguise, delta > 0))
		{
			if (delta > 0)
				++*pCount;
			else if (*pCount > 0) // a save game doesn't keep this table: never below 0
				--*pCount;
		}

		R->EAX(house);
		return ret;
	}
}

void PlayerLimit::ClearSensors()
{
	CellSensors.clear();
}

DEFINE_HOOK(0x4870D0, CellClass_Sensors_InclHouse, 0x6)
{ return SensorTest(R, false, 0x4870DE); }

DEFINE_HOOK(0x4870F0, CellClass_DisguiseSensors_InclHouse, 0x6)
{ return SensorTest(R, true, 0x487101); }

DEFINE_HOOK(0x487150, CellClass_Sensors_AddOfHouse, 0x9)
{ return SensorChange(R, false, 1, 0x487159); }

DEFINE_HOOK(0x487160, CellClass_Sensors_RemOfHouse, 0x9)
{ return SensorChange(R, false, -1, 0x487169); }

DEFINE_HOOK(0x487170, CellClass_DisguiseSensors_AddOfHouse, 0xC)
{ return SensorChange(R, true, 1, 0x48717C); }

DEFINE_HOOK(0x487180, CellClass_DisguiseSensors_RemOfHouse, 0xC)
{ return SensorChange(R, true, -1, 0x48718C); }

#pragma endregion

#pragma region Header start points

// [Header] NumberStartingPoints / Waypoint1..N (the map list's preview spots) are read into
// ScenarioClass::StartingPoints, which holds 8, with no bound: ScenarioClass::Read_Start_Points (0x689D30)
// and ScenarioClass::Read_INI (0x689E90). A map declaring more - a 30-spot map written by a map editor -
// overwrote HouseIndices, HouseHomeCells, the mission timer and its text pointer, and the shroud, fog and
// ice timers after it. The count is stored as at most 8 (both reads, at "mov [esi+113Ch], eax"), so every
// reader of it, the preview's included, stays in the table. The game's own start spots are the map's
// waypoints, read elsewhere (see Read_Scenario_INI_AssignStartSpots).
namespace
{
	void ClampHeaderStartPoints(REGISTERS* R)
	{
		const int count = static_cast<int>(R->EAX());
		if (count > 8)
		{
			Debug::Log("[PlayerLimit] [Header] NumberStartingPoints=%d read as 8 (the table holds 8)\n", count);
			R->EAX(8);
		}
	}
}

DEFINE_HOOK(0x689E1D, ScenarioClass_ReadStartPoints_AtMost8, 0x6)
{
	ClampHeaderStartPoints(R);
	return 0;
}

DEFINE_HOOK(0x689F40, ScenarioClass_ReadINI_StartPointsAtMost8, 0x6)
{
	ClampHeaderStartPoints(R);
	return 0;
}

#pragma endregion

#pragma region Player at A-AD

// A map names the house at a start spot by a house number from 4475: "<Player @ A>" (4475) to "<Player @ H>"
// (4482), the first 8 spots. The engine's decoders stop at H, and its spot table (ScenarioClass::HouseIndices,
// read through 0x68C030) at 16 spots. Here they go on, one number per spot, to the 30 of a 30-player map:
// "<Player @ I>" (4483) to "<Player @ Z>" (4500), then "<Player @ AA>" (4501) to "<Player @ AD>" (4504).
// Spots past 16 are found from each house's spot (HouseClass::GetSpawnPosition). A map editor offers them
// once its house list has them (World-Altering Editor: EditorRules.ini, after 4482=<Player @ H>).
namespace PlayerAt
{
	constexpr int First = 4475;
	constexpr int Count = SpawnerConfig::MaxPlayers;

	bool Is(int id)
	{
		return id >= First && id < First + Count;
	}

	void Name(int spot, char* out, size_t size)
	{
		if (spot < 26)
			sprintf_s(out, size, "<Player @ %c>", 'A' + spot);
		else
			sprintf_s(out, size, "<Player @ A%c>", 'A' + (spot - 26));
	}

	int FromName(const char* pName)
	{
		if (!pName)
			return -1;
		char name[20];
		for (int spot = 0; spot < Count; ++spot)
		{
			Name(spot, name, sizeof(name));
			if (strcmp(pName, name) == 0)
				return First + spot;
		}
		return -1;
	}

	// The house at a start spot, or -1.
	int HouseAtSpot(int spot)
	{
		if (spot < 0 || spot >= Count || !ScenarioClass::Instance)
			return -1;
		if (spot < 16)
			return ScenarioClass::Instance->HouseIndices[spot];
		for (const auto pHouse : HouseClass::Array)
		{
			if (!pHouse->Type->MultiplayPassive && pHouse->GetSpawnPosition() == spot)
				return pHouse->ArrayIndex;
		}
		return -1;
	}
}

// ScenarioClass: the house at a start spot (thiscall, one argument; -1 past the 16 of its table).
DEFINE_HOOK(0x68C030, ScenarioClass_HouseAtSpot_PastSixteen, 0x6)
{
	GET_STACK(int, spot, 0x4);
	if (spot < 16)
		return 0;
	R->EAX(PlayerAt::HouseAtSpot(spot));
	return 0x68C044; // retn 4
}

// The house a Player @ number stands for (fastcall, ecx = the number): null for none.
DEFINE_HOOK(0x510ED0, PlayerAt_House_AllSpots, 0x6)
{
	GET(int, id, ECX);
	HouseClass* pHouse = nullptr;
	if (PlayerAt::Is(id))
	{
		const int index = PlayerAt::HouseAtSpot(id - PlayerAt::First);
		if (index >= 0 && index < HouseClass::Array.Count)
			pHouse = HouseClass::Array.GetItem(index);
	}
	R->EAX(pHouse);
	return 0x510F4E; // ret
}

// Whether a house number is a Player @ one (fastcall, ecx = the number).
DEFINE_HOOK(0x510F60, PlayerAt_Is_AllSpots, 0x6)
{
	GET(int, id, ECX);
	R->EAX((R->EAX() & ~0xFFu) | (PlayerAt::Is(id) ? 1u : 0u));
	return 0x510FA2; // ret
}

// The number of a "<Player @ X>" name (fastcall, ecx = the name): -1 for none.
DEFINE_HOOK(0x510FB0, PlayerAt_FromName_AllSpots, 0x5)
{
	GET(const char*, pName, ECX);
	R->EAX(PlayerAt::FromName(pName));
	return 0x510FA2; // ret
}

// HouseClass::FindByCountryIndex (fastcall, ecx = the number). Phobos' trigger code (TAction 505/506, its
// TEvents) takes a house number as Player @ only for A-H (YRpp's inline HouseClass::Index_IsMP, 4475-4482)
// and looks any other up here as a country, so for Phobos Player @ I-AD are answered here with the house at
// their spot. The engine's own callers are left as they are: its trigger events look the house up only
// here, which finds no house for any Player @ number, A-H included (Ares 3.0p1 resolves Player @ itself,
// through 0x510F60 / 0x510ED0, for "spy as house" only), so I-AD stay exactly as A-H are there.
DEFINE_HOOK(0x502D30, HouseClass_FindByCountryIndex_PlayerAt, 0x9)
{
	GET(int, id, ECX);
	GET_STACK(DWORD, returnAddress, 0x0);
	if (!PlayerAt::Is(id) || id <= 4482)
		return 0;

	static const auto pImage = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
	static const DWORD imageSize = reinterpret_cast<const IMAGE_NT_HEADERS32*>(pImage
		+ reinterpret_cast<const IMAGE_DOS_HEADER*>(pImage)->e_lfanew)->OptionalHeader.SizeOfImage;
	if (returnAddress - reinterpret_cast<DWORD>(pImage) < imageSize)
		return 0;

	const int index = PlayerAt::HouseAtSpot(id - PlayerAt::First);
	R->EAX(index >= 0 && index < HouseClass::Array.Count ? HouseClass::Array.GetItem(index) : nullptr);
	return 0x502D5F; // ret
}

// The name of a Player @ number (fastcall, ecx = the number, edx = the buffer, then its size): the engine
// writes A-H; the rest are written here.
DEFINE_HOOK(0x510E10, PlayerAt_Name_AllSpots, 0x5)
{
	enum { Return4 = 0x510EC1 }; // retn 4

	GET(int, id, ECX);
	GET(char*, pBuffer, EDX);
	GET_STACK(int, size, 0x4);

	if (!PlayerAt::Is(id) || id <= 4482)
		return 0;

	if (pBuffer && size > 0)
		PlayerAt::Name(id - PlayerAt::First, pBuffer, static_cast<size_t>(size));
	return Return4;
}

#pragma endregion
