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

// Player colours past the 8 of today, for games of up to 30 players.
//
// A player's colour is an index (spawn.ini Color / HouseColors); SessionClass's colour lookup (0x69A310)
// turns it into a colour scheme. Ares hooks that lookup and keeps it as it is for indices 0-7 (its
// uimd.ini [Colors] Slot1-Slot8, or its defaults), and stops at its Count. Indices 8-29 come from uimd.ini
// [Colors] Slot9.ColorScheme ... Slot30.ColorScheme here - Ares' own key format, so a package that raises
// Ares' Count names the same schemes - and every other index still goes to Ares, so 0-7 are unchanged.
//
// The lookup is taken over by writing a jump at its start (over Syringe's jump to Ares' hook), the way
// Phobos' SkirmishUnlimitedColors does; Ares' hook is then called from here for what it handles.

#include "PlayerColors.h"
#include "Limits.h"

#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <CCINIClass.h>
#include <ColorScheme.h>
#include <SessionClass.h>

#include <cstdio>
#include <cstring>

namespace
{
	constexpr DWORD LookupAddress = 0x69A310;
	constexpr int FirstExtra = 8;

	// Ares' hook, a Syringe hook function: DWORD __cdecl (REGISTERS*).
	using AresHook = DWORD(__cdecl*)(void*);
	AresHook AresLookup = nullptr;

	char ExtraSchemeNames[Limits::MaxPlayers][0x20] = {};
	int ExtraSchemes[Limits::MaxPlayers];
	bool NamesRead = false;
	bool SchemesFound = false;

	// The layout of Syringe's REGISTERS (YRpp Syringe.h).
	struct RawRegisters
	{
		DWORD Origin, Flags, EDI, ESI, EBP, ESP, EBX, EDX, ECX, EAX;
	};

	void ReadNames()
	{
		NamesRead = true;
		CCINIClass* pINI = CCINIClass::LoadINIFile("UIMD.INI");
		if (!pINI)
			return;

		char key[0x20];
		int found = 0;
		for (int index = FirstExtra; index < Limits::MaxPlayers; ++index)
		{
			sprintf_s(key, "Slot%d.ColorScheme", index + 1);
			if (pINI->ReadString("Colors", key, "", ExtraSchemeNames[index], sizeof(ExtraSchemeNames[index])) > 0)
				++found;
		}

		CCINIClass::UnloadINIFile(pINI);
		Debug::Log("[PlayerColors] %d player colours past 8 named in uimd.ini\n", found);
	}

	// The schemes exist once the rules are read; looked up on first use after that.
	void FindSchemes()
	{
		if (SchemesFound || ColorScheme::Array.Count == 0)
			return;

		SchemesFound = true;
		for (int index = 0; index < Limits::MaxPlayers; ++index)
		{
			ExtraSchemes[index] = -1;
			if (index >= FirstExtra && ExtraSchemeNames[index][0])
			{
				const int scheme = ColorScheme::FindIndex(ExtraSchemeNames[index]);
				if (scheme < 0)
					Debug::Log("[PlayerColors] colour %d: no colour scheme \"%s\" in the rules\n", index, ExtraSchemeNames[index]);
				ExtraSchemes[index] = scheme;
			}
		}
	}

	int AskAres(SessionClass* pSession, int index)
	{
		DWORD stack[2] = { 0, static_cast<DWORD>(index) }; // [esp] = return address, [esp+4] = the index
		RawRegisters registers {};
		registers.Origin = LookupAddress;
		registers.ECX = reinterpret_cast<DWORD>(pSession);
		registers.ESP = reinterpret_cast<DWORD>(stack);
		AresLookup(&registers);
		return static_cast<int>(registers.EAX);
	}

	// SessionClass colour lookup (thiscall, one argument; returns the scheme index + 1, as Ares does).
	int __fastcall PlayerColorScheme(SessionClass* pSession, void*, int index)
	{
		if (index >= FirstExtra && index < Limits::MaxPlayers)
		{
			if (!NamesRead)
				ReadNames();
			FindSchemes();
			if (SchemesFound && ExtraSchemes[index] >= 0)
				return ExtraSchemes[index] + 1;
		}

		return AskAres(pSession, index);
	}
}

void PlayerColors::Install()
{
	const HMODULE ares = GetModuleHandleA("Ares.dll");
	AresLookup = ares ? reinterpret_cast<AresHook>(GetProcAddress(ares, "SessionClass_GetPlayerColorScheme")) : nullptr;
	if (!AresLookup)
	{
		Debug::Log("[PlayerColors] Ares' colour lookup not found: colours stay at Ares' own\n");
		return;
	}

	// jmp rel32 to PlayerColorScheme, over Syringe's jump to Ares' hook.
	BYTE code[5] = { 0xE9 };
	const DWORD target = reinterpret_cast<DWORD>(&PlayerColorScheme);
	const DWORD rel = target - (LookupAddress + 5);
	memcpy(code + 1, &rel, 4);

	DWORD protect = 0;
	VirtualProtect(reinterpret_cast<void*>(LookupAddress), sizeof(code), PAGE_EXECUTE_READWRITE, &protect);
	memcpy(reinterpret_cast<void*>(LookupAddress), code, sizeof(code));
	VirtualProtect(reinterpret_cast<void*>(LookupAddress), sizeof(code), protect, &protect);
	FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(LookupAddress), sizeof(code));
}
