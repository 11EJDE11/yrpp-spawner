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

	if (IsHost)
	{
		V5Host::Config host;
		host.GameId = GameId;
		host.ExpectedPlayers = Players;
		host.HostDelayMs = HostDelayMs;
		host.MaxDatagram = MaxDatagram;
		if (!V5Host::Start(host, HostSend))
			return false;
	}

	V5Net::Config client;
	client.GameId = GameId;
	client.Send = IsHost ? LocalClientSend : ClientSend;
	client.MaxDatagram = MaxDatagram;
	return V5Net::Start(client);
}

void V5HostClocked::Stop()
{
	if (IsHost)
	{
		// The host's game can end a few frames before the others' do - a player on a slow link
		// still needs the frames up to its own exit closed. Keep sequencing until they have left
		// too, servicing the engine socket their datagrams arrive on.
		const DWORD start = GetTickCount();
		while (V5Host::OthersStillPlaying() && GetTickCount() - start < 15000)
		{
			reinterpret_cast<void(__fastcall*)()>(0x5D4D50)(); // Windows_Message_Handler
			Game::CallBack();
			DrainLog();
			Sleep(5);
		}

		Debug::Log("[V5] the host's sequencer stops %lums after the host's game ended\n", GetTickCount() - start);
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
	if (IsHost)
		V5Host::Deliver(peer, data, len);
	else if (peer == HostPeer)
		V5Net::Deliver(data, len);

	return true;
}

void V5HostClocked::DrainLog()
{
	std::string line;
	while (V5Host::PopLogLine(line))
		Debug::Log("%s\n", line.c_str());
}
