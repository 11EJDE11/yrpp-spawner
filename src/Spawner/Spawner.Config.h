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

#pragma once
#include "Limits.h"
#include <Main.h>

class CCINIClass;

class SpawnerConfig
{
public:
	// Players in one game, humans and AI and spectators: [Settings] + [Other1]..[Other29], Multi1..Multi30.
	// With Neutral and Special that is 32 houses, the most a 32-bit house mask holds.
	static constexpr int MaxPlayers = Limits::MaxPlayers;

private:

	// Used to create NodeNameType
	// The order of entries may differ from HouseConfig
	struct PlayerConfig
	{
		bool IsHuman;
		wchar_t Name[20];
		int Color;
		int Country;
		int Difficulty;
		bool IsObserver;
		char Ip[0x20];
		int Port;

		PlayerConfig()
			: IsHuman { false }
			, Name { L"" }
			, Color { -1 }
			, Country { -1 }
			, Difficulty { -1 }
			, IsObserver { false }
			, Ip { "0.0.0.0" }
			, Port { -1 }
		{ }

		void LoadFromINIFile(CCINIClass* pINI, int index);
	};

	// Used to augment the generated HouseClass
	// The order of entries may differ from PlayerConfig
	struct HouseConfig
	{
		bool IsObserver;
		int SpawnLocations;
		double CreditsFactor;
		int HandicapDifficulty;
		int Alliances[MaxPlayers - 1];

		HouseConfig()
			: IsObserver { false }
			, SpawnLocations { -2 }
			, CreditsFactor { 1.0 }
			, HandicapDifficulty { -1 }
		{
			for (auto& ally : Alliances)
				ally = -1;
		}

		void LoadFromINIFile(CCINIClass* pINI, int index);
	};

public:
	static constexpr char FileName[] = "SPAWN.INI";

	// Game Mode Options
	int  MPModeIndex;
	bool Bases;
	int  Credits;
	bool BridgeDestroy;
	bool Crates;
	bool ShortGame;
	bool SuperWeapons;
	bool BuildOffAlly;
	int  GameSpeed;
	bool MultiEngineer;
	int  UnitCount;
	int  AIPlayers;
	int  AIDifficulty;
	bool AlliesAllowed;
	bool HarvesterTruce;
	bool FogOfWar;
	bool MCVRedeploy;
	wchar_t UIGameMode[60];
	bool SpecialHouseIsAlly;

	// SaveGame Options
	bool LoadSaveGame;
	char SavedGameDir[MAX_PATH]; // Nested paths are also supported, e.g. "Saved Games\\Yuri's Revenge"
	char SaveGameName[60];
	int CustomMissionID;
	int AutoSaveCount;
	int AutoSaveInterval;
	int NextAutoSaveNumber;
	bool ShowMPSaveGameButton;

	// Replay Options
	bool EnableReplayRecording;
	// Where a recording is written, relative to the game directory. Missing folders are created.
	char ReplayFileOut[MAX_PATH];
	// The replay to watch. Empty means no playback.
	char ReplayFile[MAX_PATH];
	// Keep the recording player's shroud instead of revealing the map.
	bool ReplayShroudEnabled;
	// Move the camera yourself instead of following the recorded view.
	bool ReplayFreeCamera;
	bool ReplayShowSelections;
	// Playback frame rate. Zero uses the recorded speed.
	int  ReplayPlaybackSpeed;
	// Watch as an observer with full map visibility.
	bool ReplaySpectator;
	// Playback only. Recording chat, beacons and taunts is unconditional.
	bool ReplayShowChatAndBeacons;
	// Player slot to watch. Zero or -1 uses the recorder.
	int  ReplayViewPlayer;
	// Show the playback control bar initially.
	bool ReplayControlBar;
	bool ReplayRenderAtDisplayRate;
	// Frames between playback keyframes. Zero still allows recorded checkpoints.
	int  ReplayKeyframeInterval;
	// Maximum keyframe storage in MB. Zero disables the limit.
	int  ReplayKeyframeStorageLimitMB;
	// Scenario Options
	int  Seed;
	int  TechLevel;
	bool IsCampaign;
	// The computer's campaign difficulty as the client writes it - 0 hard, 2 easy - which is the
	// player's difficulty reversed. -1 when spawn.ini has none.
	int  DifficultyModeComputer;
	int  Tournament;
	DWORD WOLGameID;
	char ScenarioName[260];
	char MapHash[0xff];
	wchar_t UIMapName[45];
	bool ReadMissionSection;

	// Network Options
	int Protocol;
	int FrameSendRate;
	int ReconnectTimeout;
	int ConnTimeout;
	int MaxAhead;
	int PreCalcMaxAhead;
	byte MaxLatencyLevel;
	// Test: how the measured response time picks a latency rung (percent, extra frames), and the
	// lowest rung's MaxAhead. Defaults keep the shipped behaviour.
	int LatencyScale;
	int LatencyAdd;
	int Level1MaxAhead;
	int LatencyOneWayMargin;
	bool LatencyFastResponse;
	bool FrameAwareGate;
	bool FastRetransmit;
	bool RetransmitBackoff;
	bool PacketRedundancy;
	int  RedundancyCopies;
	bool AdaptiveRedundancy;
	bool RedundantAcks;
	bool PacketBundling;
	bool AdaptiveLatencyDescent;
	int  ConnectionTimeoutFloor;
	bool RenderSkip;
	int  RenderSkipMinProcessMs;
	int  RenderSkipRenderShare;
	bool NetDiagnostics;
	bool ForceMultiplayer;
	bool Host; // True on the machine hosting the game; announces itself as the game master at start.

	// Tunnel Options
	int  TunnelId;
	char TunnelIp[0x20];
	int  TunnelPort;
	int  ListenPort;

	// V5 server-clocked tunnel ([V5] section). In V5 mode every player's Port is their V5 slot.
	bool V5Enabled;
	char V5ServerIp[64];
	int  V5ServerPort;
	unsigned int V5GameId;
	int  V5Slot;
	char V5Token[24];
	int  V5BufferFrames;

	// Host-clocked: V5 with the host's spawner as the sequencer, through the game's own connections.
	bool V5HostClocked;
	bool V5Auto;          // start in the lockstep; the game master switches to host-clocked when it's better
	bool LowLagForced;    // low lag turned on for a game of more than 8 human players
	int HumanPlayers;     // spawn.ini's human players, spectators included
	wchar_t V5Host[20];   // the host's player name
	bool V5EqualDelay;       // every player's orders are held towards the farthest player's round trip
	int  V5EqualDelayPercent; // how far: 100 = all as long as the farthest, 50 = halfway from their own
	bool V5TrimBacklog;      // a player a few frames behind draws less until caught up
	bool V5SmoothSwitch;     // switching from the lockstep: start early and ease each player into it
	int  V5AutoGainPercent;  // Auto switches when host-clocked gains at least 20 ms and this much of the lockstep's delay
	bool V5PauseWhenUnheard; // the host's clock stops while most players aren't getting its frames
	bool V5MoveHost;         // Auto: the sequencer moves to another player when that is clearly better
	bool V5SequencerReads;   // the host's sequencer takes the players' orders off the socket itself
	int  V5HostDelayMs;   // the host's own commands are held this long; -1 = the best other player's round trip
	int  V5TakeoverSilenceMs;     // no DOWN this long: the others take over from the host (0 = never)
	int  V5TakeoverSoloSilenceMs; // the same with one player left (0 = never: it could be that player who went)
	int  V5StartFrame;    // the lockstep runs until this frame, then host-clocked V5 takes over; 0 = from the start

	// Players Options
	PlayerConfig Players[MaxPlayers];

	// Houses Options
	HouseConfig Houses[MaxPlayers];

	// Extended Options
	bool Ra2Mode;
	bool DisableGameSpeed;
	bool QuickMatch;
	bool SkipScoreScreen;
	bool WriteStatistics;
	bool AINamesByDifficulty;
	bool ContinueWithoutHumans;
	bool TeamColors;      // start with team colours on (each enemy team in one colour)
	bool DefeatedBecomesObserver;
	bool Observer_ShowAIOnSidebar;
	// What a selected factory is building - both queues of a construction yard, with progress,
	// hold, funds, ready and cancel states and the queue behind it - and what a selected
	// transport, garrison or bunker holds. See Misc/Observers.SelectionInfo.cpp.
	bool Observer_ShowProduction;
	bool Observer_ShowPassengers;
	// The same for a player's allies' factories and transports (never their own).
	bool Allies_ShowProduction;
	bool Allies_ShowPassengers;
	bool DisableChat;
	// A defeated player, spawned spectators included, can no longer send chat, and their messages are
	// dropped on arrival. For ladder games, against ghosting.
	bool DisableChatWhenDefeated;

	SpawnerConfig() // default values
		// Game Mode Options
		: MPModeIndex { 1 }
		, Bases { true }
		, Credits { 10000 }
		, BridgeDestroy { true }
		, Crates { false }
		, ShortGame { false }
		, SuperWeapons { true }
		, BuildOffAlly { false }
		, GameSpeed { 0 }
		, MultiEngineer { false }
		, UnitCount { 0 }
		, AIPlayers { 0 }
		, AIDifficulty { 1 }
		, AlliesAllowed { false }
		, HarvesterTruce { false }
		, FogOfWar { false }
		, MCVRedeploy { true }
		, UIGameMode { L"" }
		, SpecialHouseIsAlly { true }

		// SaveGame
		, LoadSaveGame { false }
		, SavedGameDir { "Saved Games" }
		, SaveGameName { "" }
		, CustomMissionID { 0 }
		, AutoSaveCount { 5 }
		, AutoSaveInterval { 7200 }
		, NextAutoSaveNumber { 0 }
		, ShowMPSaveGameButton { true }
		, EnableReplayRecording { false }
		, ReplayFileOut { "replay.yrrp" }
		, ReplayFile { "" }
		, ReplayShroudEnabled { false }
		, ReplayFreeCamera { true }
		, ReplayShowSelections { false }
		, ReplayPlaybackSpeed { 0 }
		, ReplaySpectator { false }
		, ReplayShowChatAndBeacons { true }
		, ReplayViewPlayer { -1 }
		, ReplayControlBar { true }
		, ReplayRenderAtDisplayRate { true }
		, ReplayKeyframeInterval { 750 }
		, ReplayKeyframeStorageLimitMB { 512 }

		// Scenario Options
		, Seed { 0 }
		, TechLevel { 10 }
		, IsCampaign { false }
		, DifficultyModeComputer { -1 }
		, Tournament { 0 }
		, WOLGameID { 0xDEADBEEF }
		, ScenarioName { "spawnmap.ini" }
		, MapHash { "" }
		, UIMapName { L"" }
		, ReadMissionSection { false }

		// Network Options
		, Protocol { 2 }
		, FrameSendRate { 4 }
		, ReconnectTimeout { 2400 }
		, ConnTimeout { 3600 }
		, MaxAhead { -1 }
		, PreCalcMaxAhead { 0 }
		, MaxLatencyLevel { 0xFF }
		, LatencyScale { 100 }
		, LatencyAdd { 0 }
		, Level1MaxAhead { 4 }
		, LatencyOneWayMargin { -1 }
		, LatencyFastResponse { false }
		, FrameAwareGate { true }
		, FastRetransmit { true }
		, RetransmitBackoff { true }
		, PacketRedundancy { true } // With bundling: under 20% loss, half the input delay of either alone, for more datagrams
		, RedundancyCopies { 2 }
		, AdaptiveRedundancy { true }
		, RedundantAcks { true }
		, PacketBundling { true }
		, AdaptiveLatencyDescent { true }
		, ConnectionTimeoutFloor { 300 }
		, RenderSkip { true }
		, RenderSkipMinProcessMs { 20 }
		, RenderSkipRenderShare { 25 }
		, NetDiagnostics { true }
		, ForceMultiplayer { false }
		, Host { false }

		// Tunnel Options
		, TunnelId { 0 }
		, TunnelIp { "0.0.0.0" }
		, TunnelPort { 0 }
		, ListenPort { 1234 }

		, V5Enabled { false }
		, V5ServerIp { "" }
		, V5ServerPort { 50005 }
		, V5GameId { 0 }
		, V5Slot { 0 }
		, V5Token { "" }
		, V5BufferFrames { 1 }
		, V5HostClocked { false }
		, V5Auto { false }
		, LowLagForced { false }
		, HumanPlayers { 0 }
		, V5Host { L"" }
		, V5EqualDelay { true }
		, V5EqualDelayPercent { 50 }
		, V5SmoothSwitch { false }
		, V5TrimBacklog { true }
		, V5AutoGainPercent { 15 }
		, V5PauseWhenUnheard { true }
		, V5MoveHost { true }
		, V5SequencerReads { true }
		, V5HostDelayMs { -1 }
		, V5TakeoverSilenceMs { 8000 }
		, V5TakeoverSoloSilenceMs { 0 }
		, V5StartFrame { 0 }

		// Players Options
		, Players {
			PlayerConfig(),
			PlayerConfig(),
			PlayerConfig(),
			PlayerConfig(),

			PlayerConfig(),
			PlayerConfig(),
			PlayerConfig(),
			PlayerConfig()
		}

		// Houses Options
		, Houses {
			HouseConfig(),
			HouseConfig(),
			HouseConfig(),
			HouseConfig(),

			HouseConfig(),
			HouseConfig(),
			HouseConfig(),
			HouseConfig()
		}

		// Extended Options
		, Ra2Mode { false }
		, DisableGameSpeed { false }
		, QuickMatch { false }
		, SkipScoreScreen { Main::GetConfig()->SkipScoreScreen }
		, WriteStatistics { false }
		, AINamesByDifficulty { false }
		, ContinueWithoutHumans { false }
		, TeamColors { false }
		, DefeatedBecomesObserver { false }
		, Observer_ShowAIOnSidebar { false }
		, Observer_ShowProduction { true }
		, Observer_ShowPassengers { true }
		, Allies_ShowProduction { false }
		, Allies_ShowPassengers { false }
		, DisableChat { false }
		, DisableChatWhenDefeated { false }
	{ }

	void LoadFromINIFile(CCINIClass* pINI);
};
