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

#include <winsock2.h>
#include <ws2tcpip.h>

#include "StreamerServer.h"

#include <Utilities/Debug.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#pragma comment(lib, "ws2_32.lib")

namespace StreamerServer
{
	namespace
	{
		constexpr int MaxClients = 16;
		constexpr size_t MaxRequest = 16 * 1024;     // an HTTP request's headers
		constexpr size_t MaxMessage = 64 * 1024;     // a message from an overlay
		constexpr size_t MaxBacklog = 8 * 1024 * 1024; // unsent to a client that does not keep up

		// What one overlay may ask of the game. An overlay asks a few times a second; past this its
		// messages are dropped, so a careless or hostile page cannot keep the game's thread busy.
		constexpr int MaxMessagesPerSecond = 30;
		constexpr DWORD RequestTimeoutMs = 10000; // a connection that has not finished asking by then
		constexpr size_t MaxCameos = 4096;        // cameos made, found or not: more is not a real game's

#pragma region SHA-1 and Base64

		// For the WebSocket handshake's Sec-WebSocket-Accept: Base64 of the SHA-1 of the key and a GUID.
		void Sha1(const std::string& text, uint8_t (&digest)[20])
		{
			uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };

			std::string data = text;
			const uint64_t bits = static_cast<uint64_t>(text.size()) * 8;
			data += static_cast<char>(0x80);
			while (data.size() % 64 != 56)
				data += '\0';
			for (int i = 7; i >= 0; --i)
				data += static_cast<char>((bits >> (i * 8)) & 0xFF);

			auto rotate = [](uint32_t value, int count) { return (value << count) | (value >> (32 - count)); };

			for (size_t chunk = 0; chunk < data.size(); chunk += 64)
			{
				uint32_t w[80];
				for (int i = 0; i < 16; ++i)
				{
					const auto b = reinterpret_cast<const uint8_t*>(data.data() + chunk + i * 4);
					w[i] = (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) | (uint32_t(b[2]) << 8) | uint32_t(b[3]);
				}
				for (int i = 16; i < 80; ++i)
					w[i] = rotate(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

				uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
				for (int i = 0; i < 80; ++i)
				{
					uint32_t f, k;
					if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
					else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
					else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
					else { f = b ^ c ^ d; k = 0xCA62C1D6; }

					const uint32_t t = rotate(a, 5) + f + e + k + w[i];
					e = d; d = c; c = rotate(b, 30); b = a; a = t;
				}

				h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
			}

			for (int i = 0; i < 5; ++i)
			{
				digest[i * 4] = static_cast<uint8_t>(h[i] >> 24);
				digest[i * 4 + 1] = static_cast<uint8_t>(h[i] >> 16);
				digest[i * 4 + 2] = static_cast<uint8_t>(h[i] >> 8);
				digest[i * 4 + 3] = static_cast<uint8_t>(h[i]);
			}
		}

		std::string Base64(const uint8_t* data, size_t size)
		{
			static const char* const Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
			std::string out;
			for (size_t i = 0; i < size; i += 3)
			{
				const uint32_t n = (uint32_t(data[i]) << 16)
					| (i + 1 < size ? uint32_t(data[i + 1]) << 8 : 0)
					| (i + 2 < size ? uint32_t(data[i + 2]) : 0);
				out += Alphabet[(n >> 18) & 63];
				out += Alphabet[(n >> 12) & 63];
				out += i + 1 < size ? Alphabet[(n >> 6) & 63] : '=';
				out += i + 2 < size ? Alphabet[n & 63] : '=';
			}
			return out;
		}

#pragma endregion SHA-1 and Base64

		struct Client
		{
			int Id;
			SOCKET Socket;
			std::string In;
			std::string Out;
			std::string Fragments; // a message sent in pieces, so far
			bool WebSocket;
			bool Closing; // close once Out is sent
			std::string WaitingCameo; // GET /cameo/<id>.png, until the game's thread has made it
			std::string WaitingData;  // GET /state or /match, until the game's thread answers
			unsigned WaitingGeneration;
			DWORD WaitingSince;
			DWORD ConnectedAt;
			DWORD WindowStart; // the second its messages are counted in
			int WindowCount;
			std::string Origin; // the page's origin, if it sent an allowed one, for the CORS header
		};

		struct Outgoing
		{
			int Client; // -1: every overlay
			std::string Frame;
		};

		// Shared with the game's thread, under Lock.
		CRITICAL_SECTION Lock;
		std::vector<Outgoing> Pending;
		std::vector<int> Connected;
		std::vector<int> Disconnected;
		std::vector<Message> Received;
		std::map<std::string, std::pair<unsigned, std::string>> Answers; // by kind: how many answers so far, the last
		std::vector<std::string> DataRequests;
		std::map<std::string, std::string> Cameos; // by type ID: PNG, or empty for no such cameo
		std::vector<std::string> CameoRequests;
		constexpr DWORD CameoWaitMs = 5000;

		std::atomic<int> Clients { 0 };
		std::atomic<bool> Running { false };
		bool Tried = false;
		SOCKET Listener = INVALID_SOCKET;

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return text;
		}

		std::string TextFrame(const std::string& text, uint8_t opcode = 0x1)
		{
			std::string frame;
			frame += static_cast<char>(0x80 | opcode);
			const size_t size = text.size();
			if (size < 126)
			{
				frame += static_cast<char>(size);
			}
			else if (size < 65536)
			{
				frame += static_cast<char>(126);
				frame += static_cast<char>((size >> 8) & 0xFF);
				frame += static_cast<char>(size & 0xFF);
			}
			else
			{
				frame += static_cast<char>(127);
				for (int i = 7; i >= 0; --i)
					frame += static_cast<char>((static_cast<uint64_t>(size) >> (i * 8)) & 0xFF);
			}

			frame += text;
			return frame;
		}

		std::string HttpResponse(const char* status, const char* type, const std::string& body, const std::string& origin = {})
		{
			std::string out = std::string("HTTP/1.1 ") + status + "\r\n";
			out += std::string("Content-Type: ") + type + "\r\n";
			if (!origin.empty())
				out += "Access-Control-Allow-Origin: " + origin + "\r\n";
			out += "Cache-Control: no-store\r\n";
			out += "Connection: close\r\n";
			out += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
			out += body;
			return out;
		}

		// An HTTP request, whole: a WebSocket's opening handshake, or a plain GET.
		void HandleRequest(Client& client, const std::string& request)
		{
			const size_t lineEnd = request.find("\r\n");
			const std::string line = request.substr(0, lineEnd);
			std::string path = "/";
			if (line.compare(0, 4, "GET ") == 0)
			{
				const size_t end = line.find(' ', 4);
				path = line.substr(4, end == std::string::npos ? std::string::npos : end - 4);
			}
			else
			{
				client.Out += HttpResponse("405 Method Not Allowed", "text/plain", "GET only\n");
				client.Closing = true;
				return;
			}

			std::string key;
			std::string origin;
			std::string host;
			bool upgrade = false;
			size_t at = lineEnd;
			while (at != std::string::npos && at + 2 < request.size())
			{
				const size_t next = request.find("\r\n", at + 2);
				const std::string header = request.substr(at + 2, next == std::string::npos ? std::string::npos : next - at - 2);
				const size_t colon = header.find(':');
				if (colon != std::string::npos)
				{
					const std::string name = Lower(header.substr(0, colon));
					std::string value = header.substr(colon + 1);
					value.erase(0, value.find_first_not_of(" \t"));
					value.erase(value.find_last_not_of(" \t") + 1);
					if (name == "upgrade" && Lower(value) == "websocket")
						upgrade = true;
					else if (name == "sec-websocket-key")
						key = value;
					else if (name == "origin")
						origin = Lower(value);
					else if (name == "host")
						host = Lower(value);
				}

				at = next;
			}

			// Any web page can reach 127.0.0.1, so only the overlay's own pages are answered: those opened from
			// a file (origin "null"), OBS's "Local file" pages, and programs that send no origin. A site that
			// points its own name at 127.0.0.1 sends no origin for its own requests, so the host must be this
			// computer's address too.
			const std::string hostName = host.substr(0, host.rfind(':') == std::string::npos ? std::string::npos : host.rfind(':'));
			const bool allowedOrigin = origin.empty() || origin == "null" || origin == "file://" || origin == "http://absolute";
			const bool allowedHost = host.empty() || hostName == "127.0.0.1" || hostName == "localhost";
			if (!allowedOrigin || !allowedHost)
			{
				Debug::Log("[Streamer] refused a request from origin \"%s\", host \"%s\"\n", origin.c_str(), host.c_str());
				client.Out += HttpResponse("403 Forbidden", "text/plain", "Only the overlay's own pages may use the feed\n");
				client.Closing = true;
				return;
			}

			client.Origin = origin;

			if (upgrade && !key.empty())
			{
				uint8_t digest[20];
				Sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", digest);
				client.Out += "HTTP/1.1 101 Switching Protocols\r\n"
					"Upgrade: websocket\r\n"
					"Connection: Upgrade\r\n"
					"Sec-WebSocket-Accept: " + Base64(digest, sizeof(digest)) + "\r\n\r\n";
				client.WebSocket = true;
				++Clients;

				EnterCriticalSection(&Lock);
				Connected.push_back(client.Id);
				LeaveCriticalSection(&Lock);
				return;
			}

			// A cameo: made by the game's thread, which may take a frame or two.
			if (path.compare(0, 7, "/cameo/") == 0 && path.size() > 11 && path.compare(path.size() - 4, 4, ".png") == 0)
			{
				const std::string id = path.substr(7, path.size() - 11);
				const bool valid = id.size() < 32 && std::all_of(id.begin(), id.end(), [](unsigned char c)
				{
					return std::isalnum(c) || c == '_' || c == '-';
				});

				if (!valid)
				{
					client.Out += HttpResponse("404 Not Found", "text/plain", "Not found\n", client.Origin);
					client.Closing = true;
					return;
				}

				EnterCriticalSection(&Lock);
				const bool known = Cameos.count(id) != 0;
				const bool full = !known && Cameos.size() >= MaxCameos;
				if (!known && !full && std::find(CameoRequests.begin(), CameoRequests.end(), id) == CameoRequests.end())
					CameoRequests.push_back(id);
				LeaveCriticalSection(&Lock);

				if (full)
				{
					client.Out += HttpResponse("404 Not Found", "text/plain", "Not found\n", client.Origin);
					client.Closing = true;
					return;
				}

				client.WaitingCameo = id;
				client.WaitingSince = GetTickCount();
				return;
			}

			// The state or the match: asked of the game's thread, which answers on its next frame.
			const std::string kind = path.size() > 1 ? path.substr(1, path.find('?') - 1) : std::string();
			if (kind == "state" || kind == "state/full" || kind == "match")
			{
				EnterCriticalSection(&Lock);
				client.WaitingGeneration = Answers[kind].first;
				if (std::find(DataRequests.begin(), DataRequests.end(), kind) == DataRequests.end())
					DataRequests.push_back(kind);
				LeaveCriticalSection(&Lock);

				client.WaitingData = kind;
				client.WaitingSince = GetTickCount();
				return;
			}

			if (kind.empty())
				client.Out += HttpResponse("200 OK", "text/plain; charset=utf-8",
					"CnCNet streamer feed. Connect a WebSocket to this address, or GET /match, /state or /state/full.\n", client.Origin);
			else
				client.Out += HttpResponse("404 Not Found", "text/plain", "Not found\n", client.Origin);

			client.Closing = true;
		}

		// Frames from an overlay: masked, as clients send them. False to close.
		bool HandleFrames(Client& client)
		{
			for (;;)
			{
				const auto data = reinterpret_cast<const uint8_t*>(client.In.data());
				const size_t available = client.In.size();
				if (available < 2)
					return true;

				const bool fin = (data[0] & 0x80) != 0;
				const uint8_t opcode = data[0] & 0x0F;
				const bool masked = (data[1] & 0x80) != 0;
				uint64_t length = data[1] & 0x7F;
				size_t header = 2;
				if (length == 126)
				{
					if (available < 4)
						return true;
					length = (uint64_t(data[2]) << 8) | data[3];
					header = 4;
				}
				else if (length == 127)
				{
					if (available < 10)
						return true;
					length = 0;
					for (int i = 0; i < 8; ++i)
						length = (length << 8) | data[2 + i];
					header = 10;
				}

				if (!masked || length > MaxMessage)
					return false;

				if (available < header + 4 + length)
					return true;

				const uint8_t* mask = data + header;
				std::string payload(static_cast<size_t>(length), '\0');
				for (size_t i = 0; i < length; ++i)
					payload[i] = static_cast<char>(data[header + 4 + i] ^ mask[i % 4]);

				client.In.erase(0, header + 4 + static_cast<size_t>(length));

				switch (opcode)
				{
				case 0x0: // a message's next piece
				case 0x1: // text
				case 0x2: // binary: taken as text
					client.Fragments += payload;
					if (client.Fragments.size() > MaxMessage)
						return false;

					if (fin)
					{
						const DWORD now = GetTickCount();
						if (now - client.WindowStart >= 1000)
						{
							client.WindowStart = now;
							client.WindowCount = 0;
						}

						if (++client.WindowCount <= MaxMessagesPerSecond)
						{
							EnterCriticalSection(&Lock);
							Received.push_back({ client.Id, std::move(client.Fragments) });
							LeaveCriticalSection(&Lock);
						}

						client.Fragments.clear();
					}
					break;

				case 0x8: // close: answered, then closed
					client.Out += TextFrame(payload.substr(0, std::min<size_t>(payload.size(), 2)), 0x8);
					client.Closing = true;
					return true;

				case 0x9: // ping
					client.Out += TextFrame(payload, 0xA);
					break;

				default: // pong, and anything else
					break;
				}
			}
		}

		void CloseClient(Client& client)
		{
			if (client.WebSocket)
			{
				--Clients;
				EnterCriticalSection(&Lock);
				Disconnected.push_back(client.Id);
				LeaveCriticalSection(&Lock);
			}

			closesocket(client.Socket);
			client.Socket = INVALID_SOCKET;
		}

		DWORD WINAPI Run(LPVOID)
		{
			std::vector<Client> clients;
			int nextId = 1;
			char buffer[16 * 1024];

			for (;;)
			{
				fd_set readable, writable;
				FD_ZERO(&readable);
				FD_ZERO(&writable);
				FD_SET(Listener, &readable);
				for (const auto& client : clients)
				{
					FD_SET(client.Socket, &readable);
					if (!client.Out.empty())
						FD_SET(client.Socket, &writable);
				}

				timeval wait { 0, 15 * 1000 };
				const int ready = select(0, &readable, &writable, nullptr, &wait);
				if (ready == SOCKET_ERROR)
				{
					Sleep(15);
					continue;
				}

				if (FD_ISSET(Listener, &readable))
				{
					const SOCKET socket = accept(Listener, nullptr, nullptr);
					if (socket != INVALID_SOCKET)
					{
						if (static_cast<int>(clients.size()) >= MaxClients)
						{
							closesocket(socket);
						}
						else
						{
							u_long nonBlocking = 1;
							ioctlsocket(socket, FIONBIO, &nonBlocking);
							BOOL noDelay = TRUE;
							setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
							const DWORD now = GetTickCount();
							clients.push_back({ nextId++, socket, {}, {}, {}, false, false, {}, {}, 0, 0, now, now, 0, {} });
						}
					}
				}

				for (auto& client : clients)
				{
					if (client.Socket == INVALID_SOCKET || !FD_ISSET(client.Socket, &readable))
						continue;

					const int received = recv(client.Socket, buffer, sizeof(buffer), 0);
					if (received <= 0)
					{
						if (received == 0 || WSAGetLastError() != WSAEWOULDBLOCK)
							CloseClient(client);
						continue;
					}

					if (client.Closing)
						continue;

					client.In.append(buffer, received);
					if (!client.WebSocket)
					{
						const size_t end = client.In.find("\r\n\r\n");
						if (end == std::string::npos)
						{
							if (client.In.size() > MaxRequest)
								CloseClient(client);
							continue;
						}

						const std::string request = client.In.substr(0, end + 2);
						client.In.erase(0, end + 4);
						HandleRequest(client, request);
					}

					if (client.WebSocket && !HandleFrames(client))
						CloseClient(client);
				}

				// A connection still not done asking - a request never finished, or never sent - frees its
				// place for another.
				for (auto& client : clients)
				{
					if (client.Socket != INVALID_SOCKET && !client.WebSocket && client.WaitingCameo.empty()
						&& client.WaitingData.empty() && !client.Closing && GetTickCount() - client.ConnectedAt > RequestTimeoutMs)
					{
						CloseClient(client);
					}
				}

				// Cameos the game's thread has made.
				for (auto& client : clients)
				{
					if (client.Socket == INVALID_SOCKET || client.WaitingCameo.empty())
						continue;

					bool made = false;
					std::string png;
					EnterCriticalSection(&Lock);
					if (const auto it = Cameos.find(client.WaitingCameo); it != Cameos.end())
					{
						made = true;
						png = it->second;
					}
					LeaveCriticalSection(&Lock);

					if (made)
					{
						client.Out += png.empty()
							? HttpResponse("404 Not Found", "text/plain", "No such cameo\n", client.Origin)
							: HttpResponse("200 OK", "image/png", png, client.Origin);
					}
					else if (GetTickCount() - client.WaitingSince < CameoWaitMs)
					{
						continue;
					}
					else
					{
						client.Out += HttpResponse("503 Service Unavailable", "text/plain", "The game is not running\n", client.Origin);
					}

					client.WaitingCameo.clear();
					client.Closing = true;
				}

				// The state or match the game's thread answered with.
				for (auto& client : clients)
				{
					if (client.Socket == INVALID_SOCKET || client.WaitingData.empty())
						continue;

					bool answered = false;
					std::string body;
					EnterCriticalSection(&Lock);
					if (const auto it = Answers.find(client.WaitingData); it != Answers.end() && it->second.first != client.WaitingGeneration)
					{
						answered = true;
						body = it->second.second;
					}
					LeaveCriticalSection(&Lock);

					if (answered)
						client.Out += HttpResponse("200 OK", "application/json; charset=utf-8", body, client.Origin);
					else if (GetTickCount() - client.WaitingSince < CameoWaitMs)
						continue;
					else
						client.Out += HttpResponse("503 Service Unavailable", "text/plain", "The game is not running\n", client.Origin);

					client.WaitingData.clear();
					client.Closing = true;
				}

				// What the game's thread has for the overlays.
				std::vector<Outgoing> pending;
				EnterCriticalSection(&Lock);
				pending.swap(Pending);
				LeaveCriticalSection(&Lock);

				for (const auto& message : pending)
				{
					for (auto& client : clients)
					{
						if (client.Socket == INVALID_SOCKET || !client.WebSocket || client.Closing)
							continue;

						if (message.Client < 0 || message.Client == client.Id)
							client.Out += message.Frame;
					}
				}

				for (auto& client : clients)
				{
					if (client.Socket == INVALID_SOCKET || client.Out.empty())
						continue;

					if (client.Out.size() > MaxBacklog)
					{
						CloseClient(client);
						continue;
					}

					const int sent = send(client.Socket, client.Out.data(), static_cast<int>(std::min<size_t>(client.Out.size(), 1 << 20)), 0);
					if (sent > 0)
						client.Out.erase(0, sent);
					else if (sent == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK)
						CloseClient(client);
				}

				for (auto& client : clients)
				{
					if (client.Socket != INVALID_SOCKET && client.Closing && client.Out.empty())
						CloseClient(client);
				}

				clients.erase(std::remove_if(clients.begin(), clients.end(),
					[](const Client& client) { return client.Socket == INVALID_SOCKET; }), clients.end());
			}
		}

		void Queue(int client, const std::string& text)
		{
			if (!Running || Clients <= 0)
				return;

			std::string frame = TextFrame(text);
			EnterCriticalSection(&Lock);
			Pending.push_back({ client, std::move(frame) });
			LeaveCriticalSection(&Lock);
		}
	}

	bool Start(unsigned short port)
	{
		if (Tried)
			return Running;

		Tried = true;
		InitializeCriticalSection(&Lock);

		WSADATA data;
		if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
		{
			Debug::Log("[Streamer] Winsock would not start\n");
			return false;
		}

		Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (Listener == INVALID_SOCKET)
		{
			Debug::Log("[Streamer] no socket: %d\n", WSAGetLastError());
			return false;
		}

		// No other program may take the port from under it.
		BOOL exclusive = TRUE;
		setsockopt(Listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));

		// This computer only: nothing on the network can connect, and Windows' firewall does not ask.
		sockaddr_in address {};
		address.sin_family = AF_INET;
		address.sin_port = htons(port);
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (bind(Listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR
			|| listen(Listener, SOMAXCONN) == SOCKET_ERROR)
		{
			Debug::Log("[Streamer] port %u could not be had (%d): the feed is off\n", port, WSAGetLastError());
			closesocket(Listener);
			Listener = INVALID_SOCKET;
			return false;
		}

		u_long nonBlocking = 1;
		ioctlsocket(Listener, FIONBIO, &nonBlocking);

		const HANDLE thread = CreateThread(nullptr, 0, Run, nullptr, 0, nullptr);
		if (!thread)
		{
			closesocket(Listener);
			Listener = INVALID_SOCKET;
			return false;
		}

		CloseHandle(thread);
		Running = true;
		Debug::Log("[Streamer] feed on ws://127.0.0.1:%u/\n", port);
		return true;
	}

	bool IsRunning() { return Running; }

	void Send(int client, const std::string& text) { Queue(client, text); }

	void Broadcast(const std::string& text) { Queue(-1, text); }

	std::vector<std::string> TakeDataRequests()
	{
		std::vector<std::string> out;
		if (!Running)
			return out;

		EnterCriticalSection(&Lock);
		out.swap(DataRequests);
		LeaveCriticalSection(&Lock);
		return out;
	}

	void Answer(const char* kind, const std::string& text)
	{
		EnterCriticalSection(&Lock);
		auto& answer = Answers[kind];
		++answer.first;
		answer.second = text;
		LeaveCriticalSection(&Lock);
	}

	std::vector<int> TakeDisconnected()
	{
		std::vector<int> out;
		if (!Running)
			return out;

		EnterCriticalSection(&Lock);
		out.swap(Disconnected);
		LeaveCriticalSection(&Lock);
		return out;
	}

	std::vector<int> TakeConnected()
	{
		std::vector<int> out;
		if (!Running)
			return out;

		EnterCriticalSection(&Lock);
		out.swap(Connected);
		LeaveCriticalSection(&Lock);
		return out;
	}

	std::vector<Message> TakeMessages()
	{
		std::vector<Message> out;
		if (!Running)
			return out;

		EnterCriticalSection(&Lock);
		out.swap(Received);
		LeaveCriticalSection(&Lock);
		return out;
	}

	int ClientCount() { return Clients; }

	std::vector<std::string> TakeCameoRequests(size_t most)
	{
		std::vector<std::string> out;
		if (!Running)
			return out;

		EnterCriticalSection(&Lock);
		const size_t count = std::min(most, CameoRequests.size());
		out.assign(CameoRequests.begin(), CameoRequests.begin() + count);
		CameoRequests.erase(CameoRequests.begin(), CameoRequests.begin() + count);
		LeaveCriticalSection(&Lock);
		return out;
	}

	void SetCameo(const std::string& id, std::string png)
	{
		EnterCriticalSection(&Lock);
		Cameos[id] = std::move(png);
		LeaveCriticalSection(&Lock);
	}
}
