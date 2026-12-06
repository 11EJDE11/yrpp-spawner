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

/**
*  V5Relay - the engine socket in V5 mode.
*
*  V5 replaces the lockstep traffic, but the engine still sends its own peer datagrams for
*  chat, beacons and taunts through UDPInterfaceClass. Those are wrapped here and sent to the
*  V5 server, which relays them to the addressed player's engine socket. The payload is the
*  engine's own bytes, untouched.
*
*  In V5 mode each player's spawn.ini Port is that player's V5 slot, so ListAddress gives the
*  slot of every engine destination index and back.
*/

#include <Spawner/Limits.h>
#include "V5Relay.h"
#include "V5.h"
#include "V5Net.h"
#include "V5HostClocked.h"
#include "V5Host.h"
#include "../NetHack.h"

#include <Utilities/Debug.h>

#include <atomic>
#include <cstring>
#include <mutex>

namespace
{
	// Held by whoever reads the engine socket: the game thread (RecvFrom) or the sequencer's
	// (PollForSequencer, which only tries it, so a game thread stopping the sequencer while it holds
	// it can't deadlock), so a datagram peeked at is the one then taken.
	std::recursive_mutex g_readLock;

	// The socket's byte count when its head was last left for the engine: nothing to look at again
	// until that changes (a peek re-enables FD_READ, and would post the game a message each time).
	u_long g_leftAt = ~0ul;

	// What the sequencer took itself, logged now and then by the game thread.
	std::atomic<unsigned int> g_taken { 0 };
	DWORD g_lastTakenLog = 0;
}

int WINAPI V5Relay::SendTo(int sockfd, char* buf, size_t len, int flags, sockaddr_in* dest_addr, int addrlen)
{
	V5HostClocked::EngineSocket = sockfd;

	if (!V5::RelayActive)
		return NetHack::SendTo(sockfd, buf, len, flags, dest_addr, addrlen);

	const int index = dest_addr->sin_addr.s_addr - 1;
	if (index < 0 || index >= Limits::MaxPeers)
		return -1;

	const uint8_t toSlot = (uint8_t)ntohs(ListAddress::Array[index].Port);

	char packet[1400];
	const int size = V5Net::BuildRelayPacket(toSlot, buf, (int)len, packet, sizeof(packet));
	if (size < 0)
		return -1;

	sockaddr_in server {};
	server.sin_family = AF_INET;
	server.sin_addr.s_addr = V5Net::ServerIp();
	server.sin_port = V5Net::ServerPort();

	const int ret = sendto(sockfd, packet, size, flags, reinterpret_cast<sockaddr*>(&server), sizeof(server));
	V5Net::NoteRelaySent();

	// The engine checks the byte count against what it asked to send.
	return ret == SOCKET_ERROR ? ret : (int)len;
}

int WINAPI V5Relay::RecvFrom(int sockfd, char* buf, size_t len, int flags, sockaddr_in* src_addr, int* addrlen)
{
	V5HostClocked::EngineSocket = sockfd;

	if (!V5::RelayActive)
	{
		// The engine reads one datagram per FD_READ message, once per main loop at most. A V5
		// datagram taken out of the stream used to end that read with nothing for the engine, so
		// a host-clocked game (two copies of every frame, plus the engine's own traffic) on a PC
		// whose frames ran long read slower than the datagrams came: they queued in the socket
		// for up to a second and overflowed its buffer. Read on past V5's own here instead, so
		// the socket is emptied of them on every read.
		std::lock_guard<std::recursive_mutex> lock(g_readLock);
		g_leftAt = ~0ul;

		if (g_taken.load() && GetTickCount() - g_lastTakenLog > 30000)
		{
			g_lastTakenLog = GetTickCount();
			Debug::Log("[V5] the sequencer has taken %u datagrams off the socket itself; the game thread %u\n",
				g_taken.load(), V5HostClocked::Diverted);
		}
		for (int i = 0; i < 256; ++i)
		{
			const unsigned int before = V5HostClocked::Diverted;
			const int ret = NetHack::RecvFrom(sockfd, buf, len, flags, src_addr, addrlen);
			if (ret != -1 || V5HostClocked::Diverted == before)
				return ret;
		}
		WSASetLastError(WSAEWOULDBLOCK);
		return -1;
	}

	char packet[2048];
	sockaddr_in from {};
	int fromLen = sizeof(from);
	const int n = recvfrom(sockfd, packet, sizeof(packet), flags, reinterpret_cast<sockaddr*>(&from), &fromLen);
	if (n == SOCKET_ERROR)
		return n;

	uint8_t fromSlot = 0;
	const int payload = V5Net::ParseRelayDeliver(packet, n, fromSlot);
	if (payload < 0 || payload > (int)len)
		return -1;

	for (int i = 0; i < (int)std::size(ListAddress::Array); ++i)
	{
		if (ListAddress::Array[i].Port && ntohs(ListAddress::Array[i].Port) == fromSlot)
		{
			memcpy(buf, packet, payload);
			src_addr->sin_family = AF_INET;
			src_addr->sin_addr.s_addr = i + 1;
			src_addr->sin_port = 0;
			if (addrlen)
				*addrlen = sizeof(sockaddr_in);
			V5Net::NoteRelayReceived();
			return payload;
		}
	}

	return -1;
}

void V5Relay::PollForSequencer()
{
	const int sockfd = V5HostClocked::EngineSocket;
	if (sockfd < 0 || V5::RelayActive)
		return;

	std::unique_lock<std::recursive_mutex> lock(g_readLock, std::try_to_lock);
	if (!lock.owns_lock())
		return;

	for (int i = 0; i < 64; ++i)
	{
		u_long pending = 0;
		if (ioctlsocket(sockfd, FIONREAD, &pending) != 0 || pending == 0 || pending == g_leftAt)
			return;

		char datagram[2048];
		sockaddr_in from {};
		int fromLen = sizeof(from);
		const int n = recvfrom(sockfd, datagram, sizeof(datagram), MSG_PEEK, reinterpret_cast<sockaddr*>(&from), &fromLen);
		if (n == SOCKET_ERROR)
		{
			g_leftAt = pending;
			return;
		}

		// As Tunnel::RecvFrom and NetHack::RecvFrom see it.
		const char* payload = datagram;
		int len = n;
		u_short port = from.sin_port;
		u_long ip = from.sin_addr.s_addr;
		if (Tunnel::Port)
		{
			uint16_t to = 0;
			if (n >= 5)
				std::memcpy(&to, datagram + 2, 2);
			if (n < 5 || to != Tunnel::Id)
			{
				g_leftAt = pending;
				return;
			}
			std::memcpy(&port, datagram, 2);
			ip = 0;
			payload += 4;
			len -= 4;
		}

		int peer = -1;
		for (int p = 0; p < (int)std::size(ListAddress::Array); ++p)
		{
			const auto& player = ListAddress::Array[p];
			if (ip == player.Ip && (!NetHack::RequirePortMatch || port == player.Port))
			{
				peer = p;
				break;
			}
		}

		if (peer < 0 || !V5HostClocked::ForSequencer(payload, len))
		{
			g_leftAt = pending;
			return;
		}

		// The same datagram: nobody else reads while the lock is held.
		fromLen = sizeof(from);
		if (recvfrom(sockfd, datagram, sizeof(datagram), 0, reinterpret_cast<sockaddr*>(&from), &fromLen) != n)
			return;
		g_leftAt = ~0ul;
		++g_taken;
		V5Host::Deliver(peer, reinterpret_cast<const uint8_t*>(payload), len);
	}
}
