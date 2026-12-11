/**
*  yrpp-spawner
*
*  Copyright(C) 2023-present CnCNet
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

#include "Body.h"
#include <Spawner/ProtocolZero.h>
#include <Spawner/V5/V5HostClocked.h>

#include <Helpers/Macro.h>
#include <EventClass.h>
#include <ScenarioClass.h>

bool EventExt::AddEvent()
{
	return EventClass::OutList.Add(*reinterpret_cast<EventClass*>(this));
}

void EventExt::RespondEvent()
{
	switch (this->Type)
	{
	case EventTypeExt::ResponseTime2:
		ProtocolZero::HandleResponseTime2(this);
		break;

	case EventTypeExt::ChatFingerprint:
		// Draws from the synchronised randomiser, so the fingerprint is part of the simulation: a
		// replay with one removed or altered no longer plays back the way it was recorded, and its
		// per-frame hashes say so. Every peer runs this on the same frame in the same order. The salt
		// makes the count unpredictable, so no one can steer the game with what they type.
		if (ScenarioClass::Instance)
		{
			const int draws = 1 + (this->ChatFingerprint.Hash[0] & 3);
			for (int i = 0; i < draws; ++i)
				ScenarioClass::Instance->Random.Random();
		}
		break;

	case EventTypeExt::HostClockedSwitch:
		V5HostClocked::OnSwitchEvent(this->HostClockedSwitch.StartFrame, this->HostClockedSwitch.HostHouse);
		break;
	}
}

size_t EventExt::GetDataSize(EventTypeExt type)
{
	switch (type)
	{
	case EventTypeExt::ResponseTime2:
		return sizeof(EventExt::ResponseTime2);

	case EventTypeExt::ChatFingerprint:
		return sizeof(EventExt::ChatFingerprint);

	case EventTypeExt::HostClockedSwitch:
		return sizeof(EventExt::HostClockedSwitch);
	}

	return 0;
}

const char* EventExt::GetName(EventTypeExt type)
{
	switch (type)
	{
	case EventTypeExt::ResponseTime2:
		return "RESPONSE_TIME2";

	case EventTypeExt::HostClockedSwitch:
		return "HOST_CLOCKED_SWITCH";
	}

	return nullptr;
}

bool EventExt::IsValidType(EventTypeExt type)
{
	return (type >= EventTypeExt::FIRST && type <= EventTypeExt::LAST);
}

// hooks

DEFINE_HOOK(0x4C6CC8, Networking_RespondToEvent, 0x5)
{
	GET(EventExt*, pEvent, ESI);
	if (EventExt::IsValidType(pEvent->Type))
	{
		pEvent->RespondEvent();
	}

	return 0;
}

DEFINE_HOOK(0x64B6FE, sub_64B660_GetEventSize, 0x6)
{
	GET(EventTypeExt, eventType, EDI);

	if (EventExt::IsValidType(eventType))
	{
		const size_t eventSize = EventExt::GetDataSize(eventType);

		R->EDX(eventSize);
		R->EBP(eventSize);
		return 0x64B71D;
	}

	return 0;
}

DEFINE_HOOK(0x64BE7D, sub_64BDD0_GetEventSize1, 0x6)
{
	GET(EventTypeExt, eventType, EDI);

	if (EventExt::IsValidType(eventType))
	{
		const size_t eventSize = EventExt::GetDataSize(eventType);

		REF_STACK(size_t, eventSizeInStack, STACK_OFFSET(0xAC, -0x8C));
		eventSizeInStack = eventSize;
		R->ECX(eventSize);
		R->EBP(eventSize);
		return 0x64BE97;
	}

	return 0;
}

DEFINE_HOOK(0x64C30E, sub_64BDD0_GetEventSize2, 0x6)
{
	GET(EventTypeExt, eventType, ESI);

	if (EventExt::IsValidType(eventType))
	{
		const size_t eventSize = EventExt::GetDataSize(eventType);

		R->ECX(eventSize);
		R->EBP(eventSize);
		return 0x64C321;
	}

	return 0;
}

DEFINE_HOOK_AGAIN(0x65208B, EventClass_GetEventName, 0x7)
DEFINE_HOOK(0x64C5C7, EventClass_GetEventName, 0x7)
{
	GET(EventTypeExt, eventType, EAX);

	if (auto name = EventExt::GetName(eventType))
	{
		R->ECX(name);
		return R->Origin() + 0x7;
	}

	return 0;
}
