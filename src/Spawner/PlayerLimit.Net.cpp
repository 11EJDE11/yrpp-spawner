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

// More than 8 human players: the engine's network state is sized for 8.
//
// The IPX manager (0xA8E9C0) holds 7 connections in the middle of the object, and a dozen arrays are
// sized for 7 connections or 8 houses (the lockstep's sync state, latency, MPStats, the megamission
// caches, kick votes, chat mask, ...). For a game of more than 8 players they are moved into this DLL,
// bigger, by rewriting the addresses in the instructions that use them: every site is listed in
// PlayerLimit.NetSites.h (from max-players-report/netpatch.json) with the bytes it must have, and if
// any one differs nothing is written and the game stays as it was (8 humans at most).
//
// The IPX manager is copied whole, with room for 32 connections in front of it: its Connection[]
// moves from this+0x28 to this-0x80, which the 8-bit displacements can still reach, so the
// instructions keep their length.

#include "PlayerLimit.h"
#include "PlayerLimit.NetSites.h"
#include "Limits.h"
#include "Spawner.h"

#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <IPXManagerClass.h>
#include <ProgressScreenClass.h>
#include <SessionClass.h>
#include <TheirSync.h>
#include <Unsorted.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace
{
	constexpr DWORD OldIpx = 0xA8E9C0;
	constexpr int IpxSize = 0xAC;
	constexpr int IpxConnectionsBefore = 0x80;  // 32 pointers in front of the object
	constexpr int Connections = 32;              // room for; the engine creates at most Limits::MaxPeers
	constexpr int Houses = 32;
	constexpr DWORD Session = 0xA8B238;

	struct Moved
	{
		const char* Name;
		DWORD OldBase;
		int Elem;
		int OldCount;
		int NewCount;
		const NetSites::ArrayRef* Sites;
		size_t SiteCount;
		std::vector<unsigned char> Storage;

		DWORD NewBase() const { return reinterpret_cast<DWORD>(Storage.data()); }
	};

	template <size_t N>
	Moved Array(const char* name, DWORD oldBase, int elem, int oldCount, int newCount, const NetSites::ArrayRef (&sites)[N])
	{
		Moved moved { name, oldBase, elem, oldCount, newCount, sites, N, {} };
		moved.Storage.assign(static_cast<size_t>(elem) * newCount + 16, 0);
		return moved;
	}

	struct Write
	{
		DWORD Addr;
		int Size;
		DWORD Old;
		DWORD New;
	};

	alignas(16) unsigned char IpxBlock[IpxConnectionsBefore + IpxSize + 0x10];
	std::vector<Moved> Arrays;
	bool Done = false;

	// Sites a spawner hook covers: the hook uses the moved object or array itself.
	bool CoveredByHook(DWORD addr)
	{
		switch (addr)
		{
		case 0x55F667: // MPDebugPrint_DrawEventQueueDelay: mov ecx, Ipx
		case 0x648EA8: // WaitForPlayers_HideName: mov ecx, Ipx
		case 0x69B01A: // SessionClass_Callback_NoProgressWaitOnLoad: mov ecx, Ipx
		case 0x6497DC: // WaitForPlayers_CommandStallStat_Fix: ++MPStats[i].CommandCoundStalls
		case 0x64AD44: // KickVote_Record below: voters[target][n] = voter
			return true;
		default:
			return false;
		}
	}

	DWORD Read(DWORD addr, int size)
	{
		DWORD value = 0;
		memcpy(&value, reinterpret_cast<const void*>(addr), size);
		return value;
	}

	const Moved* Find(const char* name)
	{
		for (const auto& moved : Arrays)
		{
			if (!strcmp(moved.Name, name))
				return &moved;
		}
		return nullptr;
	}

	// The new value of an engine constant that holds the size of a moved table.
	bool CountValue(const NetSites::Count& count, DWORD& value)
	{
		const std::string array = count.Array;
		if (array == "ipx")
			value = count.Size == 1 ? Limits::MaxPeers : Connections; // the cap / the constructor's clear
		else if (array == "TheirSync" || array == "SyncBarCopy" || array == "PlayerLatency")
			value = Connections;
		else if (array == "MPStats")
			value = count.Old == 0xD0 ? Connections * 0x68 / 4 : Connections;
		else if (array == "MegamissionCounts" || array == "KickVotes")
			value = Houses;
		else if (array == "KickVoters")
			value = Houses * 8;
		else if (array == "OtherPlayersMangledPorts")
			value = Houses - 1;
		else
			return false;
		return true;
	}

	void WriteCode(DWORD addr, int size, DWORD value)
	{
		DWORD protect = 0;
		VirtualProtect(reinterpret_cast<void*>(addr), size, PAGE_EXECUTE_READWRITE, &protect);
		memcpy(reinterpret_cast<void*>(addr), &value, size);
		VirtualProtect(reinterpret_cast<void*>(addr), size, protect, &protect);
	}
}

bool PlayerLimit::NetArraysMoved()
{
	return Done;
}

bool PlayerLimit::MoveNetArrays()
{
	if (Done)
		return true;

	Arrays.clear();
	Arrays.push_back(Array("TheirSync", 0xAFA358, 24, 7, Connections, NetSites::TheirSync));
	Arrays.push_back(Array("SyncBarCopy", 0xAFA278, 24, 7, Connections, NetSites::SyncBarCopy));
	Arrays.push_back(Array("PlayerLatency", 0xA8DB7C, 4, 8, Connections, NetSites::PlayerLatency));
	Arrays.push_back(Array("MPStats", 0xA8B574, 0x68, 8, Connections, NetSites::MPStats));
	Arrays.push_back(Array("MegamissionCache", 0xAFA468, 640, 64, Houses * 8, NetSites::MegamissionCache));
	Arrays.push_back(Array("MegamissionCounts", 0xAC50FC, 4, 64, Houses * 8, NetSites::MegamissionCounts));
	Arrays.push_back(Array("KickVotes", 0xA8BB40, 4, 8, Houses, NetSites::KickVotes));
	Arrays.push_back(Array("KickVoters", 0xA8BB60, 4, 64, Houses * 8, NetSites::KickVoters));
	Arrays.push_back(Array("RouterResponseTimes", 0xAC5210, 4, 8, Connections, NetSites::RouterResponseTimes));
	Arrays.push_back(Array("OtherPlayersMangledPorts", 0xA8E2B2, 2, 8, Houses, NetSites::OtherPlayersMangledPorts));
	Arrays.push_back(Array("ChatMask", 0xA8D108, 1, 8, Houses, NetSites::ChatMask));

	const DWORD newIpx = reinterpret_cast<DWORD>(IpxBlock) + IpxConnectionsBefore;

	std::vector<Write> writes;
	for (const auto& ref : NetSites::IpxObject)
	{
		if (!CoveredByHook(ref.Addr))
			writes.push_back({ ref.Addr + ref.Offset, 4, ref.Old, newIpx + ref.FieldOffset });
	}

	for (const auto& ref : NetSites::IpxConnection)
		writes.push_back({ ref.Addr + ref.Offset, 1, ref.Old, ref.New });

	for (const auto& moved : Arrays)
	{
		for (size_t i = 0; i < moved.SiteCount; ++i)
		{
			const auto& ref = moved.Sites[i];
			if (CoveredByHook(ref.Addr))
				continue;

			DWORD value = 0;
			switch (ref.Kind)
			{
			case 0: value = moved.NewBase() + ref.Delta; break;
			case 1: value = moved.NewBase() + moved.Elem * moved.NewCount + ref.PastEnd; break;
			case 2: value = moved.NewBase() + ref.Delta - Session; break;
			case 3: value = moved.NewBase() + 0x28 + IpxConnectionsBefore; break;
			}
			writes.push_back({ ref.Addr + ref.Offset, 4, ref.Old, value });
		}
	}

	for (const auto& count : NetSites::Counts)
	{
		DWORD value = 0;
		if (CountValue(count, value))
			writes.push_back({ count.Addr + count.Offset, count.Size, count.Old, value });
	}

	// Everything must be as expected before anything is written.
	int mismatches = 0;
	for (const auto& write : writes)
	{
		const DWORD now = Read(write.Addr, write.Size);
		if (now != write.Old)
		{
			if (mismatches++ < 10)
				Debug::Log("[PlayerLimit] net site 0x%X holds 0x%X, not 0x%X: not moving the network arrays\n", write.Addr, now, write.Old);
		}
	}

	if (mismatches)
	{
		Debug::Log("[PlayerLimit] %d of %d net sites differ; this game stays at 8 humans at most\n", mismatches, (int)writes.size());
		Arrays.clear();
		return false;
	}

	// The state as it is now, then the room for the rest.
	memset(IpxBlock, 0, sizeof(IpxBlock));
	memcpy(IpxBlock + IpxConnectionsBefore, reinterpret_cast<const void*>(OldIpx), IpxSize);
	memcpy(IpxBlock, reinterpret_cast<const void*>(OldIpx + 0x28), 7 * sizeof(void*));

	for (auto& moved : Arrays)
	{
		memcpy(moved.Storage.data(), reinterpret_cast<const void*>(moved.OldBase), static_cast<size_t>(moved.Elem) * moved.OldCount);

		if (!strcmp(moved.Name, "KickVoters"))
			memset(moved.Storage.data() + 64 * 4, 0xFF, static_cast<size_t>(moved.NewCount - 64) * 4);

		// MPStats entries end in an IPAddressClass the session's constructor built: give the new ones a copy.
		if (!strcmp(moved.Name, "MPStats"))
		{
			for (int i = moved.OldCount; i < moved.NewCount; ++i)
				memcpy(moved.Storage.data() + i * 0x68 + 0x5C, moved.Storage.data() + 0x5C, 0x68 - 0x5C);
		}
	}

	for (const auto& write : writes)
		WriteCode(write.Addr, write.Size, write.New);

	FlushInstructionCache(GetCurrentProcess(), nullptr, 0);

	IPXManagerClass::InstancePtr = reinterpret_cast<IPXManagerClass*>(newIpx);
	IPXManagerClass::ConnectionOffset = -IpxConnectionsBefore;
	IPXManagerClass::ConnectionCapacity = Connections;

	TheirSync::Array = reinterpret_cast<TheirSync*>(Find("TheirSync")->NewBase());
	TheirSync::Count = Connections;
	SessionClass::MPStatsPtr = reinterpret_cast<SessionClass::MPStatsEntry*>(Find("MPStats")->NewBase());
	SessionClass::MPStatsCount = Connections;
	SessionClass::KickVotesPtr = reinterpret_cast<int*>(Find("KickVotes")->NewBase());
	SessionClass::KickVotesCount = Houses;
	SessionClass::KickVotersPtr = reinterpret_cast<int*>(Find("KickVoters")->NewBase());
	Game::ChatMask = reinterpret_cast<byte*>(Find("ChatMask")->NewBase());
	Game::ChatMaskCount = Houses;

	Done = true;
	Debug::Log("[PlayerLimit] moved the network state for up to %d connections and %d houses (%d sites)\n",
		Limits::MaxPeers, Houses, (int)writes.size());
	return true;
}

// Packet_64AD10 records a kick vote: voters[target * 8 + n] = voter, then ++votes[target]. A row holds 8
// voters; more would land in the next house's row, so the 9th and later are counted but not listed.
// eax = n (votes so far), esi = target, ecx = voter.
DEFINE_HOOK(0x64AD41, KickVote_Record, 0xA)
{
	GET(int, votes, EAX);
	GET(int, target, ESI);
	GET(int, voter, ECX);

	if (votes >= 0 && votes < 8 && target >= 0 && target < SessionClass::KickVotesCount)
		SessionClass::KickVoters()[target * 8 + votes] = voter;

	return 0x64AD4B;
}

#pragma region Loading screen

// ProgressScreenClass keeps the players' loading progress in a double[8] inside the object, indexed by
// the player's place in the player list, with the screen's other fields right behind it. The screen
// itself is given at most 8 players (it draws 8); the progress of players 8 and up is kept here. The
// load wait (Scenario_Load_Wait) reads all of them through Progress_Left and Get_Player_Progress, which
// are replaced, so nobody starts before the last player has loaded.
namespace
{
	int ProgressPlayers = 0;               // the game's real count
	double MoreProgress[Limits::MaxPlayers] = {};

	__declspec(naked) void ProgressCallback_Return()
	{
		__asm
		{
			retn 14h
		}
	}

	double Progress(const ProgressScreenClass* pScreen, int player)
	{
		if (player < 8)
			return pScreen->PlayerProgresses[player];
		return player < (int)std::size(MoreProgress) ? MoreProgress[player] : 0.0;
	}
}

double PlayerLimit::LoadProgress(int player)
{
	return Progress(&ProgressScreenClass::Instance, player);
}

// ProgressScreenClass::Init (thiscall; the player count is the byte argument at [esp+0xC]).
DEFINE_HOOK(0x642A60, ProgressScreenClass_Init_AtMost8, 0x5)
{
	GET_STACK(char, players, 0xC);
	ProgressPlayers = players;
	std::fill(std::begin(MoreProgress), std::end(MoreProgress), 0.0);
	if (players > 8)
		R->Stack<char>(0xC, 8);
	return 0;
}

// ProgressScreenClass' progress callback (thiscall: player, percent, ?; ret 0x14): players 8 and up here.
DEFINE_HOOK(0x643C50, ProgressScreenClass_Progress_AtMost8, 0x6)
{
	GET(ProgressScreenClass*, pScreen, ECX);
	GET_STACK(int, player, 0x4);
	GET_STACK(double, percent, 0x8);

	if (player >= 0 && player < 8)
		return 0;

	if (player < (int)std::size(MoreProgress))
		MoreProgress[player] = std::min(pScreen->MainProgress * 0.01 * percent, pScreen->MainProgress);

	return reinterpret_cast<DWORD>(&ProgressCallback_Return);
}

// ProgressScreenClass_Progress_Left (0x6433D0): everyone's progress, as a fraction.
static double __fastcall ProgressScreen_ProgressLeft(ProgressScreenClass* pThis, void*)
{
	const int players = std::max(ProgressPlayers, (int)pThis->TotalPlayers);
	if (players <= 0 || pThis->MainProgress == 0.0)
		return 0.0;

	double sum = 0.0;
	for (int i = 0; i < players; ++i)
		sum += Progress(pThis, i);

	return sum / players / pThis->MainProgress;
}
DEFINE_FUNCTION_JUMP(LJMP, 0x6433D0, ProgressScreen_ProgressLeft);

// ProgressScreenClass::Get_Player_Progress (0x643E90).
static double __fastcall ProgressScreen_PlayerProgress(ProgressScreenClass* pThis, void*, int player)
{
	const int players = std::max(ProgressPlayers, (int)pThis->TotalPlayers);
	if (player >= players || pThis->MainProgress == 0.0)
		return pThis->MainProgress;

	return Progress(pThis, player) / pThis->MainProgress;
}
DEFINE_FUNCTION_JUMP(LJMP, 0x643E90, ProgressScreen_PlayerProgress);

#pragma endregion

#pragma region Wait-for-players dialog

// The wait dialog (234) draws a sync bar for each player into one of 8 controls (control IDs at
// 0x837320, by player). In a game of more than 8 players it draws the first 8. Both reads of the
// player count in its bar loop (dialog_64A7B0) are "mov eax, Players.ActiveCount".
namespace
{
	int WaitDialogRows()
	{
		return std::min(NodeNameType::Array.Count, 8);
	}
}

DEFINE_HOOK(0x64A7B3, WaitDialog_Bars_Count, 0x5)
{
	R->EAX(WaitDialogRows());
	return 0x64A7B8;
}

DEFINE_HOOK(0x64AA7B, WaitDialog_Bars_CountAgain, 0x5)
{
	R->EAX(WaitDialogRows());
	return 0x64AA80;
}

#pragma endregion

#pragma region Megamission cache index

// Breakup_Receive_Packet files a received megamission by "slot + 8 * house", both bytes from the packet
// and unchecked. With the cache moved, one out of range goes to the last entry (house 31, slot 7:
// Special's, which never sends) instead of past the table.
namespace
{
	int SafeMegamissionIndex(int slot, int house)
	{
		if (Done && (slot < 0 || slot >= 8 || house < 0 || house >= Houses))
			return Houses * 8 - 1;
		return slot + 8 * house;
	}
}

// lea esi, [eax + edx*8]; mov [esp+0x2C], esi  (eax = slot, edx = house)
DEFINE_HOOK(0x64BF77, BreakupReceivePacket_NewIndex, 0x7)
{
	GET(int, slot, EAX);
	GET(int, house, EDX);
	const int index = SafeMegamissionIndex(slot, house);
	R->ESI(index);
	R->Stack<int>(0x2C, index);
	return 0x64BF7E;
}

// lea esi, [edi + eax*8]; or eax, -1  (edi = slot, eax = house)
DEFINE_HOOK(0x64C10D, BreakupReceivePacket_ReuseIndex, 0x6)
{
	GET(int, slot, EDI);
	GET(int, house, EAX);
	R->ESI(SafeMegamissionIndex(slot, house));
	R->EAX(-1);
	return 0x64C113;
}

#pragma endregion

#pragma region Beacons

// BeaconManagerClass keeps 3 beacons for each of 8 houses (Beacons[8][3] at 0x89C3B0, its count and art
// right behind), indexed by house with no check: a beacon placed, deleted or labelled for house 8 or up
// would write past the table. Those houses don't get beacons.
namespace
{
	bool BeaconHouseInRange(int house)
	{
		return house >= 0 && house < 8;
	}

	__declspec(naked) void Beacon_Return8()
	{
		__asm
		{
			xor eax, eax
			retn 8
		}
	}

	__declspec(naked) void Beacon_Return10()
	{
		__asm
		{
			xor eax, eax
			retn 10h
		}
	}

	__declspec(naked) void Beacon_Return14()
	{
		__asm
		{
			retn 14h
		}
	}
}

bool PlayerLimit::BeaconHouse(int house)
{
	return BeaconHouseInRange(house);
}

DWORD PlayerLimit::BeaconSkip(int argBytes)
{
	switch (argBytes)
	{
	case 8: return reinterpret_cast<DWORD>(&Beacon_Return8);
	case 0x10: return reinterpret_cast<DWORD>(&Beacon_Return10);
	default: return reinterpret_cast<DWORD>(&Beacon_Return14);
	}
}

// The hooks are ReplaySideChannels.Hook.cpp's, at the same addresses: Place 0x430BA0, Delete 0x4311C0,
// the beacon text 0x431450.

#pragma endregion
