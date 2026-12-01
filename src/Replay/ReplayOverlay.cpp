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

#include "ReplayOverlay.h"
#include "ReplayControls.h"
#include "ReplaySeek.h"
#include "ReplaySystem.h"

#include <Misc/Observers.Zoom.h>
#include <Misc/ShroudView.h>
#include <HouseClass.h>
#include <Drawing.h>
#include <Surface.h>
#include <Unsorted.h>

#include <windows.h>

#include <algorithm>
#include <cstdio>

namespace ReplaySystem
{
	namespace Overlay
	{
		namespace
		{
#pragma region Layout

			constexpr int PanelHeight = 58;
			constexpr int PanelMaxWidth = 620;
			constexpr int PanelMinWidth = 320;
			constexpr int PanelBottomMargin = 14;
			constexpr int PanelPadding = 10;

			constexpr int ButtonWidth = 30;
			constexpr int ButtonHeight = 20;
			constexpr int ButtonGap = 4;
			constexpr int ButtonRowTop = 7;

			constexpr int TrackHeight = 10;
			constexpr int TrackTop = 35;
			constexpr int HandleWidth = 7;
			constexpr int HandleOverhang = 3;

			constexpr int KeyframeTickWidth = 1;
			constexpr int MaxDrawnKeyframes = 256;

			// The tab that brings a hidden bar back, sitting at the bottom of where the bar was.
			constexpr int ShowTabWidth = 44;
			constexpr int ShowTabHeight = 14;

			// Frame stepping is left to the hotkeys: it is a debugging aid, and a step back costs a
			// whole keyframe load per click.
			enum ButtonID
			{
				Button_JumpStart = 0,
				Button_Slower,
				Button_PlayPause,
				Button_Faster,
				Button_JumpEnd,
				Button_Hide,
				// Whose view is shown; a click steps to the next player's, then the whole map.
				Button_View,
				ButtonCount
			};

			struct PanelLayout
			{
				bool Valid = false;
				RectangleStruct Panel {};
				RectangleStruct Buttons[ButtonCount] {};
				RectangleStruct Track {};
				RectangleStruct ShowTab {};
				Point2D ClockRight {};
				Point2D SpeedRight {};
			};

			bool Contains(const RectangleStruct& rect, int x, int y)
			{
				return x >= rect.X && x < rect.X + rect.Width
					&& y >= rect.Y && y < rect.Y + rect.Height;
			}

			PanelLayout ComputeLayout()
			{
				PanelLayout layout {};

				// Sit inside the tactical view rather than the whole screen, so the sidebar never
				// covers an end of the bar.
				const RectangleStruct& view = ObserverZoom::ScreenViewBounds();
				if (view.Width <= 0 || view.Height <= 0)
					return layout;

				const int width = std::clamp(view.Width - 2 * PanelPadding, PanelMinWidth, PanelMaxWidth);
				if (width > view.Width)
					return layout;

				layout.Panel.Width = width;
				layout.Panel.Height = PanelHeight;
				layout.Panel.X = view.X + (view.Width - width) / 2;
				layout.Panel.Y = view.Y + view.Height - PanelHeight - PanelBottomMargin;

				if (layout.Panel.Y < view.Y)
					return layout;

				int buttonX = layout.Panel.X + PanelPadding;
				const int buttonY = layout.Panel.Y + ButtonRowTop;
				for (int i = 0; i < Button_Hide; ++i)
				{
					layout.Buttons[i] = { buttonX, buttonY, ButtonWidth, ButtonHeight };
					buttonX += ButtonWidth + ButtonGap;
				}

				// The view button follows the transport buttons, as wide as the clock leaves room for.
				if (ShroudView::ShowableCount() > 0)
				{
					const int viewWidth = std::clamp(width - 340, 50, 120);
					layout.Buttons[Button_View] = { buttonX + 6, buttonY, viewWidth, ButtonHeight };
				}

				// Hide sits apart at the right-hand end, after the clock and speed readout.
				const int panelRight = layout.Panel.X + layout.Panel.Width - PanelPadding;
				layout.Buttons[Button_Hide] = { panelRight - ButtonWidth, buttonY, ButtonWidth, ButtonHeight };

				const int textRight = layout.Buttons[Button_Hide].X - 8;
				layout.SpeedRight = { textRight, buttonY + 4 };
				layout.ClockRight = { textRight - 60, buttonY + 4 };

				layout.ShowTab = {
					layout.Panel.X + (layout.Panel.Width - ShowTabWidth) / 2,
					layout.Panel.Y + layout.Panel.Height - ShowTabHeight,
					ShowTabWidth,
					ShowTabHeight
				};

				layout.Track.X = layout.Panel.X + PanelPadding;
				layout.Track.Y = layout.Panel.Y + TrackTop;
				layout.Track.Width = layout.Panel.Width - 2 * PanelPadding;
				layout.Track.Height = TrackHeight;

				layout.Valid = true;
				return layout;
			}

			RectangleStruct TrackHitArea(const PanelLayout& layout)
			{
				return {
					layout.Track.X - HandleWidth,
					layout.Track.Y - HandleOverhang - 3,
					layout.Track.Width + 2 * HandleWidth,
					layout.Track.Height + 2 * (HandleOverhang + 3)
				};
			}

#pragma endregion Layout

#pragma region Palette

			int Rgb(int r, int g, int b)
			{
				return Drawing::RGB_To_Int(r, g, b);
			}

			ColorStruct PanelFill() { return ColorStruct { 8, 10, 14 }; }

			int ColorPanelEdge()     { return Rgb(90, 100, 120); }
			int ColorButtonFill()    { return Rgb(38, 44, 56); }
			int ColorButtonHover()   { return Rgb(60, 72, 92); }
			int ColorButtonPressed() { return Rgb(96, 116, 148); }
			int ColorButtonEdge()    { return Rgb(112, 126, 150); }
			int ColorGlyph()         { return Rgb(224, 230, 240); }
			int ColorGlyphDim()      { return Rgb(112, 120, 134); }
			int ColorTrack()         { return Rgb(30, 35, 44); }
			int ColorTrackEdge()     { return Rgb(84, 94, 112); }
			int ColorElapsed()       { return Rgb(96, 168, 232); }
			int ColorScrub()         { return Rgb(232, 176, 72); }
			int ColorKeyframeTick()  { return Rgb(70, 116, 156); }
			int ColorHandle()        { return Rgb(236, 240, 248); }
			int ColorText()          { return Rgb(216, 222, 232); }
			int ColorTextDim()       { return Rgb(140, 150, 166); }

#pragma endregion Palette

#pragma region Drawing primitives

			void FillRect(const RectangleStruct& rect, int color)
			{
				if (rect.Width <= 0 || rect.Height <= 0)
					return;

				RectangleStruct copy = rect;
				DSurface::Composite->FillRect(&copy, color);
			}

			void DrawRect(const RectangleStruct& rect, int color)
			{
				if (rect.Width <= 0 || rect.Height <= 0)
					return;

				RectangleStruct copy = rect;
				DSurface::Composite->DrawRect(&copy, color);
			}

			void FillRectTranslucent(const RectangleStruct& rect, ColorStruct color, int opacity)
			{
				if (rect.Width <= 0 || rect.Height <= 0)
					return;

				RectangleStruct copy = rect;
				DSurface::Composite->FillRectTrans(&copy, &color, opacity);
			}

			void DrawTriangle(int x, int y, int width, int height, bool pointsRight, int color)
			{
				const int half = height / 2;
				if (half <= 0)
					return;

				for (int row = 0; row < height; ++row)
				{
					const int fromCentre = std::abs(row - half);
					const int rowWidth = std::max(1, width - (fromCentre * width) / half);
					const int rowX = pointsRight ? x : x + (width - rowWidth);

					FillRect({ rowX, y + row, rowWidth, 1 }, color);
				}
			}

			void DrawTriangleVertical(int x, int y, int width, int height, bool pointsDown, int color)
			{
				if (height <= 0)
					return;

				for (int row = 0; row < height; ++row)
				{
					const int fromBase = pointsDown ? row : height - 1 - row;
					const int rowWidth = std::max(1, width - (fromBase * width) / height);
					const int rowX = x + (width - rowWidth) / 2;

					FillRect({ rowX, y + row, rowWidth, 1 }, color);
				}
			}

			void DrawPauseBars(int x, int y, int width, int height, int color)
			{
				const int barWidth = std::max(2, width / 3);
				FillRect({ x, y, barWidth, height }, color);
				FillRect({ x + width - barWidth, y, barWidth, height }, color);
			}

			void DrawTextRightAligned(const wchar_t* text, const Point2D& rightEdge, int color)
			{
				RectangleStruct bounds = DSurface::Composite->GetRect();
				Point2D location = rightEdge;

				DSurface::Composite->DrawText(text, &bounds, &location, color, 0,
					TextPrintType::Point6 | TextPrintType::Right | TextPrintType::FullShadow);
			}

#pragma endregion Drawing primitives

#pragma region Interaction state

			struct InteractionState
			{
				bool LeftDownLastFrame = false;
				bool HadFocus = false;
				int PressedButton = -1;
				bool DraggingHandle = false;
				int ScrubFrame = 0;
				int HoveredButton = -1;
				int HoveredTrackFrame = -1;
				int HoveredTrackX = 0;

				// While the bar is hidden: the show tab is drawn only with the mouse over the bar's
				// footprint, so a hidden bar leaves the screen clear.
				bool ShowTabRevealed = false;
				bool ShowTabHovered = false;
				bool ShowTabPressed = false;
			};

			InteractionState Interaction;

			// GetAsyncKeyState reports the physical button whichever window it is pressed over, so a
			// click in another program would otherwise drive the seek bar at wherever the game last
			// saw the cursor. GameInFocus is no help: with cnc-ddraw's noactivateapp the game is never
			// told it lost focus.
			bool GameHasFocus()
			{
				return Game::hWnd && GetForegroundWindow() == Game::hWnd;
			}

			bool IsPhysicalLeftButtonDown()
			{
				return (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
			}

			bool IsLeftButtonDown()
			{
				return GameHasFocus() && IsPhysicalLeftButtonDown();
			}

			int FrameAtTrackPosition(const PanelLayout& layout, int mouseX)
			{
				const int total = std::max(1, Seek::TotalFrames());
				const int width = std::max(1, layout.Track.Width);
				const int offset = std::clamp(mouseX - layout.Track.X, 0, width);

				return static_cast<int>((static_cast<long long>(offset) * total) / width);
			}

			int TrackPositionForFrame(const PanelLayout& layout, int frame)
			{
				const int total = std::max(1, Seek::TotalFrames());
				const int clamped = std::clamp(frame, 0, total);

				return layout.Track.X
					+ static_cast<int>((static_cast<long long>(clamped) * layout.Track.Width) / total);
			}

			int DisplayFrame()
			{
				return Interaction.DraggingHandle ? Interaction.ScrubFrame : Seek::CurrentFrame();
			}

			void ActivateButton(int button)
			{
				switch (button)
				{
				case Button_JumpStart:
					Seek::RequestSeek(Seek::EarliestSeekableFrame());
					break;

				case Button_Slower:
					Controls::StepPlaybackSpeed(-1);
					break;

				case Button_PlayPause:
					Controls::TogglePlaybackPause();
					break;

				case Button_Faster:
					Controls::StepPlaybackSpeed(1);
					break;

				case Button_JumpEnd:
					Seek::RequestSeek(Seek::TotalFrames());
					break;

				case Button_Hide:
					Controls::ToggleControlBar();
					break;

				case Button_View:
					ShroudView::Step(1);
					break;

				default:
					break;
				}
			}

#pragma endregion Interaction state

#pragma region Panel drawing

			void DrawButton(const RectangleStruct& rect, int index, bool enabled)
			{
				const bool pressed = Interaction.PressedButton == index;
				const bool hovered = Interaction.HoveredButton == index;

				FillRect(rect, pressed ? ColorButtonPressed() : (hovered ? ColorButtonHover() : ColorButtonFill()));
				DrawRect(rect, ColorButtonEdge());

				const int glyph = enabled ? ColorGlyph() : ColorGlyphDim();
				const int centreX = rect.X + rect.Width / 2;
				const int centreY = rect.Y + rect.Height / 2;
				constexpr int GlyphHeight = 11;
				constexpr int GlyphWidth = 7;
				const int glyphTop = centreY - GlyphHeight / 2;

				switch (index)
				{
				case Button_JumpStart:
					FillRect({ centreX - GlyphWidth - 2, glyphTop, 2, GlyphHeight }, glyph);
					DrawTriangle(centreX - GlyphWidth + 2, glyphTop, GlyphWidth, GlyphHeight, false, glyph);
					break;

				case Button_Slower:
					DrawTriangle(centreX - GlyphWidth - 1, glyphTop, GlyphWidth, GlyphHeight, false, glyph);
					DrawTriangle(centreX + 1, glyphTop, GlyphWidth, GlyphHeight, false, glyph);
					break;

				case Button_PlayPause:
					if (Controls::IsPlaybackPaused())
						DrawTriangle(centreX - GlyphWidth / 2, glyphTop, GlyphWidth + 2, GlyphHeight, true, glyph);
					else
						DrawPauseBars(centreX - GlyphWidth / 2, glyphTop, GlyphWidth, GlyphHeight, glyph);
					break;

				case Button_Faster:
					DrawTriangle(centreX - GlyphWidth - 1, glyphTop, GlyphWidth, GlyphHeight, true, glyph);
					DrawTriangle(centreX + 1, glyphTop, GlyphWidth, GlyphHeight, true, glyph);
					break;

				case Button_JumpEnd:
					DrawTriangle(centreX - GlyphWidth + 1, glyphTop, GlyphWidth, GlyphHeight, true, glyph);
					FillRect({ centreX + GlyphWidth - 3, glyphTop, 2, GlyphHeight }, glyph);
					break;

				case Button_Hide:
					DrawTriangleVertical(centreX - 5, centreY - 3, 11, 6, true, glyph);
					break;

				case Button_View:
				{
					HouseClass* const pShown = ShroudView::ShownHouse();
					RectangleStruct bounds = rect;
					Point2D location = { rect.Width / 2, 1 };
					DSurface::Composite->DrawText(pShown ? pShown->UIName : L"Whole map", &bounds, &location,
						glyph, 0, TextPrintType::Point6 | TextPrintType::Center | TextPrintType::FullShadow);
					break;
				}

				default:
					break;
				}
			}

			void FormatClock(wchar_t* buffer, size_t bufferCount, int frames, int fps)
			{
				if (fps <= 0)
					fps = 1;

				const int totalSeconds = std::max(0, frames) / fps;
				const int hours = totalSeconds / 3600;
				const int minutes = (totalSeconds / 60) % 60;
				const int seconds = totalSeconds % 60;

				if (hours > 0)
					swprintf_s(buffer, bufferCount, L"%d:%02d:%02d", hours, minutes, seconds);
				else
					swprintf_s(buffer, bufferCount, L"%d:%02d", minutes, seconds);
			}

			void DrawTrack(const PanelLayout& layout)
			{
				FillRect(layout.Track, ColorTrack());

				// Where a backwards seek can still land, which is only as far back as the oldest
				// keyframe still on disk.
				int keyframes[MaxDrawnKeyframes] = { 0 };
				const int keyframeCount = Seek::CollectKeyframeFrames(keyframes, MaxDrawnKeyframes);

				const int displayFrame = DisplayFrame();
				const int elapsedRight = TrackPositionForFrame(layout, displayFrame);

				FillRect({ layout.Track.X, layout.Track.Y, elapsedRight - layout.Track.X, layout.Track.Height },
					Interaction.DraggingHandle ? ColorScrub() : ColorElapsed());

				for (int i = 0; i < keyframeCount; ++i)
				{
					const int tickX = TrackPositionForFrame(layout, keyframes[i]);
					FillRect({ tickX, layout.Track.Y, KeyframeTickWidth, layout.Track.Height },
						ColorKeyframeTick());
				}

				DrawRect(layout.Track, ColorTrackEdge());

				const RectangleStruct handle = {
					elapsedRight - HandleWidth / 2,
					layout.Track.Y - HandleOverhang,
					HandleWidth,
					layout.Track.Height + 2 * HandleOverhang
				};

				FillRect(handle, Interaction.DraggingHandle ? ColorScrub() : ColorHandle());
				DrawRect(handle, ColorPanelEdge());
			}

			void DrawHoveredFrame(const PanelLayout& layout)
			{
				if (Interaction.HoveredTrackFrame < 0)
					return;

				wchar_t text[32] = { 0 };
				swprintf_s(text, L"Frame %d", Interaction.HoveredTrackFrame);

				constexpr int TooltipWidth = 108;
				constexpr int TooltipHeight = 16;
				const int minX = layout.Panel.X;
				const int maxX = layout.Panel.X + layout.Panel.Width - TooltipWidth;
				const int tooltipX = std::clamp(Interaction.HoveredTrackX - TooltipWidth / 2, minX, maxX);
				const int tooltipY = std::max(ObserverZoom::ScreenViewBounds().Y,
					layout.Panel.Y - TooltipHeight - 5);
				const RectangleStruct tooltip = { tooltipX, tooltipY, TooltipWidth, TooltipHeight };

				FillRectTranslucent(tooltip, PanelFill(), 90);
				DrawRect(tooltip, ColorTrackEdge());

				RectangleStruct bounds = DSurface::Composite->GetRect();
				Point2D location = { tooltip.X + 4, tooltip.Y };
				DSurface::Composite->DrawText(text, &bounds, &location, ColorScrub(), 0,
					TextPrintType::Point6 | TextPrintType::FullShadow);
			}

			void DrawShowTab(const PanelLayout& layout)
			{
				const RectangleStruct& tab = layout.ShowTab;

				if (Interaction.ShowTabPressed)
					FillRect(tab, ColorButtonPressed());
				else if (Interaction.ShowTabHovered)
					FillRect(tab, ColorButtonHover());
				else
					FillRectTranslucent(tab, PanelFill(), 78);

				DrawRect(tab, ColorPanelEdge());
				DrawTriangleVertical(tab.X + (tab.Width - 11) / 2, tab.Y + (tab.Height - 6) / 2,
					11, 6, false, ColorGlyph());
			}

#pragma endregion Panel drawing

			// Input while the bar is hidden: only the show tab responds, and it only takes the
			// click when the press and release both land on it.
			bool ProcessHiddenBarInput(const PanelLayout& layout, int mouseX, int mouseY, bool leftDown)
			{
				Interaction.PressedButton = -1;
				Interaction.DraggingHandle = false;
				Interaction.HoveredButton = -1;
				Interaction.HoveredTrackFrame = -1;

				const bool justPressed = leftDown && !Interaction.LeftDownLastFrame;
				const bool justReleased = !leftDown && Interaction.LeftDownLastFrame;
				Interaction.LeftDownLastFrame = leftDown;

				Interaction.ShowTabHovered = Contains(layout.ShowTab, mouseX, mouseY);
				Interaction.ShowTabRevealed = Interaction.ShowTabPressed
					|| Contains(layout.Panel, mouseX, mouseY);

				if (justPressed && Interaction.ShowTabHovered)
					Interaction.ShowTabPressed = true;

				const bool holding = Interaction.ShowTabPressed;

				if (justReleased)
				{
					if (Interaction.ShowTabPressed && Interaction.ShowTabHovered)
						Controls::ToggleControlBar();

					Interaction.ShowTabPressed = false;
				}

				return holding || Interaction.ShowTabHovered;
			}

			void ResetShowTab()
			{
				Interaction.ShowTabRevealed = false;
				Interaction.ShowTabHovered = false;
				Interaction.ShowTabPressed = false;
			}
		}

		bool ProcessMouseInput(int mouseX, int mouseY)
		{
			if (!GameHasFocus())
			{
				CancelInteraction();
				Interaction.HadFocus = false;
				return false;
			}

			// The click that brought the window back to the front is not a press on the panel.
			if (!Interaction.HadFocus)
			{
				Interaction.HadFocus = true;
				Interaction.LeftDownLastFrame = IsPhysicalLeftButtonDown();
			}

			const bool leftDown = IsLeftButtonDown();
			const PanelLayout layout = ComputeLayout();

			if (!IsPlaybackActive() || !layout.Valid)
			{
				CancelInteraction();
				return false;
			}

			if (!Controls::IsControlBarVisible())
				return ProcessHiddenBarInput(layout, mouseX, mouseY, leftDown);

			ResetShowTab();

			const bool overTrack = Contains(TrackHitArea(layout), mouseX, mouseY);
			Interaction.HoveredTrackFrame = overTrack ? FrameAtTrackPosition(layout, mouseX) : -1;
			Interaction.HoveredTrackX = mouseX;

			const bool holding = Interaction.DraggingHandle || Interaction.PressedButton >= 0;

			if (!holding && !Contains(layout.Panel, mouseX, mouseY))
			{
				// Tracked even from outside, so moving onto the panel with the button already down is
				// not mistaken for a press on it.
				Interaction.LeftDownLastFrame = leftDown;
				Interaction.HoveredButton = -1;
				Interaction.HoveredTrackFrame = -1;
				return false;
			}

			const bool justPressed = leftDown && !Interaction.LeftDownLastFrame;
			const bool justReleased = !leftDown && Interaction.LeftDownLastFrame;
			Interaction.LeftDownLastFrame = leftDown;

			Interaction.HoveredButton = -1;
			for (int i = 0; i < ButtonCount; ++i)
			{
				if (Contains(layout.Buttons[i], mouseX, mouseY))
				{
					Interaction.HoveredButton = i;
					break;
				}
			}

			if (justPressed)
			{
				if (Interaction.HoveredButton >= 0)
				{
					Interaction.PressedButton = Interaction.HoveredButton;
				}
				else if (Contains(TrackHitArea(layout), mouseX, mouseY))
				{
					Interaction.DraggingHandle = true;
					Interaction.ScrubFrame = FrameAtTrackPosition(layout, mouseX);
				}
			}

			if (Interaction.DraggingHandle && leftDown)
				Interaction.ScrubFrame = FrameAtTrackPosition(layout, mouseX);

			if (justReleased)
			{
				if (Interaction.DraggingHandle)
				{
					const int target = Interaction.ScrubFrame;
					Interaction.DraggingHandle = false;

					// Committed on release rather than while dragging: every intermediate position
					// would otherwise be a keyframe load.
					if (!Seek::RequestSeek(target))
						Controls::PrintControlMessage(L"That part of the replay has not been watched yet.");
				}
				else if (Interaction.PressedButton >= 0
					&& Interaction.PressedButton == Interaction.HoveredButton)
				{
					// Only a press and a release on the same button counts, so sliding off one
					// cancels it the way a button is expected to.
					ActivateButton(Interaction.PressedButton);
				}

				Interaction.PressedButton = -1;
			}

			return true;
		}

		void CancelInteraction()
		{
			Interaction.PressedButton = -1;
			Interaction.DraggingHandle = false;
			Interaction.HoveredButton = -1;
			Interaction.HoveredTrackFrame = -1;
			ResetShowTab();
			Interaction.LeftDownLastFrame = IsLeftButtonDown();
		}

		void Draw()
		{
			if (!IsPlaybackActive() || !DSurface::Composite)
				return;

			const PanelLayout layout = ComputeLayout();
			if (!layout.Valid)
				return;

			if (!Controls::IsControlBarVisible())
			{
				if (Interaction.ShowTabRevealed)
					DrawShowTab(layout);

				return;
			}

			// Percent, not 0-255: DSurface::Fill_Rect_Trans clamps to 100 and scales by /100.
			FillRectTranslucent(layout.Panel, PanelFill(), 78);
			DrawRect(layout.Panel, ColorPanelEdge());

			const bool canRewind = Seek::EarliestSeekableFrame() < Seek::CurrentFrame();
			for (int i = 0; i < ButtonCount; ++i)
			{
				if (layout.Buttons[i].Width <= 0)
					continue;

				const bool needsRewind = (i == Button_JumpStart);
				DrawButton(layout.Buttons[i], i, !needsRewind || canRewind);
			}

			const int fps = Seek::RecordedFPS();
			wchar_t elapsed[16] = { 0 };
			wchar_t total[16] = { 0 };
			FormatClock(elapsed, std::size(elapsed), DisplayFrame(), fps);
			FormatClock(total, std::size(total), Seek::TotalFrames(), fps);

			wchar_t clock[40] = { 0 };
			swprintf_s(clock, L"%s / %s", elapsed, total);
			DrawTextRightAligned(clock, layout.ClockRight, ColorText());

			wchar_t speed[24] = { 0 };
			if (Seek::IsSeeking())
				swprintf_s(speed, L"seeking");
			else
				swprintf_s(speed, L"%.2fx", Controls::PlaybackSpeedMultiplier());

			DrawTextRightAligned(speed, layout.SpeedRight,
				Seek::IsSeeking() ? ColorScrub() : ColorTextDim());

			DrawTrack(layout);
			DrawHoveredFrame(layout);
		}
	}
}
