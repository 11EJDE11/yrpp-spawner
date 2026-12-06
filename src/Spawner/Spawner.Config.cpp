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
#include "Spawner.Config.h"

#include <CCINIClass.h>
#include <Ext/INIClass/Body.h>

void SpawnerConfig::LoadFromINIFile(CCINIClass* pINI)
{
	const char* pSettingsSection = "Settings";
	if (!pINI || !pINI->GetSection(pSettingsSection))
		return;

	{ // Game Mode Options
		MPModeIndex        = pINI->ReadInteger(pSettingsSection, "GameMode", MPModeIndex);
		Bases              = pINI->ReadBool(pSettingsSection, "Bases", Bases);
		Credits            = pINI->ReadInteger(pSettingsSection, "Credits", Credits);
		BridgeDestroy      = pINI->ReadBool(pSettingsSection, "BridgeDestroy", BridgeDestroy);
		Crates             = pINI->ReadBool(pSettingsSection, "Crates", Crates);
		ShortGame          = pINI->ReadBool(pSettingsSection, "ShortGame", ShortGame);
		SuperWeapons       = pINI->ReadBool(pSettingsSection, "Superweapons", SuperWeapons);
		BuildOffAlly       = pINI->ReadBool(pSettingsSection, "BuildOffAlly", BuildOffAlly);
		GameSpeed          = pINI->ReadInteger(pSettingsSection, "GameSpeed", GameSpeed);
		MultiEngineer      = pINI->ReadBool(pSettingsSection, "MultiEngineer", MultiEngineer);
		UnitCount          = pINI->ReadInteger(pSettingsSection, "UnitCount", UnitCount);
		AIPlayers          = pINI->ReadInteger(pSettingsSection, "AIPlayers", AIPlayers);
		AIDifficulty       = pINI->ReadInteger(pSettingsSection, "AIDifficulty", AIDifficulty);
		AlliesAllowed      = pINI->ReadBool(pSettingsSection, "AlliesAllowed", AlliesAllowed);
		HarvesterTruce     = pINI->ReadBool(pSettingsSection, "HarvesterTruce", HarvesterTruce);
		FogOfWar           = pINI->ReadBool(pSettingsSection, "FogOfWar", FogOfWar);
		MCVRedeploy        = pINI->ReadBool(pSettingsSection, "MCVRedeploy", MCVRedeploy);
		SpecialHouseIsAlly = pINI->ReadBool(pSettingsSection, "SpecialHouseIsAlly", SpecialHouseIsAlly);

		if (INIClassExt::ReadString_WithoutAresHook(pINI, pSettingsSection, "UIGameMode", "", Main::readBuffer, sizeof(Main::readBuffer)) > 0)
			MultiByteToWideChar(CP_UTF8, 0, Main::readBuffer, strlen(Main::readBuffer), UIGameMode, std::size(UIGameMode));
	}

	{ // SaveGame Options
		LoadSaveGame         = pINI->ReadBool(pSettingsSection, "LoadSaveGame", LoadSaveGame);
		/* SavedGameDir     */ pINI->ReadString(pSettingsSection, "SavedGameDir", SavedGameDir, SavedGameDir, sizeof(SavedGameDir));
		/* SaveGameName     */ pINI->ReadString(pSettingsSection, "SaveGameName", SaveGameName, SaveGameName, sizeof(SaveGameName));
		CustomMissionID      = pINI->ReadInteger(pSettingsSection, "CustomMissionID", 0);
		AutoSaveCount        = pINI->ReadInteger(pSettingsSection, "AutoSaveCount", AutoSaveCount);
		AutoSaveInterval     = pINI->ReadInteger(pSettingsSection, "AutoSaveInterval", AutoSaveInterval);
		NextAutoSaveNumber   = pINI->ReadInteger(pSettingsSection, "NextAutoSaveNumber", NextAutoSaveNumber);
		ShowMPSaveGameButton = pINI->ReadBool(pSettingsSection, "ShowMPSaveGameButton", ShowMPSaveGameButton);

		EnableReplayRecording    = pINI->ReadBool(pSettingsSection, "EnableReplayRecording", EnableReplayRecording);
		/* ReplayFileOut        */ pINI->ReadString(pSettingsSection, "ReplayFileOut", ReplayFileOut, ReplayFileOut, sizeof(ReplayFileOut));
		/* ReplayFile           */ pINI->ReadString(pSettingsSection, "ReplayFile", ReplayFile, ReplayFile, sizeof(ReplayFile));
		ReplayShroudEnabled          = pINI->ReadBool(pSettingsSection, "ReplayShroudEnabled", ReplayShroudEnabled);
		ReplayFreeCamera             = pINI->ReadBool(pSettingsSection, "ReplayFreeCamera", ReplayFreeCamera);
		ReplayShowSelections         = pINI->ReadBool(pSettingsSection, "ReplayShowSelections", ReplayShowSelections);
		ReplayPlaybackSpeed          = pINI->ReadInteger(pSettingsSection, "ReplayPlaybackSpeed", ReplayPlaybackSpeed);
		ReplaySpectator              = pINI->ReadBool(pSettingsSection, "ReplaySpectator", ReplaySpectator);
		ReplayShowChatAndBeacons     = pINI->ReadBool(pSettingsSection, "ReplayShowChatAndBeacons", ReplayShowChatAndBeacons);
		ReplayViewPlayer             = pINI->ReadInteger(pSettingsSection, "ReplayViewPlayer", ReplayViewPlayer);
		ReplayControlBar             = pINI->ReadBool(pSettingsSection, "ReplayControlBar", ReplayControlBar);
		ReplayRenderAtDisplayRate    = pINI->ReadBool(pSettingsSection, "ReplayRenderAtDisplayRate", ReplayRenderAtDisplayRate);
		ReplayKeyframeInterval        = pINI->ReadInteger(pSettingsSection, "ReplayKeyframeInterval", ReplayKeyframeInterval);
		ReplayKeyframeStorageLimitMB  = pINI->ReadInteger(pSettingsSection, "ReplayKeyframeStorageLimitMB", ReplayKeyframeStorageLimitMB);
	}

	{ // Scenario Options
		Seed               = pINI->ReadInteger(pSettingsSection, "Seed", Seed);
		TechLevel          = pINI->ReadInteger(pSettingsSection, "TechLevel", TechLevel);
		IsCampaign         = pINI->ReadBool(pSettingsSection, "IsSinglePlayer", IsCampaign);
		DifficultyModeComputer = pINI->ReadInteger(pSettingsSection, "DifficultyModeComputer", DifficultyModeComputer);
		Tournament         = pINI->ReadInteger(pSettingsSection, "Tournament", Tournament);
		WOLGameID          = pINI->ReadInteger(pSettingsSection, "GameID", WOLGameID);
		/* ScenarioName   */ pINI->ReadString(pSettingsSection, "Scenario", ScenarioName, ScenarioName, sizeof(ScenarioName));
		/* MapHash        */ pINI->ReadString(pSettingsSection, "MapHash", MapHash, MapHash, sizeof(MapHash));
		ReadMissionSection = pINI->ReadBool(pSettingsSection, "ReadMissionSection", ReadMissionSection);

		if (INIClassExt::ReadString_WithoutAresHook(pINI, pSettingsSection, "UIMapName", "", Main::readBuffer, sizeof(Main::readBuffer)) > 0)
			MultiByteToWideChar(CP_UTF8, 0, Main::readBuffer, strlen(Main::readBuffer), UIMapName, std::size(UIMapName));
	}

	{ // Network Options
		Protocol         = pINI->ReadInteger(pSettingsSection, "Protocol", Protocol);
		FrameSendRate    = pINI->ReadInteger(pSettingsSection, "FrameSendRate", FrameSendRate);
		ReconnectTimeout = pINI->ReadInteger(pSettingsSection, "ReconnectTimeout", ReconnectTimeout);
		ConnTimeout      = pINI->ReadInteger(pSettingsSection, "ConnTimeout", ConnTimeout);
		MaxAhead         = pINI->ReadInteger(pSettingsSection, "MaxAhead", MaxAhead);
		PreCalcMaxAhead  = pINI->ReadInteger(pSettingsSection, "PreCalcMaxAhead", PreCalcMaxAhead);
		MaxLatencyLevel  = (byte)pINI->ReadInteger(pSettingsSection, "MaxLatencyLevel", (int)MaxLatencyLevel);
		LatencyScale     = pINI->ReadInteger(pSettingsSection, "LatencyScale", LatencyScale);
		LatencyAdd       = pINI->ReadInteger(pSettingsSection, "LatencyAdd", LatencyAdd);
		Level1MaxAhead   = pINI->ReadInteger(pSettingsSection, "LatencyLevel1MaxAhead", Level1MaxAhead);
		LatencyOneWayMargin = pINI->ReadInteger(pSettingsSection, "LatencyOneWayMargin", LatencyOneWayMargin);
		LatencyFastResponse = pINI->ReadBool(pSettingsSection, "LatencyFastResponse", LatencyFastResponse);
		FrameAwareGate   = pINI->ReadBool(pSettingsSection, "FrameAwareGate", FrameAwareGate);
		FastRetransmit   = pINI->ReadBool(pSettingsSection, "FastRetransmit", FastRetransmit);
		RetransmitBackoff = pINI->ReadBool(pSettingsSection, "RetransmitBackoff", RetransmitBackoff);
		PacketRedundancy = pINI->ReadBool(pSettingsSection, "PacketRedundancy", PacketRedundancy);
		RedundancyCopies = pINI->ReadInteger(pSettingsSection, "RedundancyCopies", RedundancyCopies);
		AdaptiveRedundancy = pINI->ReadBool(pSettingsSection, "AdaptiveRedundancy", AdaptiveRedundancy);
		RedundantAcks    = pINI->ReadBool(pSettingsSection, "RedundantAcks", RedundantAcks);
		PacketBundling   = pINI->ReadBool(pSettingsSection, "PacketBundling", PacketBundling);
		AdaptiveLatencyDescent = pINI->ReadBool(pSettingsSection, "AdaptiveLatencyDescent", AdaptiveLatencyDescent);
		ConnectionTimeoutFloor = pINI->ReadInteger(pSettingsSection, "ConnectionTimeoutFloor", ConnectionTimeoutFloor);
		RenderSkip       = pINI->ReadBool(pSettingsSection, "RenderSkip", RenderSkip);
		RenderSkipMinProcessMs = pINI->ReadInteger(pSettingsSection, "RenderSkipMinProcessMs", RenderSkipMinProcessMs);
		RenderSkipRenderShare  = pINI->ReadInteger(pSettingsSection, "RenderSkipRenderShare", RenderSkipRenderShare);
		NetDiagnostics   = pINI->ReadBool(pSettingsSection, "NetDiagnostics", NetDiagnostics);
		ForceMultiplayer = pINI->ReadBool(pSettingsSection, "ForceMultiplayer", ForceMultiplayer);
		Host             = pINI->ReadBool(pSettingsSection, "Host", Host);
	}

	{ // Tunnel Options
		TunnelId   = pINI->ReadInteger(pSettingsSection, "Port", TunnelId);
		ListenPort = pINI->ReadInteger(pSettingsSection, "Port", ListenPort);

		const char* pTunnelSection = "Tunnel";
		if (pINI->GetSection(pTunnelSection))
		{
			pINI->ReadString(pTunnelSection, "Ip", TunnelIp, TunnelIp, sizeof(TunnelIp));
			TunnelPort = pINI->ReadInteger(pTunnelSection, "Port", TunnelPort);
		}
	}

	{ // V5 Options
		// The lobby's "low lag" option (a package checkbox, SpawnIniOption=LowLagMode): host-clocked,
		// starting in the lockstep and switching only when it would clearly be better. [V5] overrides.
		if (pINI->ReadBool("Settings", "LowLagMode", false))
		{
			V5Enabled = true;
			V5HostClocked = true;
			V5Auto = true;
			V5SmoothSwitch = true; // the switch's hitch 216-408 ms -> 32-131 (five.json); every beta test ran with it
		}

		const char* pV5Section = "V5";
		if (pINI->GetSection(pV5Section))
		{
			V5Enabled      = pINI->ReadBool(pV5Section, "Enabled", V5Enabled);
			pINI->ReadString(pV5Section, "ServerIp", V5ServerIp, V5ServerIp, sizeof(V5ServerIp));
			V5ServerPort   = pINI->ReadInteger(pV5Section, "ServerPort", V5ServerPort);
			V5GameId       = (unsigned int)pINI->ReadInteger(pV5Section, "GameId", (int)V5GameId);
			V5Slot         = pINI->ReadInteger(pV5Section, "Slot", V5Slot);
			pINI->ReadString(pV5Section, "Token", V5Token, V5Token, sizeof(V5Token));
			V5BufferFrames = pINI->ReadInteger(pV5Section, "BufferFrames", V5BufferFrames);

			V5HostClocked  = pINI->ReadBool(pV5Section, "HostClocked", V5HostClocked);
			V5Auto         = pINI->ReadBool(pV5Section, "Auto", V5Auto);
			V5HostDelayMs  = pINI->ReadInteger(pV5Section, "HostDelayMs", V5HostDelayMs);
			V5TakeoverSilenceMs     = pINI->ReadInteger(pV5Section, "TakeoverSilenceMs", V5TakeoverSilenceMs);
			V5TakeoverSoloSilenceMs = pINI->ReadInteger(pV5Section, "TakeoverSoloSilenceMs", V5TakeoverSoloSilenceMs);
			V5EqualDelay   = pINI->ReadBool(pV5Section, "EqualDelay", V5EqualDelay);
			V5EqualDelayPercent = pINI->ReadInteger(pV5Section, "EqualDelayPercent", V5EqualDelayPercent);
			V5SmoothSwitch = pINI->ReadBool(pV5Section, "SmoothSwitch", V5SmoothSwitch);
			V5TrimBacklog = pINI->ReadBool(pV5Section, "TrimBacklog", V5TrimBacklog);
			V5AutoGainPercent = pINI->ReadInteger(pV5Section, "AutoGainPercent", V5AutoGainPercent);
			V5PauseWhenUnheard = pINI->ReadBool(pV5Section, "PauseWhenUnheard", V5PauseWhenUnheard);
			V5MoveHost     = pINI->ReadBool(pV5Section, "MoveHost", V5MoveHost);
			V5SequencerReads = pINI->ReadBool(pV5Section, "SequencerReads", V5SequencerReads);
			V5StartFrame   = pINI->ReadInteger(pV5Section, "StartFrame", V5StartFrame);
			if (INIClassExt::ReadString_WithoutAresHook(pINI, pV5Section, "Host", "", Main::readBuffer, sizeof(Main::readBuffer)) > 0)
				MultiByteToWideChar(CP_UTF8, 0, Main::readBuffer, -1, V5Host, std::size(V5Host));
		}
	}

	// Players Options
	for (int i = 0; i < (int)std::size(Players); ++i)
	{
		Players[i].LoadFromINIFile(pINI, i);
		Houses[i].LoadFromINIFile(pINI, i);
	}

	// Low lag in every game of more than 8 human players, whatever the lobby's option says: the
	// lockstep has every player wait for the slowest link and the slowest computer, and with 30 there
	// is always one. Every player's spawner counts the same spawn.ini, so all agree. A [V5] section
	// that turns it off (Enabled=False) still wins, for tests.
	{
		int humans = 0;
		for (const auto& player : Players)
			humans += player.IsHuman ? 1 : 0;

		char v5Enabled[8] = "";
		const bool v5TurnedOff = pINI->ReadString("V5", "Enabled", "", v5Enabled, sizeof(v5Enabled)) > 0 && !V5Enabled;
		if (humans > 8 && !V5Enabled && !v5TurnedOff)
		{
			V5Enabled = true;
			V5HostClocked = true;
			V5Auto = true;
			V5SmoothSwitch = true;
			LowLagForced = true;
		}
	}

	// Extended Options
	{
		Ra2Mode                  = pINI->ReadBool(pSettingsSection, "Ra2Mode", Ra2Mode);
		DisableGameSpeed         = pINI->ReadBool(pSettingsSection, "DisableGameSpeed", DisableGameSpeed);
		QuickMatch               = pINI->ReadBool(pSettingsSection, "QuickMatch", QuickMatch);
		SkipScoreScreen          = pINI->ReadBool(pSettingsSection, "SkipScoreScreen", SkipScoreScreen);
		WriteStatistics          = pINI->ReadBool(pSettingsSection, "WriteStatistics", WriteStatistics);
		AINamesByDifficulty      = pINI->ReadBool(pSettingsSection, "AINamesByDifficulty", AINamesByDifficulty);
		ContinueWithoutHumans    = pINI->ReadBool(pSettingsSection, "ContinueWithoutHumans", ContinueWithoutHumans);
		TeamColors               = pINI->ReadBool(pSettingsSection, "TeamColors", TeamColors);
		DefeatedBecomesObserver  = pINI->ReadBool(pSettingsSection, "DefeatedBecomesObserver", DefeatedBecomesObserver);
		Observer_ShowAIOnSidebar = pINI->ReadBool(pSettingsSection, "Observer.ShowAIOnSidebar", Observer_ShowAIOnSidebar);
		Observer_ShowProduction  = pINI->ReadBool(pSettingsSection, "Observer.ShowProduction", Observer_ShowProduction);
		Observer_ShowPassengers  = pINI->ReadBool(pSettingsSection, "Observer.ShowPassengers", Observer_ShowPassengers);
		Allies_ShowProduction    = pINI->ReadBool(pSettingsSection, "Allies.ShowProduction", Allies_ShowProduction);
		Allies_ShowPassengers    = pINI->ReadBool(pSettingsSection, "Allies.ShowPassengers", Allies_ShowPassengers);
		DisableChat              = pINI->ReadBool(pSettingsSection, "DisableChat", DisableChat);
		DisableChatWhenDefeated  = pINI->ReadBool(pSettingsSection, "DisableChatWhenDefeated", DisableChatWhenDefeated);
	}
}

namespace
{
	// [Settings] is the local player; the others are [Other1] ... [Other29].
	void PlayerSection(int index, char (&buffer)[16])
	{
		if (index == 0)
			strcpy_s(buffer, "Settings");
		else
			sprintf_s(buffer, "Other%d", index);
	}

	void MultiTag(int index, char (&buffer)[16])
	{
		sprintf_s(buffer, "Multi%d", index + 1);
	}

	void AlliancesSection(int index, char (&buffer)[24])
	{
		sprintf_s(buffer, "Multi%d_Alliances", index + 1);
	}

	// The keys a client before 30 players wrote, one per ally.
	const char* const SpelledAllyTags[8] = {
		"HouseAllyOne",
		"HouseAllyTwo",
		"HouseAllyThree",
		"HouseAllyFour",
		"HouseAllyFive",
		"HouseAllySix",
		"HouseAllySeven",
		"HouseAllyEight"
	};
}

void SpawnerConfig::PlayerConfig::LoadFromINIFile(CCINIClass* pINI, int index)
{
	if (!pINI || index < 0 || index >= SpawnerConfig::MaxPlayers)
		return;

	char pSection[16];
	char pMultiTag[16];
	PlayerSection(index, pSection);
	MultiTag(index, pMultiTag);

	if (pINI->GetSection(pSection))
	{
		this->IsHuman = true;
		this->Difficulty = -1;

		if (INIClassExt::ReadString_WithoutAresHook(pINI, pSection, "Name", "", Main::readBuffer, sizeof(Main::readBuffer)))
			MultiByteToWideChar(CP_UTF8, 0, Main::readBuffer, -1, this->Name, std::size(this->Name));

		this->Color      = pINI->ReadInteger(pSection, "Color", this->Color);
		this->Country    = pINI->ReadInteger(pSection, "Side", this->Country);
		this->IsObserver = pINI->ReadBool(pSection, "IsSpectator", this->IsObserver);

		pINI->ReadString(pSection, "Ip", this->Ip, this->Ip, sizeof(this->Ip));
		this->Port       = pINI->ReadInteger(pSection, "Port", this->Port);
	}
	else if (!IsHuman)
	{
		this->Color       = pINI->ReadInteger("HouseColors", pMultiTag, this->Color);
		this->Country     = pINI->ReadInteger("HouseCountries", pMultiTag, this->Country);
		this->Difficulty  = pINI->ReadInteger("HouseHandicaps", pMultiTag, this->Difficulty);
	}
}

void SpawnerConfig::HouseConfig::LoadFromINIFile(CCINIClass* pINI, int index)
{
	if (!pINI || index < 0 || index >= SpawnerConfig::MaxPlayers)
		return;

	char pAlliancesSection[24];
	char pMultiTag[16];
	AlliancesSection(index, pAlliancesSection);
	MultiTag(index, pMultiTag);

	this->IsObserver         = pINI->ReadBool("IsSpectator", pMultiTag, this->IsObserver);
	this->SpawnLocations     = pINI->ReadInteger("SpawnLocations", pMultiTag, SpawnLocations);
	this->CreditsFactor      = pINI->ReadDouble("CreditsFactor", pMultiTag, CreditsFactor);
	this->HandicapDifficulty = pINI->ReadInteger("HandicapDifficulty", pMultiTag, this->HandicapDifficulty);

	if (pINI->GetSection(pAlliancesSection))
	{
		// Numbered keys, HouseAlly1 ... HouseAlly29: each the Multi index (from 0) of one ally. A client
		// before 30 players spelled the first eight out; those are read too, after the numbered ones.
		int count = 0;
		auto add = [&](int ally)
		{
			if (ally < 0 || ally >= SpawnerConfig::MaxPlayers || ally == index || count >= (int)std::size(this->Alliances))
				return;
			for (int i = 0; i < count; i++)
			{
				if (this->Alliances[i] == ally)
					return;
			}
			this->Alliances[count++] = ally;
		};

		char key[16];
		for (int i = 1; i < SpawnerConfig::MaxPlayers; i++)
		{
			sprintf_s(key, "HouseAlly%d", i);
			add(pINI->ReadInteger(pAlliancesSection, key, -1));
		}

		for (const char* const tag : SpelledAllyTags)
			add(pINI->ReadInteger(pAlliancesSection, tag, -1));
	}
}
