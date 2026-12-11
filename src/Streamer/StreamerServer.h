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

#include <string>
#include <vector>

// A WebSocket server for streamers' overlays, on this computer only (127.0.0.1): an OBS browser
// source connects to ws://127.0.0.1:<port>/ and asks for the game as JSON. Plain HTTP on the same
// port answers GET /state, /state/full and /match, for tools that poll, and
// GET /cameo/<type ID>.png with the type's cameo.
//
// Its own thread does the sockets; the game's thread takes what was asked for and hands back the
// answers. A port that cannot be had - in use, or reserved by Windows - leaves it off.
namespace StreamerServer
{
	bool Start(unsigned short port);
	bool IsRunning();

	void Send(int client, const std::string& text);
	void Broadcast(const std::string& text);

	// Overlays connected, and gone, since the last call.
	std::vector<int> TakeConnected();
	std::vector<int> TakeDisconnected();

	struct Message
	{
		int Client;
		std::string Text;
	};

	// What overlays sent since the last call.
	std::vector<Message> TakeMessages();

	int ClientCount();

	// GET /state, /state/full and /match: the kinds asked for since the last call, and the answers.
	std::vector<std::string> TakeDataRequests();
	void Answer(const char* kind, const std::string& text);

	// GET /cameo/<id>.png: the type IDs asked for since the last call, at most that many - the rest
	// wait for the next - and their PNGs, empty for an ID with no cameo, as the game's thread makes them.
	std::vector<std::string> TakeCameoRequests(size_t most);
	void SetCameo(const std::string& id, std::string png);
}
