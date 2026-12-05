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

#include <winsock2.h>
#include <windows.h>

#include "FaultInject.h"

#include <Utilities/Debug.h>
#include <Unsorted.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <queue>
#include <random>
#include <vector>

#pragma comment(lib, "ws2_32.lib")

namespace
{
	struct Spec
	{
		double DelayMs = 0.0;
		double JitterMs = 0.0;
		double LossPct = 0.0;
		double Burst = 1.0;
		double DupPct = 0.0;
	};

	struct TimedEvent
	{
		double StartMs;
		double EndMs;
		bool Outage = false;
		double ExtraDelayMs = 0.0;
		double LossPct = -1.0; // replaces the rule's loss while active
		int Port = -1;         // -1 = every destination
	};

	struct PeerState
	{
		bool Bad = false;       // Gilbert state
		double LastDueMs = 0.0; // keeps order
		unsigned Sent = 0, Dropped = 0, Delayed = 0, Duplicated = 0;
	};

	struct Pending
	{
		double DueMs;
		unsigned long long Seq;
		uintptr_t Socket;
		int Flags;
		int ToLen;
		unsigned char To[32];
		std::vector<char> Data;

		bool operator>(const Pending& o) const { return DueMs != o.DueMs ? DueMs > o.DueMs : Seq > o.Seq; }
	};

	bool g_loaded = false;
	bool g_enabled = false;
	bool g_reorder = false;
	Spec g_default;
	std::map<int, Spec> g_rules;
	std::vector<TimedEvent> g_events;
	std::map<int, PeerState> g_peers;
	std::mt19937 g_rng;
	std::uniform_real_distribution<double> g_unit(0.0, 1.0);

	CRITICAL_SECTION g_lock;
	CONDITION_VARIABLE g_wake;
	std::priority_queue<Pending, std::vector<Pending>, std::greater<Pending>> g_queue;
	unsigned long long g_seq = 0;
	bool g_threadStarted = false;

	LARGE_INTEGER g_freq {};
	LARGE_INTEGER g_start {};
	double g_firstSendMs = -1.0;

	double NowMs()
	{
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		return (double)(now.QuadPart - g_start.QuadPart) * 1000.0 / (double)g_freq.QuadPart;
	}

	Spec ParseSpec(const char* text, Spec base = {})
	{
		Spec s = base;
		char buf[256];
		strncpy_s(buf, text, _TRUNCATE);
		char* ctx = nullptr;
		for (char* tok = strtok_s(buf, ", ", &ctx); tok; tok = strtok_s(nullptr, ", ", &ctx))
		{
			char key[32] = "";
			double value = 0.0;
			if (sscanf_s(tok, "%31[^=]=%lf", key, (unsigned)sizeof(key), &value) != 2)
				continue;
			if (!_stricmp(key, "delay")) s.DelayMs = value;
			else if (!_stricmp(key, "jitter")) s.JitterMs = value;
			else if (!_stricmp(key, "loss")) s.LossPct = value;
			else if (!_stricmp(key, "burst")) s.Burst = std::max(1.0, value);
			else if (!_stricmp(key, "dup")) s.DupPct = value;
		}
		return s;
	}

	void Load()
	{
		if (g_loaded)
			return;
		g_loaded = true;

		char ini[MAX_PATH];
		GetFullPathNameA("spawn.ini", MAX_PATH, ini, nullptr);
		char value[256] = "";
		GetPrivateProfileStringA("NetFault", "Enabled", "", value, sizeof(value), ini);
		g_enabled = !_stricmp(value, "yes") || !_stricmp(value, "true") || !strcmp(value, "1");
		if (!g_enabled)
			return;

		QueryPerformanceFrequency(&g_freq);
		QueryPerformanceCounter(&g_start);
		InitializeCriticalSection(&g_lock);
		InitializeConditionVariable(&g_wake);

		g_rng.seed((unsigned)GetPrivateProfileIntA("NetFault", "Seed", 1, ini) * 2654435761u ^ GetCurrentProcessId());
		GetPrivateProfileStringA("NetFault", "Reorder", "", value, sizeof(value), ini);
		g_reorder = !_stricmp(value, "yes") || !_stricmp(value, "true");
		GetPrivateProfileStringA("NetFault", "Default", "", value, sizeof(value), ini);
		g_default = ParseSpec(value);

		// Every key of the section: PortNNNN rules and EventN timelines.
		std::vector<char> keys(16384);
		const DWORD n = GetPrivateProfileStringA("NetFault", nullptr, "", keys.data(), (DWORD)keys.size(), ini);
		for (const char* key = keys.data(); key < keys.data() + n && *key; key += strlen(key) + 1)
		{
			GetPrivateProfileStringA("NetFault", key, "", value, sizeof(value), ini);
			if (!_strnicmp(key, "Port", 4))
			{
				g_rules[atoi(key + 4)] = ParseSpec(value, g_default);
			}
			else if (!_strnicmp(key, "Event", 5))
			{
				double start = 0, duration = 0;
				char what[64] = "";
				int port = -1;
				const int got = sscanf_s(value, "%lf , %lf , %63[^,] , %d", &start, &duration, what, (unsigned)sizeof(what), &port);
				if (got < 3)
					continue;
				TimedEvent e { start * 1000.0, (start + duration) * 1000.0 };
				e.Port = got >= 4 ? port : -1;
				if (!_stricmp(what, "outage")) e.Outage = true;
				else if (!_strnicmp(what, "delay+", 6)) e.ExtraDelayMs = atof(what + 6);
				else if (!_strnicmp(what, "loss=", 5)) e.LossPct = atof(what + 5);
				g_events.push_back(e);
			}
		}

		Debug::Log("[NetFault] enabled: default delay %.0f jitter %.0f loss %.1f%% burst %.1f dup %.1f%%, %d port rules, %d timed events\n",
			g_default.DelayMs, g_default.JitterMs, g_default.LossPct, g_default.Burst, g_default.DupPct,
			(int)g_rules.size(), (int)g_events.size());
	}

	DWORD WINAPI Worker(LPVOID)
	{
		EnterCriticalSection(&g_lock);
		for (;;)
		{
			if (g_queue.empty())
			{
				SleepConditionVariableCS(&g_wake, &g_lock, INFINITE);
				continue;
			}

			const double wait = g_queue.top().DueMs - NowMs();
			if (wait > 0.5)
			{
				SleepConditionVariableCS(&g_wake, &g_lock, (DWORD)std::max(1.0, wait - 0.5));
				continue;
			}
			if (wait > 0.0)
			{
				LeaveCriticalSection(&g_lock);
				while (g_queue.top().DueMs > NowMs())
					YieldProcessor();
				EnterCriticalSection(&g_lock);
			}

			Pending p = g_queue.top();
			g_queue.pop();
			LeaveCriticalSection(&g_lock);
			sendto((SOCKET)p.Socket, p.Data.data(), (int)p.Data.size(), p.Flags, reinterpret_cast<const sockaddr*>(p.To), p.ToLen);
			EnterCriticalSection(&g_lock);
		}
	}

	void Queue(double dueMs, uintptr_t s, const char* buf, int len, int flags, const void* to, int tolen)
	{
		Pending p { dueMs, ++g_seq, s, flags, std::min(tolen, 32) };
		std::memcpy(p.To, to, (size_t)p.ToLen);
		p.Data.assign(buf, buf + len);
		g_queue.push(std::move(p));
		if (!g_threadStarted)
		{
			g_threadStarted = true;
			HANDLE h = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
			if (h)
			{
				SetThreadPriority(h, THREAD_PRIORITY_TIME_CRITICAL);
				CloseHandle(h);
			}
		}
		WakeConditionVariable(&g_wake);
	}
}

bool FaultInject::Enabled()
{
	Load();
	return g_enabled;
}

namespace { volatile LONG g_maxDatagram = 0; }

int FaultInject::MaxDatagram()
{
	return g_maxDatagram;
}

int FaultInject::SendTo(uintptr_t s, const char* buf, int len, int flags, const void* to, int tolen, uint16_t peerKey)
{
	for (LONG seen = g_maxDatagram; len > seen; seen = g_maxDatagram)
		InterlockedCompareExchange(&g_maxDatagram, len, seen);

	if (!Enabled())
		return sendto((SOCKET)s, buf, len, flags, reinterpret_cast<const sockaddr*>(to), tolen);

	EnterCriticalSection(&g_lock);
	const double now = NowMs();
	// Event times count from the first send once the game is running (frame 1), not from the
	// first send during loading, which comes at a different time on every PC.
	if (g_firstSendMs < 0.0 && Unsorted::CurrentFrame > 0)
		g_firstSendMs = now;
	const double t = g_firstSendMs < 0.0 ? -1.0 : now - g_firstSendMs;

	const auto rule = g_rules.find(peerKey);
	Spec spec = rule != g_rules.end() ? rule->second : g_default;
	bool outage = false;
	for (const auto& e : g_events)
	{
		if (t < e.StartMs || t >= e.EndMs || (e.Port >= 0 && e.Port != peerKey))
			continue;
		outage |= e.Outage;
		spec.DelayMs += e.ExtraDelayMs;
		if (e.LossPct >= 0.0)
			spec.LossPct = e.LossPct;
	}

	auto& peer = g_peers[peerKey];
	++peer.Sent;

	// Gilbert two-state loss: the mean stay in the bad state is `burst` datagrams and the share of
	// datagrams lost is about LossPct.
	bool drop = outage;
	if (!drop && spec.LossPct > 0.0)
	{
		const double p = std::min(0.99, spec.LossPct / 100.0);
		const double leave = 1.0 / spec.Burst;
		const double enter = std::min(1.0, p * leave / std::max(1e-6, 1.0 - p));
		if (peer.Bad)
			peer.Bad = g_unit(g_rng) >= leave;
		else
			peer.Bad = g_unit(g_rng) < enter;
		drop = peer.Bad;
	}
	if (drop)
	{
		++peer.Dropped;
		LeaveCriticalSection(&g_lock);
		return len;
	}

	const int copies = (spec.DupPct > 0.0 && g_unit(g_rng) * 100.0 < spec.DupPct) ? 2 : 1;
	if (copies == 2)
		++peer.Duplicated;

	for (int c = 0; c < copies; ++c)
	{
		double delay = spec.DelayMs;
		if (spec.JitterMs > 0.0)
			delay += (g_unit(g_rng) * 2.0 - 1.0) * spec.JitterMs;
		delay = std::max(0.0, delay);
		double due = now + delay;
		if (!g_reorder)
			due = std::max(due, peer.LastDueMs);
		peer.LastDueMs = due;

		if (due <= now && g_queue.empty() && c == 0)
		{
			LeaveCriticalSection(&g_lock);
			const int r = sendto((SOCKET)s, buf, len, flags, reinterpret_cast<const sockaddr*>(to), tolen);
			EnterCriticalSection(&g_lock);
			if (r < 0)
			{
				LeaveCriticalSection(&g_lock);
				return r;
			}
			continue;
		}
		++peer.Delayed;
		Queue(due, s, buf, len, flags, to, tolen);
	}
	LeaveCriticalSection(&g_lock);
	return len;
}

std::string FaultInject::Summary()
{
	if (!Enabled())
		return "{}";
	std::string out = "{";
	EnterCriticalSection(&g_lock);
	bool first = true;
	for (const auto& [port, p] : g_peers)
	{
		char buf[160];
		sprintf_s(buf, "%s\"%d\":[%u,%u,%u,%u]", first ? "" : ",", port, p.Sent, p.Dropped, p.Delayed, p.Duplicated);
		out += buf;
		first = false;
	}
	LeaveCriticalSection(&g_lock);
	return out + "}";
}
