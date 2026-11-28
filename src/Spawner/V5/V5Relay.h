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

#pragma once
#include <winsock.h>

// Sits in front of NetHack on the engine socket; passes straight through outside V5.
class V5Relay
{
public:
	static int WINAPI SendTo(int sockfd, char* buf, size_t len, int flags, sockaddr_in* dest_addr, int addrlen);
	static int WINAPI RecvFrom(int sockfd, char* buf, size_t len, int flags, sockaddr_in* src_addr, int* addrlen);

	// On the host's sequencer thread: takes the clients' V5 messages waiting at the head of the engine
	// socket and hands them to the sequencer. Stops at the first datagram that is the engine's.
	static void PollForSequencer();
};
