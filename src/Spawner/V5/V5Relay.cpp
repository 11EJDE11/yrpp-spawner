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

#include "V5Relay.h"
#include "V5.h"
#include "V5Net.h"
#include "V5HostClocked.h"
#include "../NetHack.h"

#include <Utilities/Debug.h>

int WINAPI V5Relay::SendTo(int sockfd, char* buf, size_t len, int flags, sockaddr_in* dest_addr, int addrlen)
{
	V5HostClocked::EngineSocket = sockfd;

	if (!V5::RelayActive)
		return NetHack::SendTo(sockfd, buf, len, flags, dest_addr, addrlen);

	const int index = dest_addr->sin_addr.s_addr - 1;
	if (index < 0 || index >= 8)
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

	for (int i = 0; i < 8; ++i)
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
