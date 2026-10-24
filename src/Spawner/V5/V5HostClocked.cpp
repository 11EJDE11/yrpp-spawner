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

#include <Spawner/NetHack.h>
#include <Spawner/Spawner.h>
#include <Utilities/Debug.h>

#include <HouseClass.h>
#include <UDPInterfaceClass.h>
#include <Unsorted.h>

#include <atomic>
#include <cstring>
#include <cwchar>
#include <string>

bool V5HostClocked::Enabled = false;
bool V5HostClocked::IsHost = false;
int V5HostClocked::HostPeer = -1;
int V5HostClocked::Players = 0;
int V5HostClocked::HostDelayMs = -1;
volatile int V5HostClocked::EngineSocket = -1;

namespace
{
	constexpr uint32_t Magic = 0x31354E43; // "CN51", V5Net's and V5Host's
	constexpr uint32_t GameId = 0x484F5354; // "HOST": there is one game, the one being played

	// The tunnel's buffer is 1024 bytes and the hardened build's header takes 8 of them.
	constexpr int MaxDatagram = 1000;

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
			V5Net::Deliver(data, len);
		else
			SendToPeer(peer, data, len);
	}

	V5Host::Config HostConfig()
	{
		V5Host::Config host;
		host.GameId = GameId;
		host.ExpectedPlayers = V5HostClocked::Players;
		host.HostDelayMs = V5HostClocked::HostDelayMs;
		host.MaxDatagram = MaxDatagram;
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
	client.GameId = GameId;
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

				Debug::Log("[V5] %s house %d after %lums\n", V5Host::HandoverDone() ? "handed the sequencer to"
					: "couldn't hand the sequencer to", successor, GetTickCount() - start);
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

bool V5HostClocked::Divert(int peer, const char* datagram, int len)
{
	if (!Enabled || len < 5)
		return false;

	uint32_t magic;
	std::memcpy(&magic, datagram, sizeof(magic));
	if (magic != Magic)
		return false;

	const auto* data = reinterpret_cast<const uint8_t*>(datagram);

	// The host handing the sequencer to this player.
	if (V5Host::IsHandoverPart(data, len) && !V5Host::IsRunning())
	{
		V5Host::ResumeFromHandover(peer, data, len, MyHouse(), HostConfig(), HostSend);
		return true;
	}

	// Clients' messages are for the sequencer, if this machine runs it; the sequencer's (0x80 on)
	// for this player's client, from whoever is its host now.
	if (data[4] < 0x80)
	{
		if (V5Host::IsRunning())
			V5Host::Deliver(peer, data, len);
	}
	else if (peer == HostPeer)
	{
		V5Net::Deliver(data, len);
	}

	return true;
}

void V5HostClocked::OnNewHost(int house)
{
	if (house == MyHouse())
	{
		if (!IsHost)
		{
			Debug::Log("[V5] this player is the host now\n");
			IsHost = true;
			HostPeer = -1;
			V5Net::Rejoin(LocalClientSend);
		}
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

void V5HostClocked::DrainLog()
{
	std::string line;
	while (V5Host::PopLogLine(line))
		Debug::Log("%s\n", line.c_str());
}
