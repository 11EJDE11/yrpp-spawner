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

		bool Hidden[3] {};
		bool Loaded = false;

		Layout Applied = Layout::Normal; // the layout the screen has
		bool Dirty = false;              // the engine changed something: lay the screen out again
		bool Applying = false;           // our own calls into the engine
		bool BarButtonsRemoved = false;  // the bottom bar's buttons taken off while the sidebar's stay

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

			if (Hidden[static_cast<int>(Part::Sidebar)])
				return Layout::NoSidebar;

			if (Hidden[static_cast<int>(Part::BottomBar)])
				return Layout::NoBottomBar;

			return Layout::Normal;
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

			if (layout == Layout::NoSidebar)
			{
				view.X = 0;
				view.Width = window.Width;
			}

			const int width = view.X + view.Width;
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
			Dirty = false;
			Applying = false;
		}

		bool BottomBarHidden() { return Applied != Layout::Normal; }
	}

	bool IsHidden(Part part)
	{
		Load();
		return Hidden[static_cast<int>(part)];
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

		SetHidden(part, !IsHidden(part), true);
	}
}

using namespace HideInterface;

// GScreenClass::Render: the screen laid out as wanted before the frame is drawn.
DEFINE_HOOK(0x4F4480, GScreenClass_Render_HideInterface, 0x8)
{
	if (TacticalClass::Instance && DSurface::Composite)
	{
		const auto wanted = Wanted();
		if (wanted != Applied || (Dirty && wanted != Layout::Normal))
			Apply(wanted);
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
