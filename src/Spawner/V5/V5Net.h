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
*  V5Net - the spawner's side of the V5 server-clocked tunnel transport.
*
*  Owns its own UDP socket and a network thread. The game thread hands it command blobs and
*  per-frame CRCs and takes back closed frames; everything crossing threads goes through one
*  mutex. This file deliberately knows nothing about the engine (no YRpp includes): it uses
*  winsock2, which cannot share a translation unit with the winsock.h that YRpp's windows.h
*  pulls in.
*
*  Wire format: see cncnet-server Tunnels/V5/V5Protocol.cs. The two must change together.
*/

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace V5Net
{
	// Sends a datagram to the sequencer some other way than this module's own socket.
	using SendFn = void(*)(const uint8_t* data, int len);

	struct Config
	{
		uint32_t ServerIp = 0;      // network byte order
		uint16_t ServerPort = 0;    // host byte order
		uint32_t GameId = 0;
		uint8_t  Slot = 0;
		uint64_t Token = 0;

		// Host-clocked games: the sequencer is the host's spawner, reached through the game's own
		// connection (the tunnel), or in-process on the host. Datagrams go out through Send and come
		// in through Deliver; no socket of its own.
		SendFn Send = nullptr;
		int MaxDatagram = 1200;
	};

	enum class State : int
	{
		Connecting = 0, // no WELCOME yet
		Waiting = 1,    // joined, waiting for the others
		Running = 2,
		Ended = 3,      // server ended the game
		Failed = 4,     // refused (error or start refused)
	};

	struct Blob
	{
		uint8_t House;
		std::vector<uint8_t> Data;
	};

	struct Frame
	{
		int Number;
		std::vector<Blob> Blobs;
	};

	struct Ctrl
	{
		uint8_t Type;
		std::vector<uint8_t> Payload;
	};

	struct Stats
	{
		int RttMs = -1;
		uint32_t DownReceived = 0;
		uint32_t DownLost = 0;
		uint32_t DownDuplicates = 0;
		uint32_t UpSent = 0;
		uint32_t CommandsQueued = 0;
		uint32_t CommandsAcked = 0;
		uint32_t Unacked = 0;
		uint32_t OwnClosed = 0; // of CommandsQueued, those in the closed frames taken
		int ClosedThrough = -1;
		int ServerFps = 0;
		uint32_t RelaySent = 0;
		uint32_t RelayReceived = 0;
		uint32_t BytesUp = 0;
		uint32_t BytesDown = 0;
		int LastDownAgeMs = -1;
	};

	bool Start(const Config& config);
	void Stop(uint8_t byeReason);
	bool IsStarted();

	// A datagram from the sequencer that arrived some other way (Config::Send). Any thread.
	void Deliver(const uint8_t* data, int len);

	// The slot this player goes by, once known (host-clocked games use the house).
	void SetSlot(uint8_t slot);

	// Host-clocked games: the sequencer has moved. Datagrams go out through send from now on, and
	// this player says HELLO to it again until it answers, then carries on where it was.
	void Rejoin(SendFn send);

	// Taking over from a sequencer that has gone silent (host-clocked games, V5HostClocked).
	//
	// What this player has of the stream: the closed frames through ClosedThrough, kept from just after
	// HistoryFrom (the frames themselves, executed or not), and how many of this player's own orders
	// those frames hold. Orders are numbered from 1 and every one ends up in the stream once, in order,
	// so the orders closed are exactly 1..OwnClosed.
	struct TakeoverPoint
	{
		int ClosedThrough = -1;
		uint32_t OwnClosed = 0;
		int HistoryFrom = -1;
		int ServerFps = 0;
		uint32_t ExitedHouses = 0; // houses whose EXIT is in those frames (bit mask)
	};

	// Takes no more frames, so what it reports stays true; the point it stopped at.
	TakeoverPoint TakeoverFreeze();
	// The sequencer was there after all: frames are taken again (it sends the ones missed again).
	void TakeoverThaw();
	// Follows a sequencer that took over: frames are taken again, the orders the old one acknowledged
	// that are in no closed frame this player has go out again (the new one knows which it has),
	// and the DOWN numbering, the time echo and the control ids start afresh. Then as Rejoin.
	// fresh = false: back to the old sequencer after the takeover was called off, whose control ids
	// this player has seen.
	void RejoinAfterTakeover(SendFn send, bool fresh = true);
	// Houses whose EXIT is in a closed frame this player has taken (bit mask).
	uint32_t ExitedHouses();
	// The closed frames this player has kept in (after, through], in order (event-bearing ones only).
	// False if it doesn't have all of them.
	bool GetClosedFrames(int after, int through, std::vector<Frame>& out);

	// Identity and readiness, sent in HELLO until the server starts the game.
	void SetHello(uint8_t house, uint32_t startFrame, uint32_t scenarioCrc, uint32_t contentKey, uint16_t fps,
		const std::vector<std::pair<uint8_t, uint8_t>>& slotHouses, const std::string& name, bool ready);

	State GetState();
	std::string GetError();
	int GetBaseFrame();

	// Highest frame whose contents are fully known.
	int ClosedThrough();

	// Next event-bearing frame at or below ClosedThrough, in order. False when none is ready.
	bool PopFrame(Frame& out);

	bool PopCtrl(Ctrl& out);

	void QueueCommand(std::vector<uint8_t>&& blob);
	void ReportCrc(int frame, uint32_t crc);
	void SetPacing(int executedFrame, int behind, int logicMsX10, int renderMsX10, uint8_t flags);

	// This player's desync panel is open: the sequencer waits for it rather than deciding alone.
	void SetPanelOpen(bool open);

	// Sends an uplink datagram now from the calling thread (the network thread also sends a
	// heartbeat whenever nothing has gone out for a frame's time).
	void FlushUp();

	Stats GetStats();

	// Engine-socket relay for the game's own peer traffic (chat, beacons, taunts).
	void SetRelaySocket(uintptr_t socket);
	int BuildRelayPacket(uint8_t toSlot, const char* payload, int length, char* out, int outSize);
	// Returns payload length (copied to the start of buf) and the sender slot, or -1 if buf
	// does not hold a relayed packet for this game.
	int ParseRelayDeliver(char* buf, int length, uint8_t& fromSlot);
	void NoteRelaySent();
	void NoteRelayReceived();
	uint32_t ServerIp();
	uint16_t ServerPort();

	// Messages the network thread wants logged; drained and written by the game thread so
	// the debug log is only ever touched from one thread.
	bool PopLogLine(std::string& out);
}
