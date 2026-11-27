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

#include "V5HostClocked.h"
#include "V5Host.h"
#include "V5Net.h"
#include "V5.h"

#include <Spawner/NetHack.h>
#include <Spawner/Spawner.h>
#include <Spawner/FastRetransmit.h>
#include <Spawner/GlobalPacketExt.h>
#include <Ext/Event/Body.h>
#include <Utilities/Debug.h>

#include <HouseClass.h>
#include <Unsorted.h>
#include <IPXConnClass.h>
#include <IPXManagerClass.h>
#include <SessionClass.h>
#include <UDPInterfaceClass.h>
#include <Unsorted.h>

#include <atomic>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

bool V5HostClocked::Enabled = false;
bool V5HostClocked::IsHost = false;
int V5HostClocked::HostPeer = -1;
int V5HostClocked::Players = 0;
int V5HostClocked::HostDelayMs = -1;
bool V5HostClocked::EqualDelay = false;
volatile int V5HostClocked::EngineSocket = -1;
unsigned int V5HostClocked::Diverted = 0;
bool V5HostClocked::Auto = false;

namespace
{
	constexpr uint32_t Magic = 0x31354E43; // "CN51", V5Net's and V5Host's
	constexpr uint32_t BaseGameId = 0x484F5354; // "HOST": there is one game, the one being played

	// One more each time V5 starts again in the game (after a desync's save was loaded), the same on
	// every machine. Every V5 datagram carries the game id after its type, so one of an earlier
	// session that turns up late is told apart and dropped.
	uint32_t g_session = 0;
	uint32_t GameId() { return BaseGameId + g_session; }

	// V5 is being started again after a load: everyone is in the game already.
	bool g_restart = false;

	// The tunnel's buffer is 1024 bytes and the hardened build's header takes 8 of them.
	constexpr int MaxDatagram = 1000;

	// What the sequencer sends its clients ends with its term (V5Host::Term) and this tag, which
	// the client takes off before V5Net sees the datagram.
	constexpr uint16_t TermTag = 0x5435; // "5T"
	constexpr int TermTrailer = 6;

	// The highest term this player's client has followed.
	uint32_t g_hostTerm = 1;

	// A V5 datagram to a peer, through the game's connection to it, as NetHack::SendTo sends the
	// engine's - but on its own, with no bundling. Tunnel::SendTo builds everything on the stack,
	// so this is safe from the V5 threads.
	void SendToPeer(int peer, const uint8_t* data, int len)
	{
		const int socket = V5HostClocked::EngineSocket;
		if (peer < 0 || peer >= (int)std::size(ListAddress::Array) || socket == -1)
			return;

		const auto& player = ListAddress::Array[peer];
		sockaddr_in dest {};
		dest.sin_family = AF_INET;
		dest.sin_port = player.Port;
		dest.sin_addr.S_un.S_addr = player.Ip;

		Tunnel::SendTo(socket, reinterpret_cast<char*>(const_cast<uint8_t*>(data)), static_cast<size_t>(len), 0, &dest, sizeof(dest));
	}

	// This player's V5 client, on a machine that isn't the host.
	void ClientSend(const uint8_t* data, int len)
	{
		SendToPeer(V5HostClocked::HostPeer, data, len);
	}

	// The host's own V5 client.
	void LocalClientSend(const uint8_t* data, int len)
	{
		V5Host::Deliver(V5Host::LocalPeer, data, len);
	}

	// The host's sequencer.
	void HostSend(int peer, const uint8_t* data, int len)
	{
		if (peer == V5Host::LocalPeer)
		{
			V5Net::Deliver(data, len);
			return;
		}

		if (len < 5 || data[4] < 0x80 || len + TermTrailer > 1100)
		{
			SendToPeer(peer, data, len);
			return;
		}

		uint8_t buf[1100];
		std::memcpy(buf, data, len);
		const uint32_t term = V5Host::Term();
		std::memcpy(buf + len, &term, 4);
		std::memcpy(buf + len + 4, &TermTag, 2);
		SendToPeer(peer, buf, len + TermTrailer);
	}

	V5Host::Config HostConfig()
	{
		V5Host::Config host;
		host.GameId = GameId();
		host.ExpectedPlayers = V5HostClocked::Players;
		host.HostDelayMs = V5HostClocked::HostDelayMs;
		host.EqualDelay = V5HostClocked::EqualDelay;
		if (V5::SmoothSwitch)
			host.LocalFrame = [] { return (int)Unsorted::CurrentFrame; };
		host.MaxDatagram = MaxDatagram - TermTrailer;
		// A game switching mid-way has everyone in it already: those who don't answer soon are gone.
		host.StartBarrierSeconds = V5HostClocked::Auto || g_restart ? 20 : 120;
		return host;
	}

	int MyHouse()
	{
		return HouseClass::CurrentPlayer ? HouseClass::CurrentPlayer->ArrayIndex : -1;
	}

	// A house's index in the player addresses (ListAddress), by its player's name, as Configure
	// found the host; -1 for this player's own house or none.
	int PeerOfHouse(int house)
	{
		if (house < 0 || house >= HouseClass::Array.Count)
			return -1;

		const auto* pConfig = Spawner::GetConfig();
		const wchar_t* name = HouseClass::Array[house]->UIName;
		for (int i = 1; i < (int)std::size(pConfig->Players); ++i)
		{
			if (pConfig->Players[i].IsHuman && _wcsicmp(pConfig->Players[i].Name, name) == 0)
				return i - 1;
		}
		return -1;
	}

	// The house played on a player address (ListAddress index); -1 for none.
	int HouseOfPeer(int peer)
	{
		for (int house = 0; house < HouseClass::Array.Count; ++house)
		{
			if (PeerOfHouse(house) == peer)
				return house;
		}
		return -1;
	}

	void PumpWhileStopping()
	{
		reinterpret_cast<void(__fastcall*)()>(0x5D4D50)(); // Windows_Message_Handler
		Game::CallBack();
		V5HostClocked::DrainLog();
		Sleep(5);
	}
}

void V5HostClocked::Configure(const wchar_t* hostName, int hostDelayMs)
{
	const auto* pConfig = Spawner::GetConfig();
	Enabled = false;
	IsHost = false;
	HostPeer = -1;
	g_hostTerm = 1;
	Players = 0;
	HostDelayMs = hostDelayMs;

	if (!hostName || !hostName[0])
		return;

	for (int i = 0; i < (int)std::size(pConfig->Players); ++i)
	{
		const auto& player = pConfig->Players[i];
		if (!player.IsHuman)
			continue;

		++Players;
		if (_wcsicmp(player.Name, hostName) == 0)
		{
			if (i == 0)
				IsHost = true;
			else
				HostPeer = i - 1;
		}
	}

	Enabled = IsHost || HostPeer >= 0;
	if (Enabled)
	{
		Debug::Log("[V5] host-clocked game: %d players, the host is %ls (%s)\n", Players, hostName,
			IsHost ? "this player" : ("peer " + std::to_string(HostPeer)).c_str());
	}
	else
	{
		Debug::Log("[V5] host-clocked game asked for, but no player is called %ls\n", hostName);
	}
}

bool V5HostClocked::Start()
{
	if (!Enabled)
		return false;

	if (IsHost && !V5Host::Start(HostConfig(), HostSend))
		return false;

	V5Net::Config client;
	client.GameId = GameId();
	client.Send = IsHost ? LocalClientSend : ClientSend;
	client.MaxDatagram = MaxDatagram;
	return V5Net::Start(client);
}

void V5HostClocked::Stop()
{
	if (V5Host::IsRunning())
	{
		// The host is leaving a game the others are still in - it left, or its own game ended a few
		// frames before theirs. Hand the sequencer to one of them rather than leave them waiting.
		// The engine socket the handover goes out on is serviced meanwhile.
		const DWORD start = GetTickCount();

		// Games often end for everyone within a few frames; then there's nothing to hand over.
		while (V5Host::OthersStillPlaying() && GetTickCount() - start < 1500)
			PumpWhileStopping();

		if (V5Host::OthersStillPlaying())
		{
			const int successor = V5Host::BeginHandover();
			if (successor >= 0)
			{
				while (!V5Host::HandoverDone() && GetTickCount() - start < 10000)
					PumpWhileStopping();

				// The sequencer's own log says which house took it: the first choice may have been passed over.
				Debug::Log("[V5] %s (first offered to house %d) after %lums\n", V5Host::HandoverDone() ? "handed the sequencer over"
					: "couldn't hand the sequencer over", successor, GetTickCount() - start);
			}
			else
			{
				// Nobody to hand to: wait for the others' games to end, as long as they're heard.
				while (V5Host::OthersStillPlaying() && GetTickCount() - start < 15000)
					PumpWhileStopping();
			}
		}

		Debug::Log("[V5] the sequencer on this machine stops %lums after this player's game ended\n", GetTickCount() - start);
		V5Host::Stop();
	}
	DrainLog();
}

void V5HostClocked::StopForReload()
{
	// Every player stops at once, so there is nobody to hand the sequencer over to.
	if (V5Host::IsRunning())
	{
		Debug::Log("[V5] the sequencer on this machine stops for the load\n");
		V5Host::Stop();
	}
	DrainLog();

	// Whatever of this session is still on its way is for nobody now.
	++g_session;
}

int V5HostClocked::CurrentHostHouse()
{
	if (!Enabled)
		return -1;
	return IsHost ? MyHouse() : HouseOfPeer(HostPeer);
}

bool V5HostClocked::PrepareRestart(int hostHouse)
{
	if (!Enabled || hostHouse < 0)
		return false;

	const bool isHost = hostHouse == MyHouse();
	const int hostPeer = isHost ? -1 : PeerOfHouse(hostHouse);
	if (!isHost && hostPeer < 0)
	{
		Debug::Log("[V5] can't go host-clocked again: house %d isn't a player this machine knows\n", hostHouse);
		return false;
	}

	IsHost = isHost;
	HostPeer = hostPeer;
	g_hostTerm = 1;
	g_restart = true;
	// The sequencer waits for the players still connected now.
	Players = (int)IPXManagerClass::Instance.NumConnections + 1;
	Debug::Log("[V5] host-clocked again with house %d sequencing (%s), %d players, session %u\n", hostHouse,
		IsHost ? "this player" : ("peer " + std::to_string(HostPeer)).c_str(), Players, g_session);
	return true;
}

bool V5HostClocked::IsSequencer()
{
	return Enabled && V5Host::IsRunning();
}

namespace
{
	// This machine's panel decided while another machine sequenced. If the sequencer hands over to
	// this one with the clock still stopped (its player quit the panel), the decision is applied
	// here, or nobody would resolve the pause.
	enum class PendingResolve { None, Continue, Load };
	PendingResolve g_pendingResolve = PendingResolve::None;
	uint32_t g_pendingRemoved = 0;

	void ApplyPendingResolve()
	{
		if (g_pendingResolve == PendingResolve::None || !V5Host::IsRunning() || !V5Host::IsDesyncPaused())
			return;
		const auto what = g_pendingResolve;
		g_pendingResolve = PendingResolve::None;
		Debug::Log("[V5] applying this player's desync decision as the new sequencer\n");
		if (what == PendingResolve::Continue)
			V5Host::ResolveDesyncContinue(g_pendingRemoved);
		else
			V5Host::ResolveDesyncLoad();
	}
}

void V5HostClocked::ClearPendingResolve()
{
	g_pendingResolve = PendingResolve::None;
}

bool V5HostClocked::ResolveDesyncContinue(uint32_t removedHouses)
{
	if (!Enabled)
		return false;
	g_pendingResolve = PendingResolve::Continue;
	g_pendingRemoved = removedHouses;
	if (!V5Host::IsRunning())
		return false;
	g_pendingResolve = PendingResolve::None;
	const bool resolved = V5Host::ResolveDesyncContinue(removedHouses);
	DrainLog();
	return resolved;
}

bool V5HostClocked::ResolveDesyncLoad()
{
	if (!Enabled)
		return false;
	g_pendingResolve = PendingResolve::Load;
	if (!V5Host::IsRunning())
		return false;
	g_pendingResolve = PendingResolve::None;
	const bool resolved = V5Host::ResolveDesyncLoad();
	DrainLog();
	return resolved;
}

bool V5HostClocked::Divert(int peer, const char* datagram, int len)
{
	if (!Enabled || len < 5)
		return false;

	uint32_t magic;
	std::memcpy(&magic, datagram, sizeof(magic));
	if (magic != Magic)
		return false;

	const auto* data = reinterpret_cast<const uint8_t*>(datagram);

	// Every V5 message has the game id after its type. One of an earlier V5 session in this game (V5
	// was stopped for a desync's load and started again) is V5's, but for nobody now.
	uint32_t gameId = 0;
	if (len >= 9)
		std::memcpy(&gameId, data + 5, sizeof(gameId));
	if (gameId != GameId())
		return true;

	// The host handing the sequencer to this player.
	// Only while this player's own game runs: a machine whose game has ended can't sequence.
	if (V5Host::IsHandoverPart(data, len))
	{
		const uint32_t term = V5Host::HandoverPartTerm(data, len);

		// A sequencer here that a later handover replaces: it was given up on, but started anyway.
		if (V5Host::IsRunning() && !V5Host::IsHandingOver() && term > V5Host::Term())
			V5Host::Abandon();

		if (!V5Host::IsRunning())
		{
			// Only while this player's own game runs: a machine whose game has ended can't sequence.
			if (V5::Active && V5Host::ResumeFromHandover(peer, data, len, MyHouse(), HostConfig(), HostSend))
				OnNewHost(MyHouse(), V5Host::Term());
			return true;
		}
		// Otherwise a part sent again after this sequencer started from it: the sequencer acks it again.
	}

	// Clients' messages are for the sequencer, if this machine runs it.
	if (data[4] < 0x80)
	{
		if (V5Host::IsRunning())
			V5Host::Deliver(peer, data, len);
		return true;
	}

	// The sequencer's (0x80 on), for this player's client, from the sequencer with the highest term.
	uint16_t tag = 0;
	uint32_t term = 0;
	if (len >= 5 + TermTrailer)
	{
		std::memcpy(&tag, data + len - 2, 2);
		std::memcpy(&term, data + len - TermTrailer, 4);
	}
	if (tag != TermTag)
		return true;
	len -= TermTrailer;

	const int house = HouseOfPeer(peer);
	if (V5Host::IsRunning())
	{
		// This machine sequences; another that has taken over from it means it was given up on.
		if (V5Host::IsHandingOver() || term <= V5Host::Term() || house < 0)
			return true;

		Debug::Log("[V5] house %d sequences with a later term (%u, ours %u); this machine stops\n",
			house, term, V5Host::Term());
		V5Host::Abandon();
		OnNewHost(house, term);
		V5Net::Deliver(data, len);
	}
	else if (peer == HostPeer)
	{
		if (term >= g_hostTerm)
		{
			g_hostTerm = term;
			V5Net::Deliver(data, len);
		}
	}
	else if (term > g_hostTerm && house >= 0 && V5::Active)
	{
		// The host has handed over, and this is the new one: its frames arrived before (or instead of)
		// the old host's word.
		Debug::Log("[V5] house %d (peer %d) sequences with term %u, after %u\n", house, peer, term, g_hostTerm);
		OnNewHost(house, term);
		V5Net::Deliver(data, len);
	}

	return true;
}

void V5HostClocked::OnNewHost(int house, uint32_t term)
{
	// Word of a handover that a later one has overtaken.
	if (term < g_hostTerm)
		return;
	g_hostTerm = term;

	if (house == MyHouse())
	{
		if (!IsHost)
		{
			Debug::Log("[V5] this player is the host now\n");
			IsHost = true;
			HostPeer = -1;
			V5Net::Rejoin(LocalClientSend);
		}
		ApplyPendingResolve();
		return;
	}

	const int peer = PeerOfHouse(house);
	if (peer >= 0 && (IsHost || peer != HostPeer))
	{
		Debug::Log("[V5] the host is house %d (peer %d) now\n", house, peer);
		IsHost = false;
		HostPeer = peer;
		V5Net::Rejoin(ClientSend);
	}
}

void V5HostClocked::NoteHouses()
{
	int houses[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };
	for (const auto pHouse : HouseClass::Array)
	{
		const int peer = PeerOfHouse(pHouse->ArrayIndex);
		if (peer >= 0 && peer < 8)
			houses[peer] = pHouse->ArrayIndex;
	}
	V5Host::SetPeerHouses(houses);
}

void V5HostClocked::DrainLog()
{
	std::string line;
	while (V5Host::PopLogLine(line))
		Debug::Log("%s\n", line.c_str());
}

// ---------------------------------------------------------------- automatic

namespace
{
	constexpr int MaxHouses = 8;
	constexpr int ReportEvery = 300;   // frames between round trip reports
	constexpr int DecideFrom = 900;    // the first frame the game master may decide on
	constexpr double FrameMs = 1000.0 / 60;

	// Round trips as reported: g_rtt[a][b] is a's measure of the trip to b, in ms; -1 unknown.
	int g_rtt[MaxHouses][MaxHouses];
	int g_rttVar[MaxHouses][MaxHouses];
	bool g_reported[MaxHouses] = {};
	bool g_switchSent = false;
	bool g_switchSeen = false;
	int g_lastReport = -ReportEvery;
	int g_lastDecide = -1;
	DWORD g_lastDecideMs = 0;
	int g_slowWindows = 0;

	void BroadcastGlobal(ExtGlobalPacketType& packet)
	{
		auto& players = NodeNameType::Array;
		for (int i = 1; i < players.Count; i++)
		{
			if (NodeNameType* node = players[i])
			{
				IPXManagerClass::Instance.Send_Global_Message(&packet, sizeof(packet), 0,
					reinterpret_cast<IPXAddressClass*>(&node->Address), 0, 0);
			}
		}
		IPXManagerClass::Instance.Service();
	}

	// This player's round trips to the others, as FastRetransmit measures them on each connection.
	void Report()
	{
		const int me = MyHouse();
		if (me < 0 || me >= MaxHouses)
			return;

		ExtGlobalPacketType packet {};
		packet.Command = EXT_NET_V5_LINKS;
		packet.Links.FromID = (char)me;

		auto& ipx = IPXManagerClass::Instance;
		int count = 0;
		for (int i = 0; i < (int)ipx.NumConnections && count < 8; ++i)
		{
			FastRetransmit::PeerStats stats;
			const auto* connection = ipx.Connection[i];
			if (!connection || connection->ID < 0 || connection->ID >= MaxHouses || !FastRetransmit::GetStats(connection, stats)
				|| stats.Provisional)
				continue;

			auto& entry = packet.Links.Entries[count++];
			entry.HouseID = (char)connection->ID;
			entry.RttMs = (uint16_t)std::min(65535.0, stats.Srtt * FrameMs);
			entry.VarMs = (uint16_t)std::min(65535.0, stats.RttVar * FrameMs);
			g_rtt[me][connection->ID] = entry.RttMs;
			g_rttVar[me][connection->ID] = entry.VarMs;
		}
		packet.Links.Count = (char)count;
		g_reported[me] = count > 0;
		BroadcastGlobal(packet);
	}

	int Rtt(int a, int b)
	{
		const int ab = g_rtt[a][b], ba = g_rtt[b][a];
		return ab < 0 ? ba : ba < 0 ? ab : std::max(ab, ba);
	}

	// The game master: whether the game would be better host-clocked, and with whom sequencing.
	void Decide()
	{
		const int frame = Unsorted::CurrentFrame;
		const DWORD now = GetTickCount();

		// How far the lockstep fell behind real time since the last look: a lossy or laggy player
		// makes everyone wait.
		double slow = 0;
		if (g_lastDecide >= 0 && frame > g_lastDecide)
			slow = (now - g_lastDecideMs) / ((frame - g_lastDecide) * FrameMs) - 1;
		g_lastDecide = frame;
		g_lastDecideMs = now;
		g_slowWindows = slow > 0.10 ? g_slowWindows + 1 : 0;

		// The players still in the game: this one, and those it has a connection to.
		auto& ipx = IPXManagerClass::Instance;
		bool connected[MaxHouses] = {};
		for (int i = 0; i < (int)ipx.NumConnections; ++i)
		{
			if (ipx.Connection[i] && ipx.Connection[i]->ID >= 0 && ipx.Connection[i]->ID < MaxHouses)
				connected[ipx.Connection[i]->ID] = true;
		}
		if (MyHouse() >= 0 && MyHouse() < MaxHouses)
			connected[MyHouse()] = true;

		std::vector<int> houses;
		int present = 0;
		for (int h = 0; h < MaxHouses; ++h)
		{
			present += connected[h] ? 1 : 0;
			if (g_reported[h] && connected[h])
				houses.push_back(h);
		}
		if ((int)houses.size() < present || houses.size() < 2)
			return;

		// Everyone's input delay in the lockstep is MaxAhead frames.
		const double lockMs = Game::Network::MaxAhead * FrameMs;

		int best = -1;
		double bestMean = 0, bestMax = 0;
		for (int h : houses)
		{
			double sum = 0, worst = 0, nearest = -1;
			bool known = true;
			for (int i : houses)
			{
				if (i == h)
					continue;
				const int rtt = Rtt(i, h);
				if (rtt < 0)
				{
					known = false;
					break;
				}
				const double d = rtt + 2 * FrameMs;
				sum += d;
				worst = std::max(worst, d);
				nearest = nearest < 0 ? rtt : std::min(nearest, (double)rtt);
			}
			if (!known)
				continue;

			// The host's own orders wait as long as the best-placed other player's.
			const double own = nearest + 2 * FrameMs;
			sum += own;
			worst = std::max(worst, own);
			const double mean = sum / houses.size();
			if (best < 0 || mean < bestMean - 1 || (mean <= bestMean + 1 && worst < bestMax))
			{
				best = h;
				bestMean = mean;
				bestMax = worst;
			}
		}

		if (best < 0)
			return;

		// TODO: first guesses, tested only with one far player (150 ms). Tune with more link mixes:
		// the 50 ms / 25% gain, the 20 and 50 ms allowed for the worst player, and the 10% slow
		// over two windows.
		const bool lessDelay = lockMs - bestMean >= std::max(50.0, 0.25 * lockMs) && bestMax <= lockMs + 20;
		const bool lessWaiting = g_slowWindows >= 2 && bestMax <= lockMs + 50;

		Debug::Log("[V5] frame %d: lockstep %0.f ms delay, running %.0f%% slow; host-clocked with house %d: mean %.0f ms, "
			"worst %.0f ms -> %s\n", frame, lockMs, slow * 100, best, bestMean, bestMax,
			lessDelay ? "switch (less delay)" : lessWaiting ? "switch (less waiting)" : "stay");

		if (!lessDelay && !lessWaiting)
			return;

		// The decision executes MaxAhead frames from the next send; the switch comes well after that,
		// so every player knows of it before it has to hold any orders back.
		const int start = frame + 3 * Game::Network::MaxAhead + 2 * Game::Network::FrameSendRate + 60;

		EventExt event {};
		event.Type = EventTypeExt::HostClockedSwitch;
		event.HouseIndex = (char)MyHouse();
		event.Frame = frame;
		event.HostClockedSwitch.StartFrame = start;
		event.HostClockedSwitch.HostHouse = (uint8_t)best;
		if (event.AddEvent())
		{
			g_switchSent = true;
			Debug::Log("[V5] the game goes host-clocked at frame %d with house %d sequencing\n", start, best);
		}
	}
}

void V5HostClocked::ConfigureAuto()
{
	const auto* pConfig = Spawner::GetConfig();
	Enabled = true;
	Auto = true;
	IsHost = false;
	HostPeer = -1;
	g_hostTerm = 1;
	Players = 0;
	for (const auto& player : pConfig->Players)
		Players += player.IsHuman ? 1 : 0;

	std::memset(g_rtt, -1, sizeof(g_rtt));
	std::memset(g_rttVar, -1, sizeof(g_rttVar));
	Debug::Log("[V5] automatic host-clocking: %d players start in the lockstep\n", Players);
}

void V5HostClocked::Tick()
{
	if (!Auto || !SessionClass::IsMultiplayer())
		return;

	const int frame = Unsorted::CurrentFrame;
	if (frame - g_lastReport < ReportEvery)
		return;
	g_lastReport = frame;

	Report();

	if (!g_switchSent && !g_switchSeen && frame >= DecideFrom && MyHouse() == SessionClass::Instance.MasterPlayerID())
		Decide();
}

bool V5HostClocked::HandleGlobalPacket(const ExtGlobalPacketType* packet)
{
	if (!packet || packet->Command != EXT_NET_V5_LINKS)
		return false;

	const auto& links = packet->Links;
	const int from = links.FromID;
	if (from < 0 || from >= MaxHouses)
		return true;

	for (int i = 0; i < links.Count && i < 8; ++i)
	{
		const int to = links.Entries[i].HouseID;
		if (to >= 0 && to < MaxHouses)
		{
			g_rtt[from][to] = links.Entries[i].RttMs;
			g_rttVar[from][to] = links.Entries[i].VarMs;
		}
	}
	g_reported[from] = links.Count > 0;
	return true;
}

void V5HostClocked::OnSwitchEvent(int startFrame, int hostHouse)
{
	if (!Auto || g_switchSeen)
		return;
	g_switchSeen = true;

	IsHost = hostHouse == MyHouse();
	HostPeer = IsHost ? -1 : PeerOfHouse(hostHouse);
	if (!IsHost && HostPeer < 0)
	{
		Debug::Log("[V5] can't switch to host-clocked: house %d isn't a player this machine knows\n", hostHouse);
		return;
	}

	const std::string who = IsHost ? "this player" : "peer " + std::to_string(HostPeer);
	Debug::Log("[V5] the game goes host-clocked at frame %d, house %d sequencing (%s)\n", startFrame, hostHouse, who.c_str());
	// The sequencer waits for the players still connected now, not all who started.
	Players = (int)IPXManagerClass::Instance.NumConnections + 1;
	V5::StartFrame = startFrame;
	V5::Init();
}

int V5HostClocked::RttMs(int house)
{
	const int me = MyHouse();
	if (me < 0 || me >= MaxHouses || house < 0 || house >= MaxHouses || house == me)
		return house == me ? 0 : -1;
	return Rtt(me, house);
}

int V5HostClocked::MaxRttMs()
{
	int worst = -1;
	for (int h = 0; h < MaxHouses; ++h)
	{
		if (h != MyHouse())
			worst = std::max(worst, RttMs(h));
	}
	return worst;
}
