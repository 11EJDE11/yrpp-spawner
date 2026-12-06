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

#include "Spawner.h"
#include <Replay/ReplaySystem.h>

#include <CCFileClass.h>
#include <HouseClass.h>
#include <PacketClass.h>
#include <ScenarioClass.h>
#include <SessionClass.h>
#include <Unsorted.h>
#include <Utilities/Debug.h>
#include <Utilities/Macro.h>
#include "Limits.h"

#include <algorithm>
#include <vector>

bool __forceinline IsStatisticsEnabled()
{
	// Never in a launch made to watch a replay: watching a game to its win/lose screen, or finishing
	// one taken over from playback, would otherwise overwrite the real stats.dmp.
	if (Spawner::Enabled && !SessionClass::IsCampaign() && !ReplaySystem::IsPlaybackRequested())
		return Main::GetConfig()->WriteStatistics || Spawner::GetConfig()->WriteStatistics;

	return false;
}

// A replacement frame queue (V5) ending the game on a lost connection: what Queue_AI_Multiplayer
// does on its own connection-lost path (0x648285), behind the same gate as the hooks on it.
void SendStatisticsOnNetworkAbort()
{
	if (!IsStatisticsEnabled() && SessionClass::Instance.GameMode != GameMode::Internet)
		return;

	Game::Network::ConnectionLost = 1;
	Game::RegisterGameEndTime();
	Game::SendStatisticsPacket();
}

// Write stats.dmp
DEFINE_HOOK(0x6C856C, SendStatisticsPacket_WriteStatisticsDump, 0x5)
{
	GET(void*, buf, EAX);
	const int lengthOfPacket = *reinterpret_cast<int*>(0xB0BD90);

	// A recording keeps the packet whether or not stats.dmp is written.
	ReplaySystem::RecordStatisticsPacket(buf, lengthOfPacket);

	if (IsStatisticsEnabled())
	{
		CCFileClass statsFile = CCFileClass("stats.dmp");
		if (statsFile.Open(FileAccessMode::Write))
		{
			statsFile.WriteBytes(buf, lengthOfPacket);
			statsFile.Close();
		}

		bool& bStatisticsPacketSent = *reinterpret_cast<bool*>(0xA8F900);
		bStatisticsPacketSent = true;

		return 0x6C87B8;
	}

	return 0;
}

#pragma region Players past 8

// Send_Statistics_Packet (0x6C6F50) puts the players it reports in an 8-entry array on its stack
// ([esp+0x68], with their results at [esp+0x88]), sorts them by name with the local player first, and then
// writes each one's fields (0x6C790E-0x6C855C) named by a character, '0' + its place. In a game of more than
// 8 players every player is kept here; the engine's pass writes the first 8, and then the same pass runs
// again over each next 8 in the stack arrays, the names going on past '9' (':', ';' ... 'M'), so the
// packet holds every player as the engine would have written them with room for all.
namespace StatisticsPlayers
{
	std::vector<HouseClass*> All;
	int Offset = 0;       // the place of the first player in the stack arrays
	bool Batching = false;
	int SpidGlobal = 0;   // the place SPID names (the engine's [esp+0x34])

	using NameCompare = int(__cdecl*)(const char*, const char*);
	const auto Compare = reinterpret_cast<NameCompare>(0x7C8D20);

	const char* NameOf(const HouseClass* pHouse)
	{
		return reinterpret_cast<const char*>(pHouse) + 0x15FF4;
	}

	// The result the engine gives each player at 0x6C75DD.
	int ResultOf(const HouseClass* pHouse)
	{
		const auto* p = reinterpret_cast<const unsigned char*>(pHouse);
		if (!*reinterpret_cast<const bool*>(0xA8B8C1)) // SawCompletion
			return 8;
		if (p[0x208])
			return 2;
		if (p[0x248] || p[0x247])
			return 0x210;
		return p[0x1F5] ? 0x200 : 0x100;
	}

	void LoadBatch(REGISTERS* R)
	{
		const int count = std::min(8, static_cast<int>(All.size()) - Offset);
		for (int i = 0; i < 8; ++i)
		{
			HouseClass* pHouse = i < count ? All[Offset + i] : nullptr;
			R->Stack<HouseClass*>(0x68 + i * 4, pHouse);
			R->Stack<int>(0x88 + i * 4, pHouse ? ResultOf(pHouse) : 0);
		}
		R->Stack<int>(0x2C, count);
		R->Stack<int>(0x30, 0);
		R->Stack<int>(0x34, SpidGlobal - Offset);
	}
}

// Send AI player
// Dont send observer
// Every player it sends is kept for the passes past the first 8.
DEFINE_HOOK(0x6C73F8, SendStatisticsPacket_HouseFilter, 0x6)
{
	enum { Send = 0x6C7406, DontSend = 0x6C7414 };
	using namespace StatisticsPlayers;

	GET(HouseClass*, pHouse, EAX);
	GET_STACK(int, playerCount, STACK_OFFSET(0x83A4, -0x8378));

	if (HouseClass::Array.Count > 0 && pHouse == HouseClass::Array.GetItem(0))
		All.clear();

	bool send;
	if (IsStatisticsEnabled())
	{
		const bool isMultiplayPassive = (pHouse && pHouse->Type && pHouse->Type->MultiplayPassive);
		const bool isObserver = (pHouse && pHouse->IsInitiallyObserver());
		send = !isMultiplayPassive && !isObserver;
	}
	else
	{
		// The engine's own test: the byte at +0x1EC, and not the observer.
		send = pHouse && *(reinterpret_cast<const char*>(pHouse) + 0x1EC)
			&& pHouse != *reinterpret_cast<HouseClass**>(0xAC1198);
	}

	if (send && static_cast<int>(All.size()) < Limits::MaxHouses)
		All.push_back(pHouse);

	return send && playerCount < 8 ? Send : DontSend;
}

// After the sort by name (0x6C7428) and the local player's move to the front (0x6C7479), at the SPID search:
// with more than 8 players, sort and move all of them the same way, find SPID among all, put the first 8
// in the stack array and give PLRS (pushed from ebp at 0x6C74E9) the full count.
DEFINE_HOOK(0x6C74AA, SendStatisticsPacket_AllPlayers, 0x6)
{
	enum { Search = 0x6C74B0, Searched = 0x6C74DB };
	using namespace StatisticsPlayers;

	Offset = 0;
	Batching = false;

	const int n = static_cast<int>(All.size());
	if (n <= 8)
	{
		// The stolen code: xor esi, esi; test ebp, ebp; jbe Searched.
		R->ESI(0);
		return R->EBP() ? Search : Searched;
	}

	for (int pass = 0; pass < n; ++pass)
	{
		for (int j = 1; j < n - pass; ++j)
		{
			if (Compare(NameOf(All[j - 1]), NameOf(All[j])) > 0)
				std::swap(All[j - 1], All[j]);
		}
	}

	for (int j = 1; j < n; ++j)
	{
		if (Compare(NameOf(All[j]), reinterpret_cast<const char*>(0xB779E0)) == 0)
			std::swap(All[0], All[j]);
	}

	SpidGlobal = R->Stack<int>(0x34);
	for (int j = 0; j < n; ++j)
	{
		if (Compare(NameOf(All[j]), reinterpret_cast<const char*>(0xB77830)) == 0)
		{
			SpidGlobal = j;
			break;
		}
	}

	Batching = true;
	LoadBatch(R);
	R->EBP(n);
	R->ESI(0);
	Debug::Log("[PlayerLimit] Statistics: %d players, written 8 at a time\n", n);
	return Searched;
}

// The name of a player's fields: '0' + its place among all of them.
DEFINE_HOOK(0x6C7916, SendStatisticsPacket_PlayerChar, 0x5)
{
	const int place = StatisticsPlayers::Offset + static_cast<int>(R->EAX() & 0xFF);
	R->EBX((R->EBX() & ~0xFFu) | static_cast<BYTE>('0' + place));
	return 0x6C791B;
}

// TID: the player's place (or, in mode 2, its team), among all of them.
DEFINE_HOOK(0x6C79FE, SendStatisticsPacket_TeamId, 0x7)
{
	GET(HouseClass*, pHouse, ESI);
	int team = R->Stack<int>(0x30) + StatisticsPlayers::Offset;
	if (R->EAX() == 2)
		team = *reinterpret_cast<const int*>(reinterpret_cast<const char*>(pHouse) + 0x204);
	R->EDI(team);
	return 0x6C7A0D;
}

// After the last player of a pass: the next 8, from the top of the pass.
DEFINE_HOOK(0x6C855C, SendStatisticsPacket_NextPlayers, 0x5)
{
	using namespace StatisticsPlayers;

	if (Batching && Offset + 8 < static_cast<int>(All.size()))
	{
		Offset += 8;
		LoadBatch(R);
		R->EBP(0);
		return 0x6C790E;
	}

	Offset = 0;
	Batching = false;
	return 0;
}

#pragma endregion

// Use GameStockKeepingUnit instead IsWordDominationTour for GSKU Field
DEFINE_HOOK(0x6C7053, SendStatisticsPacket_SaveGameStockKeepingUnit, 0x6)
{
	if (IsStatisticsEnabled())
		return 0x6C7030;

	return 0;
}

// Add Field HASH
// And use UIMapName instead ScenarioName for SCEN Field
DEFINE_HOOK(0x6C735E, SendStatisticsPacket_AddField_HASH, 0x5)
{
	if (IsStatisticsEnabled())
	{
		LEA_STACK(PacketClass*, pPacket, STACK_OFFSET(0x83A4, -0x8394));
		pPacket->AddField<wchar_t*>((char*)"SCEN", Spawner::GetConfig()->UIMapName, sizeof(Spawner::GetConfig()->UIMapName));
		pPacket->AddField<char*>((char*)"HASH", Spawner::GetConfig()->MapHash);
		return 0x6C737D;
	}

	return 0;
}

// Add Field MYID
DEFINE_HOOK(0x6C7921, SendStatisticsPacket_AddField_MyId, 0x6)
{
	if (IsStatisticsEnabled())
	{
		LEA_STACK(PacketClass*, pPacket, STACK_OFFSET(0x83A8, -0x8394));
		GET(HouseClass*, pHouse, ESI);
		GET(char, id, EBX);

		if (pHouse == HouseClass::CurrentPlayer)
		{
			pPacket->AddField<LONG>((char*)"MYID", id - '0');
			pPacket->AddField<DWORD>((char*)"NKEY", 0);
			pPacket->AddField<DWORD>((char*)"SKEY", 0);
		}
	}

	return 0;
}

// Add Player Fields
DEFINE_HOOK(0x6C7989, SendStatisticsPacket_AddField_ALY, 0x6)
{
	if (IsStatisticsEnabled())
	{
		LEA_STACK(PacketClass*, pPacket, STACK_OFFSET(0x83A4, -0x8394));
		GET(HouseClass*, pHouse, ESI);
		const char id = *reinterpret_cast<char*>(0x841F43);

		char fieldALY[] = "ALY*";
		fieldALY[3] = id;
		pPacket->AddField<DWORD>(fieldALY, pHouse->Allies.data);

		char fieldBSP[] = "BSP*";
		fieldBSP[3] = id;
		pPacket->AddField<DWORD>(fieldBSP, pHouse->GetSpawnPosition());
	}

	return 0;
}

// The game's duration (DURA, and AFPS from it) is EAX, the system timer now, minus ECX. Measure it
// with the scenario's elapsed timer instead of GameTimer, which started before the map loaded.
// ElapsedTimer is the engine's TTimerClass<SystemTimerClass>: Started at +0 and Accumulated at +8,
// which YRpp names StartTime and TimeLeft. Do_Win stops it, adding the time so far to Accumulated,
// and Resume_Game restarts a stopped one from now, so Started alone counts only from the restart:
// a few seconds, and thousands of frames a second.
DEFINE_HOOK(0x6C882A, RegisterGameEndTime_CorrectDuration, 0x6)
{
	if (IsStatisticsEnabled())
	{
		GET(const int, now, EAX);
		const auto& timer = ScenarioClass::Instance->ElapsedTimer;

		int elapsed = timer.TimeLeft;
		if (timer.StartTime != -1)
			elapsed += now - timer.StartTime;

		R->ECX(now - elapsed);
		return 0x6C882A + 0x6;
	}

	return 0;
}

// The engine only counts captured buildings and crates in Internet games; count them in every
// recorded game. Score tracking only.
bool __forceinline ShouldCountForStatistics()
{
	return IsStatisticsEnabled()
		|| SessionClass::Instance.GameMode == GameMode::Internet
		|| ReplaySystem::IsRecordingActive();
}

DEFINE_HOOK(0x448524, BuildingClass_Captured_SendStatistics, 0x7)
{
	enum { Send = 0x44852D, DontSend = 0x448559 };

	return ShouldCountForStatistics()
		? Send
		: DontSend;
}

// CellClass::Goodie_Check, before the crate count is incremented. Like captured buildings above,
// the game only counts crates in Internet games, and spawner games are LAN games.
DEFINE_HOOK(0x481D6B, CellClass_GoodieCheck_CountCrate, 0x7)
{
	enum { Count = 0x481D74, DontCount = 0x481D86 };

	return ShouldCountForStatistics()
		? Count
		: DontCount;
}

DEFINE_HOOK(0x55D0FB, AuxLoop_SendStatistics_1, 0x5)
{
	enum { Send = 0x55D100, DontSend = 0x55D123 };

	return IsStatisticsEnabled() || (SessionClass::Instance.GameMode == GameMode::Internet)
		? Send
		: DontSend;
}

DEFINE_HOOK(0x55D189, AuxLoop_SendStatistics_2, 0x5)
{
	enum { Send = 0x55D18E, DontSend = 0x55D1B1 };

	return IsStatisticsEnabled() || (SessionClass::Instance.GameMode == GameMode::Internet)
		? Send
		: DontSend;
}

DEFINE_HOOK(0x64C7FA, ExecuteDoList_SendStatistics_1, 0x6)
{
	enum { Send = 0x64C802, DontSend = 0x64C850 };

	return IsStatisticsEnabled() || (SessionClass::Instance.GameMode == GameMode::Internet)
		? Send
		: DontSend;
}

DEFINE_HOOK(0x64C81E, ExecuteDoList_SendStatistics_2, 0x6)
{
	enum { Send = 0x64C826, DontSend = 0x64C850 };

	return IsStatisticsEnabled() || (SessionClass::Instance.GameMode == GameMode::Internet)
		? Send
		: DontSend;
}

DEFINE_HOOK(0x64C84B, ExecuteDoList_SendStatistics_3, 0x5)
{
	Game::RegisterGameEndTime();
	Game::SendStatisticsPacket();

	return 0x64C84B + 0x5;
}

DEFINE_HOOK(0x647AE8, QueueAIMultiplayer_SendStatistics_1, 0x7)
{
	enum { Send = 0x647AF5, DontSend = 0x6482A6 };

	return IsStatisticsEnabled() || (SessionClass::Instance.GameMode == GameMode::Internet)
		? Send
		: DontSend;
}

DEFINE_HOOK(0x64823C, QueueAIMultiplayer_SendStatistics_2, 0x5)
{
	Debug::LogGame(reinterpret_cast<char*>(0x8373BC) /* "Failure executing DoList\n" */);

	enum { Send = 0x648257, DontSend = 0x64825C };

	return IsStatisticsEnabled() || (SessionClass::Instance.GameMode == GameMode::Internet)
		? Send
		: DontSend;
}

DEFINE_HOOK(0x64827D, QueueAIMultiplayer_SendStatistics_3, 0x6)
{
	enum { Send = 0x648285, DontSend = 0x6482A6 };

	return IsStatisticsEnabled() || (SessionClass::Instance.GameMode == GameMode::Internet)
		? Send
		: DontSend;
}

DEFINE_HOOK(0x648089, QueueAIMultiplayer_SendStatistics_4, 0x5)
{
	enum { Send = 0x64808E, DontSend = 0x648093 };

	return IsStatisticsEnabled() || (SessionClass::Instance.GameMode == GameMode::Internet)
		? Send
		: DontSend;
}

DEFINE_HOOK(0x64B2E4, KickPlayerNow_SendStatistics, 0x7)
{
	enum { Send = 0x64B2ED, DontSend = 0x64B352 };

	return IsStatisticsEnabled() || (SessionClass::Instance.GameMode == GameMode::Internet)
		? Send
		: DontSend;
}
