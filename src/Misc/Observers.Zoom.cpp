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

// Zoom for observers, in any replay, and for players in skirmish and campaign if [Options] SinglePlayerZoom is on:
// the mouse wheel over the battlefield zooms in or out, a middle click goes back to the normal size.
//
// The game draws the battlefield into the composite surface over DSurface::ViewBounds, with a tile
// surface caching the terrain, Z and A buffers the size of the view, and the tactical view's own
// copy of its size (Tactical::Set_View_Dimensions). Zoomed, the battlefield is drawn the same way at
// another size - larger to zoom out, smaller to zoom in - into surfaces of our own, and then scaled
// into the screen's view. Everything that works out what is on the battlefield (the view bounds,
// the tactical position and its clamping, the cells that are visible) sees that other size, so the
// game's own drawing, scrolling and clamping all just follow it. Only the mouse needs translating:
// where the screen's view shows a point of the battlefield, the hooks below turn the cursor's
// position on the screen into its position in the view drawn.
//
// While it animates, the view drawn is the larger of where it was and where it goes, and the part
// shown is cut from it - so a zoom resizes what is drawn once at its start or its end, not on every
// frame of it.
//
// Zooming out draws more, so a guard watches the frame time and backs the zoom off while the game
// has less than a 65 frames a second budget: room to spare above the 60 it runs at.

#include "Observers.Zoom.h"
#include "GameView.h"

#include <Main.h>
#include <Replay/ReplaySystem.h>
#include <Utilities/Macro.h>
#include <Utilities/Debug.h>

#include <windowsx.h>

#include <GScreenClass.h>
#include <ScenarioClass.h>
#include <MapClass.h>
#include <MessageListClass.h>
#include <CommandClass.h>
#include <RadarClass.h>
#include <SessionClass.h>
#include <SuperClass.h>
#include <Surface.h>
#include <TacticalClass.h>
#include <WWMouseClass.h>
#include <Drawing.h>
#include <Fundamentals.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstring>
#include <vector>

#include <emmintrin.h>

namespace ObserverZoom
{
	namespace
	{
		constexpr double MaxZoom = 2.0;           // twice the size
		constexpr double MinZoomFloor = 0.5;      // half the size - four times what is drawn
		constexpr double MaxDrawnPixels = 10.0e6; // about 4K: the largest view the game is known to draw
		constexpr double Step = 1.15;             // a wheel notch
		constexpr double AnimationSeconds = 0.06; // the time constant of the animation

		double Target = 1.0; // where the zoom goes
		double Shown = 1.0;  // what the screen shows now
		double Drawn = 1.0;  // the size the battlefield is drawn at

		bool Active = false;        // drawn into our own surfaces
		bool Applied = false;       // the game's view set to Drawn's size
		bool ForceFullDraw = false; // the next frame redraws everything
		bool UiPhase = false;       // ViewBounds holds the screen's view until the end of the render

		RectangleStruct Screen {};  // the screen's view: the game's own ViewBounds
		RectangleStruct View {};    // the view drawn

		DSurface* ZoomComposite = nullptr;
		DSurface* ZoomTile = nullptr;

		// The part of the view drawn that the screen shows, in the drawn surface's coordinates.
		double CropX = 0.0, CropY = 0.0, CropScale = 1.0; // CropScale: drawn pixels to a screen pixel

		// The superweapon and mission timers, drawn by the tactical view at the bottom right of the
		// view: put off while it draws zoomed, then drawn at the screen's size over the scaled view.
		struct TimerCall
		{
			int Index;
			ColorScheme* Scheme;
			int Interval;
			const wchar_t* Text;
			void* BlinkTimer;
			bool* Blink;
		};

		std::vector<TimerCall> Timers;
		bool DeferTimers = false;

		// The frame time guard. Main_Loop times each frame's work - logic and drawing, not the wait for
		// the network - and online the slowest player's average of it sets everyone's game speed. Zoomed
		// out, drawing more must not take an observer below 60 frames a second - nor near it: the guard
		// works to a budget of 65, so a slower computer or a bigger battle still has room before 60.
		//
		// The average alone says too late: the frame timer does not let a quick frame bank its spare
		// time - it sleeps to the next tick - while a slow one loses it, so uneven frames (the AI's
		// turns, a battle) drop below 60 with the average still well under 17 ms. Each frame counts
		// as at least a 65th of a second, the budget; the frames a second that gives is what the game
		// could hold. Two blocks under 63 step the zoom back in a notch and stop it going out that far
		// again; half a minute of plenty of room lets it out a notch again. And while the game is under
		// 63 anyway - a big battle, a slow computer - it does not zoom out past the normal size.
		namespace Guard
		{
			constexpr int BlockFrames = 64;
			constexpr double TargetFps = 65.0; // the budget: the game runs at 60
			constexpr double FrameMs = 1000.0 / TargetFps;
			constexpr double MinFps = TargetFps - 2.0;
			constexpr double RoomMs = 10.0 * 60.0 / TargetFps;
			constexpr double RelaxSeconds = 30.0;

			double Sum = 0.0, SumHeld = 0.0;
			int Frames = 0;
			int SlowBlocks = 0, SkipBlocks = 0;
			int SlowRun = 0;      // blocks in a row under MinFps, whatever the zoom
			bool SlowNow = false; // two of them: not one hitch
			std::chrono::steady_clock::time_point RefusedAt {};
			bool HaveRoom = false;
			std::chrono::steady_clock::time_point RoomSince {};
			double Limit = 0.0; // the furthest out the guard lets the zoom go; 0 for no limit

			// Frames left out: a zoom to a new size redraws the whole battlefield once (20-70 ms), which
			// says nothing of what the new size costs a frame. A fast scroll makes several, enough to
			// pull a block under 63 with the game drawing every other frame in good time.
			//
			// So does each step of the map's light: a nuclear missile's flash is fourteen of them within a
			// second, a Psychic Dominator's has one every nine frames, and the frames between are in good time.
			constexpr int ResizeFrames = 2; // the frame that resized and the one after
			int Settling = 0;
			int Ambient = 0; // the map's light at the last frame
		}

		// A wheel zoom keeps the point of the battlefield under the cursor where it is: the cursor's
		// place on the screen (in the composite's coordinates) and that point, in the tactical view's
		// world pixels.
		bool Anchored = false;
		double AnchorScreenX = 0.0, AnchorScreenY = 0.0;
		double AnchorWorldX = 0.0, AnchorWorldY = 0.0;

		// While it does, the centre of what the screen shows, in world pixels. The camera is kept to the
		// map for the size drawn, which is the larger one while the zoom animates: near the map's edge
		// it can stop short of that centre, and the part shown is then cut off-centre to reach it.
		bool Following = false;
		double FollowX = 0.0, FollowY = 0.0;

		std::chrono::steady_clock::time_point LastTick {};
		bool HaveTick = false;

#pragma region Game

		// Observers always, and replays whoever's view they show; players too in skirmish and campaign, with
		// [Options] SinglePlayerZoom - never online, where what a player sees must stay the same for everyone.
		bool Allowed()
		{
			if (GameView::IsObserving() || (ReplaySystem::IsPlaybackActive() && TacticalClass::Instance))
				return true;

			return Main::GetConfig()->SinglePlayerZoom && SessionClass::IsSingleplayer() && TacticalClass::Instance;
		}

		// Sets the game's view to a size: the view bounds, the tactical view's own copy (which keeps its
		// centre, clamped), and the buffers.
		void SetGameView(const RectangleStruct& view)
		{
			DSurface::ViewBounds = view;

			if (auto const pTactical = TacticalClass::Instance)
			{
				RectangleStruct copy = view;
				pTactical->SetViewDimensions(&copy);
				GameView::ResizeBuffers(view);
			}

			ForceFullDraw = true;
			Guard::Settling = Guard::ResizeFrames;
		}

		// A centre for the tactical view kept to the map, as Tactical::Convert_XY keeps it for a view
		// the size of the game's view bounds; true if it moved.
		bool ClampToMap(Point2D& centre)
		{
			return TacticalClass::Instance->ConvertXY(&centre);
		}

		// The same for a view of another size, keeping the centre's fraction of a pixel where not clamped.
		void ClampToMap(double& x, double& y, int width, int height)
		{
			auto& bounds = DSurface::ViewBounds;
			const auto saved = bounds;
			bounds.Width = width;
			bounds.Height = height;

			Point2D centre { static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)) };
			const Point2D wanted = centre;
			ClampToMap(centre);
			bounds = saved;

			if (centre.X != wanted.X)
				x = centre.X;

			if (centre.Y != wanted.Y)
				y = centre.Y;
		}

		RectangleStruct ViewFor(double zoom)
		{
			RectangleStruct view = Screen;
			view.Width = std::max(1, static_cast<int>(std::lround(Screen.Width / zoom)));
			view.Height = std::max(1, static_cast<int>(std::lround(Screen.Height / zoom)));
			return view;
		}

		// The screen's view: the game's own view bounds until a zoom changes them.
		const RectangleStruct& ScreenView()
		{
			return (Active || Applied) ? Screen : DSurface::ViewBounds;
		}

		// How far out the zoom goes: not past what the game is known to draw, nor past the whole map.
		double MinZoom()
		{
			const auto& screen = ScreenView();
			const double screenPixels = static_cast<double>(screen.Width) * screen.Height;
			double minimum = std::max(MinZoomFloor, std::sqrt(screenPixels / MaxDrawnPixels));

			const auto& visible = MapClass::Instance.VisibleRect;
			const double mapWidth = static_cast<double>(visible.Width) * Unsorted::CellWidthInPixels;
			const double mapHeight = static_cast<double>(visible.Height) * Unsorted::CellHeightInPixels;
			if (mapWidth > 0 && mapHeight > 0)
				minimum = std::max(minimum, std::min(screen.Width / mapWidth, screen.Height / mapHeight));

			return std::min(std::max(minimum, Guard::Limit), 1.0);
		}

#pragma endregion Game

#pragma region State

		// Our surfaces are kept from one zoom to the next and only ever made larger. Making them anew
		// on every resize took 5-40 ms at 1080p, on top of the full redraw a new size needs anyway.
		void ReleaseSurfaces()
		{
			GameView::DestroySurface(ZoomComposite);
			GameView::DestroySurface(ZoomTile);
		}

		void EnsureSurfaces(int width, int height)
		{
			if (ZoomComposite && ZoomTile && ZoomComposite->Width >= width && ZoomComposite->Height >= height)
				return;

			if (ZoomComposite)
			{
				width = std::max(width, ZoomComposite->Width);
				height = std::max(height, ZoomComposite->Height);
			}

			ReleaseSurfaces();
			ZoomComposite = GameView::CreateSurface(width, height);
			ZoomTile = GameView::CreateSurface(width, height);
		}

		void Deactivate()
		{
			Active = false;

			if (Applied)
			{
				SetGameView(Screen);
				Applied = false;
			}

			Drawn = 1.0;
			Following = false;
			CropX = Screen.X;
			CropY = Screen.Y;
			CropScale = 1.0;
		}

		// Draws the battlefield at `zoom`: our own surfaces that size, and the game's view set to it.
		void DrawAt(double zoom)
		{
			if (!Active && !Applied)
				Screen = DSurface::ViewBounds; // the game's own view, before it is changed

			const auto view = ViewFor(zoom);
			const bool resized = !Active || view.Width != View.Width || view.Height != View.Height;

			if (resized)
			{
				EnsureSurfaces(view.X + view.Width, view.Y + view.Height);
				Active = true;
			}

			View = view;
			Drawn = zoom;

			if (resized || !Applied)
			{
				SetGameView(view);
				Applied = true;
			}
		}

		// A frame's processing time, in milliseconds, as Main_Loop measured it.
		void GuardFrame(int ms)
		{
			using namespace Guard;

			const int ambient = ScenarioClass::Instance->AmbientCurrent;
			if (Ambient != ambient)
			{
				Ambient = ambient;
				Settling = ResizeFrames;
			}

			if (ms >= 250) // a stall - a load, a seek, the window moved - not drawing
				return;

			if (Settling > 0) // a one-off redraw of everything: a new size, or new light
			{
				--Settling;
				return;
			}

			Sum += ms;
			SumHeld += std::max(static_cast<double>(ms), FrameMs);
			if (++Frames < BlockFrames)
				return;

			const double average = Sum / Frames;
			const double heldFps = 1000.0 * Frames / SumHeld;
			Sum = SumHeld = 0.0;
			Frames = 0;

			if (SkipBlocks > 0) // the zoom just changed: these frames were partly at the old size
			{
				--SkipBlocks;
				return;
			}

			const bool slow = heldFps < MinFps;
			SlowRun = slow ? SlowRun + 1 : 0;
			SlowNow = SlowRun >= 2;
			const bool drawingMore = Active && Drawn < 1.0;
			SlowBlocks = slow && drawingMore ? SlowBlocks + 1 : 0;
			const auto now = std::chrono::steady_clock::now();
			if (average < RoomMs && heldFps >= TargetFps - 0.5 && Limit > 0.0)
			{
				if (!HaveRoom)
					RoomSince = now;

				HaveRoom = true;
			}
			else
			{
				HaveRoom = false;
			}

			if (SlowBlocks >= 2)
			{
				SlowBlocks = 0;
				SkipBlocks = 1;
				Limit = std::min(1.0, std::max(Target, Drawn) * Step);
				if (Limit > 0.97)
					Limit = 1.0;

				Target = std::max(Target, Limit);
				Anchored = false;

				wchar_t text[128];
				swprintf_s(text, L"Zoom limited to %d%%: zoomed out further the game could drop below 60 FPS.",
					static_cast<int>(std::lround(Limit * 100)));
				MessageListClass::Instance.PrintMessage(text, 0x96, -1, true);
				Debug::Log("[ObserverZoom] %.1f frames a second (%.1f ms average): zoom limited to %.2f\n", heldFps, average, Limit);
			}
			else if (HaveRoom && std::chrono::duration<double>(now - RoomSince).count() >= RelaxSeconds)
			{
				RoomSince = now;
				Limit /= Step;
				if (Limit <= MinZoomFloor)
					Limit = 0.0;
			}
		}

		void Update()
		{
			const auto now = std::chrono::steady_clock::now();
			const double seconds = HaveTick ? std::min(0.25, std::chrono::duration<double>(now - LastTick).count()) : 0.0;
			LastTick = now;
			HaveTick = true;

			if (!Allowed())
			{
				Target = Shown = 1.0;
				if (Active || Applied)
					Deactivate();

				return;
			}

			// The animation: an ease towards the target.
			if (Shown != Target)
			{
				Shown += (Target - Shown) * (1.0 - std::exp(-seconds / AnimationSeconds));
				if (std::abs(std::log(Shown / Target)) < 0.002)
					Shown = Target;
			}

			// The screen's view, before the first zoom changes the game's: the anchor below centres on it.
			if (!Active && !Applied)
				Screen = DSurface::ViewBounds;

			// What the screen shows follows the zoom so the anchored point stays under the cursor: a
			// point dx screen pixels from the screen's centre is dx / Shown world pixels from the centre
			// shown. That centre is kept to the map as for the size shown - not the size drawn, which is
			// larger while the zoom animates and would hold it back from the map's edge.
			// A replay that follows the recorded camera sets the centre itself: the zoom stays around it.
			if (ReplaySystem::IsFollowingRecordedCamera())
				Anchored = false;

			const bool anchoring = Anchored;
			double centreX = 0.0, centreY = 0.0;
			if (anchoring)
			{
				centreX = AnchorWorldX - (AnchorScreenX - (Screen.X + Screen.Width / 2.0)) / Shown;
				centreY = AnchorWorldY - (AnchorScreenY - (Screen.Y + Screen.Height / 2.0)) / Shown;
				ClampToMap(centreX, centreY,
					std::max(1, static_cast<int>(std::lround(Screen.Width / Shown))),
					std::max(1, static_cast<int>(std::lround(Screen.Height / Shown))));

				if (Shown == Target)
					Anchored = false;
			}

			if (Shown == 1.0 && Target == 1.0)
			{
				if (Active || Applied)
					Deactivate();
			}
			else
			{
				// Draw at the more zoomed out of where it is and where it goes; settle on the target
				// once there.
				double drawn = Active ? Drawn : std::min(Shown, Target);
				if (Target < drawn)
					drawn = Target;
				else if (Shown == Target)
					drawn = Target;

				if (!Active || !Applied || drawn != Drawn)
					DrawAt(drawn);
			}

			// The camera goes to that centre once the view has its new size, as near as the map lets a
			// view that size; UpdateCrop cuts the part shown where the centre is.
			Following = anchoring && Active;
			FollowX = centreX;
			FollowY = centreY;
			if (anchoring)
			{
				Point2D position { static_cast<int>(std::lround(centreX)), static_cast<int>(std::lround(centreY)) };
				ClampToMap(position);

				auto const pTactical = TacticalClass::Instance;
				if (position.X != pTactical->TacticalCoord1.X || position.Y != pTactical->TacticalCoord1.Y)
					pTactical->SetTacticalPosition(&position);
			}
		}

		// The part of the view drawn that the screen shows: around the camera's centre, or around the
		// centre a wheel zoom follows where the camera stopped short of it - inside the view drawn either
		// way.
		void UpdateCrop()
		{
			CropScale = 1.0 / Shown;
			const double cropWidth = Screen.Width * CropScale;
			const double cropHeight = Screen.Height * CropScale;

			const auto& position = TacticalClass::Instance->TacticalPos;
			const double left = Following
				? View.X + (FollowX - position.X) - cropWidth / 2.0
				: View.X + (View.Width - cropWidth) / 2.0;
			const double top = Following
				? View.Y + (FollowY - position.Y) - cropHeight / 2.0
				: View.Y + (View.Height - cropHeight) / 2.0;

			CropX = std::max(double(View.X), std::min(left, View.X + View.Width - cropWidth));
			CropY = std::max(double(View.Y), std::min(top, View.Y + View.Height - cropHeight));
		}

#pragma endregion State

#pragma region Present

		// Each screen pixel is the average of the drawn pixels it covers, each weighted by how much of
		// it is covered: an area filter, matched to the zoom. A fixed 2x2 average lined up only at 50%;
		// between that and 100% neighbouring blocks overlapped, a blur. Zoomed in, the same gives even
		// pixels where nearest-drawn made some twice the size of others.
		//
		// RGB565 is spread to 0x07E0F81F - green in the top half, red and blue in the bottom - so one
		// multiply weights all three channels, with room for the weights' 5 bits above each.
		constexpr uint32_t SpreadMask = 0x07E0F81F;
		constexpr int WeightBits = 5;
		constexpr int WeightOne = 1 << WeightBits;
		constexpr int MaxTaps = 4; // a pixel covers up to two drawn ones, three or four when not aligned

		constexpr uint32_t SpreadHalf = 0x02008010; // half a weight in each channel: rounds rather than darkens

		inline uint32_t Spread(WORD color) { return (color | (static_cast<uint32_t>(color) << 16)) & SpreadMask; }
		inline WORD Pack(uint32_t spread) { return static_cast<WORD>(spread | (spread >> 16)); }
		inline WORD Blend(uint32_t weighted) { return Pack(((weighted + SpreadHalf) >> WeightBits) & SpreadMask); }

		// Eight pixels' weighted channels, each in its own 16-bit lanes, where a 6-bit green times a
		// 5-bit weight still fits.
		struct Channels
		{
			__m128i Red = _mm_set1_epi16(WeightOne / 2);
			__m128i Green = _mm_set1_epi16(WeightOne / 2);
			__m128i Blue = _mm_set1_epi16(WeightOne / 2);

			void Add(__m128i color, __m128i weight)
			{
				Red = _mm_add_epi16(Red, _mm_mullo_epi16(_mm_srli_epi16(color, 11), weight));
				Green = _mm_add_epi16(Green, _mm_mullo_epi16(_mm_and_si128(_mm_srli_epi16(color, 5), _mm_set1_epi16(0x3F)), weight));
				Blue = _mm_add_epi16(Blue, _mm_mullo_epi16(_mm_and_si128(color, _mm_set1_epi16(0x1F)), weight));
			}

			__m128i Pack() const
			{
				return _mm_or_si128(_mm_or_si128(_mm_slli_epi16(_mm_srli_epi16(Red, WeightBits), 11),
					_mm_slli_epi16(_mm_srli_epi16(Green, WeightBits), 5)), _mm_srli_epi16(Blue, WeightBits));
			}
		};

		// Drawn rows blended into one, eight pixels at a time.
		void BlendRows(const WORD* const* pRows, const int* pWeights, int count, int width, WORD* pOut)
		{
			__m128i weights[MaxTaps];
			for (int k = 0; k < count; ++k)
				weights[k] = _mm_set1_epi16(static_cast<short>(pWeights[k]));

			int i = 0;
			for (; i + 8 <= width; i += 8)
			{
				Channels sum;
				for (int k = 0; k < count; ++k)
					sum.Add(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pRows[k] + i)), weights[k]);

				_mm_storeu_si128(reinterpret_cast<__m128i*>(pOut + i), sum.Pack());
			}

			for (; i < width; ++i)
			{
				uint32_t sum = 0;
				for (int k = 0; k < count; ++k)
					sum += Spread(pRows[k][i]) * pWeights[k];

				pOut[i] = Blend(sum);
			}
		}

		// The drawn pixels a screen row or column covers, and their weights, out of WeightOne.
		struct Taps
		{
			int First;
			int Count;
			int Weight[MaxTaps];

			bool operator==(const Taps& other) const
			{
				if (First != other.First || Count != other.Count)
					return false;

				for (int i = 0; i < Count; ++i)
				{
					if (Weight[i] != other.Weight[i])
						return false;
				}

				return true;
			}
		};

		// The taps of `count` screen pixels from `start`, `scale` drawn pixels each, within [low, high].
		void MakeTaps(double start, double scale, int count, int low, int high, std::vector<Taps>& out)
		{
			out.resize(count);
			for (int i = 0; i < count; ++i)
			{
				const double from = start + i * scale;
				const double to = from + scale;
				auto& taps = out[i];
				taps.First = static_cast<int>(std::floor(from));
				taps.Count = 0;

				// Rounded as they add up, so the weights make exactly WeightOne.
				double covered = 0.0;
				int given = 0;
				for (int pixel = taps.First; pixel < to && taps.Count < MaxTaps; ++pixel)
				{
					covered += std::min(to, pixel + 1.0) - std::max(from, double(pixel));
					const int upTo = pixel + 1 >= to || taps.Count == MaxTaps - 1
						? WeightOne : static_cast<int>(std::lround(covered / scale * WeightOne));
					taps.Weight[taps.Count++] = upTo - given;
					given = upTo;
				}

				// Clamped to the view at its edges: the first tap moves in, its weight shared.
				if (taps.First < low)
				{
					const int skip = std::min(low - taps.First, taps.Count - 1);
					for (int k = 1; k <= skip; ++k)
						taps.Weight[skip] += taps.Weight[k - 1];
					for (int k = 0; k + skip < taps.Count; ++k)
						taps.Weight[k] = taps.Weight[k + skip];
					taps.Count -= skip;
					taps.First = low;
				}

				if (taps.First > high)
					taps.First = high;

				while (taps.Count > 1 && taps.First + taps.Count - 1 > high)
				{
					taps.Weight[taps.Count - 2] += taps.Weight[taps.Count - 1];
					--taps.Count;
				}
			}
		}

		// The scaling of a frame, shared by the threads that do its rows.
		struct ScaleJob
		{
			const BYTE* SourceBits;
			BYTE* TargetBits;
			int SourcePitch;
			int TargetPitch;
			const Taps* Rows;
			const Taps* Columns;
			const int* ColumnAt[MaxTaps];     // per screen column, each tap's drawn column from FirstColumn
			const short* ColumnWeight[MaxTaps];
			int ColumnTaps;                   // the most any column has
			int FirstColumn; // the drawn columns the screen covers
			int Span;
		} Job;

		struct RowBuffers
		{
			std::vector<WORD> Vertical;
		};

		// Rows [first, last) of the screen's view: the drawn rows each covers blended into one, across
		// the columns the screen covers, then each screen pixel from the columns it covers. A row with
		// the same taps as the one above is copied from it.
		void ScaleRows(int first, int last, RowBuffers& buffers)
		{
			const Taps* pPreviousTaps = nullptr;
			WORD* pPreviousLine = nullptr;

			for (int y = first; y < last; ++y)
			{
				const Taps& rows = Job.Rows[y];
				auto const pLine = reinterpret_cast<WORD*>(Job.TargetBits + (Screen.Y + y) * Job.TargetPitch) + Screen.X;

				if (pPreviousTaps && rows == *pPreviousTaps)
				{
					std::memcpy(pLine, pPreviousLine, Screen.Width * sizeof(WORD));
					continue;
				}

				const WORD* pSource[MaxTaps];
				for (int k = 0; k < rows.Count; ++k)
					pSource[k] = reinterpret_cast<const WORD*>(Job.SourceBits + (rows.First + k) * Job.SourcePitch) + Job.FirstColumn;

				// One drawn row is used as it is.
				const WORD* pRow = pSource[0];
				if (rows.Count > 1)
				{
					BlendRows(pSource, rows.Weight, rows.Count, Job.Span, buffers.Vertical.data());
					pRow = buffers.Vertical.data();
				}

				// Eight screen pixels at a time, each tap's drawn pixels gathered into lanes.
				int x = 0;
				for (; x + 8 <= Screen.Width; x += 8)
				{
					Channels sum;
					for (int k = 0; k < Job.ColumnTaps; ++k)
					{
						const int* const pAt = Job.ColumnAt[k] + x;
						const __m128i color = _mm_set_epi16(
							static_cast<short>(pRow[pAt[7]]), static_cast<short>(pRow[pAt[6]]),
							static_cast<short>(pRow[pAt[5]]), static_cast<short>(pRow[pAt[4]]),
							static_cast<short>(pRow[pAt[3]]), static_cast<short>(pRow[pAt[2]]),
							static_cast<short>(pRow[pAt[1]]), static_cast<short>(pRow[pAt[0]]));
						sum.Add(color, _mm_loadu_si128(reinterpret_cast<const __m128i*>(Job.ColumnWeight[k] + x)));
					}

					_mm_storeu_si128(reinterpret_cast<__m128i*>(pLine + x), sum.Pack());
				}

				for (; x < Screen.Width; ++x)
				{
					uint32_t weighted = 0;
					for (int k = 0; k < Job.ColumnTaps; ++k)
						weighted += Spread(pRow[Job.ColumnAt[k][x]]) * Job.ColumnWeight[k][x];

					pLine[x] = Blend(weighted);
				}

				pPreviousTaps = &rows;
				pPreviousLine = pLine;
			}
		}

		// A few threads that share the scaling with the game's: it is mostly memory traffic, which one
		// core does not keep up with. They wait on an event each for a frame's rows and signal another
		// when done; they are never stopped - the process ending ends them.
		namespace Workers
		{
			constexpr int MaxWorkers = 3;

			int Count = -1; // not started yet
			HANDLE Start[MaxWorkers] {};
			HANDLE Done[MaxWorkers] {};
			int First[MaxWorkers + 1] {};
			int Last[MaxWorkers + 1] {};
			RowBuffers Buffers[MaxWorkers + 1];

			DWORD WINAPI Run(LPVOID pParameter)
			{
				const int index = static_cast<int>(reinterpret_cast<INT_PTR>(pParameter));
				for (;;)
				{
					WaitForSingleObject(Start[index], INFINITE);
					ScaleRows(First[index + 1], Last[index + 1], Buffers[index + 1]);
					SetEvent(Done[index]);
				}
			}

			void Ensure()
			{
				if (Count >= 0)
					return;

				SYSTEM_INFO info {};
				GetSystemInfo(&info);
				const int wanted = std::clamp(static_cast<int>(info.dwNumberOfProcessors) - 1, 0, MaxWorkers);

				Count = 0;
				for (int i = 0; i < wanted; ++i)
				{
					Start[i] = CreateEventW(nullptr, FALSE, FALSE, nullptr);
					Done[i] = CreateEventW(nullptr, FALSE, FALSE, nullptr);
					HANDLE thread = Start[i] && Done[i]
						? CreateThread(nullptr, 0, Run, reinterpret_cast<LPVOID>(static_cast<INT_PTR>(i)), 0, nullptr)
						: nullptr;

					if (!thread)
						break;

					CloseHandle(thread);
					Count = i + 1;
				}
			}
		}

		// Scales the part of the view drawn that is shown (UpdateCrop) into the screen's view.
		void Present(DSurface* pSource, DSurface* pTarget)
		{
			auto const pSourceBits = static_cast<BYTE*>(pSource->Lock(0, 0));
			if (!pSourceBits)
				return;

			auto const pTargetBits = static_cast<BYTE*>(pTarget->Lock(0, 0));
			if (!pTargetBits)
			{
				pSource->Unlock();
				return;
			}

			const int lastX = View.X + View.Width - 1;
			const int lastY = View.Y + View.Height - 1;

			static std::vector<Taps> rows, columns;
			MakeTaps(CropY, CropScale, Screen.Height, View.Y, lastY, rows);
			MakeTaps(CropX, CropScale, Screen.Width, View.X, lastX, columns);

			const int firstColumn = columns.front().First;
			const int span = columns.back().First + columns.back().Count - firstColumn;

			static std::vector<int> columnAt[MaxTaps];
			static std::vector<short> columnWeight[MaxTaps];
			int columnTaps = 1;
			for (const auto& taps : columns)
				columnTaps = std::max(columnTaps, taps.Count);

			for (int k = 0; k < columnTaps; ++k)
			{
				columnAt[k].resize(Screen.Width);
				columnWeight[k].resize(Screen.Width);
				for (int x = 0; x < Screen.Width; ++x)
				{
					const auto& taps = columns[x];
					const bool used = k < taps.Count;
					columnAt[k][x] = taps.First - firstColumn + (used ? k : 0);
					columnWeight[k][x] = static_cast<short>(used ? taps.Weight[k] : 0);
				}
			}

			Job = { pSourceBits, pTargetBits, pSource->GetPitch(), pTarget->GetPitch(), rows.data(), columns.data(),
				{ columnAt[0].data(), columnAt[1].data(), columnAt[2].data(), columnAt[3].data() },
				{ columnWeight[0].data(), columnWeight[1].data(), columnWeight[2].data(), columnWeight[3].data() },
				columnTaps, firstColumn, span };

			// The rows in equal parts, the game's thread taking the first.
			Workers::Ensure();
			const int parts = Workers::Count + 1;
			for (int i = 0; i < parts; ++i)
			{
				Workers::First[i] = Screen.Height * i / parts;
				Workers::Last[i] = Screen.Height * (i + 1) / parts;
				Workers::Buffers[i].Vertical.resize(span);
			}

			for (int i = 0; i < Workers::Count; ++i)
				SetEvent(Workers::Start[i]);

			ScaleRows(Workers::First[0], Workers::Last[0], Workers::Buffers[0]);

			if (Workers::Count > 0)
				WaitForMultipleObjects(Workers::Count, Workers::Done, TRUE, INFINITE);

			pTarget->Unlock();
			pSource->Unlock();
		}

#pragma endregion Present

#pragma region Render

		void RenderTactical(DSurface* pSurface, bool draw, int mode)
		{
			TacticalClass::Instance->Render(pSurface, draw, mode);
		}

		void DrawSidebarAndTabs(GScreenClass* pScreen, bool complete)
		{
			(*reinterpret_cast<void(__thiscall***)(GScreenClass*, bool)>(pScreen))[0x40 / 4](pScreen, complete);
		}

		// GScreenClass::Render's three tactical passes and the draw between them (0x4F44C2 to
		// 0x4F451B), zoomed or not.
		void RenderBattlefield(GScreenClass* pScreen, bool draw, bool complete)
		{
			if (ChronoScreenEffect::Active()) // the game checks Is_Active2 (0x53BAE0), the same code
				return;

			Update();

			draw = draw || ForceFullDraw;
			ForceFullDraw = false;

			if (!Active)
			{
				RenderTactical(DSurface::Composite, draw, 0);
				RenderTactical(DSurface::Composite, draw, 1);
				DrawSidebarAndTabs(pScreen, complete);
				RenderTactical(DSurface::Composite, draw, 2);
				return;
			}

			// The screen's surfaces stay the game's outside the passes; the passes draw into ours. The
			// tactical view swaps its composite and tile surfaces when it scrolls, so which of ours is
			// which is read back after each pass.
			auto const pScreenComposite = DSurface::Composite;
			auto const pScreenTile = DSurface::Tile;

			auto useZoom = [&]()
			{
				DSurface::Composite = ZoomComposite;
				DSurface::Tile = ZoomTile;
				DSurface::Temp = ZoomComposite;
				DSurface::ViewBounds = View;
			};

			auto useScreen = [&]()
			{
				ZoomComposite = DSurface::Composite;
				ZoomTile = DSurface::Tile;
				DSurface::Composite = pScreenComposite;
				DSurface::Tile = pScreenTile;
				DSurface::Temp = pScreenComposite;
				DSurface::ViewBounds = Screen;
			};

			useZoom();
			RenderTactical(DSurface::Composite, draw, 0);
			RenderTactical(DSurface::Composite, draw, 1);
			useScreen();

			// Before the sidebar: the radar's box shows the part cut.
			UpdateCrop();
			DrawSidebarAndTabs(pScreen, complete);

			useZoom();
			Timers.clear();
			DeferTimers = true;
			RenderTactical(DSurface::Composite, draw, 2);
			DeferTimers = false;
			useScreen();

			Present(ZoomComposite, pScreenComposite);

			for (const auto& timer : Timers)
			{
				TacticalClass::DrawTimer(timer.Index, timer.Scheme, timer.Interval, timer.Text, timer.BlinkTimer, timer.Blink);
			}
			Timers.clear();

			// The rest of the frame - buttons, messages, tooltips, the cursor - is the screen's.
			UiPhase = true;
		}

#pragma endregion Render

#pragma region Mouse

		// A point on the screen, in the composite's coordinates, to the point of the view drawn that
		// is shown there; and back.
		void ToDrawn(int& x, int& y)
		{
			x = static_cast<int>(std::floor(CropX + (x - Screen.X + 0.5) * CropScale));
			y = static_cast<int>(std::floor(CropY + (y - Screen.Y + 0.5) * CropScale));
		}

		void ToScreen(int& x, int& y)
		{
			x = Screen.X + static_cast<int>(std::floor((x + 0.5 - CropX) / CropScale));
			y = Screen.Y + static_cast<int>(std::floor((y + 0.5 - CropY) / CropScale));
		}

		bool OverScreenView(const Point2D& point)
		{
			const auto& view = ScreenView();
			return point.X >= view.X && point.X < view.X + view.Width && point.Y >= view.Y && point.Y < view.Y + view.Height;
		}

		void ZoomBy(int notches, const Point2D& cursor)
		{
			if (!Allowed())
				return;

			// The battlefield's point under the cursor, as the screen shows it now.
			const auto& screen = ScreenView();
			const double drawnX = Applied ? CropX + (cursor.X - Screen.X + 0.5) * CropScale : cursor.X + 0.5;
			const double drawnY = Applied ? CropY + (cursor.Y - Screen.Y + 0.5) * CropScale : cursor.Y + 0.5;
			const auto& position = TacticalClass::Instance->TacticalPos;
			const auto& view = DSurface::ViewBounds;
			AnchorWorldX = position.X + (drawnX - view.X);
			AnchorWorldY = position.Y + (drawnY - view.Y);
			AnchorScreenX = cursor.X + 0.5;
			AnchorScreenY = cursor.Y + 0.5;
			Anchored = cursor.X >= screen.X && cursor.Y >= screen.Y;

			double target = Target * std::pow(Step, notches);
			if (std::abs(std::log(target)) < 0.05) // through the normal size on the way
				target = 1.0;

			// Not out past the normal size while the game is short of the budget as it is. Back out to
			// it is fine: zoomed in draws less than it.
			const double floor = std::min(Target, 1.0);
			if (target < floor && Guard::SlowNow)
			{
				target = floor;
				const auto now = std::chrono::steady_clock::now();
				if (std::chrono::duration<double>(now - Guard::RefusedAt).count() > 3.0)
				{
					Guard::RefusedAt = now;
					MessageListClass::Instance.PrintMessage(
						L"Cannot zoom out past 100%: the game is too close to dropping below 60 FPS.", 0x96, -1, true);
				}
			}

			Target = std::clamp(target, MinZoom(), MaxZoom);
		}

		// Whether the mouse's positions are translated: the game's view is the one drawn.
		bool Translating() { return Applied; }

#pragma endregion Mouse
	}

	const RectangleStruct& ScreenViewBounds() { return ScreenView(); }

	void KeepToMap(Point2D& centre)
	{
		if (Applied)
			ClampToMap(centre);
	}

	void ScreenChanging()
	{
		Deactivate();
		ReleaseSurfaces();
		ForceFullDraw = true;
	}

	// The scenario is cleared - a new game, or playback jumping back to the start: our surfaces go, and
	// the zoom is set up again on the next frame drawn, if it is still allowed.
	void Reset()
	{
		Anchored = false;
		Following = false;
		Guard::Sum = Guard::SumHeld = 0.0;
		Guard::Frames = Guard::SlowBlocks = Guard::SkipBlocks = 0;
		Guard::SlowRun = 0;
		Guard::SlowNow = false;
		Guard::HaveRoom = false;
		Deactivate();
		ReleaseSurfaces();
		HaveTick = false;
	}
}

using namespace ObserverZoom;

DEFINE_HOOK(0x4F44C2, GScreenClass_Render_ObserverZoom, 0x5)
{
	GET(GScreenClass*, pThis, ESI);
	GET_STACK(bool, draw, 0x8);
	GET_STACK(bool, complete, 0xC);

	RenderBattlefield(pThis, draw, complete);
	return 0x4F451B;
}

// Print_Timer_On_Tactical (__fastcall, four arguments on the stack): put off while the view is drawn
// zoomed.
DEFINE_HOOK(0x6D4B50, PrintTimerOnTactical_ObserverZoom, 0x6)
{
	if (!DeferTimers)
		return 0;

	GET(int, index, ECX);
	GET(ColorScheme*, pScheme, EDX);
	GET_STACK(int, interval, 0x4);
	GET_STACK(const wchar_t*, pText, 0x8);
	GET_STACK(void*, pBlinkTimer, 0xC);
	GET_STACK(bool*, pBlink, 0x10);

	Timers.push_back({ index, pScheme, interval, pText, pBlinkTimer, pBlink });
	return 0x6E28D1; // a `retn 10h` (TActionClass::Zoom_In's)
}

// After Blit_Display: the game's view is the one drawn again, for the next frame's logic and input.
DEFINE_HOOK(0x4F459D, GScreenClass_Render_ObserverZoomEnd, 0x6)
{
	if (UiPhase)
	{
		DSurface::ViewBounds = View;
		UiPhase = false;
	}

	return 0;
}

// RadarClass::Draw_It calls Render_Radar, which makes the radar's box from the view bounds: their size,
// and the cell at their centre (from the tactical view's position). It runs with the sidebar, under
// the screen's view bounds, so zoomed the box kept the normal size and missed the centre. It gets
// the part of the battlefield the screen shows instead: the bounds that size, and the position moved
// so that their centre is the centre shown. The call is made here - a hook must not let Syringe run
// a relative call it took the place of.
DEFINE_HOOK(0x653374, RadarClass_DrawIt_ObserverZoom, 0x5)
{
	GET(RadarClass*, pRadar, ESI);

	auto const pTactical = TacticalClass::Instance;
	if (!Active || !pTactical)
	{
		pRadar->RenderRadar();
		return 0x653379;
	}

	auto& bounds = DSurface::ViewBounds;
	auto& position = pTactical->TacticalPos;
	const auto savedBounds = bounds;
	const auto savedPosition = position;

	bounds = {
		View.X, View.Y,
		std::max(1, static_cast<int>(std::lround(Screen.Width * CropScale))),
		std::max(1, static_cast<int>(std::lround(Screen.Height * CropScale)))
	};
	position.X += static_cast<int>(std::lround(CropX - View.X));
	position.Y += static_cast<int>(std::lround(CropY - View.Y));

	pRadar->RenderRadar();

	bounds = savedBounds;
	position = savedPosition;
	return 0x653379;
}

// What lies beside the battlefield or under it is found on the screen by the view's width: the radar is
// the cursor's position less that width. Outside the drawing the view bounds hold the size drawn, so
// zoomed a click on the radar landed beside its place, or missed the radar. These get the screen's
// width instead. The radar's click still keeps the camera to the map with the size drawn, as it should.
DEFINE_HOOK(0x653A3F, RadarClass_RTacticalClass_Action_ObserverZoom, 0x6)
{
	R->EBX(ScreenViewBounds().Width);
	return 0x653A45;
}

// RadarClass::AI: the plain cursor over the radar.
DEFINE_HOOK(0x65386B, RadarClass_AI_ObserverZoom, 0x6)
{
	R->EDX(ScreenViewBounds().Width);
	return 0x653871;
}

// TabClass::AI: the plain cursor over the bottom bar.
DEFINE_HOOK(0x6D06C7, TabClass_AI_ObserverZoom, 0x6)
{
	R->EDI(ScreenViewBounds().Width);
	return 0x6D06CD;
}

// The wheel over the battlefield zooms, for observers; elsewhere - over the sidebar - it scrolls the
// sidebar as it always did. The window procedure runs "SidebarUp" or "SidebarDown" for a notch.
DEFINE_HOOK(0x7779AA, Main_Window_Proc_ObserverZoomWheel, 0x5)
{
	GET(const char*, pCommand, ECX);

	Point2D mouse {};
	if (Allowed() && WWMouseClass::Instance && OverScreenView(*WWMouseClass::Instance->GetCoords(&mouse)))
	{
		ZoomBy(pCommand == CommandClass::SidebarUpName ? 1 : -1, mouse); // "SidebarUp" zooms in
	}
	else
	{
		CommandClass::ActivateFromName(pCommand);
	}

	return 0x7779AF;
}

// ScrollClass::Process_Mouse: the window's mouse messages. A middle click on the battlefield goes back
// to the normal size; the buttons' positions are translated, in a copy - the message itself is the
// keyboard's and the mouse's too.
DEFINE_HOOK(0x6930A0, ScrollClass_ProcessMouse_ObserverZoom, 0x5)
{
	GET_STACK(const UINT*, pMessage, 0x8);
	GET_STACK(const LPARAM*, pLParam, 0x10);

	if (!pMessage || !pLParam)
		return 0;

	const UINT message = *pMessage;
	if (message == WM_MBUTTONDOWN && Allowed())
	{
		const Point2D point { GET_X_LPARAM(*pLParam), GET_Y_LPARAM(*pLParam) };
		if (OverScreenView(point))
		{
			Target = 1.0;
			Anchored = false;
		}
	}

	if (!Translating())
		return 0;

	if (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_RBUTTONDOWN || message == WM_RBUTTONUP)
	{
		static LPARAM translated;
		int x = GET_X_LPARAM(*pLParam);
		int y = GET_Y_LPARAM(*pLParam);
		ToDrawn(x, y);
		translated = MAKELPARAM(static_cast<WORD>(static_cast<short>(x)), static_cast<WORD>(static_cast<short>(y)));
		R->Stack(0x10, &translated);
	}

	return 0;
}

// DisplayClass::TacticalClass::Action - the battlefield gadget: the cursor's position, before it is
// turned into a cell.
DEFINE_HOOK(0x4AAC7D, DisplayClass_TacticalAction_ObserverZoom, 0x8)
{
	if (Translating())
	{
		REF_STACK(Point2D, point, 0x1C);
		ToDrawn(point.X, point.Y);
	}

	return 0;
}

// ScrollClass::Scroll_AI - the cursor's shape and dragging - and DisplayClass::Help_Text - the name
// under the cursor: the cursor's position as Get_Mouse_XY returned it.
DEFINE_HOOK(0x692F61, ScrollClass_ScrollAI_ObserverZoom, 0x6)
{
	if (Translating())
	{
		GET(Point2D*, pPoint, EAX);
		ToDrawn(pPoint->X, pPoint->Y);
	}

	return 0;
}

DEFINE_HOOK(0x4AE53B, DisplayClass_HelpText_ObserverZoom, 0x6)
{
	if (Translating())
	{
		GET(Point2D*, pPoint, EAX);
		ToDrawn(pPoint->X, pPoint->Y);
	}

	return 0;
}

// ScrollClass::Edge_Scroll looks for the screen's edges: it gets the cursor's position on the screen
// back.
DEFINE_HOOK(0x692B60, ScrollClass_EdgeScroll_ObserverZoom, 0x6)
{
	if (Translating())
	{
		GET_STACK(const Point2D*, pPoint, 0x4);
		static Point2D onScreen;
		const auto& view = DSurface::ViewBounds;
		int x = pPoint->X + view.X;
		int y = pPoint->Y + view.Y;
		ToScreen(x, y);
		onScreen = { x - view.X, y - view.Y };
		R->Stack(0x4, &onScreen);
	}

	return 0;
}

// ScrollClass::Rightclick_Scroll puts the cursor back where the drag started: on the screen, not in the
// view drawn.
DEFINE_HOOK(0x6936C8, ScrollClass_RightclickScroll_ObserverZoom, 0x6)
{
	if (Translating())
	{
		GET(const char*, pScroll, EBX);
		const int pressX = *reinterpret_cast<const int*>(pScroll + 0x5550);
		const int pressY = *reinterpret_cast<const int*>(pScroll + 0x5554);
		int x = pressX + DSurface::ViewBounds.X;
		int y = pressY + DSurface::ViewBounds.Y;
		ToScreen(x, y);
		R->Stack(0x0, R->Stack<int>(0x0) + (x - DSurface::ViewBounds.X) - pressX);
		R->Stack(0x4, R->Stack<int>(0x4) + (y - DSurface::ViewBounds.Y) - pressY);
	}

	return 0;
}

// Main_Loop's processing time for the frame (EAX, ms, capped at 1000) - what the network's Process
// averages.
DEFINE_HOOK(0x55DE25, MainLoop_ProcessTime_ObserverZoom, 0x6)
{
	// Measured whenever an observer could zoom: zooming out is refused while the game is slow already.
	if (Allowed())
		GuardFrame(R->EAX<int>());

	return 0;
}

// A load - a saved game, or a replay seek restoring a keyframe - makes the game's surfaces and view
// afresh at the screen's size: set ours up again on the next frame.
DEFINE_HOOK(0x67E6DA, LoadGame_AfterInit_ObserverZoom, 0x6)
{
	ObserverZoom::Applied = false;
	ObserverZoom::Screen = DSurface::ViewBounds;
	return 0;
}

// The scenario starts - a new game, or playback jumping back to the start.
DEFINE_HOOK(0x685659, ScenarioClass_ClearClasses_ObserverZoom, 0xA)
{
	ObserverZoom::Reset();
	return 0;
}
