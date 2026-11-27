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

#pragma once

#include <windows.h>

class EventClass;

// Test telemetry: a JSON-lines file a test harness tails to see a game's state within a second
// (frames, network wait, input delay, mode, peers) and every end, error dialog, desync and crash
// the moment it happens. Off unless spawn.ini has [Telemetry] Enabled=yes; nothing it does
// changes the simulation.
namespace Telemetry
{
	bool Enabled();

	// An order just executed by Execute_DoList (the replay recorder's hooks call this).
	void OnEventExecuted(const EventClass* pEvent);

	// A desync noticed by the lockstep's dialog or by V5's sequencer.
	void OnDesync(int frame, const char* source, int detail);

	// A crash reaching the top-level exception filter.
	void OnCrash(EXCEPTION_POINTERS* pExceptionInfo);

	// The main game loop has finished, and the process is going away.
	void OnGameLoopFinished();
	void OnProcessExit();

	// A free-form event line ("kick", "v5", ...), for things a run should be judged on.
	void Note(const char* kind, const char* text);
}
