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

// Send AI player
// Dont send observer
// The packet's players go into an 8-entry array on the stack (and its per-player fields are named by one
// digit): in a game of more than 8 players the first 8 are sent, the humans first.
DEFINE_HOOK(0x6C73F8, SendStatisticsPacket_HouseFilter, 0x6)
{
	enum { Send = 0x6C7406, DontSend = 0x6C7414 };

	GET_STACK(int, playerCount, STACK_OFFSET(0x83A4, -0x8378));
	if (playerCount >= 8)
		return DontSend;

	if (IsStatisticsEnabled())
	{
		GET(HouseClass*, pHouse, EAX);

		const bool isMultiplayPassive = (pHouse && pHouse->Type && pHouse->Type->MultiplayPassive);
		const bool isObserver = (pHouse && pHouse->IsInitiallyObserver());

		return (isMultiplayPassive || isObserver)
			? DontSend
			: Send;
	}

	return 0;
}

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
