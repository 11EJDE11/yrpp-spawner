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

// DEPLOY, REPAIR and PRIMARY orders flip a state when they run: Mission_Unload deploys or undeploys
// on what the unit is doing (InfantryClass 0x51F6E0), BuildingClass::Repair(-1) 0x446FF0 and
// Toggle_Primary 0x448160 flip their flags. They run MaxAhead frames after the click, so a second
// press before the first has run - D pressed twice, a building clicked twice because nothing seemed
// to happen - flips it straight back. So while one of these orders is on its way for an object, a
// repeat for the same object is not sent.
//
// Repair, primary and rally point (ARCHIVE, sent by Set_Rallypoint 0x443860) clicks also show at
// once: their EVA line and sound at the click, not when the order runs, and the screen drawn as the
// order will leave it - the wrench, the PRIMARY label, the rally line. Ares draws the wrench itself
// from IsBeingRepaired (its 0x6F526C), and the label and the line come from IsPrimaryFactory and
// ArchiveTarget too, so the screen is drawn with those fields set to what the orders on their way
// will make them, and the real values are put back straight after.
//
// Only the local player's sending, sounds and drawing change. Every machine runs the same orders, and
// the fields hold their real values whenever anything but the screen's drawing reads them, so it
// cannot desync.

#include <Utilities/Macro.h>

#include <BuildingClass.h>
#include <BuildingTypeClass.h>
#include <EventClass.h>
#include <HouseClass.h>
#include <RulesClass.h>
#include <TechnoClass.h>
#include <VocClass.h>
#include <VoxClass.h>

#include <Replay/ReplaySystem.h>

#include <vector>

// The fields read and drawn with here, at the offsets the game's code uses: Repair (0x446FF0) for the
// repair flag, owner, location, health and strength; Toggle_Primary (0x448160) for the primary flag
// and the factory type; Set_Archive for ArchiveTarget.
static_assert(offsetof(BuildingClass, IsBeingRepaired) == 0x6E8);
static_assert(offsetof(BuildingClass, IsPrimaryFactory) == 0x3D3);
static_assert(offsetof(BuildingClass, ArchiveTarget) == 0x218);
static_assert(offsetof(BuildingClass, Owner) == 0x21C);
static_assert(offsetof(BuildingClass, Location) == 0x9C);
static_assert(offsetof(BuildingClass, Health) == 0x6C);
static_assert(offsetof(BuildingClass, Type) == 0x520);
static_assert(offsetof(BuildingTypeClass, Strength) == 0xA0);
static_assert(offsetof(BuildingTypeClass, Factory) == 0xEB8);

namespace
{
	// An order still on its way is forgotten after this many frames. It runs MaxAhead frames after it
	// is sent, far less than this; frames stop while the game waits for a player.
	constexpr int InFlightLifetimeFrames = 450;

	struct InFlightOrder
	{
		EventType Type;
		TargetClass Whom;
		TargetClass Target; // ARCHIVE: where the rally point goes.
		int SentFrame;
		bool FeedbackGiven; // Its sound and EVA line were given at the click, and it is drawn ahead.
	};

	// The local player's orders on their way, in click order.
	std::vector<InFlightOrder> InFlight;
	int LastFrame = -1;

	// The building whose repair or primary order is running now, its EVA line or sound already given.
	const BuildingClass* RepairFeedbackGiven = nullptr;
	const BuildingClass* PrimaryFeedbackGiven = nullptr;

	// What the screen is being drawn with, to put back.
	struct SavedState
	{
		BuildingClass* Building;
		bool IsBeingRepaired;
		bool IsPrimaryFactory;
		AbstractClass* ArchiveTarget;
	};

	std::vector<SavedState> Saved;

	bool IsToggle(EventType type)
	{
		return type == EventType::Deploy || type == EventType::Repair || type == EventType::Primary;
	}

	bool IsTracked(EventType type)
	{
		return IsToggle(type) || type == EventType::Archive;
	}

	// DEPLOY, REPAIR, PRIMARY and ARCHIVE all carry the object as their first field.
	const TargetClass& OrderObject(const EventClass& event)
	{
		return event.Deploy.Whom;
	}

	TargetClass OrderTarget(const EventClass& event)
	{
		return event.Type == EventType::Archive ? event.Archive.Whom2 : TargetClass {};
	}

	bool SameTarget(const TargetClass& a, const TargetClass& b)
	{
		return a.m_ID == b.m_ID && a.m_RTTI == b.m_RTTI;
	}

	bool IsLocalPlayers(const EventClass& event)
	{
		const auto* const pPlayer = HouseClass::CurrentPlayer;
		return pPlayer && event.HouseIndex == pPlayer->ArrayIndex;
	}

	bool IsMine(const BuildingClass* pBuilding)
	{
		return pBuilding && pBuilding->Owner && pBuilding->Owner->IsControlledByCurrentPlayer();
	}

	void DropExpired()
	{
		const int frame = Unsorted::CurrentFrame;

		// The frame went back: a new game.
		if (frame < LastFrame)
			InFlight.clear();
		LastFrame = frame;

		std::erase_if(InFlight, [frame](const InFlightOrder& order)
		{
			return frame - order.SentFrame > InFlightLifetimeFrames;
		});
	}

	bool IsInFlight(EventType type, const TargetClass& whom)
	{
		for (const auto& order : InFlight)
		{
			if (order.Type == type && SameTarget(order.Whom, whom))
				return true;
		}

		return false;
	}

	// The click the game plays for a repair turned on or off (Repair, 0x447076/0x4470C3). YRpp's
	// RulesClass doesn't have GenericClick at the game's offset, so read it there.
	int RepairClickSound()
	{
		const RulesClass* const pRules = RulesClass::Instance;
		return *reinterpret_cast<const int*>(reinterpret_cast<const char*>(pRules) + 0x70C);
	}

	// What BuildingClass::Repair(-1) will say when the order runs, said now. Not for a building at full
	// strength, where turning repair on scolds instead (0x44705B): that is left to the order.
	bool GiveRepairFeedback(BuildingClass* pBuilding)
	{
		if (!IsMine(pBuilding))
			return false;

		const bool turningOn = !pBuilding->IsBeingRepaired;
		if (turningOn && pBuilding->Health == pBuilding->Type->Strength)
			return false;

		if (turningOn)
			VoxClass::Play("EVA_Repairing");

		VocClass::PlayAt(RepairClickSound(), pBuilding->Location);
		return true;
	}

	// What Toggle_Primary will say when the order runs, said now: only a factory made primary speaks.
	bool GivePrimaryFeedback(BuildingClass* pBuilding)
	{
		if (!IsMine(pBuilding) || pBuilding->Type->Factory == AbstractType::None)
			return false;

		if (!pBuilding->IsPrimaryFactory)
			VoxClass::Play("EVA_PrimaryBuildingSelected");

		return true;
	}

	// An order on its way to the OutList, which has room. Returns false to not send it.
	bool OnOrderQueued(const EventClass& event)
	{
		if (!IsTracked(event.Type) || !IsLocalPlayers(event) || ReplaySystem::IsPlaybackActive())
			return true;

		DropExpired();

		auto whom = OrderObject(event);
		if (IsToggle(event.Type) && IsInFlight(event.Type, whom))
			return false;

		bool feedback = false;
		if (event.Type == EventType::Repair)
			feedback = GiveRepairFeedback(whom.As_Building());
		else if (event.Type == EventType::Primary)
			feedback = GivePrimaryFeedback(whom.As_Building());
		else if (event.Type == EventType::Archive)
			feedback = IsMine(whom.As_Building()); // Set_Rallypoint has said its EVA line already.

		InFlight.push_back({ event.Type, whom, OrderTarget(event), Unsorted::CurrentFrame, feedback });
		return true;
	}

	void OnEventExecute(const EventClass& event)
	{
		RepairFeedbackGiven = nullptr;
		PrimaryFeedbackGiven = nullptr;

		if (InFlight.empty() || !IsTracked(event.Type) || !IsLocalPlayers(event))
			return;

		const auto& whom = OrderObject(event);
		const auto target = OrderTarget(event);
		for (auto it = InFlight.begin(); it != InFlight.end(); ++it)
		{
			if (it->Type == event.Type && SameTarget(it->Whom, whom) && SameTarget(it->Target, target))
			{
				if (it->FeedbackGiven)
				{
					auto object = whom;
					if (event.Type == EventType::Repair)
						RepairFeedbackGiven = object.As_Building();
					else if (event.Type == EventType::Primary)
						PrimaryFeedbackGiven = object.As_Building();
				}

				InFlight.erase(it);
				return;
			}
		}
	}

	void Save(BuildingClass* pBuilding)
	{
		for (const auto& saved : Saved)
		{
			if (saved.Building == pBuilding)
				return;
		}

		Saved.push_back({ pBuilding, pBuilding->IsBeingRepaired, pBuilding->IsPrimaryFactory, pBuilding->ArchiveTarget });
	}

	void PutBack()
	{
		for (const auto& saved : Saved)
		{
			saved.Building->IsBeingRepaired = saved.IsBeingRepaired;
			saved.Building->IsPrimaryFactory = saved.IsPrimaryFactory;
			saved.Building->ArchiveTarget = saved.ArchiveTarget;
		}

		Saved.clear();
	}

	// Toggle_Primary making a factory primary: the others of its kind stop being primary (0x448195).
	void ClearOtherPrimaries(BuildingClass* pBuilding)
	{
		auto& buildings = pBuilding->Owner->Buildings;
		for (int i = 0; i < buildings.Count; ++i)
		{
			auto* const pOther = buildings.Items[i];
			if (pOther == pBuilding || pOther->InLimbo || pOther->Type->Factory != pBuilding->Type->Factory
				|| pOther->Type->Naval != pBuilding->Type->Naval)
			{
				continue;
			}

			Save(pOther);
			pOther->IsPrimaryFactory = false;
		}
	}

	// The fields the screen is drawn from, as the orders on their way will leave them.
	void DrawAhead()
	{
		PutBack();
		DropExpired();

		for (const auto& order : InFlight)
		{
			if (!order.FeedbackGiven)
				continue;

			auto whom = order.Whom;
			auto* const pBuilding = whom.As_Building();
			if (!pBuilding)
				continue;

			Save(pBuilding);
			if (order.Type == EventType::Repair)
			{
				pBuilding->IsBeingRepaired = !pBuilding->IsBeingRepaired;
			}
			else if (order.Type == EventType::Primary)
			{
				if (!pBuilding->IsPrimaryFactory)
					ClearOtherPrimaries(pBuilding);
				pBuilding->IsPrimaryFactory = !pBuilding->IsPrimaryFactory;
			}
			else if (order.Type == EventType::Archive)
			{
				auto target = order.Target;
				pBuilding->ArchiveTarget = target.As_Abstract();
			}
		}
	}
}

// The places these orders are sent, each just after the order is made and before the OutList check
// (cmp OutList.Count, 80h). A repeat leaves through the full-OutList exit.

// TechnoClass::Clicked_Event - DEPLOY from the deploy key (Deploy_Command 0x730AF0), past planning
// mode. The exit returns true, so the key still sounds as the first press did.
DEFINE_HOOK(0x6FFE55, TechnoClass_ClickedEvent_SkipRepeatedToggle, 0xA)
{
	enum { NotSent = 0x6FFEAD };

	LEA_STACK(const EventClass*, pEvent, 0x10);
	return EventClass::OutList.Count >= EventClass::MAX_EVENTS || OnOrderQueued(*pEvent) ? 0 : NotSent;
}

// DisplayClass::Mouse_Left_Release - REPAIR from a repair-cursor click (also SELL, untouched).
DEFINE_HOOK(0x4AC18C, DisplayClass_MouseLeftRelease_SkipRepeatedToggle, 0xA)
{
	enum { NotSent = 0x4AC20C };

	GET(const EventClass*, pEvent, EAX);
	return EventClass::OutList.Count >= EventClass::MAX_EVENTS || OnOrderQueued(*pEvent) ? 0 : NotSent;
}

// BuildingClass::Active_Click_With_Cell - PRIMARY from a click on a selected factory.
DEFINE_HOOK(0x443499, BuildingClass_ActiveClickWithCell_SkipRepeatedToggle, 0xA)
{
	enum { NotSent = 0x4434F2 };

	GET(const EventClass*, pEvent, EAX);
	return EventClass::OutList.Count >= EventClass::MAX_EVENTS || OnOrderQueued(*pEvent) ? 0 : NotSent;
}

// BuildingClass::Set_Rallypoint - ARCHIVE, the rally point, to the cell Nearby_Location found. Always
// sent: a later rally point replaces an earlier one.
DEFINE_HOOK(0x4439D2, BuildingClass_SetRallypoint_DrawAhead, 0xA)
{
	GET(const EventClass*, pEvent, EAX);
	if (EventClass::OutList.Count < EventClass::MAX_EVENTS)
		OnOrderQueued(*pEvent);

	return 0;
}

// EventClass::Execute: the order is running, so it is no longer on its way. The fields hold their real
// values here, as everywhere but the screen's drawing.
DEFINE_HOOK(0x4C6CC8, EventClass_Execute_PendingToggles, 0x5)
{
	PutBack();

	GET(const EventClass*, pEvent, ESI);
	OnEventExecute(*pEvent);
	return 0;
}

// BuildingClass::Repair turning repair on, for the player: EVA_Repairing. Already said at the click.
DEFINE_HOOK(0x4470AD, BuildingClass_Repair_EVAGivenOnClick, 0x5)
{
	enum { SkipEVA = 0x4470C9 };

	GET(const BuildingClass*, pBuilding, ESI);
	return pBuilding == RepairFeedbackGiven ? SkipEVA : 0;
}

// BuildingClass::Repair, for the player: the click. Already played at the click.
DEFINE_HOOK(0x4470D8, BuildingClass_Repair_ClickGivenOnClick, 0x6)
{
	enum { SkipSound = 0x4470FF };

	GET(const BuildingClass*, pBuilding, ESI);
	if (pBuilding != RepairFeedbackGiven)
		return 0;

	RepairFeedbackGiven = nullptr;
	return SkipSound;
}

// BuildingClass::Toggle_Primary making a factory primary, for the player: EVA_PrimaryBuildingSelected.
// Already said at the click.
DEFINE_HOOK(0x44821C, BuildingClass_TogglePrimary_EVAGivenOnClick, 0x5)
{
	enum { SkipEVA = 0x44822B };

	GET(const BuildingClass*, pBuilding, ESI);
	if (pBuilding != PrimaryFeedbackGiven)
		return 0;

	PrimaryFeedbackGiven = nullptr;
	return SkipEVA;
}

// GScreenClass::Render, before the battlefield is drawn - ahead of the observer zoom, which draws it
// itself (0x4F44C2) - and where both ways come back together (0x4F451B), before the gadgets and
// messages are drawn.
DEFINE_HOOK(0x4F44A5, GScreenClass_Render_DrawOrdersAhead, 0xA)
{
	DrawAhead();
	return 0;
}

DEFINE_HOOK(0x4F451B, GScreenClass_Render_PutBackOrdersAhead, 0x5)
{
	PutBack();
	return 0;
}
