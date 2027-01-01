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

// Planning mode (waypoints) shows nothing when the player clicks. The click only queues a planning
// order (Player_Assign_Mission 0x6FFBE0 -> 0x637DD0), like any other order, and the route node, its
// line and AddPlanningModeCommandSound only appear when the order runs, MaxAhead frames later
// (EventClass::Execute -> 0x637E00 -> 0x638120). An ordinary move hides the same wait with the unit's
// acknowledgement voice at the click; planning mode has nothing, so it feels slower.
//
// The plan has to stay a networked order: every machine dispatches the planned orders itself from its
// own copy of the route, so the routes must be identical everywhere. So instead the local player gets a
// preview: from the click until the order runs, this draws the line and node the order will add, and
// plays the add sound at the click rather than when the order runs. When the order runs, the preview
// goes and the game's own node takes its place. Only drawing and sound are touched, so it cannot desync.
//
// One order is changed: a click on an earlier node of the unit's own route closes the loop. The game
// only offers a loop when the cursor is over a node that exists (0x63AD50), and a node a quick player
// clicked a moment ago doesn't exist yet. A planning order to that spot would add a second node there
// instead, since nodes only merge with orders that run on the same frame (0x6381D2). So the click is
// sent as the loop order the game would have sent (PLANCONNECT), once the route's nodes exist.

#include <Utilities/Macro.h>

#include <Drawing.h>
#include <EventClass.h>
#include <HouseClass.h>
#include <PlanningTokenClass.h>
#include <RulesClass.h>
#include <Surface.h>
#include <TechnoClass.h>
#include <VocClass.h>

#include <Replay/ReplaySystem.h>

#include <cstring>
#include <vector>

// The fields read here, at the offsets the game's planning code uses.
static_assert(offsetof(TechnoClass, PlanningToken) == 0x514);
static_assert(offsetof(PlanningTokenClass, PlanningNodes) == 0x4);
static_assert(offsetof(PlanningTokenClass, StepsToClosedLoop) == 0x94);
static_assert(offsetof(PlanningMemberClass, Order) == 0x4);

namespace
{
	// The game's own limit on a route (0x6384DC, "MSG:NodeMaximum").
	constexpr int MaxRouteNodes = 16;

	// A preview whose order hasn't run this many frames after it was sent is dropped. Orders run
	// MaxAhead frames after they are sent, far less than this; frames stop while the game waits for a
	// player, so a stall doesn't expire it.
	constexpr int PreviewLifetimeFrames = 450;

	struct PendingOrder
	{
		PendingOrder(const EventClass& event, int id, int sentFrame, bool held)
			: Event { event }, ID { id }, SentFrame { sentFrame }, Held { held }
		{
		}

		EventClass Event;
		int ID;
		int SentFrame;
		bool Held; // Waiting in HeldOrders, not sent yet.
	};

	struct HeldOrder
	{
		HeldOrder(const EventClass& event, int previewID)
			: Event { event }, PreviewID { previewID }
		{
		}

		EventClass Event;
		int PreviewID; // -1: no preview.
	};

	// The local player's planning orders that have a preview, in click order.
	std::vector<PendingOrder> Pending;

	// Planning orders not sent yet, in click order. A loop waits here until the nodes it closes exist,
	// and every planning order clicked after it waits behind it, so they still run in click order.
	std::vector<HeldOrder> HeldOrders;

	int NextPreviewID = 0;
	int LastFrame = -1;
	int LastClickSoundFrame = -1;
	bool SkipNextAddSound = false;

	// Get_Origin_Event_Location (0x633BC0): where a planning order's node goes - its Target, else its
	// Follow, else its Destination - or (-1, -1, -1).
	CoordStruct OrderLocation(const EventClass& event)
	{
		CoordStruct location {};
		reinterpret_cast<CoordStruct* (__fastcall*)(CoordStruct*, const EventClass*)>(0x633BC0)(&location, &event);
		return location;
	}

	// The object OrderLocation takes the location from.
	TargetClass OrderLocationTarget(const EventClass& event)
	{
		const auto& order = event.MegaMission;
		if (order.Target.m_RTTI)
			return order.Target;

		if (order.Follow.m_RTTI)
			return order.Follow;

		return order.Destination;
	}

	bool IsNoLocation(const CoordStruct& location)
	{
		return location.X == -1 && location.Y == -1 && location.Z == -1;
	}

	bool SameLocation(const CoordStruct& a, const CoordStruct& b)
	{
		return a.X == b.X && a.Y == b.Y && a.Z == b.Z;
	}

	// The pixel the planning drawing uses for a location (0x6339E0).
	Point2D ToPixel(const CoordStruct& location)
	{
		Point2D pixel {};
		reinterpret_cast<Point2D* (__fastcall*)(Point2D*, const CoordStruct*)>(0x6339E0)(&pixel, &location);
		return pixel;
	}

	// The game draws every route twice: first the outlines of all of them (0x63B0A0), then the coloured
	// lines on top (0x63B150).
	enum class DrawPass
	{
		Outline,
		Color,
	};

	// A route's line: a solid outline (0x63D910) under a dashed and moving coloured line two pixels
	// narrower (0x63D960). The game's width is 4, or 3 for the first line of a unit that is busy.
	constexpr int RouteWidth = 4;
	constexpr int BusyRouteWidth = 3;

	void DrawRouteLine(const Point2D& from, const Point2D& to, int width, int color, DrawPass pass)
	{
		using DrawPatternLine = bool(__fastcall*)(int offset, int color, int x, int y, Point2D end, bool dashed);
		const auto draw = reinterpret_cast<DrawPatternLine>(0x63D810);

		const bool isOutline = pass == DrawPass::Outline;
		const int lines = isOutline ? width : width - 2;
		const int last = lines / 2;
		for (int offset = last - lines + 1; offset <= last; ++offset)
			draw(offset, color, from.X, from.Y, to, !isOutline);
	}

	// A square with its outline: a route node (0x635350, 0x635490) has radius 4, the start of a unit's
	// first line (0x63D400, 0x63D480) radius 3.
	void DrawSquare(const Point2D& at, int radius, int color, DrawPass pass)
	{
		if (pass == DrawPass::Outline)
		{
			RectangleStruct rect { at.X - radius, at.Y - radius, radius * 2, radius * 2 };
			DSurface::Composite->DrawRectEx(&DSurface::ViewBounds, &rect, color);
			return;
		}

		RectangleStruct rect { at.X - radius + 1, at.Y - radius + 1, radius * 2 - 2, radius * 2 - 2 };
		DSurface::Composite->FillRectEx(&DSurface::ViewBounds, &rect, color);
	}

	// The outline's colour: white for a selected unit, or one in the node under the cursor, else black.
	int OutlineColor(const TechnoClass* pTechno)
	{
		return reinterpret_cast<int(__fastcall*)(const TechnoClass*)>(0x63D0F0)(pTechno);
	}

	// The route colour: the house's laser colour 80/256 of the way to black (0x63D070, as 0x63BEF7 and
	// 0x635830 call it). The planning code reads the colour at HouseClass+0x56F9, which isn't where
	// YRpp's HouseClass::LaserColor is, so read it there.
	int RouteColor(const HouseClass* pHouse)
	{
		const auto* const laser = reinterpret_cast<const unsigned char*>(pHouse) + 0x56F9;
		RGBClass rgb { laser[0], laser[1], laser[2] };
		const RGBClass black { 0, 0, 0 };
		return reinterpret_cast<int(__fastcall*)(const RGBClass*, const RGBClass*, int)>(0x63D070)(&rgb, &black, 0x50);
	}

	// The sound 0x6385A8 plays, [Rule+0x1D8] (RulesClass::AudioVisual reads AddPlanningModeCommandSound
	// into it at 0x669B25). YRpp's RulesClass has the field at another offset, so read the game's.
	int AddPlanningModeCommandSound()
	{
		const RulesClass* const pRules = RulesClass::Instance;
		return *reinterpret_cast<const int*>(reinterpret_cast<const char*>(pRules) + 0x1D8);
	}

	struct TargetArg
	{
		int ID;
		unsigned char RTTI;
		unsigned char Padding[3];
	};
	static_assert(sizeof(TargetArg) == 8);

	// 0x638B70: an Area Guard order the route refuses - no target, or the unit's own cell.
	bool IsRefusedAreaGuard(TechnoClass* pTechno, unsigned char mission, const TargetClass& target)
	{
		const TargetArg arg { target.m_ID, target.m_RTTI, {} };
		return reinterpret_cast<bool(__fastcall*)(TechnoClass*, int, TargetArg)>(0x638B70)(pTechno, mission, arg);
	}

	bool SameTarget(const TargetClass& a, const TargetClass& b)
	{
		return a.m_ID == b.m_ID && a.m_RTTI == b.m_RTTI;
	}

	// The unit a planning order is for (a copy, since As_* aren't const).
	TargetClass OrderUnit(const EventClass& event)
	{
		return event.Type == EventType::PlanConnect ? event.PlanConnect.Target1 : event.MegaMission.Whom;
	}

	bool IsAddedNode(const EventClass& event)
	{
		return event.Type == EventType::MegaMission && event.MegaMission.PlanningState == PlanningOrderState::Adding;
	}

	bool IsPreviewedOrder(const EventClass& event)
	{
		return event.Type == EventType::PlanConnect || IsAddedNode(event);
	}

	bool IsLocalPlayers(const EventClass& event)
	{
		const auto* const pPlayer = HouseClass::CurrentPlayer;
		return pPlayer && event.HouseIndex == pPlayer->ArrayIndex;
	}

	// The order a unit's route last stored for it (as 0x638CE0 finds it): the member order in its last
	// node that belongs to it.
	const EventClass* LastRouteOrder(TechnoClass* pTechno, const PlanningTokenClass* pToken)
	{
		if (!pToken || pToken->PlanningNodes.Count <= 0)
			return nullptr;

		const auto* const pNode = pToken->PlanningNodes.Items[pToken->PlanningNodes.Count - 1];
		for (int i = 0; i < pNode->PlanningMembers.Count; ++i)
		{
			const auto* const pMember = pNode->PlanningMembers.Items[i];
			if (pMember && pMember->Owner == pTechno)
				return pMember->Order;
		}

		return nullptr;
	}

	// Where a node is drawn: at its first member's order (0x6343C0).
	bool NodeLocation(const PlanningNodeClass* pNode, CoordStruct* pLocation)
	{
		if (pNode->PlanningMembers.Count <= 0 || !pNode->PlanningMembers.Items[0] || !pNode->PlanningMembers.Items[0]->Order)
			return false;

		*pLocation = OrderLocation(*pNode->PlanningMembers.Items[0]->Order);
		return !IsNoLocation(*pLocation);
	}

	// Where the drawn route currently ends for a unit: its last node, or the unit itself.
	bool RouteEnd(TechnoClass* pTechno, CoordStruct* pEnd)
	{
		if (const auto* const pToken = pTechno->PlanningToken; pToken && pToken->PlanningNodes.Count > 0)
			return NodeLocation(pToken->PlanningNodes.Items[pToken->PlanningNodes.Count - 1], pEnd);

		*pEnd = pTechno->GetCoords();
		return true;
	}

	// Where the first line of a unit's route starts, as the game draws it (0x63B550, 0x63BE60): at the
	// unit, or for a busy one at what it is moving to or attacking. The game draws the line from the unit
	// to there itself.
	struct RouteStart
	{
		CoordStruct Location;
		int Width;
		bool HasLine; // The game draws no first line for some units, only the node.
	};

	RouteStart GetRouteStart(TechnoClass* pTechno)
	{
		RouteStart start { pTechno->GetCoords(), RouteWidth, true };

		// Waiting for its next planned order.
		if (pTechno->PlanningToken
			&& (pTechno->CurrentMission == Mission::Wait || pTechno->QueuedMission == Mission::Wait))
		{
			start.HasLine = false;
			return start;
		}

		// 0x63BE10: in Area Guard with nowhere to go and no target.
		const auto isIdleInAreaGuard = reinterpret_cast<bool(__fastcall*)(const TechnoClass*)>(0x63BE10);
		if (pTechno->GetCurrentMission() == Mission::Guard || isIdleInAreaGuard(pTechno))
			return start;

		// In limbo, or on an attack-move or the like with a target found on the way.
		if (pTechno->InLimbo || pTechno->HaveAttackMoveTarget())
		{
			start.HasLine = false;
			return start;
		}

		pTechno->GetAttackCoordinates(&start.Location);
		start.Width = BusyRouteWidth;
		return start;
	}

	// The node locations of a unit's route, real nodes first, then the previewed ones.
	std::vector<CoordStruct> RouteLocations(TechnoClass* pTechno, const TargetClass& whom)
	{
		std::vector<CoordStruct> locations;

		if (const auto* const pToken = pTechno->PlanningToken)
		{
			for (int i = 0; i < pToken->PlanningNodes.Count; ++i)
			{
				CoordStruct location {};
				if (NodeLocation(pToken->PlanningNodes.Items[i], &location))
					locations.push_back(location);
			}
		}

		for (const auto& pending : Pending)
		{
			if (pending.Event.Type == EventType::MegaMission && SameTarget(OrderUnit(pending.Event), whom))
				locations.push_back(OrderLocation(pending.Event));
		}

		return locations;
	}

	// Whether the route will take the order: the checks 0x638120 makes against the unit's route,
	// with the previewed orders counted as already added.
	bool RouteWillAccept(TechnoClass* pTechno, const EventClass& event)
	{
		const auto* const pToken = pTechno->PlanningToken;

		const auto whom = OrderUnit(event);
		int pendingNodes = 0;
		const EventClass* pLastOrder = LastRouteOrder(pTechno, pToken);
		for (const auto& pending : Pending)
		{
			if (!SameTarget(OrderUnit(pending.Event), whom))
				continue;

			// A loop closes the route ("MSG:PostLoop").
			if (pending.Event.Type == EventType::PlanConnect)
				return false;

			++pendingNodes;
			pLastOrder = &pending.Event;
		}

		// A closed loop: StepsToClosedLoop is -1 until the route loops (0x6383C4).
		if (pToken && pToken->StepsToClosedLoop >= 0)
			return false;

		const auto realNodes = pToken ? pToken->PlanningNodes.Count : 0;
		if (event.Type == EventType::PlanConnect)
			return realNodes + pendingNodes > 0;

		if (realNodes + pendingNodes >= MaxRouteNodes)
			return false;

		const auto& order = event.MegaMission;
		if (IsRefusedAreaGuard(pTechno, order.Mission, order.Target))
			return false;

		// 0x638CE0: nothing follows Enter, Capture or Eaten ("MSG:PostTerminatingCommand"), nor an attack
		// on a cell or an area guard on a cell or nowhere ("MSG:PostContinualCommand").
		if (pLastOrder)
		{
			const auto mission = static_cast<Mission>(pLastOrder->MegaMission.Mission);
			if (mission == Mission::Enter || mission == Mission::Capture || mission == Mission::Eaten)
				return false;

			const auto targetRTTI = pLastOrder->MegaMission.Target.m_RTTI;
			if ((mission == Mission::Attack || mission == Mission::Area_Guard)
				&& (targetRTTI == static_cast<unsigned char>(AbstractType::Cell)
					|| (mission == Mission::Area_Guard && targetRTTI == 0)))
			{
				return false;
			}
		}

		return true;
	}

	// A planning order to an earlier node of the unit's own route, as the loop order the game sends for
	// a click on that node (0x63AD50: Target1 the unit, Target2 an object at the node, which 0x637E00
	// finds the node by). Not to the route's last node: that is a second click on the same spot.
	bool AsLoopOrder(TechnoClass* pTechno, const EventClass& event, EventClass* pLoop)
	{
		const auto location = OrderLocation(event);
		if (IsNoLocation(location))
			return false;

		const auto whom = OrderUnit(event);
		const auto route = RouteLocations(pTechno, whom);
		if (route.size() < 2 || SameLocation(route.back(), location))
			return false;

		bool onRoute = false;
		for (size_t i = 0; i + 1 < route.size(); ++i)
			onRoute = onRoute || SameLocation(route[i], location);

		if (!onRoute)
			return false;

		*pLoop = event;
		std::memset(reinterpret_cast<char*>(pLoop) + offsetof(EventClass, MegaMission), 0,
			sizeof(EventClass) - offsetof(EventClass, MegaMission));
		pLoop->Type = EventType::PlanConnect;
		pLoop->PlanConnect.Target1 = whom;
		pLoop->PlanConnect.Target2 = OrderLocationTarget(event);

		return RouteWillAccept(pTechno, *pLoop);
	}

	// A held loop goes once the unit's earlier nodes have run: the game runs a frame's loop orders before
	// its node orders (0x64C733 holds MEGAMISSIONs back for DoList_256), so sent together the loop would
	// close before its last nodes exist.
	bool UnitHasNodesInFlight(const TargetClass& whom)
	{
		for (const auto& pending : Pending)
		{
			if (!pending.Held && pending.Event.Type == EventType::MegaMission && SameTarget(OrderUnit(pending.Event), whom))
				return true;
		}

		return false;
	}

	void SendHeldOrders()
	{
		while (!HeldOrders.empty())
		{
			auto& held = HeldOrders.front();
			if (held.Event.Type == EventType::PlanConnect && UnitHasNodesInFlight(OrderUnit(held.Event)))
				return;

			// What Queue_Mission_6521C0 does with an order.
			EventClass order { held.Event };
			order.Frame = Unsorted::CurrentFrame;
			if (!EventClass::OutList.Add(order))
				return;

			for (auto& pending : Pending)
			{
				if (pending.ID == held.PreviewID)
				{
					pending.Held = false;
					pending.SentFrame = Unsorted::CurrentFrame;
				}
			}

			HeldOrders.erase(HeldOrders.begin());
		}
	}

	void DropExpired()
	{
		const int frame = Unsorted::CurrentFrame;

		// The frame went back: a new game.
		if (frame < LastFrame)
		{
			Pending.clear();
			HeldOrders.clear();
			LastClickSoundFrame = -1;
		}
		LastFrame = frame;

		std::erase_if(Pending, [frame](const PendingOrder& pending)
		{
			return !pending.Held && frame - pending.SentFrame > PreviewLifetimeFrames;
		});
	}

	// Adds a preview for a planning order the route will take. Returns its ID, or -1.
	int AddPreview(const EventClass& event, bool held)
	{
		auto whom = OrderUnit(event);
		auto* const pTechno = whom.As_Techno();
		if (!pTechno)
			return -1;

		if (event.Type == EventType::MegaMission && IsNoLocation(OrderLocation(event)))
			return -1;

		if (event.Type == EventType::PlanConnect)
		{
			auto node = event.PlanConnect.Target2;
			if (!node.As_Abstract())
				return -1;
		}

		if (!RouteWillAccept(pTechno, event))
			return -1;

		const int id = NextPreviewID++;
		Pending.emplace_back(event, id, Unsorted::CurrentFrame, held);

		// Once per click: the game plays it once for each unit when the orders run.
		if (event.Type == EventType::MegaMission && LastClickSoundFrame != Unsorted::CurrentFrame)
		{
			LastClickSoundFrame = Unsorted::CurrentFrame;
			VocClass::PlayGlobal(AddPlanningModeCommandSound(), 0x2000, 1.0f);
		}

		return id;
	}

	// A planning order on its way to the OutList. Returns false to keep it out of the OutList: it was
	// held, to be sent later.
	bool OnPlanningOrderQueued(EventClass& event)
	{
		DropExpired();

		// Playback discards the viewer's orders, so they would never run.
		if (!IsLocalPlayers(event) || ReplaySystem::IsPlaybackActive())
			return true;

		bool hold = !HeldOrders.empty();

		if (IsAddedNode(event))
		{
			auto whom = OrderUnit(event);
			if (auto* const pTechno = whom.As_Techno())
			{
				EventClass loop { event };
				if (AsLoopOrder(pTechno, event, &loop))
				{
					event = loop;
					hold = true;
				}
			}
		}

		const int previewID = IsPreviewedOrder(event) ? AddPreview(event, hold) : -1;

		if (!hold)
			return true;

		HeldOrders.emplace_back(event, previewID);
		SendHeldOrders();
		return false;
	}

	// The order that ran, as the player gave it. Not the Destination: when a group is sent to one cell,
	// Queue_256_Sort (0x64CDA0) moves each unit's Destination to its own cell just before the orders run.
	bool MatchesPending(const EventClass& queued, const EventClass& executed)
	{
		if (queued.Type != executed.Type)
			return false;

		if (executed.Type == EventType::PlanConnect)
		{
			return SameTarget(queued.PlanConnect.Target1, executed.PlanConnect.Target1)
				&& SameTarget(queued.PlanConnect.Target2, executed.PlanConnect.Target2);
		}

		const auto& a = queued.MegaMission;
		const auto& b = executed.MegaMission;
		return SameTarget(a.Whom, b.Whom) && a.Mission == b.Mission && SameTarget(a.Target, b.Target)
			&& SameTarget(a.Follow, b.Follow);
	}

	void OnEventExecute(const EventClass& event)
	{
		SkipNextAddSound = false;

		if (Pending.empty() || !IsPreviewedOrder(event) || !IsLocalPlayers(event))
			return;

		// A unit's orders run in the order they were sent, so its first match is this one.
		for (auto it = Pending.begin(); it != Pending.end(); ++it)
		{
			if (!it->Held && MatchesPending(it->Event, event))
			{
				Pending.erase(it);

				// Its sound was played at the click.
				SkipNextAddSound = event.Type == EventType::MegaMission;
				return;
			}
		}
	}

	void DrawPending(DrawPass pass)
	{
		if (Pending.empty() || !PlanningNodeClass::IsPlanningModeActive())
			return;

		const auto* const pPlayer = HouseClass::CurrentPlayer;
		if (!pPlayer)
			return;

		const int routeColor = RouteColor(pPlayer);

		// Each unit's previews in click order, each starting where the one before ended.
		std::vector<bool> drawn(Pending.size(), false);
		for (size_t first = 0; first < Pending.size(); ++first)
		{
			if (drawn[first])
				continue;

			auto whom = OrderUnit(Pending[first].Event);
			auto* const pTechno = whom.As_Techno();

			CoordStruct from {};
			const bool haveStart = pTechno && RouteEnd(pTechno, &from);
			const int color = pass == DrawPass::Outline && pTechno ? OutlineColor(pTechno) : routeColor;

			// The first line of a route without nodes so far.
			bool isFirstLine = haveStart && (!pTechno->PlanningToken || pTechno->PlanningToken->PlanningNodes.Count <= 0);
			RouteStart start { from, RouteWidth, true };
			if (isFirstLine)
			{
				start = GetRouteStart(pTechno);
				from = start.Location;
			}

			for (size_t i = first; i < Pending.size(); ++i)
			{
				if (drawn[i] || !SameTarget(OrderUnit(Pending[i].Event), whom))
					continue;

				drawn[i] = true;
				if (!haveStart)
					continue;

				auto& event = Pending[i].Event;
				CoordStruct to {};
				if (event.Type == EventType::PlanConnect)
				{
					auto* const pNode = event.PlanConnect.Target2.As_Abstract();
					if (!pNode)
						continue;

					to = pNode->GetCoords();
				}
				else
				{
					to = OrderLocation(event);
					if (IsNoLocation(to))
						continue;
				}

				const auto fromPixel = ToPixel(from);
				const auto toPixel = ToPixel(to);
				if (!isFirstLine)
				{
					DrawRouteLine(fromPixel, toPixel, RouteWidth, color, pass);
				}
				else if (start.HasLine)
				{
					DrawSquare(fromPixel, 3, color, pass);
					DrawRouteLine(fromPixel, toPixel, start.Width, color, pass);
				}

				isFirstLine = false;
				if (event.Type == EventType::MegaMission)
					DrawSquare(toPixel, 4, color, pass);

				from = to;
			}
		}
	}
}

// Queue_Mission_6521C0 adds an order to OutList; only the planning code uses it: an order added to a
// route (0x637DD0), a loop (0x6394E0, 0x63AD50), a node deletion (0x637D00) and the commit (0x637A10).
// Here the OutList has room, so the order will go out. The order is on the stack, and nothing has been
// pushed yet, so a held order leaves through the full-OutList exit.
DEFINE_HOOK(0x6521D5, QueuePlanningOrder_Preview, 0x5)
{
	enum { NotQueued = 0x65222A };

	REF_STACK(EventClass, event, 0x4);
	return OnPlanningOrderQueued(event) ? 0 : NotQueued;
}

// EventClass::Execute, before anything can refuse the order: the previewed order is running now, so
// its preview goes and the route's own node (if the route takes it) is drawn from here on.
DEFINE_HOOK(0x4C6CC8, EventClass_Execute_PlanningPreview, 0x5)
{
	GET(const EventClass*, pEvent, ESI);
	OnEventExecute(*pEvent);
	return 0;
}

// 0x638120, the local player's order was added to a route: AddPlanningModeCommandSound. Skip it when
// the click already played it.
DEFINE_HOOK(0x638597, PlanningOrderAdded_SoundPlayedOnClick, 0x5)
{
	enum { SkipSound = 0x6385B3 };

	const bool skip = SkipNextAddSound;
	SkipNextAddSound = false;
	return skip ? SkipSound : 0;
}

// The start of the routes' coloured pass, after all their outlines: the previews' outlines go under the
// coloured lines too.
DEFINE_HOOK(0x63B150, DrawRoutes_PlanningPreviewOutline, 0x5)
{
	DrawPending(DrawPass::Outline);
	return 0;
}

// Tactical::Render, after the routes are drawn (0x6D46EA, 0x6D46EF) and before the units' action lines.
// Held orders are sent from here too: it runs every frame, after the frame's orders have run.
DEFINE_HOOK(0x6D46F4, TacticalRender_DrawPlanningPreview, 0x5)
{
	DropExpired();
	SendHeldOrders();
	DrawPending(DrawPass::Color);
	return 0;
}
