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
#include <Misc/Telemetry.h>
#include <Utilities/Debug.h>

#include <HouseClass.h>
#include <Unsorted.h>
#include <IPXConnClass.h>
#include <IPXManagerClass.h>
#include <SessionClass.h>
#include <UDPInterfaceClass.h>
#include <Unsorted.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstring>
#include <cwchar>
#include <map>
#include <string>
#include <vector>

bool V5HostClocked::Enabled = false;
bool V5HostClocked::IsHost = false;
int V5HostClocked::HostPeer = -1;
int V5HostClocked::Players = 0;
int V5HostClocked::HostDelayMs = -1;
bool V5HostClocked::EqualDelay = false;
int V5HostClocked::AutoGainPercent = 25;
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

	// The crash takeover, at the end of this file.
	bool IsTakeoverMessage(const uint8_t* data, int len);
	void TakeoverReceive(int peer, const uint8_t* data, int len);
	// A datagram of the sequencer this player follows (or of one with a later term): whether it may
	// go to this player's client, as far as a takeover under way is concerned.
	bool TakeoverAllowsHostDatagram(uint32_t term);
	bool TakeoverAllowsOtherSequencer(uint32_t term);
	void ResetTakeover();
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

	ResetTakeover();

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
	if (!Enabled)
		return false;

	// Every datagram the engine reads is a chance to run the takeover's clock, even while the game
	// thread is in a dialog that only pumps the network.
	TakeoverTick();

	if (len < 5)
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

	// The players agreeing on a successor to a sequencer that went silent.
	if (IsTakeoverMessage(data, len))
	{
		TakeoverReceive(peer, data, len);
		return true;
	}

	// The host handing the sequencer to this player.
	// Only while this player's own game runs: a machine whose game has ended can't sequence.
	if (V5Host::IsHandoverPart(data, len))
	{
		// The players are taking over from that host already, without it.
		if (TakeoverInProgress())
			return true;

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
		if (term >= g_hostTerm && TakeoverAllowsHostDatagram(term))
		{
			g_hostTerm = term;
			V5Net::Deliver(data, len);
		}
	}
	else if (term > g_hostTerm && house >= 0 && V5::Active && TakeoverAllowsOtherSequencer(term))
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
		const bool lessDelay = lockMs - bestMean >= std::max(50.0, V5HostClocked::AutoGainPercent / 100.0 * lockMs) && bestMax <= lockMs + 20;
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

// ---------------------------------------------------------------- crash takeover

int V5HostClocked::TakeoverSilenceMs = 3000;
int V5HostClocked::TakeoverSoloSilenceMs = 10000;

namespace
{
	/**
	 *  The sequencer's machine has gone silent - a crash, a force-quit, its connection gone - with no
	 *  handover. The players left agree on a successor and on the takeover point T, the last frame any
	 *  of them knows closed. The successor gets every closed frame it lacks from whoever has it and
	 *  sequences from T, so nobody ever has to take back a frame it executed.
	 *
	 *  Detection: no DOWN for TakeoverSilenceMs, half that once another player says so. With nobody
	 *  else left to agree with, TakeoverSoloSilenceMs: alone, a player can't tell the host going from
	 *  its own connection going. A machine that notices stops taking frames (V5Net::TakeoverFreeze),
	 *  so what it reports stays true, and sends the others a REPORT every 200 ms: the frames it has,
	 *  its vote, and its commitment. A player that still hears the host answers a REPORT saying so,
	 *  and nobody takes over while one does: the host is there, the silence is the reporter's.
	 *
	 *  Election: a vote goes to the best player already proposing; with none, to the game master if it
	 *  is among those reporting, or else the lowest house reporting. Every machine sees the same reports,
	 *  so they vote alike. The one voted for proposes once a strict majority of the players left (the
	 *  electorate: the houses in the sequencer's last status, less the host's) vote for it, and it has
	 *  heard everyone or waited 1.5 s. A player commits to a proposal and follows that machine from
	 *  then on (a better proposer that turns up before the first DOWN can still win it over). The
	 *  proposer takes T as the highest frame any committed player has, fetches the frames it lacks, and
	 *  starts the sequencer from T (V5Host::StartFromTakeover) with each player's order count: the
	 *  orders the old host acknowledged but never closed into a frame are sent again and taken once.
	 *  The old host and any player that didn't take part get an EXIT in frame T+1, and the new
	 *  sequencer's clock waits until a majority has had a DOWN from it. A player that has had one never
	 *  changes its mind, so two successors can never both go on.
	 *
	 *  Fencing: the successor's term is well past the old one's, so the old host's datagrams are
	 *  dropped; the successor sends the houses left out a FENCE every second, and a machine named in
	 *  one ends its game rather than go on with a game the others have left.
	 *
	 *  A second failure: a proposer that goes before it starts stops reporting and the others vote again;
	 *  one that goes after the players committed is given up after 6 s; one that goes after it started
	 *  is a new takeover from it. Whatever happens, after 20 s the game ends as it did before.
	 *
	 *  Everything runs on the game thread: the stall loop, each frame, the desync panel's loop, and
	 *  every datagram the engine reads.
	 */

	constexpr uint8_t MsgTkReport = 0x40;   // what a player has, its vote, and whether it hears the host
	constexpr uint8_t MsgTkPropose = 0x41;  // the one voted for -> the players: follow me
	constexpr uint8_t MsgTkCommit = 0x42;   // a player -> the proposer: I follow you; what I have
	constexpr uint8_t MsgTkFetch = 0x43;    // the proposer -> a player: the closed frames in (after, through]
	constexpr uint8_t MsgTkFrames = 0x44;   // the answer
	constexpr uint8_t MsgTkFence = 0x45;    // the successor -> a house left out: the game went on without you

	constexpr uint8_t TkFlagElecting = 0x01;
	constexpr uint8_t TkFlagHostAlive = 0x02;
	constexpr uint8_t TkFlagCommitted = 0x04;
	constexpr uint8_t TkFlagProposing = 0x08;

	constexpr uint32_t TakeoverTermStep = 0x100; // past any term a handover could have offered meanwhile
	constexpr DWORD TkReportEveryMs = 200;
	constexpr DWORD TkResendMs = 150;
	constexpr DWORD TkAliveMs = 1500;        // a REPORT this recent counts its sender in
	constexpr DWORD TkHostHeardMs = 1000;    // a DOWN this recent: the host is there
	constexpr DWORD TkGatherMs = 1500;       // a proposer waits this long for everyone
	constexpr DWORD TkProposeMs = 1000;
	constexpr DWORD TkFetchTimeoutMs = 1500;
	constexpr DWORD TkCommitWaitMs = 6000;   // a proposer that doesn't start in this long is given up
	constexpr DWORD TkGiveUpMs = 20000;
	constexpr DWORD TkFenceEveryMs = 1000;
	constexpr DWORD TkListenGapMs = 1500;    // a game thread away this long hasn't been reading its socket
	constexpr int TkMaxDatagram = 960;
	constexpr int TkHeaderSize = 4 + 1 + 4 + 4 + 1; // magic, type, game id, the dead host's term, sender's house

	enum class TkState { Idle, Electing, Proposing, Fetching, Committed, Following };

	struct TkReport
	{
		DWORD At = 0;
		uint32_t DeadTerm = 0;
		uint8_t Flags = 0;
		int Vote = -1;
		V5Net::TakeoverPoint Point;
	};

	struct TkCommit
	{
		bool Have = false;
		V5Net::TakeoverPoint Point;
	};

	struct Takeover
	{
		TkState State = TkState::Idle;
		uint32_t DeadTerm = 0;
		int DeadHouse = -1;
		uint32_t NewTerm = 0;
		DWORD FirstDetectedAt = 0; // a second failure during a takeover keeps the first one's
		DWORD DetectedAt = 0;
		DWORD LastDownAt = 0;      // the dead host's last DOWN
		uint32_t Electorate = 0;   // the houses still playing (this one's included), less the dead host's
		V5Net::TakeoverPoint Mine;
		DWORD LastReportSent = 0;
		DWORD HostAliveAt = 0;     // a player said it still hears the host

		// A player: the proposer it follows, and since when.
		int CommittedTo = -1;
		DWORD CommittedAt = 0;
		uint32_t Participants = 0;
		int ClosedThrough = -1;    // T: the proposer's own; a player's guess from the reports

		// The proposer.
		DWORD ProposedAt = 0;
		DWORD LastProposeSent = 0;
		TkCommit Commits[MaxHouses];
		int FetchFrom = -1;
		int FetchedThrough = -1;
		DWORD FetchProgressAt = 0;
		DWORD LastFetchSent = 0;
		std::map<int, V5Net::Frame> Frames;
	};

	Takeover g_tk;
	TkReport g_reports[MaxHouses];
	DWORD g_replyAt[MaxHouses] = {};
	DWORD g_fenceReplyAt[MaxHouses] = {};

	// The successor: the houses it left out, told every second.
	uint32_t g_fenceMask = 0;
	uint32_t g_fenceTerm = 0;
	int g_fenceHost = -1;
	DWORD g_lastFenceSent = 0;
	bool g_fenced = false;

	uint32_t g_statusMask = 0;
	bool g_statusKnown = false;
	DWORD g_lastTkTick = 0;
	DWORD g_listeningSince = 0;

	struct PauseNote
	{
		bool Paused = false;
		uint8_t Id = 0;
		int Frame = -1;
		int Closed = -1;
		std::vector<std::pair<uint32_t, uint32_t>> Groups;
	};
	PauseNote g_pause;

	uint32_t Bit(int house) { return house >= 0 && house < MaxHouses ? 1u << house : 0; }
	int Count(uint32_t mask) { int n = 0; for (; mask; mask &= mask - 1) ++n; return n; }
	bool Recent(DWORD at, DWORD now, DWORD ms) { return at != 0 && now - at <= ms; }
	int Quorum() { return Count(g_tk.Electorate) / 2 + 1; }
	int GameFrame() { return (int)Unsorted::CurrentFrame; }

	void TkLog(const char* fmt, ...)
	{
		char buf[512];
		va_list args;
		va_start(args, fmt);
		vsnprintf(buf, sizeof(buf), fmt, args);
		va_end(args);
		Debug::Log("[V5] takeover: %s (frame %d)\n", buf, GameFrame());
	}

	void TkNote(const char* kind, const char* fmt, ...)
	{
		char buf[256];
		va_list args;
		va_start(args, fmt);
		vsnprintf(buf, sizeof(buf), fmt, args);
		va_end(args);
		Telemetry::Note(kind, buf);
	}

	std::string HouseName(int house)
	{
		if (house < 0 || house >= HouseClass::Array.Count)
			return {};
		char out[128] = {};
		WideCharToMultiByte(CP_UTF8, 0, HouseClass::Array[house]->UIName, -1, out, sizeof(out) - 1, nullptr, nullptr);
		return out;
	}

	struct TkOut
	{
		uint8_t Buf[1024];
		int Len = 0;

		TkOut(uint8_t type, uint32_t deadTerm)
		{
			U32(Magic);
			U8(type);
			U32(GameId());
			U32(deadTerm);
			U8((uint8_t)MyHouse());
		}
		bool Fits(int n) const { return Len + n <= TkMaxDatagram; }
		void U8(uint8_t v) { Buf[Len++] = v; }
		void U16(uint16_t v) { std::memcpy(Buf + Len, &v, 2); Len += 2; }
		void U32(uint32_t v) { std::memcpy(Buf + Len, &v, 4); Len += 4; }
		void Raw(const void* p, int n) { std::memcpy(Buf + Len, p, n); Len += n; }
	};

	struct TkIn
	{
		const uint8_t* P;
		int Len;
		int Pos = 0;
		bool Ok = true;

		bool Need(int n) { if (!Ok || Pos + n > Len) Ok = false; return Ok; }
		uint8_t U8() { return Need(1) ? P[Pos++] : 0; }
		uint16_t U16() { uint16_t v = 0; if (Need(2)) { std::memcpy(&v, P + Pos, 2); Pos += 2; } return v; }
		uint32_t U32() { uint32_t v = 0; if (Need(4)) { std::memcpy(&v, P + Pos, 4); Pos += 4; } return v; }
		const uint8_t* Bytes(int n) { if (!Need(n)) return nullptr; const uint8_t* r = P + Pos; Pos += n; return r; }
	};

	void PutPoint(TkOut& out, const V5Net::TakeoverPoint& p)
	{
		out.U32((uint32_t)p.ClosedThrough);
		out.U32(p.OwnClosed);
		out.U32((uint32_t)p.HistoryFrom);
	}

	V5Net::TakeoverPoint GetPoint(TkIn& in)
	{
		V5Net::TakeoverPoint p;
		p.ClosedThrough = (int)in.U32();
		p.OwnClosed = in.U32();
		p.HistoryFrom = (int)in.U32();
		return p;
	}

	void TkSend(int house, const TkOut& out)
	{
		const int peer = PeerOfHouse(house);
		if (peer >= 0)
			SendToPeer(peer, out.Buf, out.Len);
	}

	// ------------------------------------------------ who takes part

	// The houses still playing, as the sequencer last said, that this machine can reach; and itself.
	uint32_t ComputeElectorate(int deadHouse)
	{
		const int me = MyHouse();
		uint32_t mask = Bit(me);
		for (int h = 0; h < MaxHouses && h < HouseClass::Array.Count; ++h)
		{
			if (h != me && PeerOfHouse(h) >= 0 && (!g_statusKnown || (g_statusMask & Bit(h))))
				mask |= Bit(h);
		}
		return mask & ~Bit(deadHouse);
	}

	bool ReportCounts(int house, DWORD now)
	{
		const auto& r = g_reports[house];
		return (g_tk.Electorate & Bit(house)) && r.DeadTerm == g_tk.DeadTerm && (r.Flags & TkFlagElecting) && Recent(r.At, now, TkAliveMs);
	}

	// This player and those reporting.
	uint32_t AliveMask(DWORD now)
	{
		uint32_t mask = Bit(MyHouse());
		for (int h = 0; h < MaxHouses; ++h)
		{
			if (ReportCounts(h, now))
				mask |= Bit(h);
		}
		return mask;
	}

	// The game master if it's in mask, or else the lowest house.
	int Preferred(uint32_t mask)
	{
		const int master = SessionClass::Instance.MasterPlayerID();
		if (mask & Bit(master))
			return master;
		for (int h = 0; h < MaxHouses; ++h)
		{
			if (mask & Bit(h))
				return h;
		}
		return -1;
	}

	bool Better(int a, int b)
	{
		return a >= 0 && (b < 0 || Preferred(Bit(a) | Bit(b)) == a);
	}

	// The best player proposing, as the reports say (this one's own proposal not counted); -1 for none.
	int BestProposer(DWORD now)
	{
		int best = -1;
		for (int h = 0; h < MaxHouses; ++h)
		{
			if (h != MyHouse() && ReportCounts(h, now) && (g_reports[h].Flags & TkFlagProposing) && Better(h, best))
				best = h;
		}
		return best;
	}

	int MyVote(DWORD now)
	{
		switch (g_tk.State)
		{
		case TkState::Electing:
		{
			const int proposer = BestProposer(now);
			return proposer >= 0 ? proposer : Preferred(AliveMask(now));
		}
		case TkState::Committed:
		{
			// A better proposer than the one followed: this player would go over to it.
			const int proposer = BestProposer(now);
			return proposer >= 0 && proposer != g_tk.CommittedTo && Better(proposer, g_tk.CommittedTo) ? proposer : g_tk.CommittedTo;
		}
		case TkState::Following:
			return g_tk.CommittedTo;
		case TkState::Proposing:
		case TkState::Fetching:
			return MyHouse();
		default:
			return -1;
		}
	}

	bool Vetoed(DWORD now)
	{
		return Recent(g_tk.HostAliveAt, now, TkAliveMs);
	}

	bool HearsHost()
	{
		if (V5HostClocked::IsHost || V5HostClocked::HostPeer < 0)
			return false;
		const auto stats = V5Net::GetStats();
		return stats.LastDownAgeMs >= 0 && stats.LastDownAgeMs < (int)TkHostHeardMs;
	}

	// ------------------------------------------------ messages out

	TkOut Report(uint32_t deadTerm, int deadHouse, uint8_t flags, int vote, const V5Net::TakeoverPoint& point)
	{
		TkOut out(MsgTkReport, deadTerm);
		out.U8((uint8_t)deadHouse);
		out.U8(flags);
		out.U8((uint8_t)vote);
		out.U32(g_tk.NewTerm);
		PutPoint(out, point);
		return out;
	}

	TkOut MyReport(DWORD now)
	{
		uint8_t flags = TkFlagElecting;
		if (g_tk.State == TkState::Committed || g_tk.State == TkState::Following)
			flags |= TkFlagCommitted;
		if (g_tk.State == TkState::Proposing || g_tk.State == TkState::Fetching)
			flags |= TkFlagProposing;
		return Report(g_tk.DeadTerm, g_tk.DeadHouse, flags, MyVote(now), g_tk.Mine);
	}

	void SendReports(DWORD now)
	{
		g_tk.LastReportSent = now;
		const TkOut out = MyReport(now);
		for (int h = 0; h < MaxHouses; ++h)
		{
			if ((g_tk.Electorate & Bit(h)) && h != MyHouse())
				TkSend(h, out);
		}
	}

	void SendCommit(int house)
	{
		TkOut out(MsgTkCommit, g_tk.DeadTerm);
		out.U32(g_tk.NewTerm);
		PutPoint(out, g_tk.Mine);
		TkSend(house, out);
	}

	void SendProposes(DWORD now)
	{
		g_tk.LastProposeSent = now;
		TkOut out(MsgTkPropose, g_tk.DeadTerm);
		out.U32(g_tk.NewTerm);
		out.U32(g_tk.Participants);
		for (int h = 0; h < MaxHouses; ++h)
		{
			if ((g_tk.Participants & Bit(h)) && h != MyHouse() && !g_tk.Commits[h].Have)
				TkSend(h, out);
		}
	}

	void SendFetch(DWORD now)
	{
		g_tk.LastFetchSent = now;
		TkOut out(MsgTkFetch, g_tk.DeadTerm);
		out.U32((uint32_t)g_tk.FetchedThrough);
		out.U32((uint32_t)g_tk.ClosedThrough);
		TkSend(g_tk.FetchFrom, out);
	}

	void SendFence(int house)
	{
		TkOut out(MsgTkFence, 0);
		out.U32(g_fenceTerm);
		out.U8((uint8_t)g_fenceHost);
		out.U32(g_fenceMask);
		TkSend(house, out);
	}

	void SendFences(DWORD now)
	{
		if (!g_fenceMask || !V5Host::IsRunning() || V5Host::Term() != g_fenceTerm || now - g_lastFenceSent < TkFenceEveryMs)
			return;
		g_lastFenceSent = now;
		for (int h = 0; h < MaxHouses; ++h)
		{
			if (g_fenceMask & Bit(h))
				SendFence(h);
		}
	}

	// ------------------------------------------------ the states

	void Abort(const char* why)
	{
		TkLog("called off (%s)", why);
		TkNote("v5_takeover_abort", "%s frame %d", why, GameFrame());
		V5Net::TakeoverThaw();
		g_tk.State = TkState::Idle;
		g_tk.FirstDetectedAt = 0;
	}

	void BeginElection(DWORD now, int downAgeMs)
	{
		// A successor that went before the game went on: the same takeover, again.
		const bool again = g_tk.State == TkState::Following;
		const DWORD first = again && g_tk.FirstDetectedAt ? g_tk.FirstDetectedAt : now;

		g_tk = Takeover {};
		g_tk.State = TkState::Electing;
		g_tk.FirstDetectedAt = first;
		g_tk.DeadTerm = g_hostTerm;
		g_tk.DeadHouse = V5HostClocked::CurrentHostHouse();
		g_tk.NewTerm = g_hostTerm + TakeoverTermStep;
		g_tk.DetectedAt = now;
		g_tk.LastDownAt = now - (DWORD)downAgeMs;
		g_tk.Electorate = ComputeElectorate(g_tk.DeadHouse);
		g_tk.Mine = V5Net::TakeoverFreeze();

		TkLog("the host (house %d, term %u) has sent nothing for %d ms; players left %08X (%d needed), this one has frames "
			"through %d", g_tk.DeadHouse, g_tk.DeadTerm, downAgeMs, g_tk.Electorate, Quorum(), g_tk.Mine.ClosedThrough);
		TkNote("v5_takeover_detect", "frame %d host %d term %u silent %d ms closed %d players %08X quorum %d", GameFrame(),
			g_tk.DeadHouse, g_tk.DeadTerm, downAgeMs, g_tk.Mine.ClosedThrough, g_tk.Electorate, Quorum());
		SendReports(now);
	}

	void Detect(DWORD now)
	{
		if (V5HostClocked::TakeoverSilenceMs <= 0 || V5HostClocked::IsHost || V5HostClocked::HostPeer < 0
			|| V5Host::IsRunning() || g_fenced || V5Net::GetState() != V5Net::State::Running)
			return;

		// Runs for every datagram: the usual answer first.
		const auto stats = V5Net::GetStats();
		if (stats.LastDownAgeMs < V5HostClocked::TakeoverSilenceMs / 2)
			return;

		const uint32_t electorate = ComputeElectorate(V5HostClocked::CurrentHostHouse());
		int need = Count(electorate) >= 2 ? V5HostClocked::TakeoverSilenceMs
			: std::max(V5HostClocked::TakeoverSilenceMs, V5HostClocked::TakeoverSoloSilenceMs);

		// Another player says the host is silent: half as long here.
		for (int h = 0; h < MaxHouses; ++h)
		{
			const auto& r = g_reports[h];
			if ((electorate & Bit(h)) && r.DeadTerm == g_hostTerm && (r.Flags & TkFlagElecting) && Recent(r.At, now, TkAliveMs))
			{
				need /= 2;
				break;
			}
		}

		// The silence counts only while this machine has been reading its socket: after its own game
		// stood still, the host's DOWNs may be waiting in it.
		if (stats.LastDownAgeMs < need || now - g_listeningSince < (DWORD)std::min(need, 1500))
			return;

		BeginElection(now, stats.LastDownAgeMs);
	}

	void Propose(DWORD now, uint32_t supporters)
	{
		const int me = MyHouse();
		g_tk.State = TkState::Proposing;
		g_tk.Participants = supporters;
		g_tk.ProposedAt = now;
		for (auto& c : g_tk.Commits)
			c = {};
		g_tk.Commits[me].Have = true;
		g_tk.Commits[me].Point = g_tk.Mine;
		TkLog("house %d proposes to take over (term %u) with houses %08X", me, g_tk.NewTerm, supporters);
		// The report first: a player follows only a proposer it has a report from.
		SendReports(now);
		SendProposes(now);
	}

	void Withdraw(DWORD now, const char* why)
	{
		TkLog("house %d stops proposing: %s", MyHouse(), why);
		g_tk.State = TkState::Electing;
		g_tk.Participants = 0;
		g_tk.Frames.clear();
		g_tk.FetchFrom = -1;
		for (auto& c : g_tk.Commits)
			c = {};
		SendReports(now);
	}

	void TickElecting(DWORD now)
	{
		if (now - g_tk.LastReportSent >= TkReportEveryMs)
			SendReports(now);

		const int me = MyHouse();
		if (MyVote(now) != me || Vetoed(now))
			return;

		const uint32_t alive = AliveMask(now);
		uint32_t supporters = Bit(me);
		for (int h = 0; h < MaxHouses; ++h)
		{
			if ((alive & Bit(h)) && g_reports[h].Vote == me)
				supporters |= Bit(h);
		}
		if (Count(supporters) < Quorum())
			return;

		// Everyone has reported and votes for this one, or it has waited long enough for them.
		const bool heardAll = (alive & g_tk.Electorate) == g_tk.Electorate;
		if (now - g_tk.DetectedAt < TkGatherMs && (!heardAll || supporters != (alive & g_tk.Electorate)))
			return;

		Propose(now, supporters);
	}

	uint32_t NextCmdSeq(int house)
	{
		const auto& p = g_tk.Commits[house].Point;
		uint32_t closed = p.OwnClosed;
		for (auto& [frame, f] : g_tk.Frames)
		{
			if (frame <= p.ClosedThrough || frame > g_tk.ClosedThrough)
				continue;
			for (auto& blob : f.Blobs)
				closed += blob.House == house ? 1 : 0;
		}
		return closed + 1;
	}

	void StartSuccessor(DWORD now)
	{
		const int me = MyHouse();
		const uint32_t leaving = (g_tk.Electorate | Bit(g_tk.DeadHouse)) & ~g_tk.Participants;

		V5Host::TakeoverState state;
		state.Term = g_tk.NewTerm;
		state.ClosedThrough = g_tk.ClosedThrough;
		state.Fps = Game::Network::RequestedFPS;
		state.CurrentFps = g_tk.Mine.ServerFps;
		state.Quorum = Quorum();
		for (int h = 0; h < MaxHouses; ++h)
		{
			if (!((g_tk.Participants | leaving) & Bit(h)))
				continue;
			V5Host::TakeoverSlot slot;
			slot.House = h;
			slot.Name = HouseName(h);
			slot.Staying = (g_tk.Participants & Bit(h)) != 0;
			if (slot.Staying)
			{
				slot.ClosedThrough = g_tk.Commits[h].Point.ClosedThrough;
				slot.NextCmdSeq = NextCmdSeq(h);
			}
			state.Slots.push_back(std::move(slot));
		}
		for (auto& [frame, f] : g_tk.Frames)
		{
			if (frame > g_tk.ClosedThrough)
				continue;
			V5Host::TakeoverFrame out;
			out.Frame = frame;
			for (auto& blob : f.Blobs)
				out.Blobs.emplace_back(blob.House, blob.Data);
			state.Frames.push_back(std::move(out));
		}
		// Stopped for the desync panels, and nobody had a frame closed after that: it stays stopped.
		if (g_pause.Paused && g_tk.ClosedThrough <= g_pause.Closed)
		{
			state.Paused = true;
			state.PauseId = g_pause.Id;
			state.PauseFrame = g_pause.Frame;
			state.PauseGroups = g_pause.Groups;
		}

		if (!V5Host::StartFromTakeover(state, me, HostConfig(), HostSend))
		{
			Withdraw(now, "the sequencer didn't start");
			return;
		}

		g_hostTerm = g_tk.NewTerm;
		V5HostClocked::IsHost = true;
		V5HostClocked::HostPeer = -1;
		V5Net::RejoinAfterTakeover(LocalClientSend);
		g_tk.State = TkState::Following;
		g_tk.CommittedTo = me;

		g_statusMask = (g_statusKnown ? g_statusMask : ~0u) & ~leaving;
		g_statusKnown = true;
		g_fenceMask |= leaving;
		g_fenceTerm = g_tk.NewTerm;
		g_fenceHost = me;
		g_lastFenceSent = 0;

		V5HostClocked::DrainLog();
		TkLog("this machine sequences from frame %d (term %u): houses %08X stay, %08X leave; %lu ms after the host's last DOWN",
			g_tk.ClosedThrough, g_tk.NewTerm, g_tk.Participants, leaving, now - g_tk.LastDownAt);
		TkNote("v5_takeover_elect", "successor %d (this machine) term %u players %08X leaving %08X T %d frame %d", me,
			g_tk.NewTerm, g_tk.Participants, leaving, g_tk.ClosedThrough, GameFrame());

		// This player's desync panel decided while the old host sequenced.
		ApplyPendingResolve();
	}

	int FetchSource()
	{
		int best = -1;
		for (int h = 0; h < MaxHouses; ++h)
		{
			if (h == MyHouse() || !(g_tk.Participants & Bit(h)) || g_tk.Commits[h].Point.ClosedThrough <= g_tk.FetchedThrough)
				continue;
			if (best < 0 || g_tk.Commits[h].Point.ClosedThrough > g_tk.Commits[best].Point.ClosedThrough)
				best = h;
		}
		return best;
	}

	void Finalize(DWORD now, uint32_t committed)
	{
		const int me = MyHouse();
		uint32_t staying = committed | Bit(me);

		// This machine gives each player the frames it lacks, from its own history and what it fetches.
		for (int h = 0; h < MaxHouses; ++h)
		{
			if (h != me && (staying & Bit(h)) && g_tk.Commits[h].Point.ClosedThrough < g_tk.Mine.HistoryFrom)
			{
				TkLog("house %d is too far behind (frames through %d) to go on", h, g_tk.Commits[h].Point.ClosedThrough);
				staying &= ~Bit(h);
			}
		}
		if (Count(staying) < Quorum())
		{
			Withdraw(now, "too few players to go on with");
			return;
		}

		int t = -1, low = INT32_MAX;
		for (int h = 0; h < MaxHouses; ++h)
		{
			if (staying & Bit(h))
			{
				t = std::max(t, g_tk.Commits[h].Point.ClosedThrough);
				low = std::min(low, g_tk.Commits[h].Point.ClosedThrough);
			}
		}

		std::vector<V5Net::Frame> own;
		if (!V5Net::GetClosedFrames(low, g_tk.Mine.ClosedThrough, own))
		{
			Withdraw(now, "this machine no longer has the frames the others lack");
			return;
		}

		g_tk.Participants = staying;
		g_tk.ClosedThrough = t;
		g_tk.Frames.clear();
		for (auto& f : own)
			g_tk.Frames[f.Number] = std::move(f);
		g_tk.FetchedThrough = g_tk.Mine.ClosedThrough;
		TkLog("taking over at frame %d with houses %08X (this machine has frames through %d)", t, staying, g_tk.Mine.ClosedThrough);

		if (t <= g_tk.FetchedThrough)
		{
			StartSuccessor(now);
			return;
		}

		g_tk.State = TkState::Fetching;
		g_tk.FetchFrom = FetchSource();
		g_tk.FetchProgressAt = now;
		SendFetch(now);
	}

	void TickProposing(DWORD now)
	{
		const int me = MyHouse();
		uint32_t committed = 0;
		for (int h = 0; h < MaxHouses; ++h)
			committed |= g_tk.Commits[h].Have ? Bit(h) : 0;

		// A better proposer: the players go over to it.
		if (const int better = BestProposer(now); better >= 0 && Better(better, me))
		{
			Withdraw(now, "a better-placed player proposes too");
			return;
		}
		if (Vetoed(now) && committed == Bit(me))
		{
			Withdraw(now, "a player still hears the host");
			return;
		}

		// Players that turn up and vote for this one join.
		const uint32_t alive = AliveMask(now);
		for (int h = 0; h < MaxHouses; ++h)
		{
			if ((alive & Bit(h)) && g_reports[h].Vote == me && !(g_tk.Participants & Bit(h)))
			{
				g_tk.Participants |= Bit(h);
				g_tk.LastProposeSent = 0;
			}
		}

		if (now - g_tk.LastReportSent >= TkReportEveryMs)
			SendReports(now);
		if (now - g_tk.LastProposeSent >= TkResendMs)
			SendProposes(now);

		const DWORD since = now - g_tk.ProposedAt;
		committed &= g_tk.Participants | Bit(me);
		const bool all = (committed & g_tk.Participants) == g_tk.Participants;
		const bool everyone = (g_tk.Participants & g_tk.Electorate) == g_tk.Electorate;
		if (all && (everyone || since >= TkProposeMs))
			Finalize(now, committed);
		else if (since >= 2 * TkProposeMs && Count(committed) >= Quorum())
			Finalize(now, committed);
		else if (since >= 4 * TkProposeMs)
			Withdraw(now, "too few players committed");
	}

	void TickFetching(DWORD now)
	{
		if (now - g_tk.LastReportSent >= TkReportEveryMs)
			SendReports(now);

		if (const int better = BestProposer(now); better >= 0 && Better(better, MyHouse()))
		{
			Withdraw(now, "a better-placed player proposes too");
			return;
		}

		if (g_tk.FetchFrom < 0 || now - g_tk.FetchProgressAt >= TkFetchTimeoutMs)
		{
			// The player with the frames has gone too: T is what the others and this machine have.
			TkLog("house %d didn't send the frames after %d; going on without it", g_tk.FetchFrom, g_tk.FetchedThrough);
			g_tk.Participants &= ~Bit(g_tk.FetchFrom);
			if (Count(g_tk.Participants) < Quorum())
			{
				Withdraw(now, "too few players left");
				return;
			}
			int t = g_tk.FetchedThrough;
			for (int h = 0; h < MaxHouses; ++h)
			{
				if (g_tk.Participants & Bit(h))
					t = std::max(t, g_tk.Commits[h].Point.ClosedThrough);
			}
			g_tk.ClosedThrough = t;
			if (t <= g_tk.FetchedThrough)
			{
				StartSuccessor(now);
				return;
			}
			g_tk.FetchFrom = FetchSource();
			g_tk.FetchProgressAt = now;
			g_tk.LastFetchSent = 0;
		}

		if (now - g_tk.LastFetchSent >= TkResendMs)
			SendFetch(now);
	}

	void Commit(DWORD now, int house, uint32_t participants)
	{
		const int peer = PeerOfHouse(house);
		if (peer < 0)
			return;

		const bool switching = g_tk.State == TkState::Committed && g_tk.CommittedTo != house;
		g_tk.State = TkState::Committed;
		g_tk.CommittedTo = house;
		g_tk.CommittedAt = now;
		g_tk.Participants = participants;
		int t = g_tk.Mine.ClosedThrough;
		for (int h = 0; h < MaxHouses; ++h)
		{
			if ((participants & Bit(h)) && g_reports[h].DeadTerm == g_tk.DeadTerm && g_reports[h].At)
				t = std::max(t, g_reports[h].Point.ClosedThrough);
		}
		g_tk.ClosedThrough = t;

		g_hostTerm = g_tk.NewTerm;
		V5HostClocked::IsHost = false;
		V5HostClocked::HostPeer = peer;
		V5Net::RejoinAfterTakeover(ClientSend);
		SendCommit(house);
		SendReports(now);

		TkLog("following house %d's takeover%s (term %u, houses %08X, frames to about %d)", house, switching ? " instead" : "",
			g_tk.NewTerm, participants, t);
		TkNote("v5_takeover_elect", "successor %d term %u players %08X T~%d frame %d", house, g_tk.NewTerm, participants, t, GameFrame());
	}

	void TickCommitted(DWORD now)
	{
		if (now - g_tk.LastReportSent >= TkReportEveryMs)
			SendReports(now);

		if (now - g_tk.CommittedAt >= TkCommitWaitMs)
		{
			TkLog("house %d didn't start sequencing in %lu ms; choosing again", g_tk.CommittedTo, now - g_tk.CommittedAt);
			g_tk.State = TkState::Electing;
			g_tk.CommittedTo = -1;
			g_tk.Participants = 0;
			SendReports(now);
		}
	}

	void Lock(int house)
	{
		g_tk.State = TkState::Following;
		g_tk.CommittedTo = house;
		// Should this successor go too, the old host isn't one of the players left.
		g_statusMask = (g_statusKnown ? g_statusMask : ~0u) & ~Bit(g_tk.DeadHouse);
		g_statusKnown = true;
		TkLog("house %d sequences (term %u); this player follows it", house, g_hostTerm);
	}

	void TickFollowing(DWORD now)
	{
		// Frames close past T: the game goes on. Stopped for the desync panels, it goes on once they decide.
		if (V5Net::ClosedThrough() <= g_tk.ClosedThrough && !g_pause.Paused)
			return;

		TkLog("the game goes on from frame %d with house %d sequencing, %lu ms after the host's last DOWN", g_tk.ClosedThrough + 1,
			g_tk.CommittedTo, now - g_tk.LastDownAt);
		TkNote("v5_takeover_resume", "frame %d T %d successor %d freeze %lu ms takeover %lu ms%s", GameFrame(), g_tk.ClosedThrough,
			g_tk.CommittedTo, now - g_tk.LastDownAt, now - g_tk.FirstDetectedAt, g_pause.Paused ? " (desync pause)" : "");
		g_tk.State = TkState::Idle;
		g_tk.FirstDetectedAt = 0;
	}

	// ------------------------------------------------ messages in

	void OnReport(int from, uint32_t deadTerm, TkIn& in, DWORD now)
	{
		in.U8(); // the dead host's house
		const uint8_t flags = in.U8();
		const uint8_t vote = in.U8();
		in.U32(); // its successor's term
		const auto point = GetPoint(in);
		if (!in.Ok)
			return;

		auto& r = g_reports[from];
		r.At = now;
		r.DeadTerm = deadTerm;
		r.Flags = flags;
		r.Vote = vote == 0xFF ? -1 : vote;
		r.Point = point;

		const bool electing = g_tk.State != TkState::Idle && g_tk.State != TkState::Following;
		if (electing && deadTerm == g_tk.DeadTerm && (flags & TkFlagHostAlive))
		{
			if (!Recent(g_tk.HostAliveAt, now, TkAliveMs))
				TkLog("house %d still hears the host", from);
			g_tk.HostAliveAt = now;
		}

		if (g_tk.State == TkState::Proposing && (g_tk.Participants & Bit(from)) && (flags & TkFlagCommitted) && r.Vote != MyHouse())
		{
			TkLog("house %d follows house %d", from, r.Vote);
			g_tk.Participants &= ~Bit(from);
		}

		if (!(flags & TkFlagElecting))
			return;

		// It thinks the host this machine still hears well has gone: tell it.
		if (!electing && deadTerm == g_hostTerm && HearsHost() && now - g_replyAt[from] >= TkReportEveryMs)
		{
			g_replyAt[from] = now;
			TkSend(from, Report(deadTerm, V5HostClocked::CurrentHostHouse(), TkFlagHostAlive, -1, V5Net::TakeoverPoint {}));
		}

		// One left out of a takeover this machine sequences: the game has gone on without it.
		if (V5Host::IsRunning() && (g_fenceMask & Bit(from)) && deadTerm < V5Host::Term() && now - g_fenceReplyAt[from] >= 500)
		{
			g_fenceReplyAt[from] = now;
			SendFence(from);
		}
	}

	void OnPropose(int from, uint32_t deadTerm, TkIn& in, DWORD now)
	{
		const uint32_t newTerm = in.U32();
		const uint32_t participants = in.U32();
		if (!in.Ok)
			return;

		switch (g_tk.State)
		{
		case TkState::Idle:
			if (deadTerm == g_hostTerm && HearsHost() && now - g_replyAt[from] >= TkReportEveryMs)
			{
				g_replyAt[from] = now;
				TkSend(from, Report(deadTerm, V5HostClocked::CurrentHostHouse(), TkFlagHostAlive, -1, V5Net::TakeoverPoint {}));
			}
			return;

		case TkState::Following:
			if (deadTerm == g_tk.DeadTerm && from == g_tk.CommittedTo)
				SendCommit(from);
			return;

		default:
			break;
		}

		if (deadTerm != g_tk.DeadTerm || newTerm != g_tk.NewTerm)
			return;

		switch (g_tk.State)
		{
		case TkState::Committed:
			if (from == g_tk.CommittedTo)
			{
				g_tk.Participants = participants;
				SendCommit(from);
			}
			else if (from == MyVote(now) && (participants & Bit(MyHouse())) && Count(participants) >= Quorum())
			{
				// A better proposer, and no DOWN from the one followed yet.
				Commit(now, from, participants);
			}
			else
			{
				TkSend(from, MyReport(now));
			}
			return;

		case TkState::Electing:
			if (Vetoed(now))
				return;
			if (from != MyVote(now) || !(participants & Bit(MyHouse())) || Count(participants) < Quorum())
			{
				TkSend(from, MyReport(now));
				return;
			}
			Commit(now, from, participants);
			return;

		default:
			TkSend(from, MyReport(now));
			return;
		}
	}

	void OnCommit(int from, uint32_t deadTerm, TkIn& in)
	{
		const uint32_t newTerm = in.U32();
		const auto point = GetPoint(in);
		if (!in.Ok || g_tk.State != TkState::Proposing || deadTerm != g_tk.DeadTerm || newTerm != g_tk.NewTerm
			|| !(g_tk.Electorate & Bit(from)))
			return;

		if (!g_tk.Commits[from].Have)
			TkLog("house %d follows this machine (frames through %d, %u own orders closed)", from, point.ClosedThrough, point.OwnClosed);
		g_tk.Commits[from].Have = true;
		g_tk.Commits[from].Point = point;
		g_tk.Participants |= Bit(from);
	}

	void OnFetch(int peer, uint32_t deadTerm, TkIn& in)
	{
		const int after = (int)in.U32();
		const int through = std::min((int)in.U32(), V5Net::ClosedThrough());
		if (!in.Ok)
			return;

		TkOut out(MsgTkFrames, deadTerm);
		out.U32((uint32_t)after);
		const int coveredAt = out.Len;
		out.U32((uint32_t)after);
		const int countAt = out.Len;
		out.U16(0);

		int covered = after;
		uint16_t count = 0;
		std::vector<V5Net::Frame> frames;
		if (through > after && V5Net::GetClosedFrames(after, through, frames))
		{
			covered = through;
			for (auto& f : frames)
			{
				int size = 5;
				for (auto& blob : f.Blobs)
					size += 3 + (int)blob.Data.size();
				if (!out.Fits(size) || f.Blobs.size() > 255)
				{
					covered = f.Number - 1;
					break;
				}
				out.U32((uint32_t)f.Number);
				out.U8((uint8_t)f.Blobs.size());
				for (auto& blob : f.Blobs)
				{
					out.U8(blob.House);
					out.U16((uint16_t)blob.Data.size());
					out.Raw(blob.Data.data(), (int)blob.Data.size());
				}
				++count;
			}
		}
		std::memcpy(out.Buf + coveredAt, &covered, 4);
		std::memcpy(out.Buf + countAt, &count, 2);
		SendToPeer(peer, out.Buf, out.Len);
	}

	void OnFrames(int from, uint32_t deadTerm, TkIn& in, DWORD now)
	{
		if (g_tk.State != TkState::Fetching || from != g_tk.FetchFrom || deadTerm != g_tk.DeadTerm)
			return;

		const int after = (int)in.U32();
		const int covered = (int)in.U32();
		const int count = in.U16();
		if (!in.Ok || after > g_tk.FetchedThrough || covered <= g_tk.FetchedThrough)
			return;

		std::vector<V5Net::Frame> got;
		for (int i = 0; i < count && in.Ok; ++i)
		{
			V5Net::Frame f;
			f.Number = (int)in.U32();
			const int blobs = in.U8();
			for (int b = 0; b < blobs && in.Ok; ++b)
			{
				const uint8_t house = in.U8();
				const uint16_t len = in.U16();
				const uint8_t* data = in.Bytes(len);
				if (data)
					f.Blobs.push_back({ house, std::vector<uint8_t>(data, data + len) });
			}
			got.push_back(std::move(f));
		}
		if (!in.Ok)
			return;

		for (auto& f : got)
		{
			if (f.Number > g_tk.FetchedThrough && f.Number <= covered)
				g_tk.Frames[f.Number] = std::move(f);
		}
		g_tk.FetchedThrough = covered;
		g_tk.FetchProgressAt = now;

		if (g_tk.FetchedThrough >= g_tk.ClosedThrough)
			StartSuccessor(now);
		else
			SendFetch(now);
	}

	void OnFence(TkIn& in)
	{
		const uint32_t newTerm = in.U32();
		const int host = in.U8();
		const uint32_t mask = in.U32();
		if (!in.Ok || !(mask & Bit(MyHouse())) || g_fenced)
			return;

		const uint32_t current = V5Host::IsRunning() ? V5Host::Term() : g_hostTerm;
		if (newTerm <= current)
			return;

		g_fenced = true;
		TkLog("house %d took over (term %u, after %u) and this player's house has left the game", host, newTerm, current);
		TkNote("v5_takeover_fenced", "successor %d term %u ours %u frame %d", host, newTerm, current, GameFrame());
		if (V5Host::IsRunning())
			V5Host::Abandon();
		V5HostClocked::DrainLog();
	}

	bool IsTakeoverMessage(const uint8_t* data, int len)
	{
		return len >= TkHeaderSize && data[4] >= MsgTkReport && data[4] <= MsgTkFence;
	}

	void TakeoverReceive(int peer, const uint8_t* data, int len)
	{
		if (!V5::Active || MyHouse() < 0 || MyHouse() >= MaxHouses)
			return;

		TkIn in { data, len };
		in.U32();
		const uint8_t type = in.U8();
		in.U32();
		const uint32_t deadTerm = in.U32();
		const int from = in.U8();
		// Only for the house that plays on the connection it came on.
		if (!in.Ok || from >= MaxHouses || from == MyHouse() || HouseOfPeer(peer) != from)
			return;

		const DWORD now = GetTickCount();
		switch (type)
		{
		case MsgTkReport: OnReport(from, deadTerm, in, now); break;
		case MsgTkPropose: OnPropose(from, deadTerm, in, now); break;
		case MsgTkCommit: OnCommit(from, deadTerm, in); break;
		case MsgTkFetch: OnFetch(peer, deadTerm, in); break;
		case MsgTkFrames: OnFrames(from, deadTerm, in, now); break;
		case MsgTkFence: OnFence(in); break;
		default: break;
		}
	}

	bool TakeoverAllowsHostDatagram(uint32_t term)
	{
		switch (g_tk.State)
		{
		case TkState::Electing:
			// The host this player hadn't given up on yet, heard again: there is nothing to take over.
			if (term < g_tk.NewTerm)
			{
				Abort("heard the host again");
				return true;
			}
			// The proposer this player followed before choosing again has started after all.
			Lock(HouseOfPeer(V5HostClocked::HostPeer));
			return true;

		case TkState::Proposing:
		case TkState::Fetching:
			// Players follow this machine now; the old host can't have them back.
			return false;

		case TkState::Committed:
			if (term >= g_tk.NewTerm)
				Lock(g_tk.CommittedTo);
			return true;

		default:
			return true;
		}
	}

	bool TakeoverAllowsOtherSequencer(uint32_t term)
	{
		switch (g_tk.State)
		{
		case TkState::Electing:
		case TkState::Committed:
			// A later sequencer than any this player is choosing between: the host handed over after all,
			// or the others have already taken over. It's followed instead.
			TkLog("a sequencer with term %u turned up", term);
			Abort("another player sequences with a later term");
			return true;

		case TkState::Proposing:
		case TkState::Fetching:
			return false;

		default:
			return true;
		}
	}

	void ResetTakeover()
	{
		g_tk = Takeover {};
		for (auto& r : g_reports)
			r = {};
		std::fill(std::begin(g_replyAt), std::end(g_replyAt), 0);
		std::fill(std::begin(g_fenceReplyAt), std::end(g_fenceReplyAt), 0);
		g_fenceMask = 0;
		g_fenceTerm = 0;
		g_fenceHost = -1;
		g_lastFenceSent = 0;
		g_fenced = false;
		g_statusMask = 0;
		g_statusKnown = false;
		g_lastTkTick = 0;
		g_listeningSince = 0;
		g_pause = {};
	}
}

void V5HostClocked::TakeoverTick()
{
	if (!Enabled || !V5::Active)
		return;

	const int me = MyHouse();
	if (me < 0 || me >= MaxHouses)
		return;

	const DWORD now = GetTickCount();
	if (g_lastTkTick && now - g_lastTkTick < 5)
		return;
	if (!g_lastTkTick || now - g_lastTkTick > TkListenGapMs)
		g_listeningSince = now;
	g_lastTkTick = now;

	SendFences(now);

	switch (g_tk.State)
	{
	case TkState::Idle: Detect(now); break;
	case TkState::Electing: TickElecting(now); break;
	case TkState::Proposing: TickProposing(now); break;
	case TkState::Fetching: TickFetching(now); break;
	case TkState::Committed: TickCommitted(now); break;
	case TkState::Following:
		TickFollowing(now);
		// The successor went too, before the game went on.
		if (g_tk.State == TkState::Following)
			Detect(now);
		break;
	}
}

bool V5HostClocked::TakeoverInProgress()
{
	return Enabled && g_tk.State != TkState::Idle;
}

bool V5HostClocked::TakeoverExpired()
{
	return TakeoverInProgress() && g_tk.FirstDetectedAt && GetTickCount() - g_tk.FirstDetectedAt >= TkGiveUpMs;
}

bool V5HostClocked::Fenced()
{
	return Enabled && g_fenced;
}

void V5HostClocked::NoteStatus(uint32_t activeHouses)
{
	g_statusMask = activeHouses;
	g_statusKnown = true;
}

void V5HostClocked::NoteDesyncPause(bool paused, int pauseId, int frame, int closed, const int* houses, const unsigned int* crcs, int count)
{
	g_pause = {};
	if (!paused)
		return;

	g_pause.Paused = true;
	g_pause.Id = (uint8_t)pauseId;
	g_pause.Frame = frame;
	g_pause.Closed = closed;
	for (int i = 0; i < count; ++i)
	{
		auto it = std::find_if(g_pause.Groups.begin(), g_pause.Groups.end(), [&](const auto& g) { return g.first == crcs[i]; });
		if (it == g_pause.Groups.end())
			it = g_pause.Groups.insert(g_pause.Groups.end(), { crcs[i], 0u });
		it->second |= houses[i] >= 0 && houses[i] < 32 ? 1u << houses[i] : 0;
	}
}
