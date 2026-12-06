/**
*  yrpp-spawner
*
*  Copyright(C) 2022-present CnCNet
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

// Test telemetry, for the network test harness. With [Telemetry] Enabled=yes in spawn.ini the game
// writes one JSON object per line to telemetry.jsonl (or [Telemetry] File=):
//
//   every line   "t" wall clock (Unix ms, GetSystemTimePreciseAsFileTime), "q" QPC ms since start,
//                "f" the game frame, "k" the kind.
//   start        the session: mode, player, house, MaxAhead/FrameSendRate/fps, timer resolution.
//   sec          once a second from its own thread, so a stalled or hung game still reports:
//                frames run, time in the network queue (Queue_AI_Multiplayer, lockstep or V5),
//                the longest frame, input delay of the local player's orders executed (order
//                queued -> executed by Execute_DoList: ms from the engine's own queue time stamp,
//                and frames), the network settings now, and each peer's round trip.
//   dialog       a window dialog of this process (Ares/Phobos/Syringe/Windows message boxes, the
//                desync dialog), with its text, once per window.
//   msgbox       a game message box (WWMessageBox::Process), with its text.
//   desync, crash, end, exit, note.
//
// Nothing here writes to the simulation. The input delay is measured where both modes meet: the
// local orders in the OutList are noted as Queue_AI_Multiplayer is entered (it drains the list
// every frame, whether it is the lockstep's or V5's replacement), and matched in order when the
// same house's order of the same type is executed.

#include "Telemetry.h"

#include <Spawner/FastRetransmit.h>
#include <Spawner/FaultInject.h>
#include <Spawner/ProtocolZero.LatencyLevel.h>
#include <Spawner/V5/V5.h>
#include <Spawner/V5/V5HostClocked.h>
#include <Replay/ReplayCanonical.h>
#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

#include <EventClass.h>
#include <HouseClass.h>
#include <IPXConnClass.h>
#include <IPXManagerClass.h>
#include <SessionClass.h>
#include <Unsorted.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <set>
#include <string>
#include <vector>

namespace
{
	// ------------------------------------------------------------- config and clocks

	bool g_loaded = false;
	bool g_enabled = false;
	char g_runId[64] = "";
	char g_label[64] = "";
	char g_path[MAX_PATH] = "";

	LARGE_INTEGER g_qpcFreq {};
	LARGE_INTEGER g_qpcStart {};

	void Load()
	{
		if (g_loaded)
			return;
		g_loaded = true;

		char ini[MAX_PATH];
		GetFullPathNameA("spawn.ini", MAX_PATH, ini, nullptr);
		g_enabled = GetPrivateProfileIntA("Telemetry", "Enabled", 0, ini) != 0;
		if (!g_enabled)
		{
			char yes[8] = "";
			GetPrivateProfileStringA("Telemetry", "Enabled", "", yes, sizeof(yes), ini);
			g_enabled = !_stricmp(yes, "yes") || !_stricmp(yes, "true");
		}
		GetPrivateProfileStringA("Telemetry", "RunId", "", g_runId, sizeof(g_runId), ini);
		GetPrivateProfileStringA("Telemetry", "Label", "", g_label, sizeof(g_label), ini);
		char file[MAX_PATH];
		GetPrivateProfileStringA("Telemetry", "File", "telemetry.jsonl", file, sizeof(file), ini);
		GetFullPathNameA(file, MAX_PATH, g_path, nullptr);

		QueryPerformanceFrequency(&g_qpcFreq);
		QueryPerformanceCounter(&g_qpcStart);
	}

	double QpcMs()
	{
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		return (double)(now.QuadPart - g_qpcStart.QuadPart) * 1000.0 / (double)g_qpcFreq.QuadPart;
	}

	long long WallMs()
	{
		// GetSystemTimePreciseAsFileTime is Windows 8+: importing it stops the DLL loading on Windows 7.
		using PreciseFn = void(WINAPI*)(LPFILETIME);
		static PreciseFn precise = reinterpret_cast<PreciseFn>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetSystemTimePreciseAsFileTime"));
		FILETIME ft;
		if (precise)
			precise(&ft);
		else
			GetSystemTimeAsFileTime(&ft);
		const unsigned long long t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
		return (long long)((t - 116444736000000000ULL) / 10000ULL);
	}

	// ------------------------------------------------------------- output

	CRITICAL_SECTION g_fileLock;
	FILE* g_file = nullptr;
	bool g_lockReady = false;

	std::string Escape(const std::string& s)
	{
		std::string out;
		out.reserve(s.size() + 8);
		for (unsigned char c : s)
		{
			switch (c)
			{
			case '"': out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\t': out += "\\t"; break;
			default:
				if (c < 0x20)
				{
					char buf[8];
					sprintf_s(buf, "\\u%04x", c);
					out += buf;
				}
				else
				{
					out += (char)c;
				}
			}
		}
		return out;
	}

	std::string Narrow(const wchar_t* w)
	{
		if (!w)
			return {};
		const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
		if (n <= 1)
			return {};
		std::string s(n - 1, '\0');
		WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
		return s;
	}

	bool Open()
	{
		if (g_file)
			return true;
		if (!g_lockReady)
		{
			InitializeCriticalSection(&g_fileLock);
			g_lockReady = true;
		}
		g_file = _fsopen(g_path, "w", _SH_DENYWR);
		return g_file != nullptr;
	}

	// One line: the common fields, then `body` (already JSON, without braces, may be empty).
	void Line(const char* kind, const std::string& body)
	{
		if (!g_enabled || !g_lockReady)
			return;

		char head[256];
		sprintf_s(head, "{\"t\":%lld,\"q\":%.3f,\"f\":%d,\"k\":\"%s\"", WallMs(), QpcMs(),
			(int)Unsorted::CurrentFrame, kind);

		EnterCriticalSection(&g_fileLock);
		if (g_file)
		{
			fputs(head, g_file);
			if (!body.empty())
			{
				fputc(',', g_file);
				fputs(body.c_str(), g_file);
			}
			fputs("}\n", g_file);
			fflush(g_file);
		}
		LeaveCriticalSection(&g_fileLock);
	}

	// Any length: a "sec" line lists every peer, 29 in a game of 30.
	std::string Fmt(const char* fmt, ...)
	{
		char buf[2048];
		va_list args;
		va_start(args, fmt);
		const int needed = vsnprintf(buf, sizeof(buf), fmt, args);
		va_end(args);
		if (needed < static_cast<int>(sizeof(buf)))
			return buf;

		std::string text(static_cast<size_t>(needed) + 1, '\0');
		va_start(args, fmt);
		vsnprintf(&text[0], text.size(), fmt, args);
		va_end(args);
		text.resize(static_cast<size_t>(needed));
		return text;
	}

	// ------------------------------------------------------------- state from the game thread

	CRITICAL_SECTION g_stateLock;
	bool g_started = false;

	struct PendingOrder
	{
		unsigned int QueuedMs; // the engine's own time stamp (timeGetTime) from QueueClass::Add
		unsigned char Type;
		int Frame;             // the frame its OutList entry was first seen at
		unsigned int Payload;  // a hash of the bytes the network carries (0: unknown length)
	};
	std::deque<PendingOrder> g_pending;
	std::deque<std::pair<unsigned int, unsigned int>> g_seenRecent; // (slot<<8|type, stamp) of entries already noted
	int g_debugMatches = 0;

	struct Window // one second's worth, reset by the writer
	{
		int FramesStart = -1;
		double QueueMs = 0.0;
		double LongestQueueMs = 0.0;
		double LongestFrameMs = 0.0;
		int SlowFrames = 0;
		std::vector<float> DelayMs;
		std::vector<int> DelayFrames;
		int Unmatched = 0;
	} g_win;

	struct Totals // the whole game, for the end line
	{
		std::vector<float> DelayMs;
		std::vector<int> DelayFrames;
		double QueueMs = 0.0;
		int SlowFrames = 0;
		int Unmatched = 0;
		int Desyncs = 0;
	} g_total;

	bool g_inQueue = false;
	double g_queueEnteredMs = 0.0;
	double g_lastFrameStartMs = -1.0;
	std::atomic<double> g_lastFrameAtMs { 0.0 };

	struct PeerSnap
	{
		int House;
		int SrttMs;
		int VarMs;
		int RtoMs;
		int Backoffs;
	};
	std::vector<PeerSnap> g_peers;
	double g_peersAtMs = -1e9;

	// The engine's OutList, laid out raw: QueueClass<EventClass, 128> keeps Head and the
	// per-entry time stamps private.
	constexpr int EventSize = 0x6F;
	constexpr int OutListSize = 128;
	struct RawOutList
	{
		int Count;
		int Head;
		int Tail;
		unsigned char Array[OutListSize * EventSize];
		int Timings[OutListSize];
	};
	RawOutList& OutListRaw() { return *reinterpret_cast<RawOutList*>(0xA802C8); }

	// FNV-1a over the bytes the network carries for the event, so an executed order is matched to the
	// one queued, not just to the oldest of its type: one lost order shifted every later match onto the
	// one before it (worst17: ~545 ms for the rest of the game). 0 when the length isn't known.
	unsigned int PayloadHash(const EventClass* ev)
	{
		const int length = Replay::GetEventPayloadLength((uint8_t)ev->Type);
		if (length < 0)
			return 0;
		const auto* bytes = reinterpret_cast<const unsigned char*>(ev) + 7;
		unsigned int hash = 2166136261u;
		for (int i = 0; i < (std::min)(length, 104); ++i)
			hash = (hash ^ bytes[i]) * 16777619u;
		return hash | 1u;
	}

	bool IsOrder(unsigned char type)
	{
		// The player's own orders: everything up to Special except Exit, plus the planning and
		// cheer events. Not the engine's own FRAMEINFO/TIMING/RESPONSE traffic.
		if (type >= (unsigned char)EventType::PowerOn && type <= (unsigned char)EventType::Special)
			return type != (unsigned char)EventType::Exit
				&& type != (unsigned char)EventType::Options
				&& type != (unsigned char)EventType::GameSpeed;
		return type >= (unsigned char)EventType::PlanConnect && type <= (unsigned char)EventType::AbandonAll;
	}

	int LocalHouse()
	{
		return HouseClass::CurrentPlayer ? HouseClass::CurrentPlayer->ArrayIndex : -1;
	}

	double TargetFrameMs()
	{
		const int fps = Game::Network::RequestedFPS;
		return fps > 0 ? 1000.0 / fps : 1000.0 / 60.0;
	}

	const char* ModeName()
	{
		if (V5::Running())
			return V5HostClocked::Enabled ? "hostclocked" : "v5";
		return "lockstep";
	}

	ULONG TimerResolution100ns()
	{
		using Fn = LONG(NTAPI*)(PULONG, PULONG, PULONG);
		static Fn fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryTimerResolution"));
		ULONG minimum = 0, maximum = 0, current = 0;
		if (fn)
			fn(&minimum, &maximum, &current);
		return current;
	}

	// ------------------------------------------------------------- stats helpers

	template <class T>
	std::string Summary(std::vector<T> v)
	{
		if (v.empty())
			return "{\"n\":0}";
		std::sort(v.begin(), v.end());
		double sum = 0.0;
		for (auto x : v)
			sum += (double)x;
		auto pct = [&](double p) { return (double)v[std::min(v.size() - 1, (size_t)(p * (double)(v.size() - 1) + 0.5))]; };
		return Fmt("{\"n\":%d,\"mean\":%.1f,\"p50\":%.1f,\"p95\":%.1f,\"max\":%.1f,\"min\":%.1f}",
			(int)v.size(), sum / (double)v.size(), pct(0.5), pct(0.95), (double)v.back(), (double)v.front());
	}

	// ------------------------------------------------------------- the per-second writer

	std::set<HWND> g_reportedWindows;

	BOOL CALLBACK CollectText(HWND hwnd, LPARAM lparam)
	{
		auto* out = reinterpret_cast<std::string*>(lparam);
		wchar_t text[512];
		if (GetWindowTextW(hwnd, text, (int)std::size(text)) > 0 && IsWindowVisible(hwnd))
		{
			if (!out->empty())
				*out += " | ";
			*out += Narrow(text);
		}
		return TRUE;
	}

	BOOL CALLBACK FindDialogs(HWND hwnd, LPARAM)
	{
		DWORD pid = 0;
		GetWindowThreadProcessId(hwnd, &pid);
		if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd))
			return TRUE;

		char cls[64];
		GetClassNameA(hwnd, cls, sizeof(cls));
		if (strcmp(cls, "#32770") != 0 || g_reportedWindows.count(hwnd))
			return TRUE;

		g_reportedWindows.insert(hwnd);
		wchar_t title[256] = L"";
		GetWindowTextW(hwnd, title, (int)std::size(title));
		std::string text;
		EnumChildWindows(hwnd, CollectText, reinterpret_cast<LPARAM>(&text));
		Line("dialog", Fmt("\"title\":\"%s\",\"text\":\"%s\"", Escape(Narrow(title)).c_str(), Escape(text).c_str()));
		return TRUE;
	}

	DWORD WINAPI WriterThread(LPVOID)
	{
		double next = QpcMs() + 1000.0;
		for (;;)
		{
			const double now = QpcMs();
			if (now < next)
			{
				Sleep((DWORD)std::max(1.0, next - now));
				continue;
			}
			next += 1000.0;
			if (next < now)
				next = now + 1000.0;

			Window w;
			std::vector<PeerSnap> peers;
			bool inQueue;
			double queueNowMs = 0.0;
			EnterCriticalSection(&g_stateLock);
			std::swap(w, g_win);
			g_win.FramesStart = (int)Unsorted::CurrentFrame;
			peers = g_peers;
			inQueue = g_inQueue;
			if (inQueue)
				queueNowMs = now - g_queueEnteredMs;
			LeaveCriticalSection(&g_stateLock);

			if (!g_started)
				continue;

			const int frame = (int)Unsorted::CurrentFrame;
			const int frames = w.FramesStart >= 0 ? frame - w.FramesStart : 0;

			std::string peerJson = "[";
			for (size_t i = 0; i < peers.size(); ++i)
			{
				const auto& p = peers[i];
				peerJson += Fmt("%s{\"h\":%d,\"rtt\":%d,\"var\":%d,\"rto\":%d,\"bo\":%d}", i ? "," : "",
					p.House, p.SrttMs, p.VarMs, p.RtoMs, p.Backoffs);
			}
			peerJson += "]";

			// The engine's own Process figure (ms of work per frame), from its counters: Main_Loop adds
			// to them every frame and the lockstep clears them every 128 frames, so take deltas.
			static int lastTicks = 0, lastFrames = 0;
			const int ticks = Game::Network::ProcessingTicks, pframes = Game::Network::ProcessingFrames;
			int dTicks = ticks - lastTicks, dFrames = pframes - lastFrames;
			if (dFrames < 0 || dTicks < 0) { dTicks = ticks; dFrames = pframes; }
			lastTicks = ticks; lastFrames = pframes;
			const double processMs = dFrames > 0 ? (double)dTicks / dFrames : -1.0;

			Line("sec", Fmt(
				"\"mode\":\"%s\",\"frames\":%d,\"queue_ms\":%.1f,\"queue_max_ms\":%.1f,\"in_queue_ms\":%.0f,"
				"\"process_ms\":%.1f,\"since_frame_ms\":%.0f,\"frame_max_ms\":%.1f,\"slow_frames\":%d,"
				"\"delay_ms\":%s,\"delay_frames\":%s,\"unmatched\":%d,"
				"\"maxahead\":%d,\"fsr\":%d,\"fps\":%d,\"latency_level\":%d,\"peers\":%s,\"faults\":%s",
				ModeName(), frames, w.QueueMs, w.LongestQueueMs, queueNowMs, processMs,
				now - g_lastFrameAtMs.load(), w.LongestFrameMs, w.SlowFrames,
				Summary(w.DelayMs).c_str(), Summary(w.DelayFrames).c_str(), w.Unmatched,
				(int)Game::Network::MaxAhead, (int)Game::Network::FrameSendRate, (int)Game::Network::RequestedFPS,
				(int)LatencyLevel::CurentLatencyLevel, peerJson.c_str(), FaultInject::Summary().c_str()));

			EnumWindows(FindDialogs, 0);
		}
	}

	void Start()
	{
		if (g_started)
			return;
		g_started = true;

		std::string name = HouseClass::CurrentPlayer ? Narrow(HouseClass::CurrentPlayer->UIName) : "";
		Line("start", Fmt(
			"\"run\":\"%s\",\"label\":\"%s\",\"mode\":\"%s\",\"v5\":%d,\"hostclocked\":%d,\"house\":%d,\"name\":\"%s\","
			"\"players\":%d,\"maxahead\":%d,\"fsr\":%d,\"fps\":%d,\"protocol\":%d,\"timer_res_us\":%.1f,"
			"\"qpc_freq\":%lld,\"build\":\"%s %s\"",
			Escape(g_runId).c_str(), Escape(g_label).c_str(), ModeName(), V5::Active ? 1 : 0, V5HostClocked::Enabled ? 1 : 0,
			LocalHouse(), Escape(name).c_str(), (int)IPXManagerClass::Instance().NumConnections + 1,
			(int)Game::Network::MaxAhead, (int)Game::Network::FrameSendRate, (int)Game::Network::RequestedFPS,
			(int)Game::Network::ProtocolVersion, TimerResolution100ns() / 10.0, (long long)g_qpcFreq.QuadPart,
			__DATE__, __TIME__));

		InitializeCriticalSection(&g_stateLock);
		g_win.FramesStart = (int)Unsorted::CurrentFrame;
		CreateThread(nullptr, 0, WriterThread, nullptr, 0, nullptr);
	}

	// ------------------------------------------------------------- per frame (game thread)

	void NoteOutList()
	{
		const int local = LocalHouse();
		auto& q = OutListRaw();
		const int frame = (int)Unsorted::CurrentFrame;
		for (int i = 0; i < q.Count && i < OutListSize; ++i)
		{
			const int slot = (q.Head + i) & (OutListSize - 1);
			const auto* ev = reinterpret_cast<const EventClass*>(&q.Array[slot * EventSize]);
			const unsigned char type = (unsigned char)ev->Type;
			if (ev->HouseIndex != local || !IsOrder(type))
				continue;

			// A burst of the same order type is stamped in the same millisecond, so the slot is part of
			// the key: an entry keeps its slot until the queue drains it.
			const auto key = std::make_pair(((unsigned int)slot << 8) | type, (unsigned int)q.Timings[slot]);
			if (std::find(g_seenRecent.begin(), g_seenRecent.end(), key) != g_seenRecent.end())
				continue; // still waiting in the list from an earlier frame

			g_seenRecent.push_back(key);
			if (g_seenRecent.size() > 256)
				g_seenRecent.pop_front();
			g_pending.push_back({ (unsigned int)q.Timings[slot], type, frame, PayloadHash(ev) });
		}
		while (g_pending.size() > 4096)
		{
			g_pending.pop_front();
			++g_win.Unmatched;
			++g_total.Unmatched;
		}
	}

	void SnapshotPeers(double now)
	{
		if (now - g_peersAtMs < 1000.0)
			return;
		g_peersAtMs = now;

		std::vector<PeerSnap> peers;
		auto& ipx = IPXManagerClass::Instance();
		for (int i = 0; i < (int)ipx.NumConnections; ++i)
		{
			FastRetransmit::PeerStats s;
			if (ipx.Connection(i) && FastRetransmit::GetStats(ipx.Connection(i), s))
			{
				// FastRetransmit counts in 60 Hz ticks.
				peers.push_back({ ipx.Connection(i)->ID, s.Srtt * 1000 / 60, s.RttVar * 1000 / 60, s.Rto * 1000 / 60, s.Backoffs });
			}
		}
		g_peers = std::move(peers);
	}

	void BeforeQueue()
	{
		Start();
		const double now = QpcMs();
		EnterCriticalSection(&g_stateLock);
		if (g_lastFrameStartMs >= 0.0)
		{
			const double interval = now - g_lastFrameStartMs;
			g_win.LongestFrameMs = std::max(g_win.LongestFrameMs, interval);
			if (interval > TargetFrameMs() * 2.0)
			{
				++g_win.SlowFrames;
				++g_total.SlowFrames;
			}
		}
		g_lastFrameStartMs = now;
		g_lastFrameAtMs.store(now);
		NoteOutList();
		g_inQueue = true;
		g_queueEnteredMs = now;
		LeaveCriticalSection(&g_stateLock);
	}

	void AfterQueue()
	{
		const double now = QpcMs();
		EnterCriticalSection(&g_stateLock);
		const double spent = now - g_queueEnteredMs;
		g_inQueue = false;
		g_win.QueueMs += spent;
		g_win.LongestQueueMs = std::max(g_win.LongestQueueMs, spent);
		g_total.QueueMs += spent;
		SnapshotPeers(now);
		LeaveCriticalSection(&g_stateLock);
	}
}

// ================================================================= API

bool Telemetry::Enabled()
{
	Load();
	return g_enabled;
}

void Telemetry::OnEventExecuted(const EventClass* pEvent)
{
	if (!g_started || !pEvent)
		return;

	const unsigned char type = (unsigned char)pEvent->Type;
	if (pEvent->HouseIndex != LocalHouse() || !IsOrder(type))
		return;

	const unsigned int nowMs = timeGetTime();
	EnterCriticalSection(&g_stateLock);
	// Orders that will never run: queued on a frame the game has since gone back before (a save
	// was loaded after a desync), or so long ago they were lost. Left in, every later order would
	// match an older one and read too long.
	while (!g_pending.empty() && (g_pending.front().Frame > (int)Unsorted::CurrentFrame
		|| nowMs - g_pending.front().QueuedMs > 10000u))
	{
		g_pending.erase(g_pending.begin());
		++g_win.Unmatched;
		++g_total.Unmatched;
	}
	// Orders of one house run in the order they were queued; take the oldest with this payload (or,
	// failing that, of this type), and count any older ones skipped on the way (lost, or dropped or
	// merged by the engine).
	const unsigned int payload = PayloadHash(pEvent);
	size_t found = SIZE_MAX;
	for (size_t i = 0; i < g_pending.size() && i < 32; ++i)
	{
		if (g_pending[i].Type == type && payload != 0 && g_pending[i].Payload == payload)
		{
			found = i;
			break;
		}
	}
	for (size_t i = 0; i < g_pending.size() && i < 32; ++i)
	{
		if (g_pending[i].Type != type || (found != SIZE_MAX && i != found))
			continue;

		const auto order = g_pending[i];
		for (size_t j = 0; j < i; ++j)
		{
			++g_win.Unmatched;
			++g_total.Unmatched;
		}
		g_pending.erase(g_pending.begin(), g_pending.begin() + (ptrdiff_t)i + 1);

		const float ms = (float)(nowMs - order.QueuedMs);
		const int frames = (int)Unsorted::CurrentFrame - order.Frame;
		if (g_debugMatches < 40)
		{
			++g_debugMatches;
			Debug::Log("[Telemetry] order type %d queued at frame %d (+%ums) executed at frame %d (event frame %u): %.0f ms, %d frames, %d pending\n",
				(int)type, order.Frame, order.QueuedMs, (int)Unsorted::CurrentFrame, (unsigned)pEvent->Frame, ms, frames, (int)g_pending.size());
		}
		g_win.DelayMs.push_back(ms);
		g_win.DelayFrames.push_back(frames);
		g_total.DelayMs.push_back(ms);
		g_total.DelayFrames.push_back(frames);
		break;
	}
	LeaveCriticalSection(&g_stateLock);
}

void Telemetry::OnDesync(int frame, const char* source, int detail)
{
	if (!Enabled() || !g_started)
		return;
	++g_total.Desyncs;
	Line("desync", Fmt("\"at\":%d,\"source\":\"%s\",\"detail\":%d", frame, Escape(source ? source : "").c_str(), detail));
}

void Telemetry::OnCrash(EXCEPTION_POINTERS* p)
{
	if (!Enabled() || !g_lockReady)
		return;

	DWORD code = 0;
	void* address = nullptr;
	if (p && p->ExceptionRecord)
	{
		code = p->ExceptionRecord->ExceptionCode;
		address = p->ExceptionRecord->ExceptionAddress;
	}

	char module[MAX_PATH] = "";
	HMODULE hmod = nullptr;
	if (address && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCSTR>(address), &hmod))
	{
		GetModuleFileNameA(hmod, module, sizeof(module));
	}

	Line("crash", Fmt("\"code\":\"0x%08lX\",\"address\":\"0x%p\",\"module\":\"%s\",\"offset\":\"0x%lX\"",
		code, address, Escape(module).c_str(),
		hmod ? (unsigned long)(reinterpret_cast<uintptr_t>(address) - reinterpret_cast<uintptr_t>(hmod)) : 0ul));
}

void Telemetry::OnGameLoopFinished()
{
	if (!Enabled() || !g_started)
		return;
	static bool done = false;
	if (done)
		return;
	done = true;

	auto* me = HouseClass::CurrentPlayer;
	std::string delayMs, delayFrames;
	double queueMs;
	int slow, unmatched;
	EnterCriticalSection(&g_stateLock);
	delayMs = Summary(g_total.DelayMs);
	delayFrames = Summary(g_total.DelayFrames);
	queueMs = g_total.QueueMs;
	slow = g_total.SlowFrames;
	unmatched = g_total.Unmatched;
	LeaveCriticalSection(&g_stateLock);

	Line("end", Fmt(
		"\"mode\":\"%s\",\"won\":%d,\"lost\":%d,\"defeated\":%d,\"connection_lost\":%d,\"out_of_sync\":%d,"
		"\"saw_completion\":%d,\"desyncs\":%d,\"queue_ms\":%.0f,\"slow_frames\":%d,\"unmatched\":%d,"
		"\"delay_ms\":%s,\"delay_frames\":%s,\"max_datagram\":%d",
		ModeName(), me && me->IsWinner ? 1 : 0, me && me->IsLoser ? 1 : 0, me && me->Defeated ? 1 : 0,
		*reinterpret_cast<int*>(0xB0BD78), (int)*reinterpret_cast<bool*>(0xA8B8C2), (int)*reinterpret_cast<bool*>(0xA8B8C1),
		g_total.Desyncs, queueMs, slow, unmatched, delayMs.c_str(), delayFrames.c_str(), FaultInject::MaxDatagram()));
}

void Telemetry::OnProcessExit()
{
	if (!Enabled() || !g_lockReady)
		return;
	Line("exit", "");
}

void Telemetry::Note(const char* kind, const char* text)
{
	if (!Enabled() || !g_lockReady)
		return;
	Line("note", Fmt("\"what\":\"%s\",\"text\":\"%s\"", Escape(kind ? kind : "").c_str(), Escape(text ? text : "").c_str()));
}

// ================================================================= hooks

// Queue_AI's one call of Queue_AI_Multiplayer (the lockstep's queue, or V5's replacement at its
// entry): time it, and note the OutList before it is drained. The call is made here because a
// hook may not move a relative call; 0x6475CD is the instruction after it.
DEFINE_HOOK(0x6475C8, QueueAI_TelemetryQueueTime, 0x5)
{
	enum { AfterCall = 0x6475CD };

	const bool on = Telemetry::Enabled() && Open();
	if (on)
		BeforeQueue();

	reinterpret_cast<void(__cdecl*)()>(0x6475F0)();

	if (on)
		AfterQueue();

	return AfterCall;
}

// WWMessageBox::Process: the game's own message boxes ("connection lost", Ares errors drawn by the
// game, the V5 messages).
DEFINE_HOOK(0x5D3490, WWMessageBox_Process_Telemetry, 0x9)
{
	GET_STACK(const wchar_t*, pMessage, 0x4);

	if (Telemetry::Enabled() && Open())
		Line("msgbox", Fmt("\"text\":\"%s\"", Escape(Narrow(pMessage)).c_str()));

	return 0;
}
