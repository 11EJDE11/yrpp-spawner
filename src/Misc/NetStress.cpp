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

// Dev-only network stress test. Gives the local player's units random orders through the click path
// (TechnoClass::ClickedMission queues a MegaMission event), so they reach the other players like real
// orders and a late one shows up as a desync. Driven by a [NetStress] section in spawn.ini:
//   Interval=N   frames between order bursts (0 = off)
//   Orders=N     units given the burst's order (default 8)
//   Radius=N     cells a move order goes from the unit (default 12)
//   Seed=N       seed for this player's choices, mixed with its house index
//   EndFrame=F   send an exit at frame F, so both players stop at the same point
//   DesyncChoice=load|continue|quit   what the game master picks in the desync dialog by itself
//   BeaconFrame=F  beacons, from frame F (BeaconTest below); BeaconAll=1 in a skirmish places one for every
//                house, allied to the player, to see them drawn (BeaconAll=2: not allied, for a replay)
//   ChatFrame=F  at frame F the player types "chat <house>" to everyone, through the game's own chat input
//   DesyncFrame=F, DesyncHouse=N   house N draws one extra scenario random number at frame F (off unless set), which
//                the sync CRC hashes: a control that a desync is detected and logged

#include <Utilities/Macro.h>
#include <Utilities/Debug.h>
#include <Replay/ReplaySystem.h>
#include <Spawner/NetDiagnostics.h>
#include <Spawner/PacketBundling.h>
#include <Spawner/FastRetransmit.h>
#include <Spawner/PlayerLimit.h>
#include <UI/DesyncDialog.h>
#include <UI/DesyncDialog.Resource.h>
#include <BeaconClass.h>
#include <BeaconManagerClass.h>
#include <CellClass.h>
#include <EventClass.h>
#include <FootClass.h>
#include <HouseClass.h>
#include <IPXConnClass.h>
#include <IPXManagerClass.h>
#include <MapClass.h>
#include <MessageListClass.h>
#include <ScenarioClass.h>
#include <SessionClass.h>
#include <Unsorted.h>

#include <cmath>
#include <random>
#include <string>
#include <vector>

namespace NetStress
{
	struct
	{
		bool Loaded;
		int Interval;
		int Orders;
		int Radius;
		int Seed;
		int EndFrame;
		int DesyncFrame;
		int DesyncHouse;
		bool DesyncRepeat;
		int SyncDumpFrame;
		bool SyncDumpRestore;
		int LeaveFrame;
		int BusyMs;       // extra work per frame (a slow PC: raises the engine's Process figure)
		int BusyJitterMs;
		int BusyFrom;
		int BusyTo;
		wchar_t LeaveName[32];
		int CrashFrame;
		wchar_t CrashName[32];
		int RenderBusyMs; // extra time in each drawn frame (a PC slow at drawing, as most slow PCs are)
		int WaitQuitMs;   // WaitQuitName clicks Leave on the wait dialog once it has waited this long
		wchar_t WaitQuitName[32];
		bool WaitQuitSilent; // the control: the quitter leaves without a word, as before
		int SwitchHoldLate; // V5's hold before a switch from the lockstep starts this many frames late
		bool LeaveDestruct; // the leaver quits as the in-game menu does: DESTRUCT, then EXIT
		int BeaconFrame;
		int ChatFrame;
		int BeaconAll;
		int SaveFrame;      // SaveName saves the game, as the in-game menu's Save does (a SAVEGAME event)
		wchar_t SaveName[32];
	} Config;
	bool SaveSent = false;

	std::mt19937 Generator;
	int LastFrame = -1;
	bool DesyncDone = false;
	int OrdersSent = 0;
	int BurstsSent = 0;
	bool ExitSent = false;

	void LoadConfig()
	{
		Config.Loaded = true;
		char path[MAX_PATH];
		GetFullPathNameA("spawn.ini", MAX_PATH, path, nullptr);
		Config.Interval = GetPrivateProfileIntA("NetStress", "Interval", 0, path);
		Config.Orders = GetPrivateProfileIntA("NetStress", "Orders", 8, path);
		Config.Radius = GetPrivateProfileIntA("NetStress", "Radius", 12, path);
		Config.Seed = GetPrivateProfileIntA("NetStress", "Seed", 1, path);
		Config.EndFrame = GetPrivateProfileIntA("NetStress", "EndFrame", 0, path);
		// LeaveFrame=F, LeaveName=N: player N leaves at frame F; the others go on to EndFrame.
		Config.LeaveFrame = GetPrivateProfileIntA("NetStress", "LeaveFrame", 0, path);
		Config.BusyMs = GetPrivateProfileIntA("NetStress", "BusyMs", 0, path);
		Config.BusyJitterMs = GetPrivateProfileIntA("NetStress", "BusyJitterMs", 0, path);
		Config.BusyFrom = GetPrivateProfileIntA("NetStress", "BusyFrom", 0, path);
		Config.BusyTo = GetPrivateProfileIntA("NetStress", "BusyTo", 0x7FFFFFFF, path);
		// Between BusyFrom and BusyTo too.
		Config.RenderBusyMs = GetPrivateProfileIntA("NetStress", "RenderBusyMs", 0, path);
		GetPrivateProfileStringW(L"NetStress", L"LeaveName", L"", Config.LeaveName, (DWORD)std::size(Config.LeaveName),
			std::wstring(path, path + strlen(path)).c_str());
		// CrashFrame=F, CrashName=N: player N's game crashes at frame F (an access violation), as a real crash would.
		Config.CrashFrame = GetPrivateProfileIntA("NetStress", "CrashFrame", 0, path);
		GetPrivateProfileStringW(L"NetStress", L"CrashName", L"", Config.CrashName, (DWORD)std::size(Config.CrashName),
			std::wstring(path, path + strlen(path)).c_str());
		// WaitQuitMs=T, WaitQuitName=N: player N clicks Leave Game on the wait dialog after waiting T ms.
		Config.WaitQuitMs = GetPrivateProfileIntA("NetStress", "WaitQuitMs", 0, path);
		GetPrivateProfileStringW(L"NetStress", L"WaitQuitName", L"", Config.WaitQuitName, (DWORD)std::size(Config.WaitQuitName),
			std::wstring(path, path + strlen(path)).c_str());
		Config.WaitQuitSilent = GetPrivateProfileIntA("NetStress", "WaitQuitSilent", 0, path) != 0;
		// SwitchHoldLate=N: orders go out through the lockstep for N frames past where V5 starts holding
		// them, so some are scheduled past the switch (what a MaxAhead rise just before it does).
		Config.SwitchHoldLate = GetPrivateProfileIntA("NetStress", "SwitchHoldLate", 0, path);
		// LeaveDestruct=1: the leaver sends DESTRUCT before its EXIT, as quitting from the in-game menu does.
		Config.LeaveDestruct = GetPrivateProfileIntA("NetStress", "LeaveDestruct", 0, path) != 0;
		// SaveFrame=F, SaveName=N: player N saves the game at frame F, as the in-game menu's Save does.
		Config.SaveFrame = GetPrivateProfileIntA("NetStress", "SaveFrame", 0, path);
		Config.BeaconFrame = GetPrivateProfileIntA("NetStress", "BeaconFrame", 0, path);
		Config.ChatFrame = GetPrivateProfileIntA("NetStress", "ChatFrame", 0, path);
		Config.BeaconAll = GetPrivateProfileIntA("NetStress", "BeaconAll", 0, path);
		GetPrivateProfileStringW(L"NetStress", L"SaveName", L"", Config.SaveName, (DWORD)std::size(Config.SaveName),
			std::wstring(path, path + strlen(path)).c_str());
		Config.DesyncFrame = GetPrivateProfileIntA("NetStress", "DesyncFrame", -1, path);
		Config.DesyncHouse = GetPrivateProfileIntA("NetStress", "DesyncHouse", 0, path);
		// Once by default, as a one-off fault would; every time the frame comes round (after a load) with this.
		Config.DesyncRepeat = GetPrivateProfileIntA("NetStress", "DesyncRepeat", 0, path) != 0;
		// Playback only: write the sync-debug dump on this frame, as a detected desync does.
		Config.SyncDumpFrame = GetPrivateProfileIntA("NetStress", "SyncDumpFrame", -1, path);
		// ...and put the scenario random number generator back afterwards, as the desync handler does.
		Config.SyncDumpRestore = GetPrivateProfileIntA("NetStress", "SyncDumpRestore", 0, path) != 0;
		// What the game master picks in the desync dialog by itself: load, continue or quit.
		char choice[16];
		GetPrivateProfileStringA("NetStress", "DesyncChoice", "", choice, sizeof(choice), path);
		DesyncDialogClass::TestAutoDecision = !_stricmp(choice, "load") ? IDC_DESYNC_LOAD
			: !_stricmp(choice, "continue") ? IDC_DESYNC_CONTINUE
			: !_stricmp(choice, "quit") ? IDC_DESYNC_QUIT : 0;
	}

	int Roll(int count)
	{
		return static_cast<int>(Generator() % static_cast<unsigned int>(count));
	}

	CellClass* CellNear(const CellStruct& origin, int radius)
	{
		for (int attempt = 0; attempt < 8; ++attempt)
		{
			const CellStruct cell {
				static_cast<short>(origin.X + Roll(radius * 2 + 1) - radius),
				static_cast<short>(origin.Y + Roll(radius * 2 + 1) - radius) };

			if (MapClass::Instance.IsWithinUsableArea(cell, true))
				return MapClass::Instance.GetCellAt(cell);
		}

		return nullptr;
	}

	void Burst(HouseClass* pPlayer)
	{
		std::vector<FootClass*> own;
		std::vector<TechnoClass*> enemies;

		for (auto const pFoot : FootClass::Array)
		{
			if (pFoot->Owner == pPlayer && pFoot->IsAlive && pFoot->IsOnMap && !pFoot->InLimbo && pFoot->IsSelectable())
				own.push_back(pFoot);
		}

		for (auto const pTechno : TechnoClass::Array)
		{
			if (pTechno->IsAlive && pTechno->IsOnMap && !pTechno->InLimbo && !pTechno->Owner->Type->MultiplayPassive
				&& !pPlayer->IsAlliedWith(pTechno->Owner))
				enemies.push_back(pTechno);
		}

		if (own.empty())
			return;

		// One order for a group, as a player gives one: move near the first unit, attack-move
		// towards an enemy, attack an enemy, or guard where they are.
		const int mode = Roll(10);
		TechnoClass* const pEnemy = enemies.empty() ? nullptr : enemies[Roll(static_cast<int>(enemies.size()))];
		FootClass* const pLead = own[Roll(static_cast<int>(own.size()))];

		Mission mission = Mission::Move;
		ObjectClass* pTarget = nullptr;
		CellClass* pCell = nullptr;

		if (mode < 4 || !pEnemy)
		{
			pCell = CellNear(pLead->GetMapCoords(), Config.Radius);
		}
		else if (mode < 7)
		{
			mission = Mission::AttackMove;
			pCell = CellNear(pEnemy->GetMapCoords(), 4);
		}
		else if (mode < 9)
		{
			mission = Mission::Attack;
			pTarget = pEnemy;
		}
		else
		{
			mission = Mission::Area_Guard;
			pCell = pLead->GetCell();
		}

		if (!pTarget && !pCell)
			return;

		const int count = std::min(Config.Orders, static_cast<int>(own.size()));
		for (int i = 0; i < count; ++i)
		{
			// A partial shuffle picks the group.
			std::swap(own[i], own[i + Roll(static_cast<int>(own.size()) - i)]);
			if (own[i]->ClickedMission(mission, pTarget, pCell, pCell))
				++OrdersSent;
		}

		++BurstsSent;
	}
}

// A PC slow at drawing: called inside the timed render (RenderSkip's hook at 0x55D8F2), so the time
// counts as drawing, and a dropped render drops it too.
void NetStress_RenderBusy()
{
	using namespace NetStress;

	if (!Config.Loaded)
		LoadConfig();

	const int frame = Unsorted::CurrentFrame;
	if (Config.RenderBusyMs <= 0 || frame < Config.BusyFrom || frame > Config.BusyTo || !SessionClass::IsMultiplayer())
		return;

	LARGE_INTEGER f, t0, t;
	QueryPerformanceFrequency(&f);
	QueryPerformanceCounter(&t0);
	do { QueryPerformanceCounter(&t); } while ((t.QuadPart - t0.QuadPart) * 1000 < (long long)Config.RenderBusyMs * f.QuadPart);
}

// Called from Call_Back, which the wait for players runs too: once this player has waited long enough,
// its Leave Game button is clicked (the dialog's result, dword_B04468 = 2, Wait_For_Players returns 8).
void NetStress_WaitQuit(unsigned long waitedMs)
{
	using namespace NetStress;

	if (!Config.Loaded)
		LoadConfig();

	auto const pPlayer = HouseClass::CurrentPlayer;
	if (Config.WaitQuitMs <= 0 || waitedMs < static_cast<unsigned long>(Config.WaitQuitMs) || !Config.WaitQuitName[0]
		|| !pPlayer || _wcsicmp(pPlayer->UIName, Config.WaitQuitName) != 0 || !SessionClass::IsMultiplayer())
		return;

	static bool logged = false;
	if (!logged)
	{
		logged = true;
		Debug::Log("[NetStress] Clicking Leave Game on the wait dialog after %lu ms at frame %d.\n", waitedMs,
			(int)Unsorted::CurrentFrame);
	}
	*reinterpret_cast<int*>(0xB04468) = 2;
}

// Test only: how many frames late V5's hold before a switch starts (0 = on time).
int NetStress_SwitchHoldLate()
{
	using namespace NetStress;
	if (!Config.Loaded)
		LoadConfig();
	return Config.SwitchHoldLate;
}

// Test only: whether a player leaving from the wait dialog stays silent (the old way, for a control).
bool NetStress_LeaveSilently()
{
	using namespace NetStress;
	if (!Config.Loaded)
		LoadConfig();
	return Config.WaitQuitSilent;
}

// Main_Loop after the message list update, outside the game logic, where clicks are handled.
namespace NetStress
{
	CoordStruct BaseCoord(const HouseClass* pHouse, int dx)
	{
		const CellStruct cell = pHouse->GetBaseCenter();
		return { (cell.X + dx) * 256 + 128, cell.Y * 256 + 128, 0 };
	}

	BeaconClass* OwnBeacon(int house, int slot)
	{
		return PlayerLimit::BeaconSlot(house, slot);
	}

	// Beacons the way a player makes them, through BeaconManagerClass, so they reach the others as the
	// game's own beacon packets: at F the player places one at its base, at F+30 a second beside it, at
	// F+60 it labels the first ("Beacon <house>"), at F+90 it deletes the second; at F+150 every player logs
	// the beacons it holds: each player's house should have exactly one, labelled.
	void BeaconTest(HouseClass* pPlayer, int frame)
	{
		const int start = Config.BeaconFrame;
		if (start <= 0 || frame < start || frame > start + 150)
			return;

		auto& manager = BeaconManagerClass::Instance;
		const int me = pPlayer->ArrayIndex;
		const bool observer = HouseClass::IsCurrentPlayerObserver();
		const auto select = [](BeaconClass* pBeacon)
		{
			if (pBeacon)
				pBeacon->Bitfield |= static_cast<byte>(BeaconClass::Flag::Selected);
			return pBeacon != nullptr;
		};

		if (frame == start)
		{
			if (Config.BeaconAll && !SessionClass::IsMultiplayer())
			{
				for (auto pHouse : HouseClass::Array)
				{
					if (!pHouse->Type->MultiplayPassive && pHouse != pPlayer)
					{
						if (Config.BeaconAll != 2) // 2: no alliances (they are not events, so a replay would differ)
						{
							pPlayer->MakeAlly(pHouse, false);
							pHouse->MakeAlly(pPlayer, false);
						}
						// In a ring round the player's base, to be seen in one screen.
						const double angle = pHouse->ArrayIndex * 6.2831853 / HouseClass::Array.Count;
						const CellStruct base = pPlayer->GetBaseCenter();
						const CoordStruct ring { (base.X + static_cast<int>(7 * std::cos(angle))) * 256 + 128,
							(base.Y + static_cast<int>(7 * std::sin(angle))) * 256 + 128, 0 };
						manager.PlaceBeacon(pHouse->ArrayIndex, ring, -1);
						wchar_t text[32];
						swprintf_s(text, L"Beacon %d", pHouse->ArrayIndex);
						manager.EditBeaconMessage(text, pHouse->ArrayIndex, 0, false);
					}
				}
			}
			if (!observer)
				manager.PlaceBeacon(me, BaseCoord(pPlayer, 0), -1);
		}
		else if (frame == start + 30 && !observer)
		{
			manager.PlaceBeacon(me, BaseCoord(pPlayer, 3), -1);
		}
		else if (frame == start + 60 && !observer)
		{
			if (select(OwnBeacon(me, 0)))
			{
				wchar_t text[32];
				swprintf_s(text, L"Beacon %d", me);
				manager.EditBeaconMessage(text, -1, -1, true);
				OwnBeacon(me, 0)->Bitfield &= ~static_cast<byte>(BeaconClass::Flag::Selected);
			}
		}
		else if (frame == start + 90 && !observer)
		{
			if (select(OwnBeacon(me, 1)))
				manager.DeleteBeacon(-1, -1);
		}
		else if (frame == start + 150)
		{
			std::string line;
			int houses = 0, right = 0;
			for (int house = 0; house < PlayerLimit::BeaconHouses(); ++house)
			{
				int count = 0;
				const BeaconClass* pFirst = nullptr;
				for (int slot = 0; slot < 3; ++slot)
				{
					if (auto pBeacon = PlayerLimit::BeaconSlot(house, slot))
					{
						++count;
						if (!pFirst)
							pFirst = pBeacon;
					}
				}
				if (!count)
					continue;

				wchar_t expected[32];
				swprintf_s(expected, L"Beacon %d", house);
				const bool ok = count == 1 && pFirst->HouseID == house && wcscmp(pFirst->Text, expected) == 0;
				++houses;
				right += ok ? 1 : 0;
				char part[48];
				sprintf_s(part, " %d:%d%s", house, count, ok ? "" : "!");
				line += part;
			}
			Debug::Log("[PlayerLimit] beacon test: %d houses with beacons, %d right (one, labelled), allocated %d:%s\n",
				houses, right, manager.AllocatedCount, line.c_str());
		}
	}
}

namespace NetStress
{
	// The keys go through Message_Input (0x55E420), as the main loop passes it the keyboard's: '\' opens
	// the prompt to everyone, then the text, then Enter sends it.
	void PressKey(short key)
	{
		reinterpret_cast<void(__fastcall*)(short*)>(0x55E420)(&key);
	}

	void ChatTest(HouseClass* pPlayer, int frame)
	{
		if (Config.ChatFrame <= 0 || frame != Config.ChatFrame || HouseClass::IsCurrentPlayerObserver())
			return;

		char text[32];
		sprintf_s(text, "CHAT %d", pPlayer->ArrayIndex);
		Debug::Log("[NetStress] Typing \"%s\" to everyone at frame %d.\n", text, frame);
		PressKey(0xDC); // VK_OEM_5, the '\' key
		Debug::Log("[NetStress] Chat prompt open: %d, scope %d\n", MessageListClass::Instance.IsEdit ? 1 : 0, MessageListClass::ChatScope);
		// The text as the IME gives it: MessageListClass::Input (0x5D4510) with each character.
		for (const char* p = text; *p; ++p)
		{
			short none = 0;
			reinterpret_cast<int(__fastcall*)(MessageListClass*, void*, short*, unsigned short)>(0x5D4510)(
				&MessageListClass::Instance, nullptr, &none, static_cast<unsigned short>(*p));
		}
		Debug::Log("[NetStress] Chat typed: \"%ls\"\n", MessageListClass::Instance.EditBuffer);
		PressKey(VK_RETURN);
		Debug::Log("[NetStress] Chat after Enter: prompt open %d\n", MessageListClass::Instance.IsEdit ? 1 : 0);
	}
}

DEFINE_HOOK(0x55DDAA, MainLoop_NetStress, 0x5)
{
	using namespace NetStress;

	if (!Config.Loaded)
		LoadConfig();

	auto const pPlayer = HouseClass::CurrentPlayer;
	const int frame = Unsorted::CurrentFrame;

	// MPDebug=1: the multiplayer debug panel on (as -MPDEBUG and its hotkey), for watching a rig game.
	static int mpDebug = -1;
	if (mpDebug < 0)
	{
		mpDebug = GetPrivateProfileIntA("NetStress", "MPDebug", 0, ".\\spawn.ini");
		if (mpDebug > 0)
		{
			*reinterpret_cast<bool*>(0xA8B8B4) = true; // EnableMultiplayerDebug
			*reinterpret_cast<bool*>(0xA8B8B5) = true; // DrawMPDebugStats
			Debug::Log("[NetStress] MP debug panel on.\n");
		}
	}

	// A slow PC: spin inside the timed part of the frame, so the engine counts it as processing.
	if (Config.BusyMs > 0 && frame >= Config.BusyFrom && frame <= Config.BusyTo && SessionClass::IsMultiplayer())
	{
		static std::mt19937 busyRng(12345);
		int ms = Config.BusyMs;
		if (Config.BusyJitterMs > 0)
			ms += (int)(busyRng() % (unsigned)(2 * Config.BusyJitterMs + 1)) - Config.BusyJitterMs;
		LARGE_INTEGER f, t0, t;
		QueryPerformanceFrequency(&f);
		QueryPerformanceCounter(&t0);
		do { QueryPerformanceCounter(&t); } while ((t.QuadPart - t0.QuadPart) * 1000 < (long long)ms * f.QuadPart);
	}

	// SyncDumpMain=F: the sync-debug dump from here, at frame F, live or in playback (the Execute_DoList
	// hook above can be pre-empted by the other hooks at its address), to compare the two.
	static int dumpAt = -2;
	if (dumpAt == -2)
		dumpAt = GetPrivateProfileIntA("NetStress", "SyncDumpMain", -1, ".\\spawn.ini");
	if (dumpAt >= 0 && frame >= dumpAt && pPlayer)
	{
		dumpAt = -1;
		EventClass event(0, EventType::FrameInfo);
		event.Frame = frame;
		const Randomizer random = ScenarioClass::Instance->Random;
		Debug::Log("[NetStress] Writing the sync-debug dump from the main loop at frame %d.\n", frame);
		EventClass::Print_CRCs_Current_Player(&event);
		ScenarioClass::Instance->Random = random;
	}

	// SensorTestFrame=F: house 25 gets a sensor on the cell at house 0's base at frame F, live and in
	// playback alike (so a recording plays back the same), and every 750 frames the cell's sensing by house 25
	// is logged: after a seek past F it can only have come from the save's side tables.
	static int sensorFrame = -2, sensorLast = -1;
	if (sensorFrame == -2)
		sensorFrame = GetPrivateProfileIntA("NetStress", "SensorTestFrame", -1, ".\\spawn.ini");
	if (sensorFrame >= 0 && pPlayer && HouseClass::Array.Count > 25 && frame != sensorLast)
	{
		sensorLast = frame;
		CellClass* pCell = MapClass::Instance.TryGetCellAt(HouseClass::Array.GetItem(0)->GetBaseCenter()); // the same cell in playback
		if (pCell && frame == sensorFrame)
			reinterpret_cast<void(__thiscall*)(CellClass*, int)>(0x487150)(pCell, 25); // Sensors_AddOfHouse
		if (pCell && frame % 750 == 0)
		{
			const bool sensed = reinterpret_cast<bool(__thiscall*)(CellClass*, int)>(0x4870D0)(pCell, 25);
			Debug::Log("[PlayerLimit] sensor test at frame %d: house 25 senses the cell: %d\n", frame, sensed ? 1 : 0);
		}
	}

	// Beacons in a skirmish too (BeaconAll), once per frame.
	static int beaconFrame = -1;
	if (pPlayer && frame != beaconFrame && !ReplaySystem::IsPlaybackActive())
	{
		beaconFrame = frame;
		BeaconTest(pPlayer, frame);

		// With BeaconAll: every Player @ number, through the engine's lookups, against each house's spot.
		if (Config.BeaconAll && frame == Config.BeaconFrame)
		{
			int right = 0, wrong = 0;
			char name[24];
			for (int spot = 0; spot < 30; ++spot)
			{
				const int id = 4475 + spot;
				HouseClass* pExpected = nullptr;
				for (auto pHouse : HouseClass::Array)
				{
					if (!pHouse->Type->MultiplayPassive && pHouse->GetSpawnPosition() == spot)
						pExpected = pHouse;
				}
				name[0] = 0;
				reinterpret_cast<void(__fastcall*)(int, char*, int)>(0x510E10)(id, name, sizeof(name));
				const int fromName = reinterpret_cast<int(__fastcall*)(const char*)>(0x510FB0)(name);
				const bool isAt = reinterpret_cast<bool(__fastcall*)(int)>(0x510F60)(id);
				const bool ok = HouseClass::FindByIndex(id) == pExpected && HouseClass::FindByCountryIndex(id) == (spot >= 8 ? pExpected : HouseClass::FindByCountryIndex(id))
					&& fromName == id && isAt;
				(ok ? right : wrong) += 1;
				if (!ok)
					Debug::Log("[PlayerLimit] Player @ check: %s (%d) wrong: name back %d, is %d\n", name, id, fromName, isAt ? 1 : 0);
			}
			Debug::Log("[PlayerLimit] Player @ check: %d right, %d wrong (last name %s)\n", right, wrong, name);
		}
	}

	if (frame == LastFrame || !SessionClass::IsMultiplayer() || ReplaySystem::IsPlaybackActive() || !pPlayer)
		return 0;

	// No orders from a spectator, a defeated player or with Interval 0, but the crash, the leave and the
	// end exit still happen (spec44: a spectator never left, so the game never ended).
	const bool noOrders = Config.Interval <= 0 || pPlayer->Defeated || HouseClass::IsCurrentPlayerObserver();

	if (LastFrame < 0 && !noOrders)
	{
		Generator.seed(static_cast<unsigned int>(Config.Seed) * 7919u + static_cast<unsigned int>(pPlayer->ArrayIndex));
		Debug::Log("[NetStress] Orders every %d frames, %d units each, from frame %d.\n", Config.Interval, Config.Orders, frame);
	}

	LastFrame = frame;

	if (Config.CrashFrame > 0 && frame >= Config.CrashFrame && Config.CrashName[0] && _wcsicmp(pPlayer->UIName, Config.CrashName) == 0)
	{
		Debug::Log("[NetStress] Crashing at frame %d.\n", frame);
		*reinterpret_cast<volatile int*>(0x10) = frame;
	}

	const bool leaving = Config.LeaveFrame > 0 && frame >= Config.LeaveFrame && Config.LeaveName[0]
		&& _wcsicmp(pPlayer->UIName, Config.LeaveName) == 0;

	if (Config.SaveFrame > 0 && frame >= Config.SaveFrame && !SaveSent && Config.SaveName[0]
		&& _wcsicmp(pPlayer->UIName, Config.SaveName) == 0)
	{
		SaveSent = true;
		Debug::Log("[NetStress] Saving the game at frame %d, as the in-game menu does.\n", frame);
		EventClass::OutList.Add(EventClass(pPlayer->ArrayIndex, EventType::SaveGame));
	}

	if ((Config.EndFrame > 0 && frame >= Config.EndFrame) || leaving)
	{
		if (!ExitSent)
		{
			ExitSent = true;
			Debug::Log("[NetStress] %d orders in %d bursts. Exiting at frame %d. ms=%lu\n", OrdersSent, BurstsSent, frame, timeGetTime());
			NetDiagnostics::LogSummary("final");
			if (leaving && Config.LeaveDestruct)
				EventClass::OutList.Add(EventClass(pPlayer->ArrayIndex, EventType::Destruct));
			EventClass::OutList.Add(EventClass(pPlayer->ArrayIndex, EventType::Exit));
		}

		return 0;
	}

	ChatTest(pPlayer, frame);

	if (noOrders)
		return 0;

	if (frame == Config.DesyncFrame && pPlayer->ArrayIndex == Config.DesyncHouse && (!DesyncDone || Config.DesyncRepeat))
	{
		DesyncDone = true;
		ScenarioClass::Instance->Random.Random();
		Debug::Log("[NetStress] Drew an extra scenario random number at frame %d, to desync.\n", frame);
	}

	if (frame % Config.Interval == 0)
		Burst(pPlayer);

	if (frame % 900 == 0)
	{
		Debug::Log("[NetStress] Frame %d: %d orders in %d bursts. ms=%lu\n", frame, OrdersSent, BurstsSent, timeGetTime());

		// FastRetransmit's estimate of each connection, and how many clean (single-send) samples made it.
		auto& ipx = IPXManagerClass::Instance();
		for (int i = 0; i < (int)ipx.NumConnections; ++i)
		{
			FastRetransmit::PeerStats stats;
			if (ipx.Connection(i) && FastRetransmit::GetStats(ipx.Connection(i), stats))
			{
				Debug::Log("[NetStress]   house %d: srtt %d ticks, var %d, rto %d, clean samples %d, provisional %d\n",
					ipx.Connection(i)->ID, stats.Srtt, stats.RttVar, stats.Rto, stats.CleanSamples, stats.Provisional ? 1 : 0);
			}
		}
	}

	return 0;
}

// Execute_DoList entry, in playback: write the sync-debug dump on SyncDumpFrame the way the desync
// handler does on the frame it detects one, to see whether writing it changes the game.
DEFINE_HOOK(0x64C380, Execute_DoList_NetStressSyncDump, 0xA)
{
	using namespace NetStress;

	// In a live game too (SyncDumpLive=1), to compare with a playback's dump of the same frame.
	if (!Config.Loaded)
		LoadConfig();

	if (Config.SyncDumpFrame < 0 || Unsorted::CurrentFrame != Config.SyncDumpFrame
		|| (!ReplaySystem::IsPlaybackActive() && GetPrivateProfileIntA("NetStress", "SyncDumpLive", 0, ".\\spawn.ini") == 0))
		return 0;

	Config.SyncDumpFrame = -1;
	EventClass event(0, EventType::FrameInfo);
	event.Frame = Unsorted::CurrentFrame;
	Debug::Log("[NetStress] Writing the sync-debug dump at frame %d (EnableMPSyncDebug=%d, restore=%d).\n",
		Unsorted::CurrentFrame, Game::EnableMPSyncDebug ? 1 : 0, Config.SyncDumpRestore ? 1 : 0);
	const Randomizer random = ScenarioClass::Instance->Random;

	if (Game::EnableMPSyncDebug)
	{
		// One file: the engine's 256 per-slot files differ only in the random number each draws.
		EventClass::Print_CRCs_All_Players(0, &event);
	}
	else
	{
		EventClass::Print_CRCs_Current_Player(&event);
	}

	if (Config.SyncDumpRestore)
		ScenarioClass::Instance->Random = random;

	return 0;
}
