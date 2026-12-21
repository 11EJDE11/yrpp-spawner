/**
*  yrpp-spawner
*
*  Copyright(C) 2023-present CnCNet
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

#include "FrameGate.h"

#include <Helpers/Macro.h>
#include <Fundamentals.h>
#include <Unsorted.h>
#include <SessionClass.h>
#include <GeneralDefinitions.h>
#include <IPXManagerClass.h>
#include <IPXConnClass.h>
#include <EventClass.h>
#include <Utilities/Debug.h>

#include <climits>

bool FrameGate::Enabled = true;

namespace
{
	int  SafeThrough[FrameGate::MaxPeers];
	bool Inited = false;
	const IPXConnClass* PeerConnections[FrameGate::MaxPeers] = {};
	int PeerIDs[FrameGate::MaxPeers] = {};
	int peerCount = -1;
	bool topologyChanged = false;

	int  lastMaxAhead = -1;
	int  lastFSR = -1;
	int  guardUntilFrame = 0;

	int  lateDataLogged = 0;

	void ClearWatermarks()
	{
		for (int i = 0; i < FrameGate::MaxPeers; ++i)
			SafeThrough[i] = INT_MIN;
	}

	void InitOnce()
	{
		if (Inited)
			return;
		ClearWatermarks();
		Inited = true;
	}

	void CheckTopology()
	{
		if (topologyChanged)
			return;

		int nconn = static_cast<int>(IPXManagerClass::Instance.NumConnections);
		if (nconn < 0) nconn = 0;
		if (nconn > FrameGate::MaxPeers) nconn = FrameGate::MaxPeers;

		// Connection[] is compacted later, so indices aren't stable player identities.
		if (peerCount < 0)
		{
			if (!nconn)
				return;
			peerCount = nconn;
			for (int i = 0; i < nconn; ++i)
			{
				const auto* connection = IPXManagerClass::Instance.Connection[i];
				PeerConnections[i] = connection;
				PeerIDs[i] = connection ? connection->ID : -1;
			}
			return;
		}

		topologyChanged = nconn != peerCount;
		for (int i = 0; i < nconn && !topologyChanged; ++i)
		{
			const auto* connection = IPXManagerClass::Instance.Connection[i];
			topologyChanged = connection != PeerConnections[i]
				|| (connection && connection->ID != PeerIDs[i]);
		}
		if (topologyChanged)
		{
			// Fall back to the engine's test for the rest of the match.
			ClearWatermarks();
			Debug::Log("[FrameGate] connections changed; using vanilla command-count gate until reset\n");
		}
	}

	void CheckEpoch(int frame, int ma, int fsr)
	{
		bool shrink = (lastMaxAhead >= 0 && ma < lastMaxAhead)
			|| (lastFSR >= 0 && fsr < lastFSR);
		if (shrink)
		{
			ClearWatermarks();
			guardUntilFrame = frame + lastMaxAhead + fsr + 4;
			Debug::Log("[FrameGate] timing shrink at frame %d: MaxAhead %d->%d FSR %d->%d, guard until frame %d\n",
				frame, lastMaxAhead, ma, lastFSR, fsr, guardUntilFrame);
		}
		lastMaxAhead = ma;
		lastFSR = fsr;
	}
}

int FrameGate::GetSafeThrough(int peer)
{
	InitOnce();
	return peer >= 0 && peer < MaxPeers ? SafeThrough[peer] : INT_MIN;
}

void FrameGate::Reset()
{
	InitOnce();
	ClearWatermarks();
	lastMaxAhead = -1;
	peerCount = -1;
	topologyChanged = false;
	lastFSR = -1;
	guardUntilFrame = 0;
	lateDataLogged = 0;
}

// True if peer i either meets vanilla's raw command-count test, or its commands
// through the current frame are provably all in hand per SafeThrough[i].
bool FrameGate::AllCommandsSatisfied(TheirSync* peers, int* gapIndex)
{
	InitOnce();
	*gapIndex = -1;

	int nconn = static_cast<int>(IPXManagerClass::Instance.NumConnections);
	if (nconn < 0) nconn = 0;
	if (nconn > MaxPeers) nconn = MaxPeers;

	if (!peers)
		peers = Peers();

	const int frame = Unsorted::CurrentFrame;
	const int ma    = Game::Network::MaxAhead;
	const int fsr   = Game::Network::FrameSendRate;

	CheckEpoch(frame, ma, fsr);
	CheckTopology();
	const bool relaxOK = Enabled && !topologyChanged && frame >= guardUntilFrame;

	bool allSat = true;
	bool relaxed = false;
	int minFrame = INT_MAX;

	for (int i = 0; i < nconn; ++i)
	{
		if (peers[i].Frame < minFrame)
			minFrame = peers[i].Frame;

		if (static_cast<unsigned int>(peers[i].CommandsReceived) >= static_cast<unsigned int>(peers[i].CommandsSent))
			continue;

		if (relaxOK && SafeThrough[i] >= frame)
		{
			relaxed = true;
			continue;
		}

		allSat = false;
		if (*gapIndex < 0)
			*gapIndex = i;
	}

	return allSat;
}

// Updates SafeThrough[peer] from one received FRAMEINFO/FRAMESYNC packet's own
// Frame + cumulative CommandCount.
void FrameGate::OnReceive(unsigned int theirEntry, const unsigned char* evBytes, int sent)
{
	InitOnce();
	if (!Enabled || !evBytes)
		return;
	CheckTopology();
	if (topologyChanged)
		return;

	const auto theirBase = reinterpret_cast<unsigned>(Peers());
	if (theirEntry < theirBase)
		return;

	const unsigned offset = theirEntry - theirBase;
	if ((offset % sizeof(TheirSync)) != 0)
		return;

	const unsigned idx = offset / sizeof(TheirSync);
	if (idx >= MaxPeers)
		return;

	const EventClass* ev = reinterpret_cast<const EventClass*>(evBytes);
	if (ev->Type != EventType::FrameInfo && ev->Type != EventType::FrameSync)
		return;

	if (Unsorted::CurrentFrame < guardUntilFrame)
		return;

	const int F = static_cast<int>(ev->Frame);

	const int C = sent;
	const int recv = reinterpret_cast<const TheirSync*>(theirEntry)->CommandsReceived;


	if (ev->Type == EventType::FrameInfo && F < Unsorted::CurrentFrame && lateDataLogged < 32)
	{
		Debug::Log("[FrameGate] late data: peer=%u stamp=%d current=%d cum=%d recv=%d safeThrough=%d\n",
			idx, F, Unsorted::CurrentFrame, C, recv, SafeThrough[idx]);
		++lateDataLogged;
	}

	if (C <= recv && (F - 1) > SafeThrough[idx])
		SafeThrough[idx] = F - 1;
}

// Replaces vanilla's command-count loop in Wait_For_Players (the raw
// recv>=sent test) with FrameGate::AllCommandsSatisfied.
DEFINE_HOOK(0x6495D5, WaitForPlayers_FrameAwareGate, 0x7)
{
	enum { Satisfied = 0x6495F9, Gapped = 0x649610 };

	const GameMode gm = SessionClass::Instance.GameMode;
	if (gm != GameMode::LAN && gm != GameMode::Internet)
		return 0;
	if (!FrameGate::Enabled)
		return 0;

	GET_STACK(TheirSync*, peers, 0x748);

	int gap = -1;
	if (FrameGate::AllCommandsSatisfied(peers, &gap))
		return Satisfied;

	R->ESI(gap);
	return Gapped;
}

int FrameGate::Unwrap_Count(int held, unsigned short count)
{
	// The count only goes up, and by far less than 32768 between packets: a small step forward from
	// the held count is new, anything else is an older packet arriving late.
	const unsigned short ahead = static_cast<unsigned short>(count - static_cast<unsigned short>(held));
	return ahead < 0x8000 ? held + ahead : held - static_cast<unsigned short>(static_cast<unsigned short>(held) - count);
}

// Each packet says how many orders its sender has sent so far. The game remembers the highest of
// these numbers and won't run a frame until it has received that many orders from the player.
// The number is only 16 bits, so after 65535 it starts again from 0. Every number after that is
// lower than the remembered 65535, so the remembered number stops going up, while the count of
// orders received keeps going up. The game then always thinks it has everything and stops waiting
// for that player. Each machine runs the frame with whatever orders it has by then: where a packet
// of a big order was lost and resent, the frame runs without it and the late orders are thrown
// away, while machines that got it in time run them, so the games no longer match. The number is
// turned back into the full count here, so a machine missing a packet waits for it again.
DEFINE_HOOK(0x64A3F9, ProcessReceivePacket_CommandCount, 0x9)
{
	enum { CountKept = 0x64A409 };

	GET(TheirSync*, their, EBP);
	GET(const unsigned char*, evBytes, EDI);

	const auto count = *reinterpret_cast<const unsigned short*>(evBytes + 0x0B);
	const int sent = FrameGate::Unwrap_Count(their->CommandsSent, count);

	FrameGate::OnReceive(reinterpret_cast<unsigned int>(their), evBytes, sent);

	if (sent > their->CommandsSent)
		their->CommandsSent = sent;

	return CountKept;
}
