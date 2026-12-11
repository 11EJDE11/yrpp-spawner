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

#include "Commands.h"
#include "ReplayCommands.h"
#include "ShroudViewCommands.h"
#include "InterfaceCommands.h"

#include <Utilities/Macro.h>

DEFINE_HOOK(0x533066, Init_Commands_RegisterCommands, 0x6)
{
	Commands::RegisterReplayCommands();
	Commands::RegisterShroudViewCommands();
	Commands::RegisterInterfaceCommands();
	return 0;
}
