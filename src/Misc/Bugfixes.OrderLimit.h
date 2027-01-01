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

#include <EventClass.h>

#include <vector>

// Keeps the unit orders that don't fit in OutList and sends them in the next batches.
namespace OrderLimit
{
	// Adds an event to OutList, making room for it first if needed.
	void Add(const EventClass& event);

	// Adds waiting orders to OutList until it holds the given number of events, just before it is sent.
	// Returns whether more are still waiting.
	bool FillBatch(int limit);

	// Keeps the unit orders in OutList for a later batch.
	void HoldBack();

	// Takes back the orders that were not sent, so that they stay ahead of the waiting ones.
	void ReturnUnsent();

	// Moves the waiting orders to the end of the list. They are older than the ones in OutList.
	void TakeWaiting(std::vector<EventClass>& events);
}
