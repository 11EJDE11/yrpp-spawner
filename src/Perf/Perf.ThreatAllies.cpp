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

// TechnoClass::Greatest_Threat (0x6F8DF0), when it looks over the whole map rather than a range or an
// area, goes through every techno there is. For each one its own house is allied with it then decides
// whether an ally may be looked at at all:
//     CombatDamage(-1) < 0
//  || (its house is not a human's && it is infantry && its type is an Engineer)
//  || its type's AttackFriendlies || Berzerk || the caller's "own house only" flag
// Every term depends only on the object doing the looking, yet it is worked out again for every ally:
// thousands of times per scan when the looker's own house owns most of what is on the map, as on
// survival maps where the computer's spawned aircraft hunt every frame and find nothing.
//
// The hook answers it once per scan: Greatest_Threat counts its calls in TargetScan (0xA8EC34) on the
// way in, so the count, the looker and the flag together name the scan in hand.
//
// Newer Phobos builds hook the place where AttackFriendlies is read (0x6F9CE9) to take it from their own
// data. With such a Phobos that hook is run for that term, once per scan, handed the registers the
// game has there; it only wants the looker and hands back the flag.
//
// Measured. A survival game with 34,000 of the computer's units (84,130 frames, logic only), this and
// the route search (Perf.AStar) switched in and out in mirrored runs so every frame is timed both ways:
// 686 s -> 579 s over the whole game (1.19x), 50.0 -> 36.1 ms a frame over its last 6,000 frames
// (1.39x), of which this is the larger part. 4.6 billion answers were compared with the game's own way
// while this was written, none different, and the game's recorded checksums match on every frame with
// it in; with a newer Phobos, 43,000 frames of that game give the same checksums with it in and out.
// In 100 ladder games the game never comes this way at all, so nothing is gained or lost there.

#include "Perf.h"

#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <HouseClass.h>
#include <InfantryClass.h>
#include <InfantryTypeClass.h>
#include <TechnoClass.h>
#include <TechnoTypeClass.h>

#include <Windows.h>
#include <cstring>

namespace
{
	static_assert(offsetof(TechnoClass, Owner) == 0x21C && offsetof(TechnoClass, Berzerk) == 0x298
		&& offsetof(InfantryClass, Type) == 0x6C0 && offsetof(InfantryTypeClass, Engineer) == 0xEC3
		&& offsetof(TechnoTypeClass, AttackFriendlies) == 0x6C0, "the fields the game's test reads");

	// The hook stands in for the game's code from 0x6F9C9B up to 0x6F9D13; set once that code is known
	// to be the game's own, or the game's with the one Phobos hook that is allowed for.
	bool Usable = false;

	// Phobos' hook at 0x6F9CE9, run for the AttackFriendlies term; null when it is not there.
	struct HookRegisters { DWORD Origin, Flags, EDI, ESI, EBP, ESP, EBX, EDX, ECX, EAX; };
	static_assert(sizeof(HookRegisters) == sizeof(REGISTERS), "Syringe's registers");
	using HookFn = DWORD(__cdecl*)(HookRegisters*);
	HookFn FriendliesHook = nullptr;
	constexpr DWORD FriendliesHookAt = 0x6F9CE9, FriendliesHookLength = 10, FriendliesHookGoesTo = 0x6F9CF9;
	const char FriendliesHookName[] = "TechnoClass_CheckAutoTarget_AttackFriendlies";

	const DWORD& TargetScan = *reinterpret_cast<const DWORD*>(0xA8EC34);

	DWORD AnsweredScan = 0;
	TechnoClass* AnsweredFor = nullptr;
	bool AnsweredOwnOnly = false;
	bool Answer = false;

	// The game's own (0x50B730), as the test calls it.
	inline bool IsHumanPlayer(HouseClass* pHouse)
	{
		return reinterpret_cast<bool(__thiscall*)(HouseClass*)>(0x50B730)(pHouse);
	}

	// The type's AttackFriendlies as the game reads it there, or as Phobos' hook hands it back in CL.
	// False if the hook answers in a way not allowed for.
	bool AttacksFriendlies(TechnoClass* pThis, REGISTERS* R, bool& result)
	{
		if (!FriendliesHook)
		{
			result = pThis->GetTechnoType()->AttackFriendlies;
			return true;
		}

		HookRegisters registers;
		memcpy(&registers, R, sizeof(registers));
		registers.Origin = FriendliesHookAt;
		const DWORD looker = registers.ESI;
		if (FriendliesHook(&registers) != FriendliesHookGoesTo || registers.ESI != looker)
			return false;

		result = static_cast<BYTE>(registers.ECX) != 0;
		return true;
	}

	// The game's test, term for term and in its order. False if it could not be worked out here.
	bool MayLookAtAllies(TechnoClass* pThis, bool ownOnly, REGISTERS* R, bool& result)
	{
		result = true;
		if (pThis->CombatDamage(-1) < 0)
			return true;

		if (!IsHumanPlayer(pThis->Owner) && pThis->WhatAmI() == AbstractType::Infantry
			&& static_cast<InfantryClass*>(pThis)->Type->Engineer)
		{
			return true;
		}

		bool friendlies = false;
		if (!AttacksFriendlies(pThis, R, friendlies))
			return false;

		result = friendlies || pThis->Berzerk || ownOnly;
		return true;
	}
}

// 0x6F9C9B: push -1 / mov ecx, esi / call CombatDamage - reached only for an ally. 0x6F9D13 goes on
// to look at the candidate; 0x6F9D93 passes over it.
DEFINE_HOOK(0x6F9C9B, TechnoClass_GreatestThreat_AllyTestOncePerScan, 0x9)
{
	enum { LookAtIt = 0x6F9D13, PassOver = 0x6F9D93 };

	if (!Usable)
		return 0;

	GET(TechnoClass*, pThis, ESI);
	const bool ownOnly = R->Stack<bool>(0x13);

	if (TargetScan != AnsweredScan || pThis != AnsweredFor || ownOnly != AnsweredOwnOnly)
	{
		bool result = false;
		if (!MayLookAtAllies(pThis, ownOnly, R, result))
			return 0; // the game's code, and Phobos' hook in it, decide for this one

		AnsweredScan = TargetScan;
		AnsweredFor = pThis;
		AnsweredOwnOnly = ownOnly;
		Answer = result;
	}

	return Answer ? LookAtIt : PassOver;
}

// The code the hook answers for has to be the game's own: a hook or patch another extension puts
// inside it would be skipped along with it. The one hook known there, Phobos' at 0x6F9CE9, is run as
// described at the top. With anything else in it the hook stands aside and the game's code runs.
void Perf::ThreatAllies::Check()
{
	// FNV-1a over the code after the hook's own bytes, Phobos' hook's bytes counted as zero so that the
	// one value serves with and without it.
	DWORD hash = 0x811C9DC5;
	for (DWORD address = 0x6F9CA4; address < 0x6F9D13; ++address)
	{
		const bool phobos = address >= FriendliesHookAt && address < FriendliesHookAt + FriendliesHookLength;
		hash = (hash ^ (phobos ? 0 : *reinterpret_cast<const BYTE*>(address))) * 0x01000193;
	}

	if (hash != 0x3DAA046D)
	{
		Debug::Log("[Perf] ThreatAllies: the ally test in Greatest_Threat is not as expected (%08X); leaving it alone.\n", hash);
		return;
	}

	static const Perf::KnownHook Known[] = { { FriendliesHookAt, FriendliesHookLength, L"Phobos.dll", FriendliesHookName } };
	if (!Perf::OnlyKnownHooks(0x6F9C9C, 0x6F9D13, Known, "ThreatAllies"))
		return;

	// The ten bytes Phobos' hook takes: mov edx, [esi] / mov ecx, esi / call [edx+84h].
	static const BYTE game[FriendliesHookLength] = { 0x8B, 0x16, 0x8B, 0xCE, 0xFF, 0x92, 0x84, 0x00, 0x00, 0x00 };
	if (memcmp(reinterpret_cast<const void*>(FriendliesHookAt), game, sizeof(game)) != 0)
	{
		if (!Perf::HookListed(L"Phobos.dll", FriendliesHookAt, FriendliesHookLength, FriendliesHookName))
		{
			Debug::Log("[Perf] ThreatAllies: the code at %08X is neither the game's nor Phobos' hook; leaving it alone.\n", FriendliesHookAt);
			return;
		}

		FriendliesHook = reinterpret_cast<HookFn>(GetProcAddress(GetModuleHandleA("Phobos.dll"), FriendliesHookName));
		if (!FriendliesHook)
		{
			Debug::Log("[Perf] ThreatAllies: Phobos' hook at %08X cannot be called; leaving it alone.\n", FriendliesHookAt);
			return;
		}

		Debug::Log("[Perf] ThreatAllies: Phobos' hook at %08X is run for the AttackFriendlies term.\n", FriendliesHookAt);
	}

	Usable = true;
}
