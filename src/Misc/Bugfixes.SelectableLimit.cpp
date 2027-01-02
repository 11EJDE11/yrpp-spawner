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

#include <Utilities/Macro.h>
#include <Utilities/Debug.h>
#include <TacticalClass.h>
#include <Unsorted.h>

#include <cstring>

// Raise the limit of units and buildings that can be selected on the screen

// On every redraw the game lists the units and buildings in view in a fixed array of 500 entries.
// Drag selection only searches that list, and clicks, the cursor and type selection rely on it too.
// Once the list is full, everything else on the screen is left out and can't be drag selected.
// Buildings are added first and all houses share the list, so big battles at high resolutions fill it.

// The array can't grow in place because other variables follow it.
// Use a bigger one and redirect every reference to the original.

namespace SelectableLimit
{
	constexpr DWORD OriginalArray = 0xB0CEC8;
	constexpr DWORD OriginalCount = 500;
	constexpr DWORD Count = 4096;

	static TacticalSelectableStruct Array[Count] {};

	constexpr DWORD EntrySize = sizeof(TacticalSelectableStruct);
	static_assert(EntrySize == 12, "The game indexes the array in steps of 12 bytes");

	// Operands that hold the array size.
	constexpr DWORD CountOperands[] = {
		0x6D9E5D, // Tactical_AddSelectableBuildings
		0x6D9EF8, // Tactical_AddSelectable
	};

	// Operands that hold an address in the array, or right after its end.
	struct AddressOperand
	{
		DWORD Address;
		DWORD Index;
		DWORD Field;
	};

	constexpr AddressOperand AddressOperands[] = {
		{ 0x6D9E91, 0, 0 }, // Tactical_AddSelectableBuildings
		{ 0x6D9EB2, 0, 4 },
		{ 0x6D9EB9, 0, 8 },
		{ 0x6D9F35, 0, 0 }, // Tactical_AddSelectable
		{ 0x6D9F56, 0, 4 },
		{ 0x6D9F5E, 0, 8 },
		{ 0x6DA0E0, 0, 0 }, // Tactical_IsAnythingInBand
		{ 0x6DA3CB, 0, 4 }, // Tactical_SelectAt
		{ 0x6DA565, 0, 0 }, // Tactical_Detach
		{ 0x6DA577, 1, 0 }, // Tactical_Detach, the end of the array
		{ 0x6DA5FF, 0, 0 }, // Tactical_Select
		{ 0x6DC43A, 0, 0 }, // Tactical_GetSelectable
	};

	static DWORD Read(DWORD address)
	{
		return *reinterpret_cast<const DWORD*>(address);
	}

	static bool IsOriginalCode()
	{
		for (const DWORD address : CountOperands)
		{
			if (Read(address) != OriginalCount)
				return false;
		}

		for (auto const& operand : AddressOperands)
		{
			if (Read(operand.Address) != OriginalArray + operand.Index * OriginalCount * EntrySize + operand.Field)
				return false;
		}

		return true;
	}

	static bool IsOriginalAddress(DWORD value)
	{
		const DWORD offset = value - OriginalArray;
		return offset == 0 || offset == 4 || offset == 8 || offset == OriginalCount * EntrySize;
	}

	// Phobos replaces Tactical_MakeSelection with its own code, which reads the original array
	// through a pointer variable. Find that variable so it can be redirected too.
	// Any other mention of the array means there is code that can't be redirected this way.
	static DWORD* FindArrayPointer(const void* pCode)
	{
		MEMORY_BASIC_INFORMATION info;
		if (!VirtualQuery(pCode, &info, sizeof(info)) || info.Type != MEM_IMAGE)
			return nullptr;

		const auto pBase = static_cast<byte*>(info.AllocationBase);
		const auto pHeader = reinterpret_cast<PIMAGE_NT_HEADERS>(pBase + reinterpret_cast<PIMAGE_DOS_HEADER>(pBase)->e_lfanew);
		const auto pSections = IMAGE_FIRST_SECTION(pHeader);
		DWORD* pFound = nullptr;

		for (int i = 0; i < pHeader->FileHeader.NumberOfSections; ++i)
		{
			auto const& section = pSections[i];
			const bool isCode = section.Characteristics & IMAGE_SCN_MEM_EXECUTE;
			const bool isWritable = section.Characteristics & IMAGE_SCN_MEM_WRITE;

			if (!(section.Characteristics & IMAGE_SCN_MEM_READ) || section.Characteristics & IMAGE_SCN_MEM_DISCARDABLE)
				continue;

			// Operands in code aren't aligned, variables are.
			const DWORD step = isCode ? 1 : sizeof(DWORD);

			for (DWORD offset = 0; offset + sizeof(DWORD) <= section.Misc.VirtualSize; offset += step)
			{
				const auto pValue = reinterpret_cast<DWORD*>(pBase + section.VirtualAddress + offset);

				if (!IsOriginalAddress(*pValue))
					continue;

				if (pFound || isCode || !isWritable || *pValue != OriginalArray)
					return nullptr;

				pFound = pValue;
			}
		}

		return pFound;
	}

	static bool Raise()
	{
		if (!IsOriginalCode())
			return false;

		constexpr DWORD MakeSelection = 0x6D9FF0;

		if (*reinterpret_cast<const byte*>(MakeSelection) == LJMP_OPCODE)
		{
			const DWORD target = MakeSelection + 5 + Read(MakeSelection + 1);
			const auto pPointer = FindArrayPointer(reinterpret_cast<const void*>(target));

			if (!pPointer)
				return false;

			Patch::Apply_OFFSET(GET_OFFSET(pPointer), &Array[0]);
		}

		for (auto const& operand : AddressOperands)
			Patch::Apply_OFFSET(operand.Address, GET_OFFSET(&Array[0]) + operand.Index * Count * EntrySize + operand.Field);

		for (const DWORD address : CountOperands)
			Patch::Apply_TYPED<DWORD>(address, { Count });

		return true;
	}
}

// Late enough for the other DLLs to have applied their patches
DEFINE_HOOK(0x6BD7CB, WinMain_InitSelectableLimit, 0x5)
{
	if (SelectableLimit::Raise())
		Debug::Log("Raised the limit of selectable objects on the screen to %d\n", SelectableLimit::Count);
	else
		Debug::Log("Another module changes selection, the limit of selectable objects on the screen is not raised\n");

	return 0;
}

// Whenever an object goes away, the game looks for it in the whole array. Only look in the used part.
DEFINE_HOOK(0x6DA569, TacticalClass_Detach_UsedSelectables, 0xA)
{
	enum { SkipLoop = 0x6DA57D };

	GET(const ObjectClass*, pObject, ECX);
	GET(TacticalSelectableStruct*, pSelectables, EAX); // whichever array is in use

	for (int i = 0; i < TacticalClass::Instance->SelectableCount; ++i)
	{
		if (pSelectables[i].Object == pObject)
			pSelectables[i].Object = nullptr;
	}

	return SkipLoop;
}

// The unused part can still point to objects that are gone. A loaded game brings its own count, which
// would put them in use until the next redraw.
DEFINE_HOOK(0x6851F0, ClearScenario_ClearSelectables, 0x5)
{
	std::memset(SelectableLimit::Array, 0, sizeof(SelectableLimit::Array));
	std::memset(&Unsorted::TacticalSelectables, 0, sizeof(Unsorted::TacticalSelectables));

	return 0;
}
