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

#include "Observers.Model.h"

#include <Replay/ReplayFormat.h>
#include <Replay/ReplaySeek.h>
#include <Replay/ReplaySystem.h>
#include <Spawner/Spawner.h>
#include <Utilities/Macro.h>

#include <AircraftTypeClass.h>
#include <BuildingClass.h>
#include <BuildingTypeClass.h>
#include <FactoryClass.h>
#include <GameOptionsClass.h>
#include <HouseClass.h>
#include <HouseTypeClass.h>
#include <InfantryTypeClass.h>
#include <RulesClass.h>
#include <SuperClass.h>
#include <SuperWeaponTypeClass.h>
#include <TechnoClass.h>
#include <TechnoTypeClass.h>
#include <UnitClass.h>
#include <UnitTypeClass.h>
#include <Unsorted.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <unordered_map>
#include <vector>

using namespace ObserverProduction;

namespace ObserverModel
{
	int Seconds(int frames) { return (std::max(frames, 0) + FramesPerSecond - 1) / FramesPerSecond; }

	int GameFramesPerSecond()
	{
		if (ReplaySystem::IsPlaybackRequested())
			return std::max(1, ReplaySystem::Seek::RecordedFPS());

		return Replay::GetReplayFPSFromGameSpeed(GameOptionsClass::Instance.GameSpeed);
	}

	bool Playing(const HouseClass* pHouse)
	{
		return !pHouse->Type->MultiplayPassive && !pHouse->IsInitiallyObserver();
	}

	bool Listed(const HouseClass* pHouse)
	{
		if (!Playing(pHouse))
			return false;

		const bool showAI = Spawner::Enabled && Spawner::GetConfig()->Observer_ShowAIOnSidebar;
		return showAI || pHouse->IsHumanPlayer;
	}

	namespace
	{
		// Money each house has earned: every payment through HouseClass::Refund_Money but refunds and
		// the AI's starting bonus. Ares pays harvesters and slaves through it too (its unload hooks),
		// so the game's own HarvestedCredits is never added to.
		std::vector<int> Earned;

		int EarnedBy(const HouseClass* pHouse)
		{
			const int index = pHouse->ArrayIndex;
			return index >= 0 && index < static_cast<int>(Earned.size()) ? Earned[index] : 0;
		}

		// What each house earned, sampled a quarter of a game second apart, over the last minute of
		// the game's clock.
		struct IncomeTrack
		{
			std::deque<std::pair<int, int>> Samples; // frame, earned by then
		};

		std::vector<IncomeTrack> Income;

		int IncomeWindow()
		{
			return 60 * GameFramesPerSecond();
		}

		void SampleIncome(const HouseClass* pHouse, int frame)
		{
			const int index = pHouse->ArrayIndex;
			if (index >= static_cast<int>(Income.size()))
				Income.resize(index + 1);

			auto& samples = Income[index].Samples;
			if (!samples.empty() && frame < samples.back().first)
				samples.clear();

			if (samples.empty() || frame - samples.back().first >= std::max(1, GameFramesPerSecond() / 4))
				samples.emplace_back(frame, EarnedBy(pHouse));

			const int window = IncomeWindow();
			while (samples.size() > 2 && samples[1].first <= frame - window)
				samples.pop_front();
		}

		// Income per minute of the game's clock. Money comes in lumps - a miner's whole load at once -
		// so a plain average over the last minute jumps up as a load comes in and drops as it leaves
		// the minute. Each lump is weighted by its age instead, rising from nothing when it comes in to
		// the most half a minute later and back to nothing as it leaves: the figure moves smoothly, at
		// the cost of showing a change about half a minute late.
		int IncomePerMinute(const HouseClass* pHouse)
		{
			const int index = pHouse->ArrayIndex;
			if (index >= static_cast<int>(Income.size()))
				return 0;

			const auto& samples = Income[index].Samples;
			if (samples.size() < 2)
				return 0;

			const int fps = GameFramesPerSecond();
			const int now = samples.back().first;
			const int span = std::min(IncomeWindow(), now - samples.front().first);
			if (span < 10 * fps)
				return 0;

			const double half = span / 2.0;
			double money = 0.0, frames = 0.0;
			for (size_t i = 1; i < samples.size(); ++i)
			{
				const double age = now - (samples[i - 1].first + samples[i].first) / 2.0;
				if (age > span)
					continue;

				const double weight = 1.0 - std::abs(age - half) / half;
				money += weight * (samples[i].second - samples[i - 1].second);
				frames += weight * (samples[i].first - samples[i - 1].first);
			}

			return frames > 0.0 ? static_cast<int>(money / frames * 60.0 * fps + 0.5) : 0;
		}

		// What each house has lost, its cost and how many of each type, with a snapshot every half
		// minute so a replay seek back can pick up where it was. Types are kept by kind and index, as a
		// load replaces the types themselves.
		struct LostState
		{
			std::vector<int> Value;
			std::vector<std::map<int, int>> Types; // kind << 16 | index: how many
		};

		LostState Lost;
		std::vector<std::pair<int, LostState>> LostHistory;
		int LastTrackedFrame = -1;
		constexpr int LostSnapshotEvery = 30 * FramesPerSecond;

		void TrackFrame(int frame)
		{
			if (frame < LastTrackedFrame)
			{
				while (!LostHistory.empty() && LostHistory.back().first > frame)
					LostHistory.pop_back();

				if (LostHistory.empty())
					Lost = {};
				else
					Lost = LostHistory.back().second;
			}

			if (LostHistory.empty() || frame - LostHistory.back().first >= LostSnapshotEvery)
				LostHistory.emplace_back(frame, Lost);

			LastTrackedFrame = frame;
		}

		int KindOf(AbstractType what)
		{
			switch (what)
			{
			case AbstractType::BuildingType: return 0;
			case AbstractType::UnitType: return 1;
			case AbstractType::InfantryType: return 2;
			case AbstractType::AircraftType: return 3;
			default: return -1;
			}
		}

		const TechnoTypeClass* TypeOfKind(int kind, int index)
		{
			auto pick = [index](const auto& types) -> const TechnoTypeClass*
			{
				return index >= 0 && index < types.Count ? types.Items[index] : nullptr;
			};

			switch (kind)
			{
			case 0: return pick(BuildingTypeClass::Array);
			case 1: return pick(UnitTypeClass::Array);
			case 2: return pick(InfantryTypeClass::Array);
			case 3: return pick(AircraftTypeClass::Array);
			default: return nullptr;
			}
		}

		void AddLost(const HouseClass* pHouse, const TechnoTypeClass* pType)
		{
			const int index = pHouse->ArrayIndex;
			const int kind = KindOf(pType->WhatAmI());
			if (index < 0 || kind < 0)
				return;

			if (index >= static_cast<int>(Lost.Value.size()))
			{
				Lost.Value.resize(index + 1);
				Lost.Types.resize(index + 1);
			}

			Lost.Value[index] += pType->GetCost();
			++Lost.Types[index][kind << 16 | pType->GetArrayIndex()];
		}

		int LostValue(const HouseClass* pHouse)
		{
			const int index = pHouse->ArrayIndex;
			return index >= 0 && index < static_cast<int>(Lost.Value.size()) ? Lost.Value[index] : 0;
		}

		// Most costly in all first.
		void SortByValue(std::vector<TypeCount>& groups)
		{
			std::stable_sort(groups.begin(), groups.end(), [](const TypeCount& a, const TypeCount& b)
			{
				return a.Type->GetCost() * a.Count > b.Type->GetCost() * b.Count;
			});
		}

		bool ShownInCombat(const TechnoTypeClass* pType)
		{
			if (!pType || pType->DontScore)
				return false;

			if (pType->WhatAmI() == AbstractType::BuildingType)
			{
				const auto pBuildingType = static_cast<const BuildingTypeClass*>(pType);
				return !pBuildingType->Wall && !pBuildingType->Insignificant;
			}

			return true;
		}

		void LostTypes(const HouseClass* pHouse, std::vector<TypeCount>& out)
		{
			out.clear();
			const int index = pHouse->ArrayIndex;
			if (index < 0 || index >= static_cast<int>(Lost.Types.size()))
				return;

			for (const auto& [key, count] : Lost.Types[index])
			{
				const auto pType = TypeOfKind(key >> 16, key & 0xFFFF);
				if (count > 0 && ShownInCombat(pType))
					out.push_back({ pType, count });
			}

			SortByValue(out);
		}

		// Value of what the house has destroyed, from the game's kill counters by type.
		template <typename TType>
		int KilledValue(UnitTrackerClass& tracker, const DynamicVectorClass<TType*>& types)
		{
			if (tracker.InNetworkFormat)
				return 0;

			int value = 0;
			const int count = std::min(types.Count, static_cast<int>(std::size(tracker.UnitTotals)));
			for (int i = 0; i < count; ++i)
			{
				if (const int killed = tracker.UnitTotals[i])
					value += killed * types.Items[i]->GetCost();
			}

			return value;
		}

		template <typename TType>
		void AddKilled(UnitTrackerClass& tracker, const DynamicVectorClass<TType*>& types, std::vector<TypeCount>& out)
		{
			if (tracker.InNetworkFormat)
				return;

			const int count = std::min(types.Count, static_cast<int>(std::size(tracker.UnitTotals)));
			for (int i = 0; i < count; ++i)
			{
				if (const int killed = tracker.UnitTotals[i]; killed > 0 && ShownInCombat(types.Items[i]))
					out.push_back({ types.Items[i], killed });
			}
		}

		void KilledTypes(HouseClass* pHouse, std::vector<TypeCount>& out)
		{
			out.clear();
			AddKilled(pHouse->KilledUnitTypes, UnitTypeClass::Array, out);
			AddKilled(pHouse->KilledInfantryTypes, InfantryTypeClass::Array, out);
			AddKilled(pHouse->KilledAircraftTypes, AircraftTypeClass::Array, out);
			AddKilled(pHouse->KilledBuildingTypes, BuildingTypeClass::Array, out);
			SortByValue(out);
		}

		int DestroyedValue(HouseClass* pHouse)
		{
			return KilledValue(pHouse->KilledUnitTypes, UnitTypeClass::Array)
				+ KilledValue(pHouse->KilledInfantryTypes, InfantryTypeClass::Array)
				+ KilledValue(pHouse->KilledAircraftTypes, AircraftTypeClass::Array)
				+ KilledValue(pHouse->KilledBuildingTypes, BuildingTypeClass::Array);
		}

		// When each house's queue first ran short of money, by house index and queue.
		std::unordered_map<int, int> ShortSince;
		constexpr int NoFundsAfterFrames = 90;

		bool StuckForMoney(const HouseClass* pHouse, Slot slot, bool shortNow, int frame)
		{
			const int key = pHouse->ArrayIndex * static_cast<int>(Slot::Count) + static_cast<int>(slot);
			if (!shortNow)
			{
				ShortSince.erase(key);
				return false;
			}

			auto [it, added] = ShortSince.emplace(key, frame);
			if (frame < it->second)
				it->second = frame;

			return frame - it->second >= NoFundsAfterFrames;
		}

		// Ties: tech level, then cost, then name - as the build strip, but without its first rule (the
		// viewer's own side first), which would order each player's buildings by the observer's side.
		bool TechOrder(const TechnoTypeClass* a, const TechnoTypeClass* b)
		{
			if (a->TechLevel != b->TechLevel)
				return a->TechLevel < b->TechLevel;

			const int costA = a->GetCost();
			const int costB = b->GetCost();
			if (costA != costB)
				return costA < costB;

			return wcscmp(a->UIName ? a->UIName : L"", b->UIName ? b->UIName : L"") < 0;
		}

		// Units cheapest first.
		bool IsMiner(const TechnoTypeClass* pType)
		{
			return pType->WhatAmI() == AbstractType::UnitType
				&& (static_cast<const UnitTypeClass*>(pType)->Harvester || pType->ResourceGatherer);
		}

		// Buildings by their part in a build: construction yard, power, barracks, refinery and oil, war
		// factory, radar and airfield, naval yard, the rest - then the defences.
		int BuildingRank(const BuildingTypeClass* pType)
		{
			if (pType->BuildCat == BuildCat::Combat)
				return 9;
			if (pType->ConstructionYard)
				return 0;
			if (pType->PowerBonus > 0)
				return 1;
			if (pType->Factory == AbstractType::InfantryType)
				return 2;
			if (pType->Refinery || pType->ProduceCashAmount > 0)
				return 3;
			if (pType->Factory == AbstractType::UnitType && !pType->Naval)
				return 4;
			if (pType->Radar || pType->Factory == AbstractType::AircraftType)
				return 5;
			if (pType->Factory == AbstractType::UnitType)
				return 6;
			return 7;
		}

		void CollectUnits(std::vector<PlayerInfo>& players, std::vector<int>& rowOf)
		{
			for (const auto pTechno : TechnoClass::Array)
			{
				if (!pTechno || !pTechno->IsAlive || pTechno->Health <= 0 || !pTechno->Owner)
					continue;

				const int houseIndex = pTechno->Owner->ArrayIndex;
				if (houseIndex < 0 || houseIndex >= static_cast<int>(rowOf.size()) || rowOf[houseIndex] < 0)
					continue;

				const auto what = pTechno->WhatAmI();
				if (what == AbstractType::Building)
				{
					const auto pBuildingType = static_cast<const BuildingTypeClass*>(pTechno->GetTechnoType());
					if (pTechno->InLimbo || !pBuildingType || pBuildingType->Wall)
						continue;

					// A civilian building garrisoned by the player is not theirs; a captured tech building is.
					if (pBuildingType->CanBeOccupied && !pBuildingType->Capturable && !pBuildingType->NeedsEngineer)
						continue;

					auto& owner = players[rowOf[houseIndex]];
					if (pBuildingType->ProduceCashAmount > 0)
						++owner.Derricks;

					// A deployed miner - Yuri's slave miner, as its refinery - is still a miner.
					const auto pUndeploysInto = pBuildingType->UndeploysInto;
					if (pUndeploysInto && (pUndeploysInto->Harvester || pUndeploysInto->ResourceGatherer))
						++owner.Harvesters;

					owner.BuildingValue += pBuildingType->GetCost();
					AddToGroups(owner.Buildings, pBuildingType);
					continue;
				}

				// In limbo: inside a transport counts, still in the factory or dying does not.
				if (pTechno->InLimbo && !pTechno->Transporter)
					continue;

				const auto pType = pTechno->GetTechnoType();
				// Spawned aircraft, missiles and a slave miner's slaves belong to what made them.
				if (!pType || pType->Spawned || pType->MissileSpawn || pType->Slaved)
					continue;

				auto& player = players[rowOf[houseIndex]];
				if (what == AbstractType::Unit)
				{
					const auto pUnitType = static_cast<const UnitTypeClass*>(pType);
					if (pUnitType->Harvester || pType->ResourceGatherer)
					{
						++player.Harvesters;
						AddToGroups(player.Miners, pType);
						continue;
					}

					if (IsBaseUnit(pType))
						continue;
				}

				switch (what)
				{
				case AbstractType::Infantry: ++player.Infantry; break;
				case AbstractType::Aircraft: ++player.Aircraft; break;
				default: pType->Naval ? ++player.Ships : ++player.Vehicles; break;
				}

				player.Army += pType->GetCost();
				AddToGroups(player.Units, pType);
			}

			for (auto& player : players)
			{
				std::stable_sort(player.Units.begin(), player.Units.end(), UnitOrder);
				std::stable_sort(player.Buildings.begin(), player.Buildings.end(), BuildingOrder);
			}
		}
	}

	bool IsBaseUnit(const TechnoTypeClass* pType)
	{
		for (const auto pBase : RulesClass::Instance->BaseUnit)
		{
			if (pBase == pType)
				return true;
		}

		return false;
	}

	// Miners first, in the same place for every player; then the cheapest first.
	bool UnitOrder(const TypeCount& a, const TypeCount& b)
	{
		const bool minerA = IsMiner(a.Type);
		const bool minerB = IsMiner(b.Type);
		if (minerA != minerB)
			return minerA;

		const int costA = a.Type->GetCost();
		const int costB = b.Type->GetCost();
		return costA != costB ? costA < costB : TechOrder(a.Type, b.Type);
	}

	bool BuildingOrder(const TypeCount& a, const TypeCount& b)
	{
		const int rankA = BuildingRank(static_cast<const BuildingTypeClass*>(a.Type));
		const int rankB = BuildingRank(static_cast<const BuildingTypeClass*>(b.Type));
		return rankA != rankB ? rankA < rankB : TechOrder(a.Type, b.Type);
	}

	bool Collect(std::vector<PlayerInfo>& players, bool everyone)
	{
		const int frame = Unsorted::CurrentFrame;
		TrackFrame(frame);

		players.clear();
		int teamCount = 0;
		std::vector<int> rowOf(HouseClass::Array.Count, -1);

		for (const auto pHouse : HouseClass::Array)
		{
			if (!pHouse || !(everyone ? Playing(pHouse) : Listed(pHouse)))
				continue;

			SampleIncome(pHouse, frame);

			PlayerInfo player {};
			player.House = pHouse;
			player.Defeated = pHouse->Defeated;
			player.Credits = std::max(0, static_cast<int>(pHouse->Available_Money()));
			player.Income = IncomePerMinute(pHouse);
			player.PowerOutput = pHouse->PowerOutput;
			player.PowerDrain = pHouse->PowerDrain;
			player.Destroyed = DestroyedValue(pHouse);
			player.Lost = LostValue(pHouse);
			KilledTypes(pHouse, player.Killed);
			LostTypes(pHouse, player.LostByType);

			// As the game's own observer sidebar counts them.
			for (int i = 0; i < 20; ++i)
				player.Kills += pHouse->KilledUnitsOfHouses[i] + pHouse->KilledBuildingsOfHouses[i];
			player.Alive = pHouse->OwnedUnits + pHouse->OwnedBuildings + pHouse->OwnedInfantry + pHouse->OwnedAircraft;

			// Teams: allied with an earlier listed player, else a team of its own.
			player.Team = -1;
			for (const auto& other : players)
			{
				if (other.House->IsMutualAlly(pHouse))
				{
					player.Team = other.Team;
					break;
				}
			}

			if (player.Team < 0)
				player.Team = teamCount++;

			if (!player.Defeated)
			{
				for (int slot = 0; slot < static_cast<int>(Slot::Count); ++slot)
				{
					const auto s = static_cast<Slot>(slot);
					player.HasRow[slot] = GetRow(FactoryFor(pHouse, s), pHouse, s, player.Rows[slot]);
					auto& row = player.Rows[slot];
					const bool shortNow = player.HasRow[slot] && row.State == RowState::NoFunds;
					if (shortNow && !StuckForMoney(pHouse, s, true, frame))
						row.State = RowState::Building;
					else if (!shortNow)
						StuckForMoney(pHouse, s, false, frame);
				}

				for (const auto pSuper : pHouse->Supers)
				{
					if (!pSuper || !pSuper->IsPresent || !pSuper->Type || !pSuper->Type->ShowTimer)
						continue;

					const int left = pSuper->RechargeTimer.GetTimeLeft();
					player.Supers.push_back({ pSuper->Type, Seconds(left), pSuper->IsReady || left <= 0,
						pSuper->IsSuspended });
				}

				std::stable_sort(player.Supers.begin(), player.Supers.end(), [](const SuperInfo& a, const SuperInfo& b)
				{
					return a.Ready != b.Ready ? a.Ready : a.SecondsLeft < b.SecondsLeft;
				});
			}

			rowOf[pHouse->ArrayIndex] = static_cast<int>(players.size());
			players.push_back(std::move(player));
		}

		// Team numbers in the order the teams first appear.
		std::vector<int> renumber(teamCount, -1);
		int teams = 0;
		for (auto& player : players)
		{
			if (renumber[player.Team] < 0)
				renumber[player.Team] = teams++;

			player.Team = renumber[player.Team];
		}

		const bool showTeams = teams > 1 && teams < static_cast<int>(players.size());
		std::stable_sort(players.begin(), players.end(), [](const PlayerInfo& a, const PlayerInfo& b)
		{
			return a.Team < b.Team;
		});

		for (int i = 0; i < static_cast<int>(players.size()); ++i)
			rowOf[players[i].House->ArrayIndex] = i;

		CollectUnits(players, rowOf);
		return showTeams;
	}

	void OnPaid(const HouseClass* pHouse, int amount, uintptr_t returnAddress)
	{
		switch (returnAddress)
		{
		case 0x4CA04B: // FactoryClass::Abandon: production cancelled
		case 0x446E94: // BuildingClass::Grand_Opening: a free unit that could not be placed
		case 0x446EE2:
		case 0x686A78: // Read_Scenario_INI: the AI's starting bonus
			return;
		default:
			break;
		}

		const int index = pHouse->ArrayIndex;
		if (index < 0 || amount <= 0)
			return;

		if (index >= static_cast<int>(Earned.size()))
			Earned.resize(index + 1);

		Earned[index] += amount;
	}

	void OnKilled(TechnoClass* pVictim, ObjectClass* pSource)
	{
		if (!pSource || !pVictim->Owner)
			return;

		const auto pType = pVictim->GetTechnoType();
		if (!pType || pType->DontScore)
			return;

		if (pVictim->WhatAmI() == AbstractType::Building && pType->Insignificant)
			return;

		AddLost(pVictim->Owner, pType);
	}

	void Forget()
	{
		ShortSince.clear();
		Income.clear();
	}
}

// HouseClass::Refund_Money: every payment to a house; the return address says what for.
DEFINE_HOOK(0x4F9950, HouseClass_RefundMoney_ObserverIncome, 0xA)
{
	GET(HouseClass*, pHouse, ECX);
	GET_STACK(uintptr_t, returnAddress, 0x0);
	GET_STACK(int, amount, 0x4);

	ObserverModel::OnPaid(pHouse, amount, returnAddress);
	return 0;
}

// TechnoClass::Record_The_Kill_Object, past its prologue: the object in ESI, what killed it at
// [esp+14h].
DEFINE_HOOK(0x702D46, TechnoClass_RecordTheKill_ObserverLost, 0x8)
{
	GET(TechnoClass*, pVictim, ESI);
	GET_STACK(ObjectClass*, pSource, 0x14);

	ObserverModel::OnKilled(pVictim, pSource);
	return 0;
}
