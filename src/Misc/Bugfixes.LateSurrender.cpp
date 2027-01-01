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

#include "Bugfixes.LateSurrender.h"

#include <Utilities/Debug.h>
#include <Utilities/Macro.h>
#include <EventClass.h>
#include <HouseClass.h>

// A player whose surrender lands just after the match is decided goes out of sync with everyone.
//
// When the last enemy is defeated, MPlayer_Defeated (0x4FC0B0) marks the local player's house as a
// winner (Flag_To_Win) or loser (Flag_To_Lose), and the game runs on for a moment before it ends. That
// mark is on a different house on every machine. A surrender order (DESTRUCT) calls Flag_To_Die
// (0x4FC980), which does nothing for a house that carries the mark: a surrender sent just before the
// win and carried out just after it destroyed the house on every machine except the player's own.
//
// Seen 2027-01-01: the last enemy quit at frame 11718, the win was marked at 11720, and a winner's
// surrender, sent at 11718, was carried out at 11754. Their game was the odd one out at 11763.
// It happens to losers too, when anything of theirs outlives their last building: ladder game 1186313,
// marked by 18120, surrendered 18123, only their copy differs from 18124.
//
// Fix: once the match is decided, a surrender does nothing on any machine, so the result stands. Which
// house is marked differs, but every machine marks its own on the same frame, so they all agree that
// the match is over. Any marked house counts, not only the current player's: in a replay the viewer can
// switch players after the mark is set.
//
// Quitting is not affected: EXIT destroys the house by itself, and the player who quit has no game left
// to compare. Nor is removing a player who dropped (REMOVEPLAYER), which shares these instructions.
//
// This changes what the game does, so every player needs it.

bool LateSurrender::IsMatchDecided()
{
	for (const auto pHouse : HouseClass::Array)
	{
		if (pHouse->IsWinner || pHouse->IsLoser)
			return true;
	}

	return false;
}

namespace
{
	// DESTRUCT jumps straight here with ESI still the order. REMOVEPLAYER (0x4C7B73) runs into the same
	// instructions with ESI the index of the house it removes, which is never a valid address.
	bool IsSurrender(DWORD esi)
	{
		return esi >= 0x10000 && reinterpret_cast<const EventClass*>(esi)->Type == EventType::Destruct;
	}
}

// EventClass::Execute, the end of DESTRUCT and REMOVEPLAYER, with the house in EDI. The stolen
// instructions are mov ecx, edi / call Flag_To_Die.
DEFINE_HOOK(0x4C7BDF, EventClass_Execute_Destruct_MatchDecided, 0x7)
{
	enum { Done = 0x4C7BE6 };

	GET(HouseClass* const, pHouse, EDI);

	if (IsSurrender(R->ESI()) && LateSurrender::IsMatchDecided())
		Debug::Log("Ignoring the surrender of house %d: the match is already decided.\n", pHouse->ArrayIndex);
	else
		pHouse->FlagToDie();

	return Done;
}
