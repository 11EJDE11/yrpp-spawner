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

// The loading screen's watch on the other players.
//
// The engine's load wait (Scenario_Load_Wait 0x684370) waits until every player reports having loaded.
// If the average progress stops moving for ConnTimeout, each machine drops the players it hasn't seen
// finish, on its own clock and without a word on the screen: players force-closed the game rather
// than wait, and a player finishing just as the time ran out could be dropped by some machines and not
// others, a game split at frame 0.
//
// Here every machine notes when it last heard from each player and when their progress last moved.
// One player decides for everyone, the same on every machine: the lowest house id not dropped. It puts
// a 10 second countdown on everyone's loading screen for a player who has loaded and then gone quiet
// for 8 seconds (closed the game, lost the connection: once loaded a player reports every second), or
// one whose progress hasn't moved for as long as the engine's own wait allows (ConnTimeout, counting
// the countdown) - a player still loading, or whose game hasn't started, is judged only by that, as a
// busy PC can be silent for half a minute while it loads. If they recover the countdown goes;
// otherwise the decider drops them, and everyone does. Nobody leaves the loading screen while a
// countdown runs, and the decider holds it while it sends a drop again for a few seconds, so all start
// with the same players. The engine's own timeout stays as it was, for a decider that is itself the
// one missing.
//
// A dropped player's progress is set to complete, so the wait can end, and its connection goes when
// the wait returns, as the engine drops players who didn't load (Destroy_Connection, the house dies
// at frame 0). Players aren't taken out of the list during the wait: the loading screen's rows
// follow it, and the progress bars are kept by each player's place in it.

#include "LoadWatch.h"
#include "GlobalPacketExt.h"
#include "Limits.h"
#include "PlayerLimit.h"
#include "PacketBundling.h"
#include "Spawner.h"

#include <Replay/ReplaySystem.h>
#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <ColorScheme.h>
#include <HouseClass.h>
#include <IPXManagerClass.h>
#include <ProgressScreenClass.h>
#include <SessionClass.h>
#include <StringTable.h>
#include <Surface.h>

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace
{
	constexpr int MaxIndex = Limits::MaxPlayers;
	constexpr DWORD CountdownMs = 10000;
	// Nothing heard from a player who has loaded: it reports every second while it waits. A player
	// still loading, or whose game hasn't even started, can be silent for long stretches on a busy PC
	// (three games starting on one PC sent nothing for over 25 s), so it is judged only by its
	// progress, which mustn't stop for as long as the engine's own wait allows.
	constexpr DWORD GoneLoadedMs = 8000;
	constexpr DWORD ResendMs = 1000;
	// A drop or a recovery is sent again every RepeatMs for RepeatForMs, and the decider holds the
	// loading screen meanwhile: a global packet isn't acknowledged, and one lost drop would let that
	// player start the game with the player the others dropped.
	constexpr DWORD RepeatMs = 300;
	constexpr DWORD RepeatForMs = 3000;
	// A countdown that ends with no word from the decider (it has gone too): the engine's wait decides.
	constexpr DWORD NoWordMs = 5000;
	constexpr DWORD RedrawMs = 250;
	// The engine's load wait ends at 0.9995 of everyone's progress (the double at 0x7F0E70); a player is
	// taken as loaded a little before.
	constexpr double LoadedProgress = 0.999;
	constexpr double HeldProgress = 0.998;
	// The loading screen's background, centred on the screen: 800x600, or 640x480 on a 640 screen.
	constexpr int BackgroundHeight = 600;
	constexpr int BackgroundHeight640 = 480;
	constexpr int MaxLines = 6;
	constexpr int LineHeight = 16;

	enum Kind : char { KindCountdown = 1, KindRecovered = 2, KindDropped = 3 };
	enum Reason : char { WhyNone = 0, WhyStuck = 1, WhyGone = 2 };

	// Wrap-safe: whether the tick count `now` has reached `when`.
	bool Reached(DWORD now, DWORD when)
	{
		return static_cast<long>(now - when) >= 0;
	}

	struct Player
	{
		bool Known = false;
		int House = -1;
		const NodeNameType* Node = nullptr;
		wchar_t Name[21] = {};
		int Slot = -1;            // its peer slot (NetHack's address 1.0.0.0 + slot)
		bool EverHeard = false;   // a progress report or any datagram has come from it
		DWORD Heard = 0;          // last progress report from it
		double Progress = -1;
		DWORD Moved = 0;          // when its progress last moved

		// The decider's countdown.
		bool Counting = false;
		DWORD Deadline = 0;
		char Why = WhyNone;
		DWORD LastSent = 0;
		DWORD RepeatUntil = 0;    // a drop or a recovery is sent again until then
		char Repeat = 0;          // which: KindDropped or KindRecovered

		// The countdown on this screen (the decider's own, or what it sent).
		bool Shown = false;
		DWORD ShownUntil = 0;
		char ShownWhy = WhyNone;

		bool IsDropped = false;
	};

	// A message that came before this machine reached the load wait, to be read when it does.
	struct Early
	{
		const NodeNameType* From;
		char Kind, Target, Seconds, Why;
	};

	Player g_players[MaxIndex];
	int g_count = 0;
	bool g_active = false;
	bool g_ended = false;
	bool g_removedMe = false;
	DWORD g_lastRedraw = 0;
	bool g_bannerShown = false;
	std::vector<Early> g_early;
	std::vector<std::string> g_rejected;

	// What was under the lines on the loading screen, kept as plain pixels.
	std::vector<unsigned char> g_saved;
	int g_savedWidth = 0, g_savedHeight = 0, g_savedBpp = 0, g_savedTop = 0;

	bool Applies()
	{
		return Spawner::Enabled && SessionClass::IsMultiplayer() && !ReplaySystem::IsPlaybackRequested();
	}

	int Me()
	{
		return HouseClass::CurrentPlayer ? HouseClass::CurrentPlayer->ArrayIndex : -1;
	}

	double ProgressOf(int index)
	{
		const double main = ProgressScreenClass::Instance.MainProgress;
		return main > 0 ? PlayerLimit::LoadProgress(index) / main : 0.0;
	}

	bool Loaded(int index)
	{
		return ProgressOf(index) >= LoadedProgress;
	}

	DWORD StuckMs()
	{
		// As long as the engine's own wait gives a stuck player (ConnTimeout, in 60ths of a second),
		// counting the countdown, and a little less so this comes first.
		const long long total = static_cast<long long>(Spawner::GetConfig()->ConnTimeout) * 1000 / 60;
		return static_cast<DWORD>(std::max<long long>(10000, total - CountdownMs - 2000));
	}

	int IndexOfHouse(int house)
	{
		for (int i = 0; i < g_count; ++i)
		{
			if (g_players[i].Known && g_players[i].House == house)
				return i;
		}
		return -1;
	}

	// Who decides: the player with the lowest house id not dropped. Every machine has the same players
	// and drops only on the decider's word, so all name the same one. If it is the one missing, nobody
	// decides, and the engine's own wait drops whoever didn't load, as before: a stand-in chosen by
	// whom each machine still hears could drop a decider that others still hear.
	int Decider()
	{
		int lowest = -1;
		for (int i = 0; i < g_count; ++i)
		{
			const auto& p = g_players[i];
			if (p.Known && !p.IsDropped && p.House >= 0 && (lowest < 0 || p.House < lowest))
				lowest = p.House;
		}
		return lowest;
	}

	// Anything that has come from it: its progress reports, and every datagram the spawner saw.
	DWORD LastHeard(Player& p)
	{
		const DWORD datagram = PacketBundling::LastReceived(p.Slot);
		if (datagram)
			p.EverHeard = true;
		return datagram && static_cast<long>(datagram - p.Heard) > 0 ? datagram : p.Heard;
	}

	void Begin()
	{
		if (g_active || g_ended)
			return;

		g_active = true;
		const DWORD now = GetTickCount();
		g_count = std::min(NodeNameType::Array.Count, MaxIndex);
		for (int i = 0; i < g_count; ++i)
		{
			auto& p = g_players[i];
			p = Player {};
			if (const NodeNameType* node = NodeNameType::Array[i])
			{
				p.Known = true;
				p.Node = node;
				p.House = node->HouseIndex;
				p.Slot = static_cast<int>(node->Address.sin_addr.s_addr) - 1;
				wcsncpy_s(p.Name, node->Name, _TRUNCATE);
			}
			p.Heard = now;
			p.Moved = now;
			p.EverHeard = PacketBundling::LastReceived(p.Slot) != 0;
			p.Progress = ProgressOf(i);
		}

		Debug::Log("[LoadWatch] %d players; deciding house %d, this house %d; stuck after %u s, countdown %u s\n",
			g_count, Decider(), Me(), StuckMs() / 1000, CountdownMs / 1000);
	}

	void Send(char kind, int house, int seconds, char why)
	{
		ExtGlobalPacketType packet {};
		packet.Command = EXT_NET_LOAD_WATCH;
		packet.LoadWatch.Kind = kind;
		packet.LoadWatch.TargetID = static_cast<char>(house);
		packet.LoadWatch.Seconds = static_cast<char>(std::clamp(seconds, 0, 100));
		packet.LoadWatch.Reason = why;
		packet.LoadWatch.FromID = static_cast<char>(Me());

		auto& nodes = NodeNameType::Array;
		for (int i = 0; i < nodes.Count; ++i)
		{
			NodeNameType* node = nodes[i];
			if (node && node->HouseIndex != Me())
			{
				IPXManagerClass::Instance().Send_Global_Message(&packet, sizeof(packet), 0,
					reinterpret_cast<IPXAddressClass*>(&node->Address), 0, 0);
			}
		}
		IPXManagerClass::Instance().Service();
	}

	void Drop(int index)
	{
		auto& p = g_players[index];
		if (p.IsDropped)
			return;

		p.IsDropped = true;
		p.Shown = false;
		PlayerLimit::MarkPlayerLoaded(index);
		Debug::Log("[LoadWatch] %ls (house %d) is dropped: %s\n", p.Name, p.House,
			p.ShownWhy == WhyGone || p.Why == WhyGone ? "nothing heard from it" : "its loading stopped");

		if (p.House == Me())
			g_removedMe = true;
	}

	void Leave()
	{
		Debug::Log("[LoadWatch] Leaving: this player was dropped for not loading.\n");
		MessageBoxW(nullptr,
			StringTable::TryFetchString("GUI:LoadWatchRemoved",
				L"You were removed from the game because your game didn't finish loading in time."),
			L"Yuri's Revenge", MB_OK | MB_ICONERROR | MB_TOPMOST);
		ExitProcess(0);
	}

	// The loading screen draws again (ProgressScreenClass_LoadTextColor2 0x643AE0, thiscall, a double;
	// one whose two halves are both -1 means "where the rows were last drawn").
	void Redraw()
	{
		union { double d; unsigned long long u; } where;
		where.u = ~0ull;
		using Fn = char(__thiscall*)(ProgressScreenClass*, double);
		reinterpret_cast<Fn>(0x643AE0)(&ProgressScreenClass::Instance, where.d);
	}

	// The rows [top, top + height) of the surface into g_saved (back = false) or back from it.
	void CopyBand(Surface* pSurface, int top, int width, int height, bool back)
	{
		const int bpp = pSurface->GetBytesPerPixel();
		const int pitch = pSurface->GetPitch();
		if (bpp <= 0 || pitch <= 0)
			return;
		if (back && (width != g_savedWidth || height != g_savedHeight || bpp != g_savedBpp || top != g_savedTop))
			return;

		auto* pixels = static_cast<unsigned char*>(pSurface->Lock(0, 0));
		if (!pixels)
			return;

		const size_t row = static_cast<size_t>(width) * bpp;
		if (!back)
		{
			g_saved.resize(row * height);
			g_savedWidth = width;
			g_savedHeight = height;
			g_savedBpp = bpp;
			g_savedTop = top;
		}
		for (int y = 0; y < height; ++y)
		{
			unsigned char* line = pixels + static_cast<size_t>(top + y) * pitch;
			if (back)
				memcpy(line, g_saved.data() + y * row, row);
			else
				memcpy(g_saved.data() + y * row, line, row);
		}
		pSurface->Unlock();
	}

	bool AnyShown()
	{
		for (int i = 0; i < g_count; ++i)
		{
			if (g_players[i].Shown && !g_players[i].IsDropped)
				return true;
		}
		return false;
	}

	bool AnyRepeating(DWORD now)
	{
		for (int i = 0; i < g_count; ++i)
		{
			if (g_players[i].Repeat && !Reached(now, g_players[i].RepeatUntil))
				return true;
		}
		return false;
	}

	void Read(const NodeNameType* from, char kind, char target, char seconds, char why)
	{
		const DWORD now = GetTickCount();
		int sender = -1;
		for (int i = 0; i < g_count; ++i)
		{
			if (g_players[i].Node == from)
				sender = g_players[i].House;
		}

		if (sender < 0 || sender == Me() || sender != Decider())
		{
			char text[96];
			sprintf_s(text, "from house %d, the decider is %d", sender, Decider());
			if (std::find(g_rejected.begin(), g_rejected.end(), text) == g_rejected.end())
			{
				g_rejected.push_back(text);
				Debug::Log("[LoadWatch] ignored a message %s\n", text);
			}
			return;
		}

		const int index = IndexOfHouse(target);
		if (index < 0)
			return;

		auto& p = g_players[index];
		switch (kind)
		{
		case KindCountdown:
			if (!p.IsDropped)
			{
				if (!p.Shown)
					Debug::Log("[LoadWatch] House %d counts down on %ls (house %d)\n", sender, p.Name, p.House);
				p.Shown = true;
				p.ShownUntil = now + static_cast<DWORD>(seconds) * 1000;
				p.ShownWhy = why;
			}
			break;

		case KindRecovered:
			p.Shown = false;
			break;

		case KindDropped:
			p.ShownWhy = why;
			Drop(index);
			break;
		}
	}
}

void LoadWatch::Heard(int index)
{
	if (index >= 0 && index < MaxIndex)
	{
		g_players[index].Heard = GetTickCount();
		g_players[index].EverHeard = true;
	}
}

void LoadWatch::Tick()
{
	if (!Applies() || g_ended)
		return;

	if (!g_active)
	{
		Begin();
		for (const auto& early : g_early)
			Read(early.From, early.Kind, early.Target, early.Seconds, early.Why);
		g_early.clear();
	}

	const DWORD now = GetTickCount();
	const int me = Me();
	const bool deciding = me >= 0 && Decider() == me;

	for (int i = 0; i < g_count; ++i)
	{
		auto& p = g_players[i];
		if (!p.Known || p.IsDropped || p.House == me)
			continue;

		const double progress = ProgressOf(i);
		if (progress != p.Progress)
		{
			p.Progress = progress;
			p.Moved = now;
		}

		// A countdown, and then no word: the decider has gone quiet; the engine's own wait goes on.
		if (!deciding && p.Shown && Reached(now, p.ShownUntil + NoWordMs))
			p.Shown = false;

		if (!deciding)
			continue;

		// Loaded and silent: gone. Not loaded and no progress for the engine's time: "stopped loading",
		// or "not responding" if nothing has ever come from it.
		const bool loaded = progress >= LoadedProgress;
		const DWORD heard = LastHeard(p);
		const bool gone = loaded && Reached(now, heard + GoneLoadedMs);
		const bool stuck = !loaded && Reached(now, p.Moved + StuckMs());
		const char why = gone ? WhyGone : stuck ? (p.EverHeard ? WhyStuck : WhyGone) : WhyNone;

		if (why != WhyNone && !p.Counting)
		{
			p.Counting = true;
			p.Deadline = now + CountdownMs;
			p.Why = why;
			Debug::Log("[LoadWatch] %ls (house %d): %s; dropping in %u s unless it recovers "
				"(progress %.3f, moved %u ms ago, heard %u ms ago, ever heard %d)\n",
				p.Name, p.House, why == WhyGone ? "nothing heard" : "loading stopped", CountdownMs / 1000, progress,
				now - p.Moved, now - heard, p.EverHeard ? 1 : 0);
			Send(KindCountdown, p.House, CountdownMs / 1000, why);
			p.LastSent = now;
		}
		else if (why == WhyNone && p.Counting)
		{
			p.Counting = false;
			Debug::Log("[LoadWatch] %ls (house %d) recovered\n", p.Name, p.House);
			Send(KindRecovered, p.House, 0, WhyNone);
			p.LastSent = now;
			p.Repeat = KindRecovered;
			p.RepeatUntil = now + RepeatForMs;
		}
		else if (p.Counting && Reached(now, p.Deadline))
		{
			Drop(i);
			Send(KindDropped, p.House, 0, p.Why);
			p.LastSent = now;
			p.Repeat = KindDropped;
			p.RepeatUntil = now + RepeatForMs;
		}
		else if (p.Counting && Reached(now, p.LastSent + ResendMs))
		{
			Send(KindCountdown, p.House, static_cast<int>((p.Deadline - now + 999) / 1000), p.Why);
			p.LastSent = now;
		}

		p.Shown = p.Counting && !p.IsDropped;
		p.ShownUntil = p.Deadline;
		p.ShownWhy = p.Why;
	}

	// Drops and recoveries are sent again for a while (the decider holds the screen meanwhile).
	for (int i = 0; i < g_count; ++i)
	{
		auto& p = g_players[i];
		if (p.Repeat && !Reached(now, p.RepeatUntil) && Reached(now, p.LastSent + RepeatMs))
		{
			Send(p.Repeat, p.House, 0, p.Why);
			p.LastSent = now;
		}
	}

	if (g_removedMe)
		Leave();

	if ((AnyShown() || g_bannerShown) && Reached(now, g_lastRedraw + RedrawMs))
	{
		g_lastRedraw = now;
		Redraw();
	}
}

void LoadWatch::End()
{
	if (!g_active || g_ended)
		return;

	g_ended = true;
	g_active = false;

	if (g_removedMe)
		Leave();

	for (int i = 0; i < g_count; ++i)
	{
		const auto& p = g_players[i];
		if (!p.IsDropped)
			continue;

		// Still connected (the engine's own timeout didn't take it): drop it as the engine does.
		bool connected = false;
		for (int n = 0; n < NodeNameType::Array.Count; ++n)
			connected |= NodeNameType::Array[n] && NodeNameType::Array[n]->HouseIndex == p.House;

		if (connected)
		{
			Debug::Log("[LoadWatch] Player %ls failed to make it into the game. Dropping %ls\n", p.Name, p.Name);
			SessionClass::Destroy_Connection(p.House, 1);
		}
	}

	g_saved.clear();
	g_saved.shrink_to_fit();
}

bool LoadWatch::Holding()
{
	return g_active && (AnyShown() || AnyRepeating(GetTickCount()));
}

void LoadWatch::Draw(Surface* pSurface)
{
	if (!pSurface || !g_active)
		return;

	const DWORD now = GetTickCount();
	const int width = pSurface->GetWidth();

	// What was under the lines, kept once and put back before each drawing: just above the loading
	// screen's background, or over its top when the screen is no bigger than it.
	const int height = pSurface->GetHeight();
	const int background = width <= 640 ? BackgroundHeight640 : BackgroundHeight;
	const int panelTop = std::max(0, (height - background) / 2);
	const int bandHeight = std::min(8 + MaxLines * LineHeight, height);
	const int bandTop = panelTop >= bandHeight + 4 ? panelTop - bandHeight - 4 : 0;
	if (g_saved.empty() && width > 0 && bandHeight > 0)
		CopyBand(pSurface, bandTop, width, bandHeight, false);
	if (!g_saved.empty() && g_bannerShown)
		CopyBand(pSurface, bandTop, width, bandHeight, true);

	// One line a player, and with more than fit, the last says how many more.
	int shown[MaxIndex] = {};
	int total = 0;
	for (int i = 0; i < g_count; ++i)
	{
		if (g_players[i].Shown && !g_players[i].IsDropped)
			shown[total++] = i;
	}

	const int lines = std::min(total, MaxLines);
	wchar_t text[MaxLines][160] = {};
	for (int line = 0; line < lines; ++line)
	{
		if (line == MaxLines - 1 && total > MaxLines)
		{
			swprintf_s(text[line], StringTable::TryFetchString("GUI:LoadWatchMore", L"and %d more"), total - line);
			break;
		}

		const auto& p = g_players[shown[line]];
		const int seconds = Reached(now, p.ShownUntil) ? 0 : static_cast<int>((p.ShownUntil - now + 999) / 1000);
		const wchar_t* format = p.ShownWhy == WhyGone
			? StringTable::TryFetchString("GUI:LoadWatchNotResponding", L"%ls is not responding - removing in %d s")
			: StringTable::TryFetchString("GUI:LoadWatchStuck", L"%ls has stopped loading - removing in %d s");
		swprintf_s(text[line], format, p.Name, seconds);
	}

	g_bannerShown = lines > 0;
	if (!lines)
		return;

	// Above the panel the lines sit at the bottom of the band, next to it; over it, at the top.
	const int firstY = bandTop > 0 ? bandTop + bandHeight - 6 - lines * LineHeight : bandTop;
	RectangleStruct band { 0, firstY, width, 6 + lines * LineHeight };
	ColorStruct black { 0, 0, 0 };
	pSurface->FillRectTrans(&band, &black, 60);

	int index = ColorScheme::FindIndex("Red");
	if (index < 0)
		index = ColorScheme::White;
	ColorScheme* pColor = ColorScheme::Array.GetItemOrDefault(index);

	const RectangleStruct bounds = pSurface->GetRect();
	for (int line = 0; line < lines; ++line)
	{
		Point2D result {};
		Fancy_Text_Print_Wide(result, text[line], pSurface, bounds, Point2D { width / 2, firstY + 4 + line * LineHeight }, pColor,
			nullptr, static_cast<TextPrintType>(static_cast<int>(TextPrintType::Center) | static_cast<int>(TextPrintType::FullShadow)));
	}
}

bool LoadWatch::HandleGlobalPacket(const ExtGlobalPacketType* packet, const IPXAddressClass* address)
{
	if (!packet || packet->Command != EXT_NET_LOAD_WATCH)
		return false;

	if (!Applies() || g_ended || !address)
		return true;

	// The sender by its address in the player list (the game's connections come later).
	const NodeNameType* from = nullptr;
	for (int n = 0; n < NodeNameType::Array.Count; ++n)
	{
		const NodeNameType* node = NodeNameType::Array[n];
		if (node && *reinterpret_cast<const IPXAddressClass*>(&node->Address) == *address)
		{
			from = node;
			break;
		}
	}
	if (!from)
		return true;

	const auto& watch = packet->LoadWatch;
	if (!g_active)
	{
		// This machine is still loading: read it once it waits, with the houses all assigned.
		if (g_early.size() < 256)
			g_early.push_back({ from, watch.Kind, watch.TargetID, watch.Seconds, watch.Reason });
		return true;
	}

	Read(from, watch.Kind, watch.TargetID, watch.Seconds, watch.Reason);
	return true;
}

// Scenario_Load_Wait's loop, at its top: `mov ecx, Keyboard` (6 bytes, absolute).
DEFINE_HOOK(0x6843E9, ScenarioLoadWait_LoadWatch, 0x6)
{
	LoadWatch::Tick();
	return 0;
}

// Read_Scenario, just after Scenario_Load_Wait returns: `mov bl, al; mov eax, Session` (7 bytes).
DEFINE_HOOK(0x684B43, ReadScenario_AfterLoadWait_LoadWatch, 0x7)
{
	LoadWatch::End();
	return 0;
}

// ProgressScreenClass_LoadTextColor2, after the rows and before the screen goes up:
// `mov edx, HiddenSurface` (6 bytes, absolute).
DEFINE_HOOK(0x643C38, ProgressScreen_LoadWatchLines, 0x6)
{
	LoadWatch::Draw(DSurface::Hidden);
	return 0;
}
