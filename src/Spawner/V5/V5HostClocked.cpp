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

#include <Spawner/Limits.h>
#include "V5HostClocked.h"
#include "V5Host.h"
#include "V5Net.h"
#include "V5.h"

#include <Spawner/NetHack.h>
#include <Spawner/Spawner.h>
#include <Spawner/FastRetransmit.h>
#include <Spawner/PacketBundling.h>
#include <Spawner/PacketRedundancy.h>
#include <Spawner/GlobalPacketExt.h>
#include "V5Relay.h"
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
bool V5HostClocked::EqualDelay = true;
int V5HostClocked::EqualDelayPercent = 50;
int V5HostClocked::AutoGainPercent = 15;
bool V5HostClocked::PauseWhenUnheard = true;
bool V5HostClocked::MoveHost = true;
bool V5HostClocked::SequencerReads = true;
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

	// Moving the sequencer away from this machine (MoveHost): its player plays on as a client of the
	// new host, and the frozen sequencer here stops once everyone has been told.
	bool g_movingAway = false;
	DWORD g_moveStartMs = 0;
	DWORD g_lastMoveMs = 0;   // when the sequencer last came here or left (no move within a minute of it)
	double g_hostBest = -1;   // this machine's best score as the host since the sequencer came here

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
			// Moving away: this player's client follows the new host already.
			if (!(g_movingAway && !V5HostClocked::IsHost))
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
		host.BigGame = Spawner::GetConfig()->HumanPlayers > 8;
		host.HostDelayMs = V5HostClocked::HostDelayMs;
		host.EqualDelay = V5HostClocked::EqualDelay;
		host.EqualDelayPercent = V5HostClocked::EqualDelayPercent;
		host.PauseWhenUnheard = V5HostClocked::PauseWhenUnheard;
		if (V5::SmoothSwitch)
			host.LocalFrame = [] { return (int)Unsorted::CurrentFrame; };
		host.MaxDatagram = MaxDatagram - TermTrailer;
		// A game switching mid-way has everyone in it already: those who don't answer soon are gone.
		host.StartBarrierSeconds = V5HostClocked::Auto || g_restart ? 20 : 120;
		if (V5HostClocked::SequencerReads)
			host.PollInput = V5Relay::PollForSequencer;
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
		Game::WindowsMessageHandler();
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
	// A sequencer datagram from the host being taken over from: false to drop it.
	bool TakeoverFromOldHost(int house, uint32_t term, const uint8_t* data, int len);
	bool TakeoverAcceptsHandoverFrom(int peer);
	void TakeoverHandoverResumed();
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

void V5HostClocked::StopAfterCrash()
{
	if (!V5Host::IsRunning())
	{
		DrainLog();
		return;
	}

	const DWORD start = GetTickCount();
	const int successor = V5Host::BeginHandover(true);
	if (successor >= 0)
	{
		while (!V5Host::HandoverDone() && GetTickCount() - start < 3000)
		{
			// The successor's ack comes in on the engine's socket: read it dry, through the receive
			// hook that takes V5's datagrams out; the engine's own are dropped, as nothing will read them.
			const int socket = EngineSocket;
			if (socket != -1)
			{
				for (int i = 0; i < 64; ++i)
				{
					char buf[2048];
					sockaddr_in from {};
					int fromLen = sizeof(from);
					if (V5Relay::RecvFrom(socket, buf, sizeof(buf), 0, &from, &fromLen) == -1)
						break;
				}
			}
			DrainLog();
			Sleep(5);
		}
		Debug::Log("[V5] crashed: %s (first offered to house %d) after %lums\n", V5Host::HandoverDone()
			? "handed the sequencer over" : "couldn't hand the sequencer over", successor, GetTickCount() - start);
	}

	V5Host::Stop();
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
	Players = (int)IPXManagerClass::Instance().NumConnections + 1;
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
		// The players are taking over from that host already, without it - unless it is the successor
		// this player follows, handing over in its turn.
		if (TakeoverInProgress() && !TakeoverAcceptsHandoverFrom(peer))
			return true;

		const uint32_t term = V5Host::HandoverPartTerm(data, len);

		// A sequencer here that a later handover replaces: it was given up on, but started anyway.
		if (V5Host::IsRunning() && !V5Host::IsHandingOver() && term > V5Host::Term())
			V5Host::Abandon();

		if (!V5Host::IsRunning())
		{
			// Only while this player's own game runs: a machine whose game has ended can't sequence.
			if (V5::Active && V5Host::ResumeFromHandover(peer, data, len, MyHouse(), HostConfig(), HostSend))
			{
				TakeoverHandoverResumed();
				OnNewHost(MyHouse(), V5Host::Term());
			}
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

	// The host the players are taking over from, heard again: dropped, or the takeover is called off
	// and it is followed again.
	if (!TakeoverFromOldHost(house, term, data, len))
		return true;

	if (V5Host::IsRunning() && !(g_movingAway && !IsHost))
	{
		// Moving the sequencer away: the new host's frames, before (or instead of) word of it.
		if (g_movingAway && V5Host::IsHandingOver() && term > V5Host::Term() && house >= 0)
		{
			OnNewHost(house, term);
			V5Net::Deliver(data, len);
			return true;
		}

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

bool V5HostClocked::ForSequencer(const char* datagram, int len)
{
	if (!Enabled || len < 9 || !V5Host::IsRunning())
		return false;

	const auto* data = reinterpret_cast<const uint8_t*>(datagram);
	uint32_t magic, gameId;
	std::memcpy(&magic, data, sizeof(magic));
	std::memcpy(&gameId, data + 5, sizeof(gameId));
	if (magic != Magic || data[4] >= 0x80 || gameId != GameId())
		return false;

	// As Divert takes them: the takeover's and a handover's own go there.
	return !IsTakeoverMessage(data, len) && !V5Host::IsHandoverPart(data, len);
}

void V5HostClocked::OnNewHost(int house, uint32_t term)
{
	// Word of a handover that a later one has overtaken.
	if (term < g_hostTerm)
		return;
	g_hostTerm = term;

	if (house == MyHouse())
	{
		g_lastMoveMs = GetTickCount();
		g_hostBest = -1;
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
	// A player that has already left the lockstep game (quit: the engine dropped its connection) isn't
	// expected at the switch. Without this it was taken for one that never joined, and everyone was told
	// "house N did not join in time". A defeated player still watching keeps its connection.
	auto stillConnected = [](int house)
	{
		auto& ipx = IPXManagerClass::Instance();
		for (int i = 0; i < (int)ipx.NumConnections; ++i)
		{
			if (ipx.Connection(i) && ipx.Connection(i)->ID == house)
				return true;
		}
		return false;
	};

	int houses[Limits::MaxPeers];
	std::fill(std::begin(houses), std::end(houses), -1);
	for (const auto pHouse : HouseClass::Array)
	{
		const int peer = PeerOfHouse(pHouse->ArrayIndex);
		if (peer < 0 || peer >= Limits::MaxPeers)
			continue;
		if (pHouse != HouseClass::CurrentPlayer && !stillConnected(pHouse->ArrayIndex))
		{
			Debug::Log("[V5] house %d (peer %d) has left the game: not expected at the switch\n", pHouse->ArrayIndex, peer);
			continue;
		}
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
	constexpr int MaxHouses = Limits::MaxHouses;
	constexpr int ReportEvery = 300;   // frames between round trip reports
	constexpr int DecideFrom = 900;    // the first frame the game master may decide on
	constexpr double FrameMs = 1000.0 / 60;

	// Round trips as reported: g_rtt[a][b] is a's measure of the trip to b, in ms; -1 unknown.
	int g_rtt[MaxHouses][MaxHouses];
	int g_rttVar[MaxHouses][MaxHouses];
	int g_loss[MaxHouses][MaxHouses];     // a's measure of what it loses from b, per mille; -1 unknown
	int g_lossBase[MaxHouses][2];         // this player's counts at its last report: received, missed

	// After the switch the engine's acked packets stop, and with them the round trips above: the
	// players ping each other (EXT_NET_V5_PING) and report those, into a matrix of their own.
	constexpr DWORD PingEveryMs = 1000;
	constexpr int PingLossWindow = 20;    // pings counted for loss, all sent at least 2 s before a report
	// The median of the last PingWindow round trips and their median deviation: a short spike leaves
	// both alone (move27: averages carried a 10 s +300 ms spike into 3 reports in a row, and a move).
	constexpr int PingWindow = 15;
	struct PingStats
	{
		int Rtts[PingWindow] = {};
		int Samples = 0;
		uint64_t Answered = 0;            // bit seq % 64: that ping was answered

		void Add(int rtt) { Rtts[Samples++ % PingWindow] = rtt; }

		void Get(int& rtt, int& var) const
		{
			const int n = std::min(Samples, PingWindow);
			int v[PingWindow];
			std::copy(Rtts, Rtts + n, v);
			std::nth_element(v, v + n / 2, v + n);
			rtt = v[n / 2];
			for (int i = 0; i < n; ++i)
				v[i] = std::abs(Rtts[i] - rtt);
			std::nth_element(v, v + n / 2, v + n);
			var = v[n / 2];
		}
	};
	PingStats g_ping[MaxHouses];
	uint32_t g_pingSeq = 0;
	DWORD g_lastPingMs = 0;
	int g_pRtt[MaxHouses][MaxHouses];
	int g_pVar[MaxHouses][MaxHouses];
	int g_pLoss[MaxHouses][MaxHouses];
	bool g_pReported[MaxHouses] = {};
	DWORD g_switchSeenMs = 0;
	int g_moveHouse = -1, g_moveStreak = 0, g_moves = 0;
	constexpr int MoveAfterReports = 5;   // the same better host in this many reports in a row (~25 s)
	// The host's own line has got worse since the sequencer came here (not just someone better placed):
	// sooner, and sooner after a move (play41: a host whose line went +250 ms 25 s after it took over
	// held everyone at 420 ms for the rest of that minute).
	// ~20 s. Each player's report carries a median up to 5 s old, so a 10 s spike shows in 3 reports
	// in a row (real43: 3 moved the host for one).
	constexpr int MoveAfterReportsWorse = 4;
	constexpr DWORD MoveGapMs = 60000, MoveGapWorseMs = 20000;
	constexpr int MaxMoves = 3;           // moves of the sequencer away from one machine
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
				IPXManagerClass::Instance().Send_Global_Message(&packet, sizeof(packet), 0,
					reinterpret_cast<IPXAddressClass*>(&node->Address), 0, 0);
			}
		}
		IPXManagerClass::Instance().Service();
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

		auto& ipx = IPXManagerClass::Instance();
		int count = 0;
		for (int i = 0; i < (int)ipx.NumConnections && count < Limits::MaxPeers; ++i)
		{
			FastRetransmit::PeerStats stats;
			const auto* connection = ipx.Connection(i);
			if (!connection || connection->ID < 0 || connection->ID >= MaxHouses || !FastRetransmit::GetStats(connection, stats)
				|| stats.Provisional)
				continue;

			auto& entry = packet.Links.Entries[count++];
			entry.HouseID = (char)connection->ID;
			entry.RttMs = (uint16_t)std::min(65535.0, stats.Srtt * FrameMs);
			entry.VarMs = (uint16_t)std::min(65535.0, stats.RttVar * FrameMs);
			g_rtt[me][connection->ID] = entry.RttMs;
			g_rttVar[me][connection->ID] = entry.VarMs;

			// Loss since the last report (every copy of a packet lost), from 20 packets on.
			int received = 0, missed = 0;
			if (PacketRedundancy::InboundCounts(connection, received, missed))
			{
				auto& base = g_lossBase[connection->ID];
				const int r = received - base[0], m = missed - base[1];
				if (r + m >= 20)
				{
					g_loss[me][connection->ID] = m * 1000 / (r + m);
					base[0] = received;
					base[1] = missed;
				}
			}
			packet.Links.LossPermille[count - 1] = (uint16_t)std::max(0, g_loss[me][connection->ID]);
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

	// What a patchy link costs on top of its round trip, for choosing the host: every frame goes through
	// the host, so its links' loss and jitter reach everyone, a client's only itself. Two deviations of the
	// round trip, and 3 ms for each 1% lost (both copies of a packet): a player at 30 ms with 10% loss
	// scores like one at 60 ms with none.
	double Patchiness(int a, int b)
	{
		const int var = std::max(g_rttVar[a][b], g_rttVar[b][a]);
		const int loss = std::max(g_loss[a][b], g_loss[b][a]);
		return 2.0 * std::max(0, var) + 0.3 * std::max(0, loss);
	}

	// A player's delay host-clocked: the RTT and this. The RTTs come from the lockstep's acks, which
	// already carry a frame or so of the engine's own framing; 2 frames on top guessed 33-49 ms on a
	// LAN that measured 13, and 116 / 199 ms for links that measured 78 / 162.
	constexpr double LinkOverheadMs = 10.0;

	int PingRtt(int a, int b)
	{
		const int ab = g_pRtt[a][b], ba = g_pRtt[b][a];
		return ab < 0 ? ba : ba < 0 ? ab : std::max(ab, ba);
	}

	double PingPatchiness(int a, int b)
	{
		const int var = std::max(g_pVar[a][b], g_pVar[b][a]);
		const int loss = std::max(g_pLoss[a][b], g_pLoss[b][a]);
		return 2.0 * std::max(0, var) + 0.3 * std::max(0, loss);
	}

	struct HostScore
	{
		bool Known = false;
		double Delay = 0, Mean = 0, Worst = 0, Score = 0, Tie = 0, Patchy = 0;
	};

	// Everyone's delay with house h sequencing, from the lockstep's round trips or (pings) those
	// measured after the switch.
	HostScore ScoreHost(int h, const std::vector<int>& houses, bool pings)
	{
		HostScore out;
		double sum = 0, worst = 0, nearest = -1, patchy = 0, scoreWorst = 0;
		for (int i : houses)
		{
			if (i == h)
				continue;
			const int rtt = pings ? PingRtt(i, h) : Rtt(i, h);
			if (rtt < 0)
				return out;
			const double d = rtt + LinkOverheadMs;
			sum += d;
			worst = std::max(worst, d);
			nearest = nearest < 0 ? rtt : std::min(nearest, (double)rtt);
			const double p = pings ? PingPatchiness(i, h) : Patchiness(i, h);
			patchy += p;
			scoreWorst = std::max(scoreWorst, d + p);
		}

		// The host's own orders wait as long as the best-placed other player's.
		const double own = nearest + LinkOverheadMs;
		sum += own;
		worst = std::max(worst, own);
		const double mean = sum / houses.size();
		// With EqualDelay everyone waits EqualDelayPercent of the way to the farthest player (V5Host
		// HoldMs), so at 100 the worst link is everyone's delay: by the mean, five16 picked AU (mean 146,
		// worst 293; all measured 277-279 ms) over USW (mean 150, worst 176).
		const double share = std::clamp(V5HostClocked::EqualDelayPercent, 0, 100) / 100.0;
		const double delay = V5HostClocked::EqualDelay ? mean + (worst - mean) * share : mean;
		// Chosen by the score (delay and patchiness); the switch is decided on the delay alone, as the
		// lockstep suffers loss too (12% lost: lockstep 451-491 ms, host-clocked 146-161).
		scoreWorst = std::max(scoreWorst, own);
		out.Known = true;
		out.Delay = delay;
		out.Mean = mean;
		out.Worst = worst;
		out.Score = delay + patchy / houses.size();
		out.Tie = V5HostClocked::EqualDelay ? mean : scoreWorst;
		out.Patchy = patchy / houses.size();
		return out;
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
		auto& ipx = IPXManagerClass::Instance();
		bool connected[MaxHouses] = {};
		for (int i = 0; i < (int)ipx.NumConnections; ++i)
		{
			if (ipx.Connection(i) && ipx.Connection(i)->ID >= 0 && ipx.Connection(i)->ID < MaxHouses)
				connected[ipx.Connection(i)->ID] = true;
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
		double bestMean = 0, bestMax = 0, bestScore = 0, bestTie = 0, bestPatchy = 0, bestPlainMean = 0;
		for (int h : houses)
		{
			const HostScore s = ScoreHost(h, houses, false);
			if (!s.Known)
				continue;
			if (best < 0 || s.Score < bestScore - 1 || (s.Score <= bestScore + 1 && s.Tie < bestTie))
			{
				best = h;
				bestMean = s.Delay;
				bestPlainMean = s.Mean;
				bestMax = s.Worst;
				bestScore = s.Score;
				bestTie = s.Tie;
				bestPatchy = s.Patchy;
			}
		}

		if (best < 0)
			return;

		// The gain: at least 20 ms and AutoGainPercent of the lockstep's delay. 50 ms kept a LAN game
		// in the lockstep at 66 ms, host-clocked 13. Still guesses: the 20 and 50 ms allowed for the
		// worst player, and the 10% slow over two windows.
		const bool lessDelay = lockMs - bestMean >= std::max(20.0, V5HostClocked::AutoGainPercent / 100.0 * lockMs) && bestMax <= lockMs + 20;
		const bool lessWaiting = g_slowWindows >= 2 && bestMax <= lockMs + 50;

		Debug::Log("[V5] frame %d: lockstep %0.f ms delay, running %.0f%% slow; host-clocked with house %d: delay %.0f ms "
			"(mean %.0f, worst %.0f%s; patchiness +%.0f) -> %s\n", frame, lockMs, slow * 100, best, bestMean, bestPlainMean, bestMax,
			V5HostClocked::EqualDelay ? ", equal delay" : "", bestPatchy,
			lessDelay ? "switch (less delay)" : lessWaiting ? "switch (less waiting)" : "stay");
		for (int h : houses)
		{
			char row[1024] = ""; // up to 29 links
			int len = 0;
			for (int i : houses)
				if (i != h && len < (int)sizeof(row) - 24)
					len += sprintf_s(row + len, sizeof(row) - len, " %d:%d/%d/%d", i, Rtt(i, h),
						std::max(g_rttVar[i][h], g_rttVar[h][i]), std::max(g_loss[i][h], g_loss[h][i]));
			Debug::Log("[V5]   house %d links (house:rtt/var ms/loss per mille):%s\n", h, row);
		}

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

namespace
{
	// The players still in the game (this one, and those it has a connection to) that have reported
	// (from the pings: pings), or none if some haven't.
	std::vector<int> ReportedHouses(bool pings)
	{
		auto& ipx = IPXManagerClass::Instance();
		bool connected[MaxHouses] = {};
		for (int i = 0; i < (int)ipx.NumConnections; ++i)
		{
			if (ipx.Connection(i) && ipx.Connection(i)->ID >= 0 && ipx.Connection(i)->ID < MaxHouses)
				connected[ipx.Connection(i)->ID] = true;
		}
		if (MyHouse() >= 0 && MyHouse() < MaxHouses)
			connected[MyHouse()] = true;

		std::vector<int> houses;
		int present = 0;
		for (int h = 0; h < MaxHouses; ++h)
		{
			present += connected[h] ? 1 : 0;
			if ((pings ? g_pReported[h] : g_reported[h]) && connected[h])
				houses.push_back(h);
		}
		if ((int)houses.size() < present || houses.size() < 2)
			houses.clear();
		return houses;
	}

	void SendPings()
	{
		const DWORD now = timeGetTime();
		if (now - g_lastPingMs < PingEveryMs || MyHouse() < 0)
			return;
		g_lastPingMs = now;

		const uint32_t seq = g_pingSeq++;
		for (auto& p : g_ping)
			p.Answered &= ~(1ull << (seq % 64));

		ExtGlobalPacketType packet {};
		packet.Command = EXT_NET_V5_PING;
		packet.Ping.FromID = (char)MyHouse();
		packet.Ping.ToID = -1;
		packet.Ping.Echo = 0;
		packet.Ping.Seq = seq;
		packet.Ping.SentMs = now;
		// Everyone's MPDEBUG Process: only the host hears the others' costs otherwise (play39: T-server's
		// slow minute showed on the host's screen, not the user's).
		packet.Ping.ProcessMs = (short)std::clamp(V5::OwnFrameCostMs(), 0, 999);
		BroadcastGlobal(packet);
	}

	void HandlePing(const ExtGlobalPacketType& packet, IPXAddressClass* address)
	{
		const auto& ping = packet.Ping;
		const int me = MyHouse();
		if (me < 0 || ping.FromID < 0 || ping.FromID >= MaxHouses || ping.FromID == me)
			return;

		if (!ping.Echo)
		{
			V5::SetProcessFigure(ping.FromID, ping.ProcessMs);

			// Straight back to the one that sent it; the engine sends it with its next service.
			if (!address)
				return;
			ExtGlobalPacketType reply = packet;
			reply.Ping.ToID = ping.FromID;
			reply.Ping.FromID = (char)me;
			reply.Ping.Echo = 1;
			IPXManagerClass::Instance().Send_Global_Message(&reply, sizeof(reply), 0, address, 0, 0);
			return;
		}

		if (ping.ToID != me || g_pingSeq - ping.Seq > 60)
			return;
		auto& p = g_ping[(int)ping.FromID];
		p.Answered |= 1ull << (ping.Seq % 64);
		p.Add((int)std::min<DWORD>(timeGetTime() - ping.SentMs, 65535));
	}

	// This player's pings to the others, as a LINKS report.
	void ReportPings()
	{
		const int me = MyHouse();
		if (me < 0 || me >= MaxHouses)
			return;

		ExtGlobalPacketType packet {};
		packet.Command = EXT_NET_V5_LINKS;
		packet.Links.FromID = (char)me;
		packet.Links.Pings = 1;

		auto& ipx = IPXManagerClass::Instance();
		int count = 0;
		for (int i = 0; i < (int)ipx.NumConnections && count < Limits::MaxPeers; ++i)
		{
			const auto* connection = ipx.Connection(i);
			if (!connection || connection->ID < 0 || connection->ID >= MaxHouses)
				continue;
			const int h = connection->ID;
			const auto& p = g_ping[h];
			if (p.Samples < 3)
				continue;

			// Loss: pings not answered among those sent 2-22 s ago, one way taken as half.
			int loss = 0;
			if (g_pingSeq >= (uint32_t)PingLossWindow + 2)
			{
				int missing = 0;
				for (uint32_t k = g_pingSeq - 2 - PingLossWindow; k < g_pingSeq - 2; ++k)
					missing += ((p.Answered >> (k % 64)) & 1) ? 0 : 1;
				loss = missing * 1000 / PingLossWindow / 2;
			}

			int rtt = 0, var = 0;
			p.Get(rtt, var);
			auto& entry = packet.Links.Entries[count++];
			entry.HouseID = (char)h;
			entry.RttMs = (uint16_t)rtt;
			entry.VarMs = (uint16_t)var;
			packet.Links.LossPermille[count - 1] = (uint16_t)loss;
			g_pRtt[me][h] = entry.RttMs;
			g_pVar[me][h] = entry.VarMs;
			g_pLoss[me][h] = loss;
		}
		packet.Links.Count = (char)count;
		g_pReported[me] = count > 0;
		BroadcastGlobal(packet);
	}

	// The host: whether another player sequencing would now be clearly better for everyone.
	void ConsiderMove()
	{
		const int me = MyHouse();
		const DWORD now = GetTickCount();
		const auto houses = ReportedHouses(true);
		if (houses.empty() || now - g_switchSeenMs < 30000)
			return;

		const HostScore here = ScoreHost(me, houses, true);
		if (!here.Known)
			return;
		if (g_hostBest < 0 || here.Score < g_hostBest)
			g_hostBest = here.Score;
		const bool worse = here.Score - g_hostBest >= std::max(30.0, 0.25 * g_hostBest);
		const int after = worse ? MoveAfterReportsWorse : MoveAfterReports;

		int best = -1;
		HostScore top;
		for (int h : houses)
		{
			const HostScore s = ScoreHost(h, houses, true);
			if (s.Known && (best < 0 || s.Score < top.Score - 1 || (s.Score <= top.Score + 1 && s.Tie < top.Tie)))
			{
				best = h;
				top = s;
			}
		}

		// The same rule as switching from the lockstep: at least 20 ms and AutoGainPercent better.
		const double need = std::max(20.0, V5HostClocked::AutoGainPercent / 100.0 * here.Score);
		const bool better = best >= 0 && best != me && here.Score - top.Score >= need;
		g_moveStreak = better ? (best == g_moveHouse ? g_moveStreak + 1 : 1) : 0;
		g_moveHouse = better ? best : -1;

		Debug::Log("[V5] frame %d: sequencing here: delay %.0f ms (score %.0f%s); best house %d: delay %.0f (score %.0f) -> %s\n",
			(int)Unsorted::CurrentFrame, here.Delay, here.Score, worse ? ", worse than here at best" : "", best, top.Delay, top.Score,
			!better ? "stay" : g_moveStreak < after ? "better" : "move");
		if (better)
		{
			for (int h : houses)
			{
				char row[1024] = ""; // up to 29 links
				int len = 0;
				for (int i : houses)
					if (i != h && len < (int)sizeof(row) - 24)
						len += sprintf_s(row + len, sizeof(row) - len, " %d:%d/%d/%d", i, PingRtt(i, h),
							std::max(g_pVar[i][h], g_pVar[h][i]), std::max(g_pLoss[i][h], g_pLoss[h][i]));
				Debug::Log("[V5]   house %d pings (house:rtt/var ms/loss per mille):%s\n", h, row);
			}
		}

		if (g_moveStreak < after || g_moves >= MaxMoves || (g_lastMoveMs && now - g_lastMoveMs < (worse ? MoveGapWorseMs : MoveGapMs)))
			return;

		const int to = V5Host::BeginMove(best);
		if (to < 0)
		{
			Debug::Log("[V5] couldn't move the sequencer to house %d\n", best);
			return;
		}
		g_movingAway = true;
		g_moveStartMs = now;
		g_lastMoveMs = now;
		g_moveStreak = 0;
		++g_moves;
		Debug::Log("[V5] moving the sequencer to house %d (offered to house %d)\n", best, to);
	}

	// The old host, once the new one has everyone: its frozen sequencer stops.
	void FinishMove()
	{
		if (!g_movingAway)
			return;
		if (!V5Host::IsRunning())
		{
			g_movingAway = false;
			return;
		}
		if (V5HostClocked::IsHost)
			return;
		if (V5Host::HandoverDone() || GetTickCount() - g_moveStartMs > 15000)
		{
			Debug::Log("[V5] the sequencer moved to house %d; the one here stops after %lums\n",
				V5HostClocked::CurrentHostHouse(), GetTickCount() - g_moveStartMs);
			V5Host::Stop();
			V5HostClocked::DrainLog();
			g_movingAway = false;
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
	std::memset(g_loss, -1, sizeof(g_loss));
	std::memset(g_lossBase, 0, sizeof(g_lossBase));
	std::memset(g_pRtt, -1, sizeof(g_pRtt));
	std::memset(g_pVar, -1, sizeof(g_pVar));
	std::memset(g_pLoss, -1, sizeof(g_pLoss));
	std::fill(std::begin(g_pReported), std::end(g_pReported), false);
	std::fill(std::begin(g_ping), std::end(g_ping), PingStats {});
	g_pingSeq = 0;
	g_lastPingMs = 0;
	g_moveHouse = -1;
	g_moveStreak = 0;
	g_moves = 0;
	g_movingAway = false;
	g_lastMoveMs = 0;
	g_hostBest = -1;
	Debug::Log("[V5] automatic host-clocking: %d players start in the lockstep%s\n", Players,
		Spawner::GetConfig()->LowLagForced ? " (low lag turned on: more than 8 human players)" : "");
}

void V5HostClocked::Tick()
{
	if (!Auto || !SessionClass::IsMultiplayer())
		return;

	// Host-clocked: the pings that replace the engine's round trips, and a move of the sequencer.
	const bool hostClocked = g_switchSeen && V5::Active;
	if (hostClocked)
	{
		SendPings();
		FinishMove();
	}

	const int frame = Unsorted::CurrentFrame;
	if (frame - g_lastReport < ReportEvery)
		return;
	g_lastReport = frame;

	if (hostClocked)
		ReportPings();
	else
		Report();

	if (!g_switchSent && !g_switchSeen && frame >= DecideFrom && MyHouse() == SessionClass::Instance.MasterPlayerID())
		Decide();
	else if (hostClocked && MoveHost && IsHost && !g_movingAway && V5Host::IsRunning() && !V5Host::IsHandingOver())
		ConsiderMove();
}

bool V5HostClocked::HandleGlobalPacket(const ExtGlobalPacketType* packet, IPXAddressClass* address)
{
	if (packet && packet->Command == EXT_NET_V5_PING)
	{
		HandlePing(*packet, address);
		return true;
	}
	if (!packet || packet->Command != EXT_NET_V5_LINKS)
		return false;

	const auto& links = packet->Links;
	const int from = links.FromID;
	if (from < 0 || from >= MaxHouses)
		return true;

	for (int i = 0; i < links.Count && i < Limits::MaxPeers; ++i)
	{
		const int to = links.Entries[i].HouseID;
		if (to >= 0 && to < MaxHouses)
		{
			(links.Pings ? g_pRtt : g_rtt)[from][to] = links.Entries[i].RttMs;
			(links.Pings ? g_pVar : g_rttVar)[from][to] = links.Entries[i].VarMs;
			(links.Pings ? g_pLoss : g_loss)[from][to] = links.LossPermille[i];
		}
	}
	(links.Pings ? g_pReported : g_reported)[from] = links.Count > 0;
	return true;
}

void V5HostClocked::OnSwitchEvent(int startFrame, int hostHouse)
{
	if (!Auto || g_switchSeen)
		return;
	g_switchSeen = true;
	g_switchSeenMs = GetTickCount();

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
	Players = (int)IPXManagerClass::Instance().NumConnections + 1;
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

int V5HostClocked::TakeoverSilenceMs = 8000;
int V5HostClocked::TakeoverSoloSilenceMs = 0;

namespace
{
	/**
	 *  The sequencer's machine has gone silent - a crash, a force-quit, its connection gone - with no
	 *  handover. The players left agree on a successor and on the takeover point T, the last frame any
	 *  of them knows closed. The successor gets every closed frame it lacks from whoever has it and
	 *  sequences from T, so nobody ever has to take back a frame it executed.
	 *
	 *  Detection: no DOWN for TakeoverSilenceMs; once another player says so, half that but never under
	 *  4 s. With nobody else left to agree with only if TakeoverSoloSilenceMs is set (it isn't by
	 *  default): alone, a player can't tell the host going from its own cable going, and taking over
	 *  would hand the game to whoever pulled theirs. A machine that notices stops taking frames
	 *  (V5Net::TakeoverFreeze), so what it reports stays true, and sends the others a REPORT every
	 *  200 ms: the frames it has, its vote, the players it counts and the hosts it knows have died. A
	 *  player that still hears the host answers a REPORT saying so, and so does the host itself if a
	 *  REPORT reaches it, with a DOWN at once; nobody proposes or commits while one of those is recent.
	 *
	 *  Election: a vote goes to the best player already proposing; with none, to the game master if it
	 *  is among those reporting, or else the lowest house reporting. Every machine sees the same reports,
	 *  so they vote alike. The electorate is the union of every reporter's: the houses in the
	 *  sequencer's last status, less the hosts that died. The one voted for proposes once a strict
	 *  majority of it votes for it and it has heard everyone (or waited 1.5 s, and up to 6 s for a
	 *  player whose traffic still arrives). A player commits to a proposal and follows that machine (a
	 *  better proposer can win it over until its first DOWN). The proposer takes T as the highest frame
	 *  any committed player has, fetches the frames it lacks, and starts the sequencer from T
	 *  (V5Host::StartFromTakeover) with each player's order count: the orders the old host acknowledged
	 *  but never closed into a frame are sent again and taken once. The old host, any earlier dead host
	 *  whose EXIT never reached the stream, and any player that didn't take part get an EXIT in frame
	 *  T+1. The new sequencer's clock waits until a majority has had a DOWN from it, and a player that
	 *  has had one never changes its mind, so two successors can't both go on.
	 *
	 *  Until T+1 closes it can all be undone: nobody has executed past T, and the EXITs are only in the
	 *  successor's open frame. A DOWN of the old host's that is new (it goes further than this player
	 *  has, or a run of them), or a word that someone hears it, puts everyone back with it: a player
	 *  not yet committed simply carries on; a committed one asks the successor, which stops and tells
	 *  them all (REVERT). A player that turns up late during the hold is let in, its EXIT taken out.
	 *
	 *  Fencing: once its clock runs, the successor sends the houses it left out a FENCE every second
	 *  (none after a takeover by a lone player). A machine named in one ends its game, but only if it
	 *  really has lost what it follows and the term is exactly the one after its own.
	 *
	 *  A second failure: a proposer that goes before it starts stops reporting and the others vote again;
	 *  one that goes after the players committed is given up after 6 s; one that goes after it started
	 *  is a new takeover from it, which EXITs the first dead host too. Whatever happens, after 20 s the
	 *  game ends as it did before.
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
	constexpr uint8_t MsgTkRevert = 0x46;   // the proposer -> its players: the old host is there, back to it
	constexpr uint8_t MsgTkRevertAsk = 0x47; // a player -> the proposer: I hear the old host

	constexpr uint8_t TkFlagElecting = 0x01;
	constexpr uint8_t TkFlagHostAlive = 0x02;
	constexpr uint8_t TkFlagCommitted = 0x04;
	constexpr uint8_t TkFlagProposing = 0x08;

	constexpr uint32_t TakeoverTermStep = 0x100; // past any term a handover could have offered meanwhile
	constexpr int TkMinHalvedMs = 4000;      // the silence threshold is never halved below this
	constexpr int TkFenceSilenceMs = 8000;   // what a FENCE needs when takeovers are off here
	constexpr DWORD TkReportEveryMs = 200;
	constexpr DWORD TkResendMs = 150;
	constexpr DWORD TkAliveMs = 1500;        // a REPORT this recent counts its sender in
	constexpr DWORD TkHostHeardMs = 1000;    // a DOWN this recent: the host is there
	constexpr DWORD TkGatherMs = 1500;       // a proposer waits this long for everyone
	constexpr DWORD TkTrafficAliveMs = 6000; // a player heard from this recently is waited for...
	constexpr DWORD TkSlowWaitMs = 6000;     // ...until this long after the takeover began
	constexpr DWORD TkProposeMs = 1000;
	constexpr DWORD TkFetchTimeoutMs = 1500;
	constexpr DWORD TkCommitWaitMs = 6000;   // a proposer that doesn't start in this long is given up
	constexpr DWORD TkGiveUpMs = 20000;
	constexpr DWORD TkFenceEveryMs = 1000;
	constexpr DWORD TkRevertForMs = 3000;    // a REVERT goes out again this long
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
		uint32_t Electorate = 0;   // the houses still playing (this one's included), less the dead hosts
		uint32_t MustExit = 0;     // dead hosts whose EXIT isn't in the stream yet, this one's included
		V5Net::TakeoverPoint Mine;
		DWORD LastReportSent = 0;
		DWORD HostAliveAt = 0;     // a player said it still hears the host

		// As they were before, should the takeover be undone.
		uint32_t DeadMaskBefore = 0;
		uint32_t StatusMaskBefore = 0;
		bool StatusKnownBefore = false;

		// The old host heard again: its DOWNs, to tell a live one from a late one.
		uint32_t OldDownSeq = 0;
		int OldDownRun = 0;
		DWORD OldDownRunFrom = 0;
		DWORD OldDownAt = 0;
		DWORD RevertAskedAt = 0;

		// A player: the proposer it follows, and since when.
		int CommittedTo = -1;
		int LastCommittedTo = -1;  // kept after giving up on it, should it start after all
		DWORD CommittedAt = 0;
		uint32_t Participants = 0;
		int ClosedThrough = -1;    // T: the proposer's own; a player's guess from the reports

		// The proposer.
		bool Successor = false;    // this machine's sequencer started from the takeover
		DWORD ProposedAt = 0;
		DWORD LastProposeSent = 0;
		TkCommit Commits[MaxHouses];
		DWORD LateProposeAt[MaxHouses] = {};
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

	// Hosts this player saw die in a takeover that went on (bit mask), until their EXIT is in the stream.
	uint32_t g_deadMask = 0;

	// The successor: the houses it left out, told every second once its clock runs.
	uint32_t g_fenceMask = 0;
	uint32_t g_fenceTerm = 0;
	int g_fenceHost = -1;
	DWORD g_lastFenceSent = 0;
	bool g_fenced = false;

	// A takeover this machine proposed and called off: its players are told for a while.
	struct RevertNote
	{
		uint32_t DeadTerm = 0;
		uint32_t NewTerm = 0;
		uint32_t Players = 0;
		DWORD Until = 0;
		DWORD LastSent = 0;
	};
	RevertNote g_revert;

	// A takeover called off with no frame taken since: the next one is the same freeze, and its 20 s
	// count from the first.
	DWORD g_calledOffFirst = 0;
	int g_calledOffClosed = -1;

	void NoteCalledOff()
	{
		g_calledOffFirst = g_tk.FirstDetectedAt;
		g_calledOffClosed = std::max({ V5Net::ClosedThrough(), g_tk.Mine.ClosedThrough, g_tk.ClosedThrough });
	}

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
	bool Holding() { return g_tk.Successor && V5Host::IsTakeoverHold(); }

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
		out.U32(p.ExitedHouses);
	}

	V5Net::TakeoverPoint GetPoint(TkIn& in)
	{
		V5Net::TakeoverPoint p;
		p.ClosedThrough = (int)in.U32();
		p.OwnClosed = in.U32();
		p.HistoryFrom = (int)in.U32();
		p.ExitedHouses = in.U32();
		return p;
	}

	void TkSend(int house, const TkOut& out)
	{
		const int peer = PeerOfHouse(house);
		if (peer >= 0)
			SendToPeer(peer, out.Buf, out.Len);
	}

	// ------------------------------------------------ who takes part

	// Every human house this machine can reach, and itself.
	uint32_t ReachableMask()
	{
		const int me = MyHouse();
		uint32_t mask = Bit(me);
		for (int h = 0; h < MaxHouses && h < HouseClass::Array.Count; ++h)
		{
			if (h != me && PeerOfHouse(h) >= 0)
				mask |= Bit(h);
		}
		return mask;
	}

	// The houses still playing, as the sequencer last said, that this machine can reach; and itself.
	uint32_t ComputeElectorate(int deadHouse)
	{
		uint32_t mask = ReachableMask();
		if (g_statusKnown)
			mask &= g_statusMask | Bit(MyHouse());
		return mask & ~Bit(deadHouse) & ~g_deadMask;
	}

	// Engine traffic from that player arrives: it is there, if slow to take part.
	bool TrafficAlive(int house, DWORD now)
	{
		const int peer = PeerOfHouse(house);
		if (peer < 0)
			return false;
		const DWORD last = PacketBundling::LastReceived(peer);
		return last != 0 && now - last <= TkTrafficAliveMs;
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

	// Electorate members not reporting that are still heard: waited for a while.
	uint32_t SlowMask(DWORD now, uint32_t have)
	{
		uint32_t mask = 0;
		for (int h = 0; h < MaxHouses; ++h)
		{
			if ((g_tk.Electorate & Bit(h)) && !(have & Bit(h)) && TrafficAlive(h, now))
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
		out.U32(g_tk.Electorate);
		out.U32(g_tk.MustExit);
		return out;
	}

	TkOut MyReport(DWORD now)
	{
		uint8_t flags = TkFlagElecting;
		if (g_tk.State == TkState::Committed || g_tk.State == TkState::Following)
			flags |= TkFlagCommitted;
		// The successor in its hold still proposes: a player that turns up late follows it.
		if (g_tk.State == TkState::Proposing || g_tk.State == TkState::Fetching || Holding())
			flags |= TkFlagProposing;
		return Report(g_tk.DeadTerm, g_tk.DeadHouse, flags, MyVote(now), g_tk.Mine);
	}

	void SendReports(DWORD now)
	{
		g_tk.LastReportSent = now;
		const TkOut out = MyReport(now);
		// The old host too: a REPORT that reaches it shows the way to it is open, and it answers.
		for (int h = 0; h < MaxHouses; ++h)
		{
			if (((g_tk.Electorate | Bit(g_tk.DeadHouse)) & Bit(h)) && h != MyHouse())
				TkSend(h, out);
		}
	}

	// "This machine still hears the host" (or is it).
	void SendHostAlive(int house, uint32_t deadTerm, int deadHouse)
	{
		TkSend(house, Report(deadTerm, deadHouse, TkFlagHostAlive, -1, V5Net::TakeoverPoint {}));
	}

	void SendCommit(int house)
	{
		TkOut out(MsgTkCommit, g_tk.DeadTerm);
		out.U32(g_tk.NewTerm);
		PutPoint(out, g_tk.Mine);
		out.U32(g_tk.MustExit);
		TkSend(house, out);
	}

	void SendPropose(int house, uint32_t participants)
	{
		TkOut out(MsgTkPropose, g_tk.DeadTerm);
		out.U32(g_tk.NewTerm);
		out.U32(participants);
		out.U32(g_tk.MustExit);
		TkSend(house, out);
	}

	void SendProposes(DWORD now)
	{
		g_tk.LastProposeSent = now;
		for (int h = 0; h < MaxHouses; ++h)
		{
			if ((g_tk.Participants & Bit(h)) && h != MyHouse() && !g_tk.Commits[h].Have)
				SendPropose(h, g_tk.Participants);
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

	bool FencesDue()
	{
		// Not while the takeover can still be undone, and only for this sequencer's own term.
		return g_fenceMask && V5Host::IsRunning() && V5Host::Term() == g_fenceTerm && !V5Host::IsTakeoverHold();
	}

	void SendFences(DWORD now)
	{
		if (!FencesDue() || now - g_lastFenceSent < TkFenceEveryMs)
			return;
		g_lastFenceSent = now;
		for (int h = 0; h < MaxHouses; ++h)
		{
			if (g_fenceMask & Bit(h))
				SendFence(h);
		}
	}

	void SendRevert(int house, uint32_t deadTerm, uint32_t newTerm)
	{
		TkOut out(MsgTkRevert, deadTerm);
		out.U32(newTerm);
		TkSend(house, out);
	}

	void SendReverts(DWORD now)
	{
		if (!g_revert.Until || now >= g_revert.Until || now - g_revert.LastSent < TkReportEveryMs)
			return;
		g_revert.LastSent = now;
		for (int h = 0; h < MaxHouses; ++h)
		{
			if ((g_revert.Players & Bit(h)) && h != MyHouse())
				SendRevert(h, g_revert.DeadTerm, g_revert.NewTerm);
		}
	}

	// A committed player hears the old host: it asks the proposer to call it off.
	void AskRevert(DWORD now)
	{
		if (g_tk.CommittedTo < 0 || now - g_tk.RevertAskedAt < TkReportEveryMs)
			return;
		g_tk.RevertAskedAt = now;
		TkOut out(MsgTkRevertAsk, g_tk.DeadTerm);
		out.U32(g_tk.NewTerm);
		TkSend(g_tk.CommittedTo, out);
	}

	// ------------------------------------------------ the states

	// Called off after this player followed a proposer (or was it): back to the old host.
	void RevertSelf(const char* why)
	{
		TkLog("undone (%s): back to house %d (term %u)", why, g_tk.DeadHouse, g_tk.DeadTerm);
		TkNote("v5_takeover_revert", "%s host %d term %u T %d frame %d", why, g_tk.DeadHouse, g_tk.DeadTerm, g_tk.ClosedThrough,
			GameFrame());
		g_deadMask = g_tk.DeadMaskBefore;
		g_statusMask = g_tk.StatusMaskBefore;
		g_statusKnown = g_tk.StatusKnownBefore;
		g_hostTerm = g_tk.DeadTerm;
		V5HostClocked::IsHost = false;
		V5HostClocked::HostPeer = PeerOfHouse(g_tk.DeadHouse);
		V5Net::RejoinAfterTakeover(ClientSend, false);
		NoteCalledOff();
		g_tk.State = TkState::Idle;
		g_tk.FirstDetectedAt = 0;
	}

	// Called off: it takes frames from the old host again.
	void Abort(const char* why)
	{
		// It followed a proposer before choosing again: back to the old host the longer way.
		if (g_hostTerm != g_tk.DeadTerm)
		{
			RevertSelf(why);
			return;
		}
		TkLog("called off (%s)", why);
		TkNote("v5_takeover_abort", "%s frame %d", why, GameFrame());
		V5Net::TakeoverThaw();
		NoteCalledOff();
		g_tk.State = TkState::Idle;
		g_tk.FirstDetectedAt = 0;
	}

	// This machine proposed: its players are told to go back to the old host, for a while.
	void TellRevert(DWORD now, uint32_t players)
	{
		g_revert.DeadTerm = g_tk.DeadTerm;
		g_revert.NewTerm = g_tk.NewTerm;
		g_revert.Players = players & ~Bit(MyHouse());
		g_revert.Until = now + TkRevertForMs;
		g_revert.LastSent = 0;
		SendReverts(now);
	}

	// The proposer, before its sequencer started: the old host is there.
	void ProposerGoesBack(DWORD now, const char* why)
	{
		uint32_t committed = 0;
		for (int h = 0; h < MaxHouses; ++h)
			committed |= g_tk.Commits[h].Have ? Bit(h) : 0;
		TellRevert(now, committed | g_tk.Participants);
		Abort(why);
	}

	// The successor, while its clock hasn't started: undoes the takeover. False if it is too late.
	bool SuccessorGoesBack(DWORD now, const char* why)
	{
		if (!V5Host::AbandonTakeoverHold())
			return false;
		V5HostClocked::DrainLog();
		g_fenceMask = 0;
		TellRevert(now, g_tk.Participants);
		RevertSelf(why);
		return true;
	}

	// Anything that says the old host is there, by the state this machine is in.
	// True if this machine follows the old host again.
	bool OldHostIsThere(DWORD now, const char* why)
	{
		switch (g_tk.State)
		{
		case TkState::Electing:
			Abort(why);
			return true;

		case TkState::Proposing:
		case TkState::Fetching:
			ProposerGoesBack(now, why);
			return true;

		case TkState::Committed:
			AskRevert(now);
			return false;

		case TkState::Following:
			if (g_tk.Successor)
				return SuccessorGoesBack(now, why);
			AskRevert(now);
			return false;

		default:
			return false;
		}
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
		g_tk.DeadMaskBefore = g_deadMask;
		g_tk.StatusMaskBefore = g_statusMask;
		g_tk.StatusKnownBefore = g_statusKnown;
		g_tk.Mine = V5Net::TakeoverFreeze();
		if (g_calledOffFirst && g_tk.Mine.ClosedThrough <= g_calledOffClosed)
			g_tk.FirstDetectedAt = g_calledOffFirst;
		g_calledOffFirst = 0;
		// The hosts that died earlier and whose EXIT is in the stream now need no other.
		g_deadMask &= ~g_tk.Mine.ExitedHouses;
		g_tk.MustExit = (g_deadMask | Bit(g_tk.DeadHouse)) & ~g_tk.Mine.ExitedHouses;
		g_tk.Electorate = ComputeElectorate(g_tk.DeadHouse);

		TkLog("the host (house %d, term %u) has sent nothing for %d ms; players left %08X (%d needed), this one has frames "
			"through %d; dead hosts to leave %08X", g_tk.DeadHouse, g_tk.DeadTerm, downAgeMs, g_tk.Electorate, Quorum(),
			g_tk.Mine.ClosedThrough, g_tk.MustExit);
		TkNote("v5_takeover_detect", "frame %d host %d term %u silent %d ms closed %d players %08X quorum %d", GameFrame(),
			g_tk.DeadHouse, g_tk.DeadTerm, downAgeMs, g_tk.Mine.ClosedThrough, g_tk.Electorate, Quorum());
		SendReports(now);
	}

	void Detect(DWORD now)
	{
		const int silence = V5HostClocked::TakeoverSilenceMs;
		if (silence <= 0 || V5HostClocked::IsHost || V5HostClocked::HostPeer < 0
			|| V5Host::IsRunning() || g_fenced || V5Net::GetState() != V5Net::State::Running)
			return;

		// Runs for every datagram: the usual answer first.
		const auto stats = V5Net::GetStats();
		if (stats.LastDownAgeMs < std::min(silence, TkMinHalvedMs))
			return;

		const uint32_t electorate = ComputeElectorate(V5HostClocked::CurrentHostHouse());
		int need = silence;
		if (Count(electorate) < 2)
		{
			// Alone: only if asked for. It could be this player's own connection that has gone, and the
			// player taking over would win a game the host still plays.
			if (V5HostClocked::TakeoverSoloSilenceMs <= 0)
				return;
			need = std::max(silence, V5HostClocked::TakeoverSoloSilenceMs);
		}

		// Another player says the host is silent: half as long here, but not under 4 s.
		for (int h = 0; h < MaxHouses; ++h)
		{
			const auto& r = g_reports[h];
			if ((electorate & Bit(h)) && r.DeadTerm == g_hostTerm && (r.Flags & TkFlagElecting) && Recent(r.At, now, TkAliveMs))
			{
				need = std::max(need / 2, std::min(need, TkMinHalvedMs));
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

	// Stops proposing, with no player committed to it, or with players that will go elsewhere.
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

		// Everyone has reported and votes for this one, or it has waited long enough for them: a player
		// whose traffic still arrives is slow, not gone, and is waited for longer.
		const DWORD since = now - g_tk.DetectedAt;
		const bool heardAll = (alive & g_tk.Electorate) == g_tk.Electorate;
		if (since < TkGatherMs && (!heardAll || supporters != (alive & g_tk.Electorate)))
			return;
		if (since < TkSlowWaitMs && SlowMask(now, alive))
			return;

		Propose(now, supporters);
	}

	uint32_t BlobsOf(int house, int after, int through, const std::map<int, V5Net::Frame>& frames)
	{
		uint32_t n = 0;
		for (auto& [frame, f] : frames)
		{
			if (frame <= after || frame > through)
				continue;
			for (auto& blob : f.Blobs)
				n += blob.House == house ? 1 : 0;
		}
		return n;
	}

	uint32_t NextCmdSeq(int house)
	{
		const auto& p = g_tk.Commits[house].Point;
		return p.OwnClosed + BlobsOf(house, p.ClosedThrough, g_tk.ClosedThrough, g_tk.Frames) + 1;
	}

	void StartSuccessor(DWORD now)
	{
		const int me = MyHouse();
		uint32_t exited = 0;
		for (int h = 0; h < MaxHouses; ++h)
		{
			if (g_tk.Participants & Bit(h))
				exited |= g_tk.Commits[h].Point.ExitedHouses;
		}
		const uint32_t leaving = (g_tk.Electorate | g_tk.MustExit | Bit(g_tk.DeadHouse)) & ~g_tk.Participants;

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
			slot.AlreadyExited = !slot.Staying && (exited & Bit(h)) != 0;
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
		g_tk.Successor = true;

		// Should this one go too, these hosts still leave the game.
		g_deadMask = (g_deadMask | g_tk.MustExit | Bit(g_tk.DeadHouse)) & ~exited;
		g_statusMask = (g_statusKnown ? g_statusMask : ~0u) & ~leaving;
		g_statusKnown = true;

		// Those left out are told once the clock runs - not after a takeover by a lone player, which
		// may be that player's connection that went, not the host.
		g_fenceMask = Count(g_tk.Electorate) >= 2 ? leaving & ~exited : 0;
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
		// Players still heard, if not yet taking part, are waited for until a while into the takeover.
		const bool slow = now - g_tk.DetectedAt < TkSlowWaitMs && SlowMask(now, g_tk.Participants) != 0;
		committed &= g_tk.Participants | Bit(me);
		const bool all = (committed & g_tk.Participants) == g_tk.Participants;
		const bool everyone = (g_tk.Participants & g_tk.Electorate) == g_tk.Electorate;
		if (all && (everyone || (since >= TkProposeMs && !slow)))
			Finalize(now, committed);
		else if (since >= 2 * TkProposeMs && !slow && Count(committed) >= Quorum())
			Finalize(now, committed);
		else if (since >= 4 * TkProposeMs && !slow)
			Withdraw(now, "too few players committed"); // those committed give up on it in 6 s
	}

	void TickFetching(DWORD now)
	{
		if (now - g_tk.LastReportSent >= TkReportEveryMs)
			SendReports(now);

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

	void Commit(DWORD now, int house, uint32_t participants, uint32_t mustExit)
	{
		const int peer = PeerOfHouse(house);
		if (peer < 0)
			return;

		const bool switching = g_tk.State == TkState::Committed && g_tk.CommittedTo != house;
		g_tk.State = TkState::Committed;
		g_tk.CommittedTo = house;
		g_tk.LastCommittedTo = house;
		g_tk.CommittedAt = now;
		g_tk.Participants = participants;
		g_tk.MustExit |= mustExit;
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
		g_tk.LastCommittedTo = house;
		// Should this successor go too, the old host isn't one of the players left, and leaves the game.
		g_deadMask |= g_tk.MustExit | Bit(g_tk.DeadHouse);
		g_statusMask = (g_statusKnown ? g_statusMask : ~0u) & ~Bit(g_tk.DeadHouse);
		g_statusKnown = true;
		TkLog("house %d sequences (term %u); this player follows it", house, g_hostTerm);
	}

	void TickFollowing(DWORD now)
	{
		// Reports go on while it can still be undone: the old host answers them if it is there.
		if (now - g_tk.LastReportSent >= TkReportEveryMs)
			SendReports(now);

		// Frames close past T: the game goes on. The successor knows once its clock may start (stopped
		// for the desync panels, it goes on once they decide).
		const bool done = g_tk.Successor ? !Holding() : V5Net::ClosedThrough() > g_tk.ClosedThrough;
		if (!done)
			return;

		TkLog("the game goes on from frame %d with house %d sequencing, %lu ms after the host's last DOWN", g_tk.ClosedThrough + 1,
			g_tk.CommittedTo, now - g_tk.LastDownAt);
		TkNote("v5_takeover_resume", "frame %d T %d successor %d freeze %lu ms takeover %lu ms%s", GameFrame(), g_tk.ClosedThrough,
			g_tk.CommittedTo, now - g_tk.LastDownAt, now - g_tk.FirstDetectedAt, g_pause.Paused ? " (desync pause)" : "");
		g_tk.State = TkState::Idle;
		g_tk.FirstDetectedAt = 0;
	}

	// The successor in its hold: a player left out for being late, that has its frames through no later
	// than T and within this machine's history, stays after all.
	void AdmitLate(int house, const V5Net::TakeoverPoint& point)
	{
		const int t = g_tk.ClosedThrough;
		if (point.ClosedThrough > t || V5Net::ClosedThrough() < t)
			return;

		std::vector<V5Net::Frame> frames;
		if (!V5Net::GetClosedFrames(point.ClosedThrough, t, frames))
		{
			TkLog("house %d turned up with frames through %d, too far behind to stay", house, point.ClosedThrough);
			return;
		}

		std::map<int, V5Net::Frame> byFrame;
		std::vector<V5Host::TakeoverFrame> missing;
		for (auto& f : frames)
		{
			V5Host::TakeoverFrame out;
			out.Frame = f.Number;
			for (auto& blob : f.Blobs)
				out.Blobs.emplace_back(blob.House, blob.Data);
			missing.push_back(std::move(out));
			byFrame[f.Number] = std::move(f);
		}

		V5Host::TakeoverSlot slot;
		slot.House = house;
		slot.Name = HouseName(house);
		slot.Staying = true;
		slot.ClosedThrough = point.ClosedThrough;
		slot.NextCmdSeq = point.OwnClosed + BlobsOf(house, point.ClosedThrough, t, byFrame) + 1;
		if (!V5Host::AdmitDuringTakeoverHold(slot, missing))
			return;

		g_tk.Participants |= Bit(house);
		g_tk.Commits[house].Have = true;
		g_tk.Commits[house].Point = point;
		g_fenceMask &= ~Bit(house);
		g_statusMask |= Bit(house);
		V5HostClocked::DrainLog();
		TkLog("house %d turned up late (frames through %d) and stays", house, point.ClosedThrough);
		TkNote("v5_takeover_late", "house %d closed %d T %d frame %d", house, point.ClosedThrough, t, GameFrame());
	}

	// ------------------------------------------------ messages in

	void OnReport(int peer, int from, uint32_t deadTerm, TkIn& in, DWORD now)
	{
		const int deadHouse = in.U8();
		const uint8_t flags = in.U8();
		const uint8_t vote = in.U8();
		in.U32(); // its successor's term
		const auto point = GetPoint(in);
		const uint32_t electorate = in.U32();
		const uint32_t mustExit = in.U32();
		if (!in.Ok)
			return;

		auto& r = g_reports[from];
		r.At = now;
		r.DeadTerm = deadTerm;
		r.Flags = flags;
		r.Vote = vote == 0xFF ? -1 : vote;
		r.Point = point;

		// This machine is the host it thinks has gone: the REPORT got here, so the way back is open. The
		// host says it is here, with a DOWN at once.
		if ((flags & TkFlagElecting) && V5Host::IsRunning() && !V5Host::IsHandingOver() && deadTerm == V5Host::Term()
			&& deadHouse == MyHouse() && now - g_replyAt[from] >= TkReportEveryMs)
		{
			if (!g_replyAt[from] || now - g_replyAt[from] > 5000)
				TkLog("house %d thinks this machine has gone; it is told otherwise", from);
			g_replyAt[from] = now;
			SendHostAlive(from, deadTerm, deadHouse);
			V5Host::SendDownNow(peer);
			return;
		}

		const bool inRound = g_tk.State != TkState::Idle && deadTerm == g_tk.DeadTerm;
		if (inRound && (flags & TkFlagElecting))
		{
			// Everyone counts the same players: the union of what each says.
			g_tk.MustExit |= mustExit;
			g_tk.Electorate = (g_tk.Electorate | (electorate & ReachableMask())) & ~g_tk.MustExit;
		}

		if (inRound && (flags & TkFlagHostAlive))
		{
			if (!Recent(g_tk.HostAliveAt, now, TkAliveMs))
				TkLog("house %d still hears the host", from);
			g_tk.HostAliveAt = now;
			// Past the vote, it is undone while it still can be.
			if (g_tk.State != TkState::Electing && OldHostIsThere(now, "a player still hears the host"))
				return;
		}

		if (g_tk.State == TkState::Proposing && (g_tk.Participants & Bit(from)) && (flags & TkFlagCommitted) && r.Vote != MyHouse())
		{
			TkLog("house %d follows house %d", from, r.Vote);
			g_tk.Participants &= ~Bit(from);
		}

		if (!(flags & TkFlagElecting))
			return;

		// It thinks the host this machine still hears well has gone: tell it.
		if ((g_tk.State == TkState::Idle || g_tk.State == TkState::Following) && deadTerm == g_hostTerm && HearsHost()
			&& now - g_replyAt[from] >= TkReportEveryMs)
		{
			g_replyAt[from] = now;
			SendHostAlive(from, deadTerm, V5HostClocked::CurrentHostHouse());
		}

		// The successor in its hold: one that turns up late and votes for it is asked in.
		if (Holding() && deadTerm == g_tk.DeadTerm && !(g_tk.Participants & Bit(from)) && !(g_tk.MustExit & Bit(from))
			&& (ReachableMask() & Bit(from)) && r.Vote == MyHouse() && now - g_tk.LateProposeAt[from] >= TkResendMs)
		{
			g_tk.LateProposeAt[from] = now;
			SendPropose(from, g_tk.Participants | Bit(from));
		}

		// One left out of a takeover this machine sequences: the game has gone on without it.
		if (FencesDue() && (g_fenceMask & Bit(from)) && deadTerm < V5Host::Term() && now - g_fenceReplyAt[from] >= 500)
		{
			g_fenceReplyAt[from] = now;
			SendFence(from);
		}
	}

	void OnPropose(int from, uint32_t deadTerm, TkIn& in, DWORD now)
	{
		const uint32_t newTerm = in.U32();
		const uint32_t participants = in.U32();
		const uint32_t mustExit = in.U32();
		if (!in.Ok)
			return;

		switch (g_tk.State)
		{
		case TkState::Idle:
			if (deadTerm == g_hostTerm && HearsHost() && now - g_replyAt[from] >= TkReportEveryMs)
			{
				g_replyAt[from] = now;
				SendHostAlive(from, deadTerm, V5HostClocked::CurrentHostHouse());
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
				g_tk.MustExit |= mustExit;
				SendCommit(from);
			}
			else if (from == MyVote(now) && (participants & Bit(MyHouse())) && Count(participants) >= Quorum())
			{
				// A better proposer, and no DOWN from the one followed yet.
				Commit(now, from, participants, mustExit);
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
			Commit(now, from, participants, mustExit);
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
		const uint32_t mustExit = in.U32();
		if (!in.Ok || deadTerm != g_tk.DeadTerm || newTerm != g_tk.NewTerm || !(ReachableMask() & Bit(from)))
			return;

		if (Holding())
		{
			if (!(g_tk.Participants & Bit(from)))
				AdmitLate(from, point);
			return;
		}
		if (g_tk.State != TkState::Proposing)
			return;

		if (!g_tk.Commits[from].Have)
			TkLog("house %d follows this machine (frames through %d, %u own orders closed)", from, point.ClosedThrough, point.OwnClosed);
		g_tk.Commits[from].Have = true;
		g_tk.Commits[from].Point = point;
		g_tk.Participants |= Bit(from);
		g_tk.MustExit |= mustExit;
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

		// Only from the takeover of what this machine follows, and only if it really has lost it: anyone
		// could send one.
		const int threshold = V5HostClocked::TakeoverSilenceMs > 0 ? V5HostClocked::TakeoverSilenceMs : TkFenceSilenceMs;
		uint32_t current;
		if (V5Host::IsRunning())
		{
			current = V5Host::Term();
			if (newTerm != current + TakeoverTermStep || !V5Host::MostPlayersSilent(threshold))
				return;
		}
		else
		{
			current = g_hostTerm;
			const auto stats = V5Net::GetStats();
			if (newTerm != current + TakeoverTermStep || (stats.LastDownAgeMs >= 0 && stats.LastDownAgeMs < threshold))
				return;
		}

		g_fenced = true;
		TkLog("house %d took over (term %u, after %u) and this player's house has left the game", host, newTerm, current);
		TkNote("v5_takeover_fenced", "successor %d term %u ours %u frame %d", host, newTerm, current, GameFrame());
		if (V5Host::IsRunning())
			V5Host::Abandon();
		V5HostClocked::DrainLog();
	}

	void OnRevert(int from, uint32_t deadTerm, TkIn& in)
	{
		const uint32_t newTerm = in.U32();
		if (!in.Ok || deadTerm != g_tk.DeadTerm || newTerm != g_tk.NewTerm || g_tk.Successor)
			return;

		const bool following = (g_tk.State == TkState::Committed || g_tk.State == TkState::Following) && from == g_tk.CommittedTo;
		const bool gaveUpOnIt = g_tk.State == TkState::Electing && g_hostTerm == g_tk.NewTerm && from == g_tk.LastCommittedTo;
		if (following || gaveUpOnIt)
			RevertSelf("the successor called it off");
	}

	void OnRevertAsk(int from, uint32_t deadTerm, TkIn& in, DWORD now)
	{
		const uint32_t newTerm = in.U32();
		if (!in.Ok)
			return;

		if (deadTerm == g_tk.DeadTerm && newTerm == g_tk.NewTerm)
		{
			if (g_tk.State == TkState::Proposing || g_tk.State == TkState::Fetching)
			{
				TkLog("house %d hears the old host", from);
				ProposerGoesBack(now, "a player hears the old host");
				return;
			}
			if (Holding())
			{
				TkLog("house %d hears the old host", from);
				SuccessorGoesBack(now, "a player hears the old host");
				return;
			}
		}

		// Called off already: it missed the word.
		if (deadTerm == g_revert.DeadTerm && newTerm == g_revert.NewTerm)
			SendRevert(from, deadTerm, newTerm);
	}

	bool IsTakeoverMessage(const uint8_t* data, int len)
	{
		return len >= TkHeaderSize && data[4] >= MsgTkReport && data[4] <= MsgTkRevertAsk;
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
		case MsgTkReport: OnReport(peer, from, deadTerm, in, now); break;
		case MsgTkPropose: OnPropose(from, deadTerm, in, now); break;
		case MsgTkCommit: OnCommit(from, deadTerm, in); break;
		case MsgTkFetch: OnFetch(peer, deadTerm, in); break;
		case MsgTkFrames: OnFrames(from, deadTerm, in, now); break;
		case MsgTkFence: OnFence(in); break;
		case MsgTkRevert: OnRevert(from, deadTerm, in); break;
		case MsgTkRevertAsk: OnRevertAsk(from, deadTerm, in, now); break;
		default: break;
		}
	}

	bool TakeoverFromOldHost(int house, uint32_t term, const uint8_t* data, int len)
	{
		if (g_tk.State == TkState::Idle || house < 0 || house != g_tk.DeadHouse || term != g_tk.DeadTerm)
			return true;

		// Only its DOWNs say it is there; anything else of its is dropped meanwhile.
		constexpr uint8_t MsgDown = 0x82;
		if (len < 21 || data[4] != MsgDown)
			return false;

		uint32_t seq;
		int closed;
		std::memcpy(&seq, data + 9, 4);
		std::memcpy(&closed, data + 17, 4);

		const DWORD now = GetTickCount();
		if (seq > g_tk.OldDownSeq)
		{
			if (!g_tk.OldDownAt || now - g_tk.OldDownAt > 1000)
			{
				g_tk.OldDownRun = 1;
				g_tk.OldDownRunFrom = now;
			}
			else
			{
				++g_tk.OldDownRun;
			}
			g_tk.OldDownSeq = seq;
			g_tk.OldDownAt = now;
		}

		// A late DOWN, stuck somewhere on the way, is no sign of life: one that goes further than this
		// player has, or a run of new ones, is.
		int have = std::max(V5Net::ClosedThrough(), g_tk.Mine.ClosedThrough);
		if (g_tk.State != TkState::Electing)
			have = std::max(have, g_tk.ClosedThrough);
		const bool further = closed > have;
		const bool live = g_tk.OldDownRun >= 5 && now - g_tk.OldDownRunFrom >= 250;
		if (!further && !live)
			return false;

		TkLog("house %d, the old host, is there after all (frames through %d, this player has %d)", house, closed, have);
		return OldHostIsThere(now, "heard the host again");
	}

	bool TakeoverAllowsHostDatagram(uint32_t term)
	{
		switch (g_tk.State)
		{
		case TkState::Electing:
			// Not the old host's (TakeoverFromOldHost has those): the proposer this player followed before
			// choosing again has started after all.
			if (term < g_tk.NewTerm)
				return false;
			Lock(HouseOfPeer(V5HostClocked::HostPeer));
			return true;

		case TkState::Proposing:
		case TkState::Fetching:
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
			V5Net::TakeoverThaw();
			g_tk.State = TkState::Idle;
			g_tk.FirstDetectedAt = 0;
			return true;

		case TkState::Proposing:
		case TkState::Fetching:
			return false;

		default:
			return true;
		}
	}

	bool TakeoverAcceptsHandoverFrom(int peer)
	{
		return g_tk.State == TkState::Following && !g_tk.Successor && HouseOfPeer(peer) == g_tk.CommittedTo;
	}

	void TakeoverHandoverResumed()
	{
		if (g_tk.State == TkState::Idle)
			return;
		TkLog("the successor handed the sequencer to this machine");
		g_tk.State = TkState::Idle;
		g_tk.FirstDetectedAt = 0;
	}

	void ResetTakeover()
	{
		g_tk = Takeover {};
		for (auto& r : g_reports)
			r = {};
		std::fill(std::begin(g_replyAt), std::end(g_replyAt), 0);
		std::fill(std::begin(g_fenceReplyAt), std::end(g_fenceReplyAt), 0);
		g_deadMask = 0;
		g_fenceMask = 0;
		g_fenceTerm = 0;
		g_fenceHost = -1;
		g_lastFenceSent = 0;
		g_fenced = false;
		g_revert = {};
		g_calledOffFirst = 0;
		g_calledOffClosed = -1;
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
	SendReverts(now);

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
	// Following a successor whose clock is stopped for the desync panels: that takes as long as they do.
	if (g_tk.State == TkState::Following && g_pause.Paused)
		return false;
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
