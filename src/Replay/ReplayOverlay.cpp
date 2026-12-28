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
#include <cmath>
#include <cstdio>

namespace ReplaySystem
{
	namespace Overlay
	{
		namespace
		{
#pragma region Layout

			// The timeline runs along the top with a time at each end. Under it: whose view is shown on
			// the left, the transport in the middle, the speed and the hide button on the right.
			constexpr int PanelHeight = 62;
			constexpr int PanelMaxWidth = 640;
			constexpr int PanelMinWidth = 380;
			constexpr int PanelSideMargin = 10;
			constexpr int PanelBottomMargin = 14;
			constexpr int PanelPadding = 12;
			constexpr int PanelRadius = 7;

			constexpr int TrackCentre = 15;
			constexpr int TrackHeight = 4;
			constexpr int TrackHoverHeight = 6;
			constexpr int TrackHitHeight = 18;
			constexpr int KnobRadius = 6;
			constexpr int TimeWidth = 34;
			constexpr int TimeWidthWithHours = 48;

			constexpr int ControlsCentre = 41;
			constexpr int ButtonHeight = 24;
			constexpr int ButtonRadius = 5;
			constexpr int PlaySize = 28;
			constexpr int JumpWidth = 28;
			constexpr int JumpGap = 6;
			constexpr int StepWidth = 22;
			constexpr int SpeedWidth = 52;
			constexpr int HideWidth = 24;
			constexpr int GroupGap = 8;
			constexpr int ViewNameMinWidth = 50;
			constexpr int ViewNameMaxWidth = 176;

			constexpr int TextHeight = 16;
			constexpr int TooltipHeight = 20;

			constexpr int MaxDrawnKeyframes = 256;

			// The tab that brings a hidden bar back, sitting at the bottom of where the bar was.
			constexpr int ShowTabWidth = 48;
			constexpr int ShowTabHeight = 16;

			// Frame stepping is left to the hotkeys: it is a debugging aid, and a step back costs a
			// whole keyframe load per click.
			enum ButtonID
			{
				Button_JumpStart = 0,
				Button_PlayPause,
				Button_JumpEnd,
				Button_ViewPrevious,
				// Whose view is shown; a click steps to the next player's, then the whole map.
				Button_View,
				Button_ViewNext,
				Button_Slower,
				// The speed itself; a click goes back to the speed the game was recorded at.
				Button_Speed,
				Button_Faster,
				Button_Hide,
				ButtonCount
			};

			struct PanelLayout
			{
				bool Valid = false;
				RectangleStruct Panel {};
				RectangleStruct Buttons[ButtonCount] {};
				RectangleStruct ViewGroup {};
				RectangleStruct SpeedGroup {};
				RectangleStruct Track {};
				RectangleStruct ShowTab {};
				Point2D ElapsedLeft {};
				Point2D TotalRight {};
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

				const int width = std::clamp(view.Width - 2 * PanelSideMargin, PanelMinWidth, PanelMaxWidth);
				if (width > view.Width)
					return layout;

				layout.Panel.Width = width;
				layout.Panel.Height = PanelHeight;
				layout.Panel.X = view.X + (view.Width - width) / 2;
				layout.Panel.Y = view.Y + view.Height - PanelHeight - PanelBottomMargin;

				if (layout.Panel.Y < view.Y)
					return layout;

				const int left = layout.Panel.X + PanelPadding;
				const int right = layout.Panel.X + width - PanelPadding;

				const bool hasHours = Seek::TotalFrames() / std::max(1, Seek::RecordedFPS()) >= 3600;
				const int timeWidth = hasHours ? TimeWidthWithHours : TimeWidth;
				const int trackCentre = layout.Panel.Y + TrackCentre;
				layout.ElapsedLeft = { left, trackCentre - TextHeight / 2 };
				layout.TotalRight = { right, trackCentre - TextHeight / 2 };
				layout.Track = {
					left + timeWidth + KnobRadius,
					trackCentre - TrackHeight / 2,
					right - left - 2 * (timeWidth + KnobRadius),
					TrackHeight
				};

				const int controlsCentre = layout.Panel.Y + ControlsCentre;
				const int buttonY = controlsCentre - ButtonHeight / 2;

				const int playX = layout.Panel.X + (width - PlaySize) / 2;
				const int transportLeft = playX - JumpGap - JumpWidth;
				layout.Buttons[Button_JumpStart] = { transportLeft, buttonY, JumpWidth, ButtonHeight };
				layout.Buttons[Button_PlayPause] = { playX, controlsCentre - PlaySize / 2, PlaySize, PlaySize };
				layout.Buttons[Button_JumpEnd] = { playX + PlaySize + JumpGap, buttonY, JumpWidth, ButtonHeight };

				// The view group is as wide as the transport leaves room for.
				const int nameWidth = std::min(transportLeft - GroupGap - left - 2 * StepWidth, ViewNameMaxWidth);
				if (nameWidth >= ViewNameMinWidth && ShroudView::ShowableCount() > 0)
				{
					layout.ViewGroup = { left, buttonY, nameWidth + 2 * StepWidth, ButtonHeight };
					layout.Buttons[Button_ViewPrevious] = { left, buttonY, StepWidth, ButtonHeight };
					layout.Buttons[Button_View] = { left + StepWidth, buttonY, nameWidth, ButtonHeight };
					layout.Buttons[Button_ViewNext] = { left + StepWidth + nameWidth, buttonY, StepWidth, ButtonHeight };
				}

				layout.Buttons[Button_Hide] = { right - HideWidth, buttonY, HideWidth, ButtonHeight };

				const int speedX = right - HideWidth - GroupGap - SpeedWidth - 2 * StepWidth;
				layout.SpeedGroup = { speedX, buttonY, SpeedWidth + 2 * StepWidth, ButtonHeight };
				layout.Buttons[Button_Slower] = { speedX, buttonY, StepWidth, ButtonHeight };
				layout.Buttons[Button_Speed] = { speedX + StepWidth, buttonY, SpeedWidth, ButtonHeight };
				layout.Buttons[Button_Faster] = { speedX + StepWidth + SpeedWidth, buttonY, StepWidth, ButtonHeight };

				layout.ShowTab = {
					layout.Panel.X + (width - ShowTabWidth) / 2,
					layout.Panel.Y + PanelHeight - ShowTabHeight,
					ShowTabWidth,
					ShowTabHeight
				};

				layout.Valid = true;
				return layout;
			}

			RectangleStruct TrackHitArea(const PanelLayout& layout)
			{
				return {
					layout.Track.X - KnobRadius,
					layout.Track.Y + layout.Track.Height / 2 - TrackHitHeight / 2,
					layout.Track.Width + 2 * KnobRadius,
					TrackHitHeight
				};
			}

#pragma endregion Layout

#pragma region Palette

			const ColorStruct ColorPanel { 10, 13, 19 };
			const ColorStruct ColorPanelEdge { 86, 98, 120 };
			const ColorStruct ColorLight { 255, 255, 255 };
			const ColorStruct ColorGlyph { 226, 232, 242 };
			const ColorStruct ColorGlyphDim { 98, 106, 120 };
			const ColorStruct ColorText { 226, 232, 242 };
			const ColorStruct ColorTextDim { 150, 160, 176 };
			const ColorStruct ColorAccent { 84, 164, 240 };
			const ColorStruct ColorScrub { 240, 180, 72 };

			// Opacities, in percent.
			constexpr int PanelOpacity = 82;
			constexpr int EdgeOpacity = 70;
			constexpr int GroupOpacity = 8;
			constexpr int HoverOpacity = 16;
			constexpr int PressedOpacity = 30;
			constexpr int TrackOpacity = 22;
			constexpr int TrackHoverOpacity = 24;
			constexpr int KeyframeOpacity = 45;

#pragma endregion Palette

#pragma region Drawing primitives

			void FillRect(const RectangleStruct& rect, const ColorStruct& color, int opacity = 100)
			{
				if (rect.Width <= 0 || rect.Height <= 0)
					return;

				RectangleStruct copy = rect;

				// Fill_Rect_Trans rounds down, so even at 100 it would leave a solid colour a shade dark.
				if (opacity >= 100)
				{
					DSurface::Composite->FillRect(&copy, Drawing::RGB_To_Int(color));
					return;
				}

				// Percent, not 0-255: DSurface::Fill_Rect_Trans clamps to 100 and scales by /100.
				ColorStruct copyColor = color;
				DSurface::Composite->FillRectTrans(&copy, &copyColor, opacity);
			}

			// Draws a shape with smooth edges. distance(x, y) is how far a point lies outside the shape's
			// edge, in pixels, negative inside it; a pixel the edge crosses is blended by how much of it
			// the shape covers. Only pixels within area are visited.
			template <typename TDistance>
			void DrawShape(const RectangleStruct& area, const ColorStruct& color, int opacity, TDistance distance)
			{
				Surface* const pSurface = DSurface::Composite;
				const RectangleStruct bounds = pSurface->GetRect();
				const int left = std::max(area.X, bounds.X);
				const int top = std::max(area.Y, bounds.Y);
				const int right = std::min(area.X + area.Width, bounds.X + bounds.Width);
				const int bottom = std::min(area.Y + area.Height, bounds.Y + bounds.Height);
				if (left >= right || top >= bottom || pSurface->GetBytesPerPixel() != 2)
					return;

				auto pRow = static_cast<WORD*>(pSurface->Lock(left, top));
				if (!pRow)
					return;

				const int stride = pSurface->GetPitch() / 2;
				for (int y = top; y < bottom; ++y, pRow += stride)
				{
					for (int x = left; x < right; ++x)
					{
						const float coverage = std::clamp(0.5f - distance(x + 0.5f, y + 0.5f), 0.0f, 1.0f);
						const int alpha = static_cast<int>(coverage * opacity * 2.56f + 0.5f);
						if (alpha <= 0)
							continue;

						WORD& pixel = pRow[x - left];
						ColorStruct under;
						Drawing::Int_To_RGB(pixel, under);
						pixel = static_cast<WORD>(Drawing::RGB_To_Int(
							under.R + (color.R - under.R) * alpha / 256,
							under.G + (color.G - under.G) * alpha / 256,
							under.B + (color.B - under.B) * alpha / 256));
					}
				}

				pSurface->Unlock();
			}

			// Calls draw(area, centreX, centreY) for each corner square of a rounded rectangle.
			template <typename TDraw>
			void ForEachCorner(const RectangleStruct& rect, int radius, TDraw draw)
			{
				const int right = rect.X + rect.Width - radius;
				const int bottom = rect.Y + rect.Height - radius;

				draw(RectangleStruct { rect.X, rect.Y, radius, radius }, rect.X + radius, rect.Y + radius);
				draw(RectangleStruct { right, rect.Y, radius, radius }, right, rect.Y + radius);
				draw(RectangleStruct { rect.X, bottom, radius, radius }, rect.X + radius, bottom);
				draw(RectangleStruct { right, bottom, radius, radius }, right, bottom);
			}

			void FillRoundRect(const RectangleStruct& rect, int radius, const ColorStruct& color, int opacity)
			{
				radius = std::min({ radius, rect.Width / 2, rect.Height / 2 });
				if (radius <= 0)
				{
					FillRect(rect, color, opacity);
					return;
				}

				// Only the corners need the slow path.
				FillRect({ rect.X + radius, rect.Y, rect.Width - 2 * radius, radius }, color, opacity);
				FillRect({ rect.X, rect.Y + radius, rect.Width, rect.Height - 2 * radius }, color, opacity);
				FillRect({ rect.X + radius, rect.Y + rect.Height - radius, rect.Width - 2 * radius, radius }, color, opacity);

				ForEachCorner(rect, radius, [&](const RectangleStruct& area, int centreX, int centreY)
				{
					DrawShape(area, color, opacity, [=](float x, float y)
					{
						return std::hypot(x - centreX, y - centreY) - radius;
					});
				});
			}

			void OutlineRoundRect(const RectangleStruct& rect, int radius, const ColorStruct& color, int opacity)
			{
				const int innerWidth = rect.Width - 2 * radius;
				const int innerHeight = rect.Height - 2 * radius;
				FillRect({ rect.X + radius, rect.Y, innerWidth, 1 }, color, opacity);
				FillRect({ rect.X + radius, rect.Y + rect.Height - 1, innerWidth, 1 }, color, opacity);
				FillRect({ rect.X, rect.Y + radius, 1, innerHeight }, color, opacity);
				FillRect({ rect.X + rect.Width - 1, rect.Y + radius, 1, innerHeight }, color, opacity);

				ForEachCorner(rect, radius, [&](const RectangleStruct& area, int centreX, int centreY)
				{
					DrawShape(area, color, opacity, [=](float x, float y)
					{
						return std::abs(std::hypot(x - centreX, y - centreY) - radius + 0.5f) - 0.5f;
					});
				});
			}

			void FillCircle(float centreX, float centreY, float radius, const ColorStruct& color, int opacity = 100)
			{
				const int left = static_cast<int>(centreX - radius) - 1;
				const int top = static_cast<int>(centreY - radius) - 1;
				const int size = static_cast<int>(2 * radius) + 4;

				DrawShape({ left, top, size, size }, color, opacity, [=](float x, float y)
				{
					return std::hypot(x - centreX, y - centreY) - radius;
				});
			}

			// An upright triangle on its side: the flat edge at baseX, the point at tipX.
			void FillTriangle(float baseX, float tipX, float centreY, float halfHeight, const ColorStruct& color)
			{
				const float width = std::abs(tipX - baseX);
				const float slant = std::hypot(width, halfHeight);
				const RectangleStruct area = {
					static_cast<int>(std::min(baseX, tipX)) - 1,
					static_cast<int>(centreY - halfHeight) - 1,
					static_cast<int>(width) + 3,
					static_cast<int>(2 * halfHeight) + 3
				};

				DrawShape(area, color, 100, [=](float x, float y)
				{
					const float along = tipX > baseX ? x - baseX : baseX - x;
					const float side = (along * halfHeight + std::abs(y - centreY) * width - width * halfHeight) / slant;
					return std::max(-along, side);
				});
			}

			// A two-stroke arrowhead around a centre, its point towards (directionX, directionY).
			void DrawChevron(float centreX, float centreY, int directionX, int directionY, const ColorStruct& color)
			{
				constexpr float Depth = 2.0f;
				constexpr float Spread = 4.0f;
				constexpr float HalfStroke = 0.9f;

				const RectangleStruct area = {
					static_cast<int>(centreX) - 6, static_cast<int>(centreY) - 6, 13, 13
				};

				DrawShape(area, color, 100, [=](float x, float y)
				{
					// Turned so the point is towards +along, with both strokes folded onto one.
					const float along = (x - centreX) * directionX + (y - centreY) * directionY;
					const float across = std::abs((x - centreX) * directionY - (y - centreY) * directionX);
					const float position = std::clamp(
						((Depth - along) * 2 * Depth + across * Spread) / (4 * Depth * Depth + Spread * Spread), 0.0f, 1.0f);

					return std::hypot(along - Depth + position * 2 * Depth, across - position * Spread) - HalfStroke;
				});
			}

			void DrawEye(float centreX, float centreY, const ColorStruct& color)
			{
				// The outline is where two circles overlap, one centred below and one above.
				constexpr float HalfWidth = 7.0f;
				constexpr float HalfHeight = 4.5f;
				constexpr float Radius = (HalfWidth * HalfWidth + HalfHeight * HalfHeight) / (2 * HalfHeight);
				constexpr float HalfStroke = 0.65f;

				const RectangleStruct area = {
					static_cast<int>(centreX) - 9, static_cast<int>(centreY) - 7, 18, 14
				};

				DrawShape(area, color, 100, [=](float x, float y)
				{
					const float lid = std::hypot(x - centreX, std::abs(y - centreY) + Radius - HalfHeight) - Radius;
					const float pupil = std::hypot(x - centreX, y - centreY) - 2.0f;
					return std::min(std::abs(lid) - HalfStroke, pupil);
				});
			}

			int TextWidth(const wchar_t* text)
			{
				return Drawing::GetTextDimensions(text, { 0, 0 }, 0).Width;
			}

			// The text goes in as an argument: Fancy_Text_Print takes its first one as a printf format,
			// and a player's name can hold a %. Location is relative to the bounds, which clip the text.
			void PrintText(const wchar_t* text, const RectangleStruct& bounds, const Point2D& location,
				const ColorStruct& color, TextPrintType alignment = TextPrintType::LASTPOINT)
			{
				Point2D end { 0, 0 };
				Fancy_Text_Print_Wide(end, L"%s", DSurface::Composite, bounds, location,
					Drawing::RGB_To_Int(color), 0, TextPrintType::Point6 | TextPrintType::FullShadow | alignment, text);
			}

			void PrintTextCentred(const wchar_t* text, const RectangleStruct& rect, const ColorStruct& color)
			{
				PrintText(text, rect, { rect.Width / 2, (rect.Height - TextHeight) / 2 }, color, TextPrintType::Center);
			}

#pragma endregion Drawing primitives

#pragma region Interaction state

			struct InteractionState
			{
				bool LeftDownLastFrame = false;
				bool HadFocus = false;
				int PressedButton = -1;
				bool DraggingKnob = false;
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
				return Interaction.DraggingKnob ? Interaction.ScrubFrame : Seek::CurrentFrame();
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

				case Button_Speed:
					Controls::ResetPlaybackSpeed();
					break;

				case Button_Hide:
					Controls::ToggleControlBar();
					break;

				case Button_ViewPrevious:
					ShroudView::Step(-1);
					break;

				case Button_View:
				case Button_ViewNext:
					ShroudView::Step(1);
					break;

				default:
					break;
				}
			}

#pragma endregion Interaction state

#pragma region Panel drawing

			bool IsButtonEnabled(int button)
			{
				switch (button)
				{
				case Button_JumpStart:
					return Seek::EarliestSeekableFrame() < Seek::CurrentFrame();

				case Button_Slower:
					return Controls::PlaybackFPS() > Controls::SpeedLadder[0];

				case Button_Faster:
					return Controls::PlaybackFPS() < Controls::SpeedLadder[Controls::SpeedLadderCount - 1];

				default:
					return true;
				}
			}

			const wchar_t* ButtonTooltip(int button)
			{
				switch (button)
				{
				case Button_JumpStart:    return L"Go to start";
				case Button_PlayPause:    return Controls::IsPlaybackPaused() ? L"Play" : L"Pause";
				case Button_JumpEnd:      return L"Go to end";
				case Button_ViewPrevious: return L"Previous player's view";
				case Button_View:
				case Button_ViewNext:     return L"Next player's view";
				case Button_Slower:       return L"Slower";
				case Button_Speed:        return L"Back to recorded speed";
				case Button_Faster:       return L"Faster";
				case Button_Hide:         return L"Hide controls";
				default:                  return nullptr;
				}
			}

			void DrawViewName(const RectangleStruct& rect)
			{
				constexpr int EyeWidth = 16;
				constexpr int EyeGap = 5;
				constexpr int Margin = 3;

				HouseClass* const pShown = ShroudView::ShownHouse();
				const wchar_t* const name = pShown ? pShown->UIName : L"Whole map";

				// The eye takes the player's colour, lightened so a dark one still shows on the panel.
				ColorStruct eye = ColorTextDim;
				if (pShown)
				{
					const auto lighten = [](BYTE channel) { return static_cast<BYTE>(channel + (255 - channel) / 4); };
					eye = { lighten(pShown->Color.R), lighten(pShown->Color.G), lighten(pShown->Color.B) };
				}

				// Eye and name are centred together. A name too long for the button is cut off at its end.
				const int textRoom = rect.Width - EyeWidth - EyeGap - 2 * Margin;
				const int textWidth = std::min(TextWidth(name), textRoom);
				const int left = rect.X + (rect.Width - EyeWidth - EyeGap - textWidth) / 2;

				DrawEye(left + EyeWidth / 2.0f, rect.Y + rect.Height / 2.0f, eye);
				PrintText(name, { left + EyeWidth + EyeGap, rect.Y, textRoom, rect.Height },
					{ 0, (rect.Height - TextHeight) / 2 }, ColorText);
			}

			void DrawSpeed(const RectangleStruct& rect)
			{
				if (Seek::IsSeeking())
				{
					PrintTextCentred(L"Seeking", rect, ColorScrub);
					return;
				}

				const double multiplier = Controls::PlaybackSpeedMultiplier();
				wchar_t speed[24] = { 0 };
				swprintf_s(speed, L"%.2fx", multiplier);
				PrintTextCentred(speed, rect, std::abs(multiplier - 1.0) < 0.005 ? ColorText : ColorAccent);
			}

			void DrawPlayButton(const RectangleStruct& rect, bool hovered, bool pressed)
			{
				const float centreX = rect.X + rect.Width / 2.0f;
				const float centreY = rect.Y + rect.Height / 2.0f;
				const ColorStruct face = pressed ? ColorAccent : (hovered ? ColorLight : ColorGlyph);

				FillCircle(centreX, centreY, rect.Width / 2.0f, face);

				if (Controls::IsPlaybackPaused())
				{
					FillTriangle(centreX - 4.0f, centreX + 7.0f, centreY, 6.5f, ColorPanel);
				}
				else
				{
					const int x = rect.X + rect.Width / 2;
					const int y = rect.Y + rect.Height / 2;
					FillRect({ x - 5, y - 6, 3, 12 }, ColorPanel);
					FillRect({ x + 2, y - 6, 3, 12 }, ColorPanel);
				}
			}

			void DrawButton(const RectangleStruct& rect, int index)
			{
				const bool enabled = IsButtonEnabled(index);
				const bool pressed = enabled && Interaction.PressedButton == index;
				const bool hovered = enabled && Interaction.HoveredButton == index && !Interaction.DraggingKnob
					&& (Interaction.PressedButton < 0 || Interaction.PressedButton == index);

				if (index == Button_PlayPause)
				{
					DrawPlayButton(rect, hovered, pressed);
					return;
				}

				if (pressed || hovered)
					FillRoundRect(rect, ButtonRadius, ColorLight, pressed ? PressedOpacity : HoverOpacity);

				const ColorStruct glyph = enabled ? ColorGlyph : ColorGlyphDim;
				const int x = rect.X + rect.Width / 2;
				const int y = rect.Y + rect.Height / 2;

				switch (index)
				{
				case Button_JumpStart:
					FillRect({ x - 6, y - 5, 2, 10 }, glyph);
					FillTriangle(x + 5.0f, x - 4.0f, static_cast<float>(y), 5.5f, glyph);
					break;

				case Button_JumpEnd:
					FillTriangle(x - 5.0f, x + 4.0f, static_cast<float>(y), 5.5f, glyph);
					FillRect({ x + 4, y - 5, 2, 10 }, glyph);
					break;

				case Button_ViewPrevious:
					DrawChevron(static_cast<float>(x), static_cast<float>(y), -1, 0, glyph);
					break;

				case Button_ViewNext:
					DrawChevron(static_cast<float>(x), static_cast<float>(y), 1, 0, glyph);
					break;

				case Button_View:
					DrawViewName(rect);
					break;

				case Button_Slower:
					FillRect({ x - 4, y - 1, 8, 2 }, glyph);
					break;

				case Button_Speed:
					DrawSpeed(rect);
					break;

				case Button_Faster:
					FillRect({ x - 4, y - 1, 8, 2 }, glyph);
					FillRect({ x - 1, y - 4, 2, 3 }, glyph);
					FillRect({ x - 1, y + 1, 2, 3 }, glyph);
					break;

				case Button_Hide:
					DrawChevron(static_cast<float>(x), static_cast<float>(y), 0, 1, glyph);
					break;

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

			void DrawTimes(const PanelLayout& layout)
			{
				const int fps = Seek::RecordedFPS();
				const RectangleStruct screen = DSurface::Composite->GetRect();
				wchar_t text[16] = { 0 };

				FormatClock(text, std::size(text), DisplayFrame(), fps);
				PrintText(text, screen, layout.ElapsedLeft, Interaction.DraggingKnob ? ColorScrub : ColorText);

				FormatClock(text, std::size(text), Seek::TotalFrames(), fps);
				PrintText(text, screen, layout.TotalRight, ColorTextDim, TextPrintType::Right);
			}

			void DrawTrack(const PanelLayout& layout)
			{
				const bool active = Interaction.DraggingKnob || Interaction.HoveredTrackFrame >= 0;
				const int centreY = layout.Track.Y + layout.Track.Height / 2;
				const int height = active ? TrackHoverHeight : TrackHeight;
				const RectangleStruct track = { layout.Track.X, centreY - height / 2, layout.Track.Width, height };

				FillRoundRect(track, height / 2, ColorLight, TrackOpacity);

				const int knobX = TrackPositionForFrame(layout, DisplayFrame());

				// From the knob to the mouse, where a click would go.
				if (Interaction.HoveredTrackFrame >= 0 && !Interaction.DraggingKnob)
				{
					const int hoverX = TrackPositionForFrame(layout, Interaction.HoveredTrackFrame);
					FillRect({ knobX, track.Y, hoverX - knobX, height }, ColorLight, TrackHoverOpacity);
				}

				const ColorStruct played = Interaction.DraggingKnob || Seek::IsSeeking() ? ColorScrub : ColorAccent;
				FillRoundRect({ track.X, track.Y, knobX - track.X, height }, height / 2, played, 100);

				// Where a backwards seek can still land, which is only as far back as the oldest
				// keyframe still on disk.
				int keyframes[MaxDrawnKeyframes] = { 0 };
				const int keyframeCount = Seek::CollectKeyframeFrames(keyframes, MaxDrawnKeyframes);
				for (int i = 0; i < keyframeCount; ++i)
				{
					FillRect({ TrackPositionForFrame(layout, keyframes[i]), centreY + TrackHoverHeight / 2 + 1, 1, 2 },
						ColorAccent, KeyframeOpacity);
				}

				FillCircle(static_cast<float>(knobX), static_cast<float>(centreY),
					active ? KnobRadius : KnobRadius - 1.0f, Interaction.DraggingKnob ? ColorScrub : ColorLight);
			}

			void DrawTooltip(const PanelLayout& layout, const wchar_t* text, int centreX, const ColorStruct& color)
			{
				const int width = TextWidth(text) + 16;
				const RectangleStruct tooltip = {
					std::clamp(centreX - width / 2, layout.Panel.X, layout.Panel.X + layout.Panel.Width - width),
					std::max(ObserverZoom::ScreenViewBounds().Y, layout.Panel.Y - TooltipHeight - 5),
					width,
					TooltipHeight
				};

				FillRoundRect(tooltip, ButtonRadius, ColorPanel, 90);
				OutlineRoundRect(tooltip, ButtonRadius, ColorPanelEdge, EdgeOpacity);
				PrintTextCentred(text, tooltip, color);
			}

			void DrawTooltips(const PanelLayout& layout)
			{
				const int frame = Interaction.DraggingKnob ? Interaction.ScrubFrame : Interaction.HoveredTrackFrame;
				if (frame >= 0 && Interaction.PressedButton < 0)
				{
					wchar_t clock[16] = { 0 };
					FormatClock(clock, std::size(clock), frame, Seek::RecordedFPS());

					wchar_t text[48] = { 0 };
					swprintf_s(text, L"%s  (frame %d)", clock, frame);
					DrawTooltip(layout, text, TrackPositionForFrame(layout, frame),
						Interaction.DraggingKnob ? ColorScrub : ColorText);
					return;
				}

				const int button = Interaction.HoveredButton;
				if (button < 0 || (Interaction.PressedButton >= 0 && Interaction.PressedButton != button))
					return;

				if (const wchar_t* const text = ButtonTooltip(button))
				{
					const RectangleStruct& rect = layout.Buttons[button];
					DrawTooltip(layout, text, rect.X + rect.Width / 2, ColorText);
				}
			}

			void DrawShowTab(const PanelLayout& layout)
			{
				const RectangleStruct& tab = layout.ShowTab;

				FillRoundRect(tab, ButtonRadius, ColorPanel, PanelOpacity);
				if (Interaction.ShowTabPressed || Interaction.ShowTabHovered)
				{
					FillRoundRect(tab, ButtonRadius, ColorLight,
						Interaction.ShowTabPressed ? PressedOpacity : HoverOpacity);
				}

				OutlineRoundRect(tab, ButtonRadius, ColorPanelEdge, EdgeOpacity);
				DrawChevron(tab.X + tab.Width / 2.0f, tab.Y + tab.Height / 2.0f, 0, -1, ColorGlyph);
			}

#pragma endregion Panel drawing

			// Input while the bar is hidden: only the show tab responds, and it only takes the
			// click when the press and release both land on it.
			bool ProcessHiddenBarInput(const PanelLayout& layout, int mouseX, int mouseY, bool leftDown)
			{
				Interaction.PressedButton = -1;
				Interaction.DraggingKnob = false;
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

			const bool holding = Interaction.DraggingKnob || Interaction.PressedButton >= 0;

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
					Interaction.DraggingKnob = true;
					Interaction.ScrubFrame = FrameAtTrackPosition(layout, mouseX);
				}
			}

			if (Interaction.DraggingKnob && leftDown)
				Interaction.ScrubFrame = FrameAtTrackPosition(layout, mouseX);

			if (justReleased)
			{
				if (Interaction.DraggingKnob)
				{
					const int target = Interaction.ScrubFrame;
					Interaction.DraggingKnob = false;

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
			Interaction.DraggingKnob = false;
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

			FillRoundRect(layout.Panel, PanelRadius, ColorPanel, PanelOpacity);
			OutlineRoundRect(layout.Panel, PanelRadius, ColorPanelEdge, EdgeOpacity);

			DrawTimes(layout);
			DrawTrack(layout);

			if (layout.ViewGroup.Width > 0)
				FillRoundRect(layout.ViewGroup, ButtonRadius, ColorLight, GroupOpacity);
			FillRoundRect(layout.SpeedGroup, ButtonRadius, ColorLight, GroupOpacity);

			for (int i = 0; i < ButtonCount; ++i)
			{
				if (layout.Buttons[i].Width > 0)
					DrawButton(layout.Buttons[i], i);
			}

			DrawTooltips(layout);
		}
	}
}
