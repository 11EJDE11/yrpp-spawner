/**
*  yrpp-spawner
*
*  Copyright(C) 2022-present CnCNet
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

#include <Main.h>
#include "Spawner.h"
#include "NetHack.h"
#include "PlayerColors.h"
#include "PlayerLimit.h"
#include "ProtocolZero.h"
#include "ProtocolZero.LatencyLevel.h"
#include "FrameGate.h"
#include "FastRetransmit.h"
#include "NetDiagnostics.h"
#include "RenderSkip.h"
#include "PacketRedundancy.h"
#include "PacketBundling.h"
#include "PendingSends.h"
#include "V5/V5.h"
#include "V5/V5HostClocked.h"
#include <Replay/ReplaySystem.h>
#include <Utilities/Debug.h>
#include <Utilities/DumperTypes.h>
#include <Misc/Bugfixes.Desyncs.h>
#include <Misc/ShroudTracker.h>

#include <Ext/Session/Body.h>
#include <UI/DesyncDialog.h>

#include <GameOptionsClass.h>
#include <GameStrings.h>
#include <HouseClass.h>
#include <IPXManagerClass.h>
#include <LoadOptionsClass.h>
#include <WWMessageBox.h>
#include <MPGameModeClass.h>
#include <ScenarioClass.h>
#include <time.h>
#include <UDPInterfaceClass.h>
#include <Unsorted.h>
#include <WWMouseClass.h>

#include <cassert>

#if !defined(IS_HARDENED_VER) && !defined(IS_CNCNET_YR_VER)
bool Spawner::Enabled = false;
#endif
bool Spawner::Started = false;
std::unique_ptr<SpawnerConfig> Spawner::Config = nullptr;
bool Spawner::DoSave = false;
int Spawner::NextAutoSaveFrame = -1;
int Spawner::NextAutoSaveNumber = 0;

void Spawner::Init()
{
	Spawner::Config = std::make_unique<SpawnerConfig>();

	auto pINI = CCINIClass::LoadINIFile(SpawnerConfig::FileName);
	Spawner::Config->LoadFromINIFile(pINI);
	CCINIClass::UnloadINIFile(pINI);

	PlayerColors::Install();

	// A game of more than 8 players needs the engine's network state, sized for 8, moved and enlarged.
	int players = 0;
	int humans = 0;
	for (const auto& player : Spawner::Config->Players)
	{
		if (player.IsHuman)
			++humans;
		if (player.IsHuman || player.Country >= 0)
			++players;
	}

	if (players > 8 || humans > 8)
	{
		if (!PlayerLimit::MoveNetArrays() && humans > 8)
			Debug::Log("[PlayerLimit] %d humans, but the network state could not be moved: expect trouble\n", humans);
	}
}

bool Spawner::StartGame()
{
	if (Spawner::Started)
		return false;

	Spawner::Started = true;
	Game::IsActive = true;
	Game::InitUIStuff();

	FPStateGuard::Repair("Spawner::StartGame");

	char* pScenarioName = Config->ScenarioName;

	if (strstr(pScenarioName, "RA2->"))
		pScenarioName += sizeof("RA2->") - 1;

	if (strstr(pScenarioName, "PlayMovies->"))
	{
		pScenarioName += sizeof("PlayMovies->") - 1;
		char* context = nullptr;
		char* movieName = strtok_s(pScenarioName, Main::readDelims, &context);
		for (; movieName; movieName = strtok_s(nullptr, Main::readDelims, &context))
			Game::PlayMovie(movieName);

		return false;
	}

	Spawner::LoadSidesStuff();

	bool result = StartScenario(pScenarioName);

	// After the scenario exists, so there is a house to make an observer of
	if (result)
		ReplaySystem::ApplyPlaybackSpectator();

	if (Main::GetConfig()->DumpTypes)
		DumperTypes::Dump();

	WWMouseClass::PrepareScreen();

	return result;
}

void Spawner::AssignHouses()
{
	ScenarioClass::AssignHouses();

	// Ahead of the loop below so that MakeObserver(), which only acts on the current player, sees
	// the house a replay is being watched from rather than the one that recorded it.
	ReplaySystem::ApplyPlaybackViewPlayer();

	const int count = std::min(HouseClass::Array.Count, (int)std::size(Spawner::Config->Houses));
	for (int indexOfHouseArray = 0; indexOfHouseArray < count; indexOfHouseArray++)
	{
		const auto pHouse = HouseClass::Array.GetItem(indexOfHouseArray);

		if (pHouse->Type->MultiplayPassive)
			continue;

		const auto pHousesConfig = &Spawner::Config->Houses[indexOfHouseArray];
		const int nSpawnLocations = pHousesConfig->SpawnLocations;
		const bool isObserver = pHouse->IsHumanPlayer && pHousesConfig->IsObserver;

		// Set Alliances
		for (char i = 0; i < (char)std::size(pHousesConfig->Alliances); ++i)
		{
			const int alliesIndex = pHousesConfig->Alliances[i];
			if (alliesIndex != -1)
				pHouse->Allies.Add(alliesIndex);
		}

		// Set AI UIName
		if (Spawner::Config->AINamesByDifficulty && !pHouse->IsHumanPlayer)
		{
			const auto pAIConfig = &Spawner::Config->Players[indexOfHouseArray];

			switch (pAIConfig->Difficulty)
			{
			case 0:
				wcscpy_s(pHouse->UIName, StringTable::LoadString(GameStrings::GUI_AIHard));
				break;

			case 1:
				wcscpy_s(pHouse->UIName, StringTable::LoadString(GameStrings::GUI_AINormal));
				break;

			case 2:
				wcscpy_s(pHouse->UIName, StringTable::LoadString(GameStrings::GUI_AIEasy));
				break;
			}
		}

		// Set SpawnLocations
		if (!isObserver)
		{
			pHouse->StartingPoint = (nSpawnLocations < 0)
				? -2
				: std::clamp(nSpawnLocations, 0, SpawnerConfig::MaxPlayers - 1);
		}
		else
		{
			if (pHouse->MakeObserver())
				TabClass::Instance.ThumbActive = false;

			{ // Remove SpawnLocations for Observer
				ScenarioClass* pScenarioClass = ScenarioClass::Instance;
				for (char i = 0; i < (char)std::size(pScenarioClass->HouseIndices); ++i)
				{
					if (pHouse->ArrayIndex == pScenarioClass->HouseIndices[i])
						pScenarioClass->HouseIndices[i] = -1;
				}

				pHouse->StartingPoint = -1;
			}
		}

		// Set Bonus Money
		if (pHousesConfig->CreditsFactor != 1.0)
			pHouse->Balance = int(pHouse->Balance * pHousesConfig->CreditsFactor);

		// Set Handicap Difficulty
		if (pHousesConfig->HandicapDifficulty != -1)
			pHouse->AssignHandicap(pHousesConfig->HandicapDifficulty);
	}

	// With the spectator seat known and before anything on the map has looked around.
	ShroudTracker::OnHousesAssigned();
}

bool Spawner::StartScenario(const char* pScenarioName)
{
	if (pScenarioName[0] == 0 && !Config->LoadSaveGame)
	{
		Debug::Log("Failed Read Scenario [%s]\n", pScenarioName);

		WWMessageBox::Instance.Process(
			StringTable::LoadString(GameStrings::TXT_UNABLE_READ_SCENARIO),
			StringTable::LoadString(GameStrings::TXT_OK),
			0);

		return false;
	}

	const auto pSession = &SessionClass::Instance;
	const auto pGameModeOptions = &GameModeOptionsClass::Instance;
	const bool isReplayPlayback = ReplaySystem::IsPlaybackRequested();

	// Which spawn.ini player slot this screen belongs to. Always 0 outside replay playback, where
	// it is whichever player the replay is being watched from.
	const int localPlayerIndex = ReplaySystem::GetViewPlayerIndex();

	strcpy_s(Game::ScenarioName, 0x200, pScenarioName);
	pSession->ReadScenarioDescriptions();

	{ // Set MPGameMode
		pSession->MPGameMode = MPGameModeClass::Get(Spawner::Config->MPModeIndex);
		if (!pSession->MPGameMode)
			pSession->MPGameMode = MPGameModeClass::Get(1);
	}

	{ // Set Options
		pGameModeOptions->MPModeIndex       = Spawner::Config->MPModeIndex;
		// pGameModeOptions->ScenarioIndex
		pGameModeOptions->Bases             = Spawner::Config->Bases;
		pGameModeOptions->Money             = Spawner::Config->Credits;
		pGameModeOptions->BridgeDestruction = Spawner::Config->BridgeDestroy;
		pGameModeOptions->Crates            = Spawner::Config->Crates;
		pGameModeOptions->ShortGame         = Spawner::Config->ShortGame;
		pGameModeOptions->SWAllowed         = Spawner::Config->SuperWeapons;
		pGameModeOptions->BuildOffAlly      = Spawner::Config->BuildOffAlly;
		pGameModeOptions->GameSpeed         = Spawner::Config->GameSpeed;
		pGameModeOptions->MultiEngineer     = Spawner::Config->MultiEngineer;
		pGameModeOptions->UnitCount         = Spawner::Config->UnitCount;
		pGameModeOptions->AIPlayers         = Spawner::Config->AIPlayers;
		pGameModeOptions->AIDifficulty      = Spawner::Config->AIDifficulty;
		// pGameModeOptions->AISlots
		pGameModeOptions->AlliesAllowed     = Spawner::Config->AlliesAllowed;
		pGameModeOptions->HarvesterTruce    = Spawner::Config->HarvesterTruce;
		// pGameModeOptions->CaptureTheFlag
		pGameModeOptions->FogOfWar          = Spawner::Config->FogOfWar;
		pGameModeOptions->MCVRedeploy       = Spawner::Config->MCVRedeploy;
		wcscpy(pGameModeOptions->MapDescription, Spawner::Config->UIMapName);

		Game::Seed = Spawner::Config->Seed;
		Game::TechLevel = Spawner::Config->TechLevel;
		Game::PlayerColor = Spawner::Config->Players[localPlayerIndex].Color;
		GameOptionsClass::Instance.GameSpeed = Spawner::Config->GameSpeed;

		Spawner::NextAutoSaveNumber = Spawner::Config->NextAutoSaveNumber;
	}

	{ // Added AI Players
		const auto pAISlots = &pGameModeOptions->AISlots;
		for (char slotIndex = 0; slotIndex < (char)std::size(pAISlots->Allies); ++slotIndex)
		{
			const auto pPlayerConfig = &Spawner::Config->Players[slotIndex];
			if (pPlayerConfig->IsHuman)
				continue;

			pAISlots->Difficulties[slotIndex] = pPlayerConfig->Difficulty;
			pAISlots->Countries[slotIndex]    = pPlayerConfig->Country;
			pAISlots->Colors[slotIndex]       = pPlayerConfig->Color;
			pAISlots->Allies[slotIndex]       = -1;
		}
	}

	{ // Added Human Players
		NetHack::RequirePortMatch = false;
		const char maxPlayers = Spawner::Config->IsCampaign ? 1 : (char)std::size(Spawner::Config->Players);
		for (char playerIndex = 0; playerIndex < maxPlayers; playerIndex++)
		{
			const auto pPlayer = &Spawner::Config->Players[playerIndex];
			if (!pPlayer->IsHuman)
				continue;

			const auto pNode = GameCreate<NodeNameType>();
			NodeNameType::Array.AddItem(pNode);

			wcscpy_s(pNode->Name, pPlayer->Name);
			pNode->Country = pPlayer->Country;
			pNode->Color = pPlayer->Color;
			pNode->Time = -1;

			if (pPlayer->IsObserver && !Spawner::Config->IsCampaign)
			{
				if (pNode->Country < 0)
					pNode->Country = HouseTypeClass::TempObserverID;

				pNode->SpectatorFlag = 0xFFFFFFFF;

				if (playerIndex == localPlayerIndex)
					Game::ObserverMode = true;
			}

			if (playerIndex > 0)
			{
				const auto playerPort = static_cast<u_short>(pPlayer->Port);
				const auto listenPort = static_cast<u_short>(Spawner::Config->ListenPort);

				pNode->Address.sin_addr.s_addr = playerIndex;
				ListAddress::Array[playerIndex - 1].Ip = inet_addr(pPlayer->Ip);
				ListAddress::Array[playerIndex - 1].Port = htons(playerPort);

				// Accumulate this flag across all players in the loop.
				// Do not overwrite it on each iteration.
				if (playerPort != listenPort)
					NetHack::RequirePortMatch = true;
			}
		}

		Game::PlayerCount = NodeNameType::Array.Count;
	}

	const bool forceMultiplayer = Main::GetConfig()->ForceMultiplayer || Config->ForceMultiplayer;
	const bool deferForceMultiplayer = Config->LoadSaveGame && Game::PlayerCount <= 1 && forceMultiplayer;

	{ // Set SessionType
		if (Spawner::Config->IsCampaign)
			pSession->GameMode = GameMode::Campaign;
		else if (Game::PlayerCount > 1 || (forceMultiplayer && !deferForceMultiplayer))
			pSession->GameMode = GameMode::Internet; // HACK: will be set to LAN later
		else
			pSession->GameMode = GameMode::Skirmish;
	}

	if (ReplaySystem::IsSpectatorPlayback())
		Game::ObserverMode = true;

	Game::InitRandom();

	// StartScenario
	if (SessionClass::IsCampaign())
	{
		pGameModeOptions->Crates = true;

		if (Config->LoadSaveGame)
			return Spawner::LoadSavedGame(Config->SaveGameName);

		// A campaign takes its difficulty from RA2MD.INI's [Options] Difficulty, which Read_Scenario_INI
		// and HouseClass::Read_INI both read, and that only says what the player picked last. spawn.ini
		// says what this mission was started on, and a replay carries it, so playback gets the same.
		if (Config->DifficultyModeComputer >= 0 && Config->DifficultyModeComputer <= 2)
			GameOptionsClass::Instance.Difficulty = 2 - Config->DifficultyModeComputer;

		// Rename MISSIONMD.INI to this
		// because Ares has LoadScreenText.Color and Phobos has Starkku's PR #1145
		// 2025-05-28: Moved to a hook in Spawner.Hook.cpp - Starkku
		// if (Spawner::Config->ReadMissionSection) // before parsing
		// Patch::Apply_RAW(0x839724, "Spawn.ini");

		bool result = ScenarioClass::StartScenario(pScenarioName, 1, 0);

		if (Spawner::Config->CustomMissionID != 0) // after parsing
			ScenarioClass::Instance->EndOfGame = true;

		return result;
	}
	else if (SessionClass::IsSkirmish() && !deferForceMultiplayer)
	{
		return Config->LoadSaveGame
			? Spawner::LoadSavedGame(Config->SaveGameName)
			: ScenarioClass::StartScenario(pScenarioName, 0, -1);
	}
	else /* if (SessionClass::IsMultiplayer()) */
	{
		Spawner::InitNetwork();
		bool result = Config->LoadSaveGame
			? Spawner::LoadSavedGame(Config->SaveGameName)
			: ScenarioClass::StartScenario(pScenarioName, 0, -1);

		if (!result)
			return false;

		pSession->GameMode = GameMode::LAN;

		// Until the host announces itself there is no known game master. This
		// makes our Am_I_Master replacement fall back to the "first human house"
		// heuristic, and clears any stale value from a previous game (the session
		// is a reused singleton). Mirrors Vinifera's spawner.
		pSession->MasterPlayerID() = -1;
		pSession->MasterPlayerName()[0] = L'\0';

		if (deferForceMultiplayer)
		{
			// A Skirmish save already identifies the local house; player names may differ.
			if (pSession->StartSpots.Count != 1 || !HouseClass::CurrentPlayer)
			{
				Debug::Log("Cannot apply ForceMultiplayer: expected one player and a loaded local house.\n");
				return false;
			}

			const auto pPlayer = pSession->StartSpots.Items[0];
			const auto pHouse = HouseClass::CurrentPlayer;
			pPlayer->HouseIndex = pHouse->ArrayIndex;
			wcscpy_s(pHouse->UIName, pPlayer->Name);

			// SessionClass stores the host name in a wchar_t[21] buffer.
			constexpr size_t MasterPlayerNameCapacity = 21;
			wcscpy_s(pSession->MasterPlayerName(), MasterPlayerNameCapacity, pPlayer->Name);
		}
		else if (Config->LoadSaveGame && !Spawner::Reconcile_Players())
			return false;

		if (Config->LoadSaveGame)
			DesyncDialog.Note_Save_Loaded(Config->SaveGameName, Unsorted::CurrentFrame);

		if (!isReplayPlayback && !pSession->CreateConnections())
			return false;

		// Let the other players know who the game host is, so the game master is the
		// same on every machine.
		if (Config->Host && !isReplayPlayback)
			SessionExt::Announce_Master();

		// Ares does not support MultiEngineer switching in multiplayer, however
		// we can disable it simply by setting EngineerCaptureLevel to 1 - Belonit

		// https://ares-developers.github.io/Ares-docs/restored/multiengineer.html
		// https://github.com/Phobos-developers/Antares/blob/7241a5ff20f4dbf7153cc77e16edca5c9db473d4/src/Ext/Infantry/Body.cpp#L44-L46

		if (!pGameModeOptions->MultiEngineer)
			RulesClass::Instance->EngineerCaptureLevel = 1.0;

		if (Main::GetConfig()->AllowChat == false)
		{
			Game::ChatMask[0] = false;
			Game::ChatMask[1] = false;
			Game::ChatMask[2] = false;
			Game::ChatMask[3] = false;
			Game::ChatMask[4] = false;
			Game::ChatMask[5] = false;
			Game::ChatMask[6] = false;
			Game::ChatMask[7] = false;
		}

		return true;
	}
}

bool Spawner::LoadSavedGame(const char* saveGameName)
{
	if (!saveGameName[0] || !LoadOptionsClass::LoadMission(saveGameName))
	{
		Debug::Log("Failed Load Game [%s]\n", saveGameName);

		WWMessageBox::Instance.Process(
			StringTable::LoadString(GameStrings::TXT_ERROR_LOADING_GAME),
			StringTable::LoadString(GameStrings::TXT_OK),
			0);

		return false;
	}

	return true;
}

void Spawner::InitNetwork()
{
	const auto pSpawnerConfig = Spawner::GetConfig();
	const bool isReplayPlayback = ReplaySystem::IsPlaybackRequested();

	Tunnel::Id = htons((u_short)pSpawnerConfig->TunnelId);
	Tunnel::Ip = inet_addr(pSpawnerConfig->TunnelIp);
	Tunnel::Port = htons((u_short)pSpawnerConfig->TunnelPort);

	// Tunnel packets identify players by their tunnel IDs in the port field.
	if (Tunnel::Port)
		NetHack::RequirePortMatch = true;

	// Host-clocked V5 keeps the game's own connections (whatever tunnel the game uses) and carries
	// the V5 traffic on them; a V5 server game replaces them.
	if (pSpawnerConfig->V5Enabled && pSpawnerConfig->V5HostClocked && !isReplayPlayback)
	{
		if (pSpawnerConfig->V5Auto)
			V5HostClocked::ConfigureAuto();
		else
			V5HostClocked::Configure(pSpawnerConfig->V5Host, pSpawnerConfig->V5HostDelayMs);
		V5HostClocked::HostDelayMs = pSpawnerConfig->V5HostDelayMs;
		V5HostClocked::TakeoverSilenceMs = pSpawnerConfig->V5TakeoverSilenceMs;
		V5HostClocked::TakeoverSoloSilenceMs = pSpawnerConfig->V5TakeoverSoloSilenceMs;
		V5HostClocked::EqualDelay = pSpawnerConfig->V5EqualDelay;
		V5HostClocked::EqualDelayPercent = std::clamp(pSpawnerConfig->V5EqualDelayPercent, 0, 100);
		V5::SmoothSwitch = pSpawnerConfig->V5SmoothSwitch;
		V5::TrimBacklog = pSpawnerConfig->V5TrimBacklog;
		V5HostClocked::AutoGainPercent = std::clamp(pSpawnerConfig->V5AutoGainPercent, 0, 100);
		V5HostClocked::PauseWhenUnheard = pSpawnerConfig->V5PauseWhenUnheard;
		V5HostClocked::MoveHost = pSpawnerConfig->V5MoveHost;
		V5HostClocked::SequencerReads = pSpawnerConfig->V5SequencerReads;
	}

	V5::Enabled = !isReplayPlayback && pSpawnerConfig->V5Enabled
		&& (V5HostClocked::Enabled || (pSpawnerConfig->V5ServerIp[0] && pSpawnerConfig->V5GameId));
	V5::BufferFrames = std::clamp(pSpawnerConfig->V5BufferFrames, 0, 10);
	V5::StartFrame = V5HostClocked::Enabled ? std::max(0, pSpawnerConfig->V5StartFrame) : 0;
	if (V5::Enabled && !V5HostClocked::Enabled)
	{
		// V5 owns the lockstep traffic; the engine socket only carries relayed chat, so it
		// binds an ephemeral port and never talks to a V2/V3 tunnel.
		Tunnel::Port = 0;
		strcpy_s(V5::ServerIp, pSpawnerConfig->V5ServerIp);
		V5::ServerPort = pSpawnerConfig->V5ServerPort;
		V5::GameId = pSpawnerConfig->V5GameId;
		V5::Slot = pSpawnerConfig->V5Slot;
		V5::Token = _strtoui64(pSpawnerConfig->V5Token, nullptr, 16);
	}

	UDPInterfaceClass::UDPListenPort = (Tunnel::Port || (V5::Enabled && !V5HostClocked::Enabled))
		? 0 : (u_short)pSpawnerConfig->ListenPort;

	UDPInterfaceClass::Instance = GameCreate<UDPInterfaceClass>();
	UDPInterfaceClass::Instance->Init();
	UDPInterfaceClass::Instance->OpenSocket();
	UDPInterfaceClass::Instance->StartListening();
	UDPInterfaceClass::Instance->DiscardInBuffers();
	UDPInterfaceClass::Instance->DiscardOutBuffers();
	IPXManagerClass::Instance().SetTiming(60, -1, 600, 1);

	Game::Network::PlanetWestwoodStartTime = time(NULL);
	Game::Network::GameStockKeepingUnit = 0x2901;

	ProtocolZero::Enable = !isReplayPlayback && (pSpawnerConfig->Protocol == 0);

	// Playback has no peers, so none of the netcode features have anything to act on.
	FastRetransmit::Enabled    = !isReplayPlayback && pSpawnerConfig->FastRetransmit;
	FastRetransmit::Backoff    = pSpawnerConfig->FastRetransmit && pSpawnerConfig->RetransmitBackoff;
	PacketRedundancy::Enabled  = !isReplayPlayback && pSpawnerConfig->PacketRedundancy;
	PacketRedundancy::Copies   = PacketRedundancy::ClampCopies(pSpawnerConfig->RedundancyCopies);
	PacketRedundancy::Adaptive = pSpawnerConfig->AdaptiveRedundancy;
	PacketRedundancy::Acks     = pSpawnerConfig->RedundantAcks;
	PacketBundling::Enabled    = !isReplayPlayback && pSpawnerConfig->PacketBundling;
	FrameGate::Enabled         = !isReplayPlayback && pSpawnerConfig->FrameAwareGate;
	RenderSkip::Enabled        = !isReplayPlayback && pSpawnerConfig->RenderSkip;
	RenderSkip::MinProcessMs       = std::clamp(pSpawnerConfig->RenderSkipMinProcessMs, 1, 1000);
	RenderSkip::RenderSharePercent = std::clamp(pSpawnerConfig->RenderSkipRenderShare, 0, 100);
	NetDiagnostics::Enabled    = !isReplayPlayback && pSpawnerConfig->NetDiagnostics;
	FastRetransmit::Reset();
	PacketRedundancy::Reset();
	PacketBundling::Reset();
	FrameGate::Reset();
	PendingSends::Reset();
	RenderSkip::Reset();
	NetDiagnostics::Reset();
	if (ProtocolZero::Enable)
	{
		Game::Network::FrameSendRate = 2;
		Game::Network::PreCalcMaxAhead = pSpawnerConfig->PreCalcMaxAhead;

		LatencyLevel::AllowDescent = pSpawnerConfig->AdaptiveLatencyDescent;
		LatencyLevel::ResponseScale = std::clamp(pSpawnerConfig->LatencyScale, 25, 200);
		LatencyLevel::ResponseAdd = std::clamp(pSpawnerConfig->LatencyAdd, 0, 30);
		LatencyLevel::Level1MaxAhead = std::clamp(pSpawnerConfig->Level1MaxAhead, 2, 4);
		LatencyLevel::FastResponse = pSpawnerConfig->LatencyFastResponse;
		LatencyLevel::OneWayMarginX10 = pSpawnerConfig->LatencyOneWayMargin < 0 ? -1 : std::clamp(pSpawnerConfig->LatencyOneWayMargin, 0, 100);
		ProtocolZero::ConnectionTimeoutFloor = pSpawnerConfig->ConnectionTimeoutFloor;

		ProtocolZero::NextSendFrame = -1;
		ProtocolZero::WorstMaxAhead = LatencyLevel::GetMaxAhead(LatencyLevelEnum::LATENCY_LEVEL_6);

		ProtocolZero::MaxLatencyLevel = std::clamp(
			pSpawnerConfig->MaxLatencyLevel,
			(byte)LatencyLevelEnum::LATENCY_LEVEL_1,
			(byte)LatencyLevelEnum::LATENCY_LEVEL_MAX
		);
	}
	else
	{
		Game::Network::FrameSendRate = isReplayPlayback ? 1 : pSpawnerConfig->FrameSendRate;
	}

	// Playback has no peers to stay ahead of, and every frame's events come out of the file on the
	// frame they were recorded on, so send rate and MaxAhead are both pinned to 1
	if (isReplayPlayback)
		Game::Network::MaxAhead = 1;
	else if (pSpawnerConfig->MaxAhead == -1)
		Game::Network::MaxAhead = Game::Network::FrameSendRate * 6;
	else
		Game::Network::MaxAhead = pSpawnerConfig->MaxAhead;

	Game::Network::MaxMaxAhead      = 0;
	Game::Network::ProtocolVersion  = 2;
	Game::Network::LatencyFudge     = 0;
	Game::Network::RequestedFPS     = 60;
	Game::Network::Tournament       = pSpawnerConfig->Tournament;
	Game::Network::WOLGameID        = pSpawnerConfig->WOLGameID;
	Game::Network::ReconnectTimeout = pSpawnerConfig->ReconnectTimeout;

	if (pSpawnerConfig->QuickMatch)
	{
		Game::EnableMPDebug     = false;
		Game::DrawMPDebugStats  = false;
		Game::EnableMPSyncDebug = false;
	}

	// A game that starts in the lockstep takes these at the switch instead.
	if (V5::Enabled && V5::StartFrame <= 0 && !V5HostClocked::Auto)
		V5::ApplyEngineSettings();

	Game::Network::Init();

	// An automatic game starts V5 when the game master decides to switch.
	if (V5::Enabled && !V5HostClocked::Auto)
		V5::Init();
}

/**
 *  Reconciles loaded data with the "Players" vector.
 *
 *  This function is for supporting loading a saved multiplayer game.
 *  When the game is loaded, we have to figure out which house goes with
 *  which entry in the Players vector. We also have to figure out if
 *  everyone who was originally in the game is still with us, and if not,
 *  turn their stuff over to the computer.
 *
 *  Original author: Vinifera Project
 *  Migration: TaranDahl
 */
bool Spawner::Reconcile_Players()
{
	int i;
	bool found;
	int house;
	HouseClass* pHouse;

	// Just use this as Playernodes.
	auto players = SessionClass::Instance.StartSpots;

	// If there are no players, there's nothing to do.
	if (players.Count == 0)
		return true;

	// Make sure every name we're connected to can be found in a House.
	for (i = 0; i < players.Count; i++)
	{
		found = false;

		for (house = 0; house < players.Count; house++)
		{
			pHouse = HouseClass::Array.Items[house];
			if (!pHouse)
				continue;

			Debug::LogAndMessage("%ls\n", players.Items[i]->Name);
			Debug::LogAndMessage("%ls\n", pHouse->UIName);

			if (!wcscmp(players.Items[i]->Name, pHouse->UIName))
			{
				found = true;
				break;
			}
		}

		if (!found)
		{
			Debug::Log("Reconcile_Players: player %d ('%ls') could not be matched to a saved house.\n",
				i, players.Items[i]->Name);
			return false;
		}
	}

	/**
	 *  Loop through all Houses; if we find a human-owned house that we're
	 *  not connected to, turn it over to the computer.
	 */
	for (house = 0; house < players.Count; house++)
	{
		pHouse = HouseClass::Array.Items[house];

		if (!pHouse)
			continue;

		// Skip this house if it wasn't human to start with.
		if (!pHouse->IsHumanPlayer)
			continue;

		/**
		 *  Try to find this name in the Players vector; if it's found, set
		 *  its ID to this house.
		 */
		found = false;
		for (i = 0; i < players.Count; i++)
		{
			if (!wcscmp(players.Items[i]->Name, pHouse->UIName))
			{
				found = true;
				players.Items[i]->HouseIndex = house;
				break;
			}
		}

		// If this name wasn't found, remove it
		if (!found)
		{
			/**
			 *  Turn the player's house over to the computer's AI
			 */
			pHouse->IsHumanPlayer = false;
			pHouse->Production = true;
			pHouse->IQLevel = RulesClass::Instance->MaxIQLevels;

			static wchar_t buffer[21];
			std::swprintf(buffer, sizeof(buffer), L"%s (AI)", pHouse->UIName);
			std::wcscpy(pHouse->UIName, buffer);
			//strcpy(pHouse->IniName, Fetch_String(TXT_COMPUTER));

			SessionClass::Instance.MPlayerCount--;
		}
	}

	/**
	 *  If all went well, our Session.NumPlayers value should now equal the value
	 *  from the saved game, minus any players we removed.
	 */
	if (SessionClass::Instance.MPlayerCount != players.Count)
	{
		Debug::Log("Reconcile_Players: player count mismatch (saved houses: %d, connected players: %d).\n",
			SessionClass::Instance.MPlayerCount, players.Count);
		return false;
	}

	return true;
}

void Spawner::LoadSidesStuff()
{
	RulesClass* pRules = RulesClass::Instance;
	CCINIClass* pINI = CCINIClass::INI_Rules;

	pRules->Read_Countries(pINI);
	pRules->Read_Sides(pINI);

	for (auto const& pItem : HouseTypeClass::Array)
		pItem->LoadFromINI(pINI);
}

void Spawner::RespondToSaveGame()
{
	// Mark that we'd like to save the game.
	Spawner::DoSave = true;
}

/**
 *  We do it by ourselves here instead of letting original Westwood code save when
 *  the event is executed, because saving mid-frame before Remove_All_Inactive()
 *  has been called can lead to save corruption
 *  In other words, by doing it here we fix a Westwood bug/oversight
 *
 *  Original author: Rampastring, ZivDero
 *  Migration: TaranDahl
 *  Further changes: Kerbiter
 */
void Spawner::After_Main_Loop()
{
	if (!Spawner::Enabled)
		return;

	auto pConfig = Spawner::GetConfig();

	const bool doSaveSP =
		SessionClass::IsSingleplayer()
		&& pConfig->AutoSaveCount > 0
		&& pConfig->AutoSaveInterval > 0;

	const bool doSaveMP =
		SessionClass::Instance.GameMode == GameMode::LAN
		&& pConfig->AutoSaveInterval > 0;

	const bool isAutoSaving = (doSaveSP || doSaveMP)
		&& Unsorted::CurrentFrame == Spawner::NextAutoSaveFrame;

	// Schedule to make a save if it's time to autosave.
	// The save might be triggered manually, so we have to OR it.
	Spawner::DoSave |= isAutoSaving;

	if (Spawner::DoSave)
	{
		auto PrintMessage = [](const wchar_t* pMessage)
		{
			MessageListClass::Instance.PrintMessage(
				pMessage,
				RulesClass::Instance->MessageDelay,
				HouseClass::CurrentPlayer->ColorSchemeIndex,
				/* bSilent: */ true
			);

			// Force a redraw so that our message gets printed.
			if (Game::SpecialDialog == 0)
			{
				MapClass::Instance.MarkNeedsRedraw(2);
				MapClass::Instance.Render();
			}
		};

		auto SaveGame = [PrintMessage](const char* fName, const wchar_t* description)
		{
			const bool saved = ScenarioClass::SaveGame(fName, description);
			if (saved)
				PrintMessage(StringTable::LoadString(GameStrings::TXT_GAME_WAS_SAVED));
			else
				PrintMessage(StringTable::LoadString(GameStrings::TXT_ERROR_SAVING_GAME));
			return saved;
		};

		// Send the message.
		PrintMessage(StringTable::LoadString(GameStrings::TXT_SAVING_GAME));

		std::wstring saveGameDescription;
		if (SessionClass::IsCampaign())
			saveGameDescription = ScenarioClass::Instance->UINameLoaded;
		else
			saveGameDescription = ScenarioClass::Instance->Name;
		saveGameDescription += L" - ";

		// This whole situation is a mess, but basically there's a myriad of ways to save
		// scattered across Phobos (quicksave hotkey and save trigger action) and spawner
		// (autosave), all in different conditions (multi- or singleplayer).

		// Previously everything only supported singleplayer, so Phobos didn't have to
		// account for multiplayer. Now we have to support both singleplayer and multiplayer,
		// but only spawner can do proper multiplayer saves on-demand, *and* also without
		// spawner there is no point in doing multiplayer saves at all.

		// What I came up with is: for synced situations (trigger action) we save on Phobos
		// side only if save event code (0x4C7A14) is patched (heuristic, any better ideas
		// are welcome), and for unsynced situations (quicksave) we also check for that patch
		// and emit the event that uses it.

		// If anyone wants to untangle that mess in a nice way - be my guest.
		// - Kerbiter

		// Singleplayer autosave.
		if (SessionClass::Instance.IsSingleplayer())
		{
			// ASSUMPTION: There will be no save events emitted in singleplayer
			// situations, and the only other way for the spawner to save is
			// through the autosave, which is what we are doing here.

			// If you want to fixup this - again, be my guest.
			// - Kerbiter

			assert(isAutoSaving);

			static char saveFileName[32];
			static wchar_t saveDescription[128];

			saveGameDescription += StringTable::TryFetchString("TXT_AUTOSAVE_SUFFIX", L"Autosave (slot %d)");
			std::sprintf(saveFileName, "AUTOSAVE%d.SAV", Spawner::NextAutoSaveNumber + 1);
			std::swprintf(saveDescription, saveGameDescription.c_str(), Spawner::NextAutoSaveNumber + 1);

			SaveGame(saveFileName, saveDescription);

			Spawner::NextAutoSaveNumber = (Spawner::NextAutoSaveNumber + 1) % pConfig->AutoSaveCount;
			Spawner::NextAutoSaveFrame = Unsorted::CurrentFrame + pConfig->AutoSaveInterval;
		}
		else if (SessionClass::Instance.GameMode == GameMode::LAN)
		{
			// CnCNet client follows the legacy approach of fixed save name and copies it
			// over to it's own directory. The description isn't read now, but we write it
			// regardless as it shouldn't impact anything. The suffix for it is unavailable
			// though as it would require a custom event (seems overkill for such).
			saveGameDescription += StringTable::LoadString(GameStrings::TXT_MULTIPLAYER_GAME);
			const bool saved = SaveGame(GameStrings::SAVEGAME_NET, saveGameDescription.c_str());
			DesyncDialog.Note_Save_Made(Unsorted::CurrentFrame, saved);

			Spawner::NextAutoSaveFrame = Unsorted::CurrentFrame + pConfig->AutoSaveInterval;
		}

		Spawner::DoSave = false;
	}
}
