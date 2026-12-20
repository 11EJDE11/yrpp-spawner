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
//
// The minimap is the radar's own picture. The radar keeps drawing while the sidebar is hidden
// (PowerClass::Draw_It always calls RadarClass::Draw_It), into a surface of its own that is then
// copied to the sidebar's: that surface is copied, scaled, to a corner of the battlefield once the
// frame is drawn, with the box of the part shown. A left click on it is taken from the keyboard queue
// before the battlefield's button sees it, and the view is moved as the radar moves it.

#include "HideInterface.h"
#include "GameView.h"
#include "Observers.Zoom.h"

#include <Utilities/Macro.h>

#include <CCINIClass.h>
#include <CCToolTip.h>
#include <GadgetClass.h>
#include <MessageListClass.h>
#include <MouseClass.h>
#include <RadarClass.h>
#include <WWKeyboardClass.h>
#include <WWMouseClass.h>
#include <Drawing.h>
#include <ScenarioClass.h>
#include <StringTable.h>
#include <Surface.h>
#include <TacticalClass.h>
#include <ToolTipManager.h>

#include <GScreenClass.h>

#include <Windows.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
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

		constexpr const char* MinimapKey = "ObserverMinimap";
		bool MinimapSetting = false;      // the streamer's own setting
		bool MinimapHiddenByHand = false; // hidden by the hotkey although an overlay asks for it
		int MinimapCornerSetting = static_cast<int>(Corner::TopRight);
		double MinimapSizeSetting = 0.15;
		RectangleStruct MinimapBounds {}; // where it was drawn last, for the mouse; empty if it was not
		bool MinimapDragging = false;     // the left button went down on it and is still held
		bool MinimapReleaseOwed = false;  // that press was taken: its release is taken too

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
			auto& ini = CCINIClass::INI_RA2MD;
			for (int i = 0; i < 3; ++i)
				Hidden[i] = ini.ReadBool(OptionsSection, Keys[i], false);

			MinimapSetting = ini.ReadBool(OptionsSection, MinimapKey, false);

			char corner[32];
			if (ini.ReadString(OptionsSection, "ObserverMinimapCorner", "", corner, sizeof(corner)) > 0)
			{
				const int parsed = ParseCorner(corner);
				if (parsed >= 0)
					MinimapCornerSetting = parsed;
			}

			char size[32];
			if (ini.ReadString(OptionsSection, "ObserverMinimapSize", "", size, sizeof(size)) > 0)
			{
				char* end = nullptr;
				const double parsed = std::strtod(size, &end);
				if (end != size)
					MinimapSizeSetting = std::clamp(parsed, 0.0, 0.5);
			}
		}

		void WriteOption(const char* key, bool value)
		{
			// The game writes the settings it holds back to RA2MD.INI when its own options change.
			CCINIClass::INI_RA2MD.WriteBool(OptionsSection, key, value);

			char path[MAX_PATH];
			if (GetFullPathNameA("RA2MD.INI", MAX_PATH, path, nullptr))
				WritePrivateProfileStringA(OptionsSection, key, value ? "yes" : "no", path);
		}

		void Remember(Part part)
		{
			const int i = static_cast<int>(part);
			WriteOption(Keys[i], Hidden[i]);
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

		// Where the minimap goes: a corner of the battlefield shown, as wide as the share asked for
		// of the screen's width, the radar's shape - and no more than half the battlefield either way.
		bool PlaceMinimap(const RectangleStruct& radar, RectangleStruct& bounds)
		{
			const bool asked = Overlay.Minimap && !MinimapHiddenByHand;
			const double size = asked && Overlay.MinimapSize >= 0.0 ? Overlay.MinimapSize : MinimapSizeSetting;
			const int corner = asked && Overlay.MinimapCorner >= 0 ? Overlay.MinimapCorner : MinimapCornerSetting;

			const auto& view = DSurface::ViewBounds;
			double width = size > 0.0 ? size * DSurface::WindowBounds.Width : radar.Width;
			double height = width * radar.Height / radar.Width;
			if (height > view.Height / 2.0)
			{
				width *= view.Height / 2.0 / height;
				height = view.Height / 2.0;
			}
			if (width > view.Width / 2.0)
			{
				height *= view.Width / 2.0 / width;
				width = view.Width / 2.0;
			}

			bounds.Width = static_cast<int>(std::lround(width));
			bounds.Height = static_cast<int>(std::lround(height));
			if (bounds.Width < 16 || bounds.Height < 16)
				return false;

			constexpr int margin = 8;
			const bool left = corner == static_cast<int>(Corner::TopLeft) || corner == static_cast<int>(Corner::BottomLeft);
			const bool top = corner == static_cast<int>(Corner::TopLeft) || corner == static_cast<int>(Corner::TopRight);
			bounds.X = left ? view.X + margin : view.X + view.Width - margin - bounds.Width;
			bounds.Y = top ? view.Y + margin : view.Y + view.Height - margin - bounds.Height;
			return true;
		}

		// The radar's picture copied, scaled, into the composite, with a frame and the box of the part
		// of the map shown - as the radar draws them.
		void DrawMinimap(DSurface* pComposite)
		{
			MinimapBounds = {};
			auto& radar = RadarClass::Instance;
			auto const pRadar = reinterpret_cast<DSurface*>(radar.unknown_121C); // RadarClass::RadarSurface
			const auto source = radar.RadarRect; // where the radar's picture goes on the sidebar
			if (!IsMinimapShown() || !pRadar || radar.RadarState != RadarStateType::Active
				|| source.Width <= 0 || source.Height <= 0)
			{
				return;
			}

			RectangleStruct bounds;
			if (!PlaceMinimap(source, bounds))
				return;

			const int sourceWidth = std::min(source.Width, pRadar->GetWidth());
			const int sourceHeight = std::min(source.Height, pRadar->GetHeight());
			if (sourceWidth <= 0 || sourceHeight <= 0 || pRadar->GetBytesPerPixel() != 2 || pComposite->GetBytesPerPixel() != 2
				|| bounds.X < 1 || bounds.Y < 1 || bounds.X + bounds.Width + 1 > pComposite->GetWidth()
				|| bounds.Y + bounds.Height + 1 > pComposite->GetHeight())
			{
				return;
			}

			auto const pSourceBits = static_cast<const BYTE*>(pRadar->Lock(0, 0));
			if (!pSourceBits)
				return;

			auto const pTargetBits = static_cast<BYTE*>(pComposite->Lock(0, 0));
			if (!pTargetBits)
			{
				pRadar->Unlock();
				return;
			}

			const int sourcePitch = pRadar->GetPitch();
			const int targetPitch = pComposite->GetPitch();
			for (int y = 0; y < bounds.Height; ++y)
			{
				auto const pFrom = reinterpret_cast<const WORD*>(pSourceBits + (y * sourceHeight / bounds.Height) * sourcePitch);
				auto const pTo = reinterpret_cast<WORD*>(pTargetBits + (bounds.Y + y) * targetPitch) + bounds.X;
				for (int x = 0; x < bounds.Width; ++x)
					pTo[x] = pFrom[x * sourceWidth / bounds.Width];
			}

			pComposite->Unlock();
			pRadar->Unlock();

			const DWORD color = radar.unknown_1208; // the radar's frame and box colour
			RectangleStruct frame { bounds.X - 1, bounds.Y - 1, bounds.Width + 2, bounds.Height + 2 };
			pComposite->DrawRect(&frame, color);

			// The box of the part of the map shown, as the radar has it on the sidebar.
			const auto& shown = radar.RadarViewRect;
			int left = bounds.X + (shown.X - source.X) * bounds.Width / sourceWidth;
			int top = bounds.Y + (shown.Y - source.Y) * bounds.Height / sourceHeight;
			int right = bounds.X + (shown.X + shown.Width - source.X) * bounds.Width / sourceWidth;
			int bottom = bounds.Y + (shown.Y + shown.Height - source.Y) * bounds.Height / sourceHeight;
			left = std::clamp(left, bounds.X, bounds.X + bounds.Width - 2);
			top = std::clamp(top, bounds.Y, bounds.Y + bounds.Height - 2);
			right = std::clamp(right, left + 2, bounds.X + bounds.Width);
			bottom = std::clamp(bottom, top + 2, bounds.Y + bounds.Height);
			RectangleStruct box { left, top, right - left, bottom - top };
			pComposite->DrawRect(&box, color);

			MinimapBounds = bounds;
		}

		// The view moved to the place on the minimap, as RadarClass::RTacticalClass::Action moves it
		// for a click on the radar: the radar's cell there, kept far enough in for the view to stay
		// on the map.
		void MoveViewTo(int x, int y)
		{
			auto& radar = RadarClass::Instance;
			const auto source = radar.RadarRect;
			const auto& bounds = MinimapBounds;
			if (bounds.Width <= 0 || bounds.Height <= 0 || source.Width <= 0 || source.Height <= 0)
				return;

			Point2D point {
				source.X + std::clamp((x - bounds.X) * source.Width / bounds.Width, 0, source.Width - 1),
				source.Y + std::clamp((y - bounds.Y) * source.Height / bounds.Height, 0, source.Height - 1)
			};
			CellStruct cell {};
			ObjectClass* pObject = nullptr;
			reinterpret_cast<void(__thiscall*)(RadarClass*, Point2D*, CellStruct*, ObjectClass**)>(0x656750)( // Click_Cell_Calc
				&radar, &point, &cell, &pObject);
			if (!cell.X && !cell.Y)
				return;

			const auto& view = DSurface::ViewBounds;
			const auto& map = MapClass::Instance.MapRect;
			int cellX = cell.X, cellY = cell.Y;
			const int across = view.Width / 60 + 2;
			const int edge = map.Width - across / 2 - 1;
			const int topEdge = view.Height / 60 + map.Width + 1;
			const int bottomEdge = 2 * map.Height - view.Height / 60 + map.Width - 1;
			if (cellY - cellX > edge)
			{
				const int shift = cellY - cellX - edge;
				cellY -= shift;
				cellX += shift;
			}
			if (cellX - cellY > map.Width - across / 2 - 2)
			{
				const int shift = cellX - cellY - edge + 1;
				cellY += shift;
				cellX -= shift;
			}
			if (cellX + cellY < topEdge)
			{
				const int shift = topEdge - cellX - cellY;
				cellX += shift;
				cellY += shift;
			}
			if (cellX + cellY > bottomEdge)
			{
				const int shift = cellX + cellY - bottomEdge;
				cellX -= shift;
				cellY -= shift;
			}

			const CellStruct target { static_cast<short>(cellX), static_cast<short>(cellY) };
			auto const pCell = MapClass::Instance.TryGetCellAt(target);
			if (!pCell)
				return;

			auto coords = pCell->GetCellCoords();
			TacticalClass::Instance->SetTacticalPosition(&coords);
			reinterpret_cast<void(__thiscall*)(GScreenClass*, int)>(0x4F42F0)(&MapClass::Instance, 1); // Flag_To_Redraw
			if (auto const pZBuffer = ZBuffer::Instance)
				pZBuffer->MaxValue = 0x8000;
		}

		// Left clicks and drags on the minimap, taken from the keyboard queue before the buttons -
		// the battlefield's among them - read it.
		void MinimapInput()
		{
			auto const pKeyboard = WWKeyboardClass::Instance;
			if (!pKeyboard)
				return;

			const bool shown = MinimapBounds.Width > 0 && Applied == Layout::NoSidebar;
			if (MinimapDragging)
			{
				if (shown && pKeyboard->Down(VK_LBUTTON))
					MoveViewTo(WWMouseClass::Instance->GetX(), WWMouseClass::Instance->GetY());
				else
					MinimapDragging = false;
			}

			auto check = [pKeyboard]() { return reinterpret_cast<unsigned short(__thiscall*)(WWKeyboardClass*)>(0x54F000)(pKeyboard); };
			auto get = [pKeyboard]() { return reinterpret_cast<unsigned short(__thiscall*)(WWKeyboardClass*)>(0x54F050)(pKeyboard); };

			for (int taken = 0; taken < 16; ++taken)
			{
				const unsigned short key = check();
				if ((key & 0xFF) != VK_LBUTTON)
					return;

				if (key != VK_LBUTTON) // the button let go: the release of a press taken is taken too
				{
					if (!MinimapReleaseOwed)
						return;

					get();
					MinimapReleaseOwed = false;
					MinimapDragging = false;
					continue;
				}

				// A press: the mouse's position follows it in the queue.
				const int x = pKeyboard->Buffer[(pKeyboard->Head + 1) % 256];
				const int y = pKeyboard->Buffer[(pKeyboard->Head + 2) % 256];
				const auto& bounds = MinimapBounds;
				if (!shown || x < bounds.X || y < bounds.Y || x >= bounds.X + bounds.Width || y >= bounds.Y + bounds.Height)
					return;

				get();
				MinimapReleaseOwed = true;
				MinimapDragging = true;
				MoveViewTo(x, y);
			}
		}
	}

	int ParseCorner(const char* name)
	{
		static constexpr const char* names[] = { "TopLeft", "TopRight", "BottomLeft", "BottomRight" };
		for (int i = 0; i < 4; ++i)
		{
			if (name && _stricmp(name, names[i]) == 0)
				return i;
		}

		return -1;
	}

	bool IsMinimapShown()
	{
		Load();
		return (MinimapSetting || Overlay.Minimap) && !MinimapHiddenByHand;
	}

	void ToggleMinimap()
	{
		if (!GameView::IsObserving())
		{
			MessageListClass::Instance.PrintMessage(
				StringTable::TryFetchString("TXT_MINIMAP_OBSERVERS",
					L"Only observers can show the minimap, with the sidebar hidden."),
				0x96, -1, true);
			return;
		}

		if (IsMinimapShown())
		{
			if (MinimapSetting)
			{
				MinimapSetting = false;
				WriteOption(MinimapKey, false);
			}
			if (Overlay.Minimap)
				MinimapHiddenByHand = true;
		}
		else if (MinimapHiddenByHand)
		{
			MinimapHiddenByHand = false; // back to what the overlay asks
		}
		else
		{
			MinimapSetting = true;
			WriteOption(MinimapKey, true);
		}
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

		// Asked afresh, or no longer asked: the hotkey's hiding it is over.
		if (request.Minimap != Overlay.Minimap)
			MinimapHiddenByHand = false;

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
	if (Applied != Layout::NoSidebar || !pComposite)
	{
		MinimapBounds = {};
		return 0;
	}

	DrawMinimap(pComposite);
	if (!AppliedEdges.Any())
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

// GScreenClass::Input, before the buttons read the keyboard: clicks on the minimap are its own.
DEFINE_HOOK(0x4F434B, GScreenClass_Input_Minimap, 0x6)
{
	MinimapInput();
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
