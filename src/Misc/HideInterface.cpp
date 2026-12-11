/**
*  yrpp-spawner
*
*  Copyright(C) 2025-present CnCNet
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

// Hiding the sidebar and the bottom bar gives their part of the screen to the battlefield.
//
// The engine still has the machinery of the days its sidebar could be put away: TabClass::Activate(0)
// takes the sidebar's and the bottom bar's buttons off the screen, and the sidebar is then not drawn
// or blitted. The battlefield is drawn into the composite surface, which is the screen less the
// sidebar's width - so for it to take the sidebar's place, the composite and tile surfaces are made
// the screen's full width, and the game's view (its bounds, the tactical view's copy, the Z and A
// buffers, the battlefield's button and tooltip) is set to the new size. The bottom bar is drawn into
// the composite below the view; hidden, the view takes its rows instead, and the bar is not drawn.
//
// The engine turns the sidebar back on every frame (SidebarClass::AI) and on loads; while it is
// hidden, that is refused. Whatever else the engine changes - a load making the surfaces afresh -
// is put right on the next frame drawn.
//
// With the sidebar hidden, a streamer's overlay can have edges of the screen kept free: the view is
// then that much smaller (the composite stays the screen's width, so all of it is blitted), the
// message list moves with the view, and the edges are filled black once the frame is drawn.

#include "HideInterface.h"
#include "GameView.h"
#include "Observers.Zoom.h"

#include <Utilities/Macro.h>

#include <CCINIClass.h>
#include <CCToolTip.h>
#include <GadgetClass.h>
#include <MessageListClass.h>
#include <MouseClass.h>
#include <ScenarioClass.h>
#include <StringTable.h>
#include <Surface.h>
#include <TacticalClass.h>
#include <ToolTipManager.h>

#include <GScreenClass.h>

#include <Windows.h>

#include <algorithm>
#include <cmath>

namespace HideInterface
{
	namespace
	{
		enum class Layout
		{
			Normal,
			NoBottomBar,
			NoSidebar, // no bottom bar either
		};

		constexpr const char* OptionsSection = "Options";
		constexpr const char* Keys[] = { "ObserverHideSidebar", "ObserverHideBottomBar", "HideSuperWeaponTimers" };

		bool Hidden[3] {};       // the streamer's own setting
		bool ShownByHand[3] {};  // shown by the hotkey although an overlay hides it
		OverlayRequest Overlay;  // what the overlays ask for
		bool Loaded = false;

		// The edges of the screen kept free, in pixels.
		struct Edges
		{
			int Top = 0, Right = 0, Bottom = 0;
			bool operator==(const Edges& other) const
			{
				return Top == other.Top && Right == other.Right && Bottom == other.Bottom;
			}
			bool operator!=(const Edges& other) const { return !(*this == other); }
			bool Any() const { return Top || Right || Bottom; }
		};

		Layout Applied = Layout::Normal; // the layout the screen has
		bool Dirty = false;              // the engine changed something: lay the screen out again
		bool Applying = false;           // our own calls into the engine
		bool BarButtonsRemoved = false;  // the bottom bar's buttons taken off while the sidebar's stay
		Edges AppliedEdges;              // the edges kept free in the layout the screen has

		void Load()
		{
			if (Loaded)
				return;

			Loaded = true;
			for (int i = 0; i < 3; ++i)
				Hidden[i] = CCINIClass::INI_RA2MD.ReadBool(OptionsSection, Keys[i], false);
		}

		void Remember(Part part)
		{
			const int i = static_cast<int>(part);

			// The game writes the settings it holds back to RA2MD.INI when its own options change.
			CCINIClass::INI_RA2MD.WriteBool(OptionsSection, Keys[i], Hidden[i]);

			char path[MAX_PATH];
			if (GetFullPathNameA("RA2MD.INI", MAX_PATH, path, nullptr))
				WritePrivateProfileStringA(OptionsSection, Keys[i], Hidden[i] ? "yes" : "no", path);
		}

		Layout Wanted()
		{
			Load();
			if (!GameView::IsObserving())
				return Layout::Normal;

			if (IsHidden(Part::Sidebar))
				return Layout::NoSidebar;

			if (IsHidden(Part::BottomBar))
				return Layout::NoBottomBar;

			return Layout::Normal;
		}

		// The edges the overlays want kept free, for a layout.
		Edges WantedEdges(Layout layout)
		{
			if (layout != Layout::NoSidebar)
				return {};

			const auto& window = DSurface::WindowBounds;
			auto pixels = [](double share, int size)
			{
				return static_cast<int>(std::lround(std::clamp(share, 0.0, 0.4) * size));
			};

			Edges edges;
			edges.Top = pixels(Overlay.Top, window.Height);
			edges.Bottom = pixels(Overlay.Bottom, window.Height);
			edges.Right = pixels(Overlay.Right, window.Width);
			return edges;
		}

		bool ActivateTabs(int control)
		{
			return reinterpret_cast<bool(__thiscall*)(TabClass*, int)>(0x6D04F0)(&TabClass::Instance, control);
		}

		// The bottom bar's buttons - its commands, and the thumb that opens or closes it - and their
		// tooltips, off the screen; as TabClass::Activate(0) takes them, without the sidebar's.
		void RemoveBottomBarButtons()
		{
			reinterpret_cast<void(__thiscall*)(TabClass*)>(0x6D14F0)(&TabClass::Instance); // Hide_Advanced_Commands
			reinterpret_cast<void(__thiscall*)(GScreenClass*, GadgetClass*)>(0x4F4450)( // GScreenClass::Remove_A_Button
				&TabClass::Instance, reinterpret_cast<GadgetClass*>(0xB0CC40)); // TabThumbButtonDeactivated
			if (auto const pToolTips = CCToolTip::Instance)
				pToolTips->Remove(241);
		}

		void ReplaceSurface(DSurface*& pSurface, int width, int height)
		{
			auto pOld = pSurface;
			pSurface = GameView::CreateSurface(width, height);
			if (DSurface::Temp == pOld)
				DSurface::Temp = pSurface;

			GameView::DestroySurface(pOld);
		}

		// The game's view at a new size, as DisplayClass::Set_View_Dimensions sets it - without
		// starting the message list afresh, which would lose its messages and a message being typed.
		void SetView(const RectangleStruct& view)
		{
			DSurface::ViewBounds = view;

			RectangleStruct copy = view;
			reinterpret_cast<void(__thiscall*)(TacticalClass*, RectangleStruct*)>(0x6D5F60)(TacticalClass::Instance, &copy);
			GameView::ResizeBuffers(view);

			auto const pBattlefield = reinterpret_cast<GadgetClass*>(0x8A06F8); // DisplayClass::TacButton
			pBattlefield->X = view.X;
			pBattlefield->Y = view.Y;
			pBattlefield->Width = view.Width;
			pBattlefield->Height = view.Height;

			if (auto const pToolTips = CCToolTip::Instance)
			{
				ToolTip tip;
				tip.GadgetID = 500;
				tip.Bounds = view;
				tip.Text = nullptr;
				tip.field_18 = false;
				pToolTips->Remove(500);
				pToolTips->Add(tip);
			}

			// The messages at the view's top left, as Set_View_Dimensions puts them (MessageListClass::
			// Init at the view's X + 3 and Y); those showing, and a message being typed, move with them.
			auto& messages = MessageListClass::Instance;
			const int dx = view.X + 3 - messages.MessagePos.X;
			const int dy = view.Y - messages.MessagePos.Y;
			if (dx || dy)
			{
				messages.MessagePos.X += dx;
				messages.MessagePos.Y += dy;
				messages.EditPos.X += dx;
				messages.EditPos.Y += dy;
				for (GadgetClass* pLabel = reinterpret_cast<GadgetClass*>(messages.MessageList); pLabel; pLabel = pLabel->GetNext())
					pLabel->X += dx;
				if (auto const pEdit = reinterpret_cast<GadgetClass*>(messages.EditLabel))
				{
					pEdit->X += dx;
					pEdit->Y += dy;
				}
				messages.ComputeY();
			}

			MessageListClass::Instance.SetWidth(view.Width);
		}

		void Apply(Layout layout)
		{
			Applying = true;
			ObserverZoom::ScreenChanging();

			// The game's own view: the screen less the sidebar and the bottom bar.
			RectangleStruct normal {};
			reinterpret_cast<RectangleStruct*(__thiscall*)(RectangleStruct*)>(0x72AD20)(&normal); // Get_Sidebar_Clip_Bounds

			RectangleStruct view = normal;
			const auto& window = DSurface::WindowBounds;
			if (layout != Layout::Normal)
				view.Height = window.Height - view.Y;

			const auto edges = WantedEdges(layout);
			if (layout == Layout::NoSidebar)
			{
				view.X = 0;
				view.Width = window.Width - edges.Right;
				view.Y = std::max(view.Y, edges.Top);
				view.Height = window.Height - edges.Bottom - view.Y;
			}

			// Without the sidebar the composite is the whole screen, edges kept free included.
			const int width = layout == Layout::NoSidebar ? window.Width : view.X + view.Width;
			if (DSurface::Composite->GetWidth() != width)
			{
				ReplaceSurface(DSurface::Composite, width, window.Height);
				ReplaceSurface(DSurface::Tile, width, window.Height);
			}

			// Turning the tabs off takes the bottom bar's buttons with the sidebar's, and on puts both
			// back, the bar as it was left - open or closed. On, the sidebar places itself by the view
			// (SidebarClass::InitGUI): the game's own view, until the view is set below.
			DSurface::ViewBounds = normal;
			const bool sidebar = layout != Layout::NoSidebar;
			if (TabClass::Instance.IsSidebarActive != sidebar)
				ActivateTabs(sidebar ? 1 : 0);

			if (layout == Layout::NoBottomBar)
			{
				RemoveBottomBarButtons();
				BarButtonsRemoved = true;
			}
			else if (layout == Layout::Normal && BarButtonsRemoved)
			{
				ActivateTabs(0);
				ActivateTabs(1);
			}

			SetView(view);

			reinterpret_cast<void(__thiscall*)(GScreenClass*, int)>(0x4F42F0)(&TabClass::Instance, 2); // Flag_To_Redraw: all of it
			*reinterpret_cast<bool*>(0xB0B518) = true; // SidebarBlitRequested_FullRedraw

			Applied = layout;
			AppliedEdges = edges;
			Dirty = false;
			Applying = false;
		}

		bool BottomBarHidden() { return Applied != Layout::Normal; }
	}

	bool IsHidden(Part part)
	{
		Load();
		const int i = static_cast<int>(part);
		return (Hidden[i] || Overlay.Hide[i]) && !ShownByHand[i];
	}

	void SetHidden(Part part, bool hidden, bool remember)
	{
		Load();
		Hidden[static_cast<int>(part)] = hidden;
		if (remember)
			Remember(part);
	}

	void Toggle(Part part)
	{
		if (part != Part::Timers && !GameView::IsObserving())
		{
			MessageListClass::Instance.PrintMessage(
				StringTable::TryFetchString("TXT_HIDE_SIDEBAR_OBSERVERS",
					L"Only observers can hide the sidebar and the bottom bar."),
				0x96, -1, true);
			return;
		}

		const int i = static_cast<int>(part);
		if (IsHidden(part))
		{
			if (Hidden[i])
				SetHidden(part, false, true);
			if (Overlay.Hide[i])
				ShownByHand[i] = true;
		}
		else if (ShownByHand[i])
		{
			ShownByHand[i] = false; // back to what the overlay asks
		}
		else
		{
			SetHidden(part, true, true);
		}
	}

	void SetOverlayRequest(const OverlayRequest& request)
	{
		for (int i = 0; i < 3; ++i)
		{
			// Asked afresh, or no longer asked: the hotkey's showing it is over.
			if (request.Hide[i] != Overlay.Hide[i])
				ShownByHand[i] = false;
		}

		Overlay = request;
	}
}

using namespace HideInterface;

// GScreenClass::Render: the screen laid out as wanted before the frame is drawn.
DEFINE_HOOK(0x4F4480, GScreenClass_Render_HideInterface, 0x8)
{
	if (TacticalClass::Instance && DSurface::Composite)
	{
		const auto wanted = Wanted();
		if (wanted != Applied || (Dirty && wanted != Layout::Normal) || WantedEdges(wanted) != AppliedEdges)
			Apply(wanted);
	}

	return 0;
}

// GScreenClass::Render, once the frame is drawn and before the cursor: the edges kept free are black
// - whatever was drawn there, tooltips and the debug panel included.
DEFINE_HOOK(0x4F4583, GScreenClass_Render_KeptFree, 0x6)
{
	auto const pComposite = DSurface::Composite;
	if (Applied != Layout::NoSidebar || !AppliedEdges.Any() || !pComposite)
		return 0;

	const auto& view = DSurface::ViewBounds;
	const int width = pComposite->GetWidth();
	const int height = pComposite->GetHeight();
	RectangleStruct rects[] = {
		{ 0, 0, width, view.Y },                                                   // top
		{ 0, view.Y + view.Height, width, height - view.Y - view.Height },         // bottom
		{ view.X + view.Width, view.Y, width - view.X - view.Width, view.Height },  // right
	};

	for (auto& rect : rects)
	{
		if (rect.Width > 0 && rect.Height > 0)
			pComposite->FillRect(&rect, 0);
	}

	return 0;
}

// TabClass::Activate: while the sidebar is hidden, the engine does not turn it back on. Anything else
// that changes it - a load - has the screen laid out again.
DEFINE_HOOK(0x6D04F0, TabClass_Activate_HideInterface, 0x7)
{
	GET(TabClass*, pThis, ECX);
	GET_STACK(int, control, 0x4);

	const bool active = pThis->IsSidebarActive;
	const bool becomes = control == -1 ? !active : control == 1;
	if (becomes == active)
		return 0;

	if (!Applying)
	{
		if (Applied == Layout::NoSidebar && becomes)
		{
			R->EAX(0);
			return 0x6D0679; // `retn 4`
		}

		if (Applied != Layout::Normal)
			Dirty = true;
	}

	if (becomes)
		BarButtonsRemoved = false; // they come back with the sidebar's

	return 0;
}

// TabClass::Draw_It: the bottom bar is not drawn while hidden - the battlefield has its rows.
DEFINE_HOOK(0x6D0BD1, TabClass_DrawIt_HideBottomBar, 0x6)
{
	return BottomBarHidden() ? 0x6D0E28 : 0;
}

// TabClass::AI gives the cursor its plain shape over the bottom bar: not while the battlefield is
// there instead.
DEFINE_HOOK(0x6D06BD, TabClass_AI_HideBottomBar, 0x6)
{
	return BottomBarHidden() ? 0x6D0702 : 0;
}

// GScreenClass::Do_Blit leaves the bottom bar's rows out of some blits, as unchanged: not while the
// battlefield is there instead.
DEFINE_HOOK(0x4F4A38, GScreenClass_DoBlit_HideBottomBar, 0x5)
{
	return BottomBarHidden() ? 0x4F4A57 : 0;
}

// ScrollClass::Edge_Scroll puts the screen's right edge at the composite's width plus the sidebar's:
// with the sidebar hidden the composite is the screen's whole width.
DEFINE_HOOK(0x692BB8, ScrollClass_EdgeScroll_HideSidebar, 0x8)
{
	if (Applied == Layout::NoSidebar)
		R->EBP(DSurface::WindowBounds.Width - 1);

	return 0;
}

// Print_Timer_On_Tactical (__fastcall, four arguments on the stack): the superweapon timers hidden. The
// mission timer, when running, is always the first.
DEFINE_HOOK(0x6D4B50, PrintTimerOnTactical_HideTimers, 0x6)
{
	GET(int, index, ECX);

	if (!IsHidden(Part::Timers))
		return 0;

	auto const pScenario = ScenarioClass::Instance;
	if (index == 0 && pScenario && pScenario->MissionTimer.StartTime != -1)
		return 0;

	return 0x6E28D1; // a `retn 10h` (TActionClass::Zoom_In's)
}

// A load - a saved game, or a replay seek restoring a keyframe - makes the surfaces and the view
// afresh at their normal sizes.
DEFINE_HOOK(0x67E6DA, LoadGame_AfterInit_HideInterface, 0x6)
{
	Dirty = true;
	return 0;
}

// The scenario starts - a new game, or playback jumping back to the start.
DEFINE_HOOK(0x685659, ScenarioClass_ClearClasses_HideInterface, 0xA)
{
	Dirty = true;
	return 0;
}
