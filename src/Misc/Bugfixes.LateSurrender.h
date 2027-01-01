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

namespace LateSurrender
{
	// Whether the game has marked a house as winner or loser. Each machine marks its own player's house,
	// all on the same frame, and a marked house can't be flagged to die: from then on, nothing that every
	// machine runs may destroy a house that way, or the marked one goes out of sync.
	bool IsMatchDecided();
}
