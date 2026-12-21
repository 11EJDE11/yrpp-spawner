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

// The game, for streamers' overlays: the client's "Enable streamer tools" option (RA2MD.INI
// [Options] StreamerTools) starts a WebSocket server on 127.0.0.1 (StreamerToolsPort, 7531 by
// default; see StreamerServer.cpp), and this sends it the game as JSON.
//
// An observer - live, or watching a replay - is sent everything about every player, as the
// observer sidebar shows it. A player is sent only their own house, and of the others only what
// everyone's screen shows: names, countries, colours, teams, who is defeated, and the superweapon
// timers. Every client simulates the whole game, so anything more would hand a player the enemy's
// hidden state. In a Quick Match every name is "Player", as the game shows them.
//
// Nothing is collected unless an overlay asks. On connecting it is sent a hello - the version, and
// whether the view is an observer's or a player's - and then asks, sending JSON objects with a
// "type" (version 1):
//   {"type":"match"}   the map, the game's options and the players.
//   {"type":"state"}   the game's clock and each player's money, income, power, army counts and
//                      value, what they have destroyed and lost in value, production, and
//                      superweapons. It carries matchVersion, which changes when the match does (a
//                      player defeated, alliances changed).
//   {"type":"subscribe", "details": true}
//                      the state with each player's lists by type added from then on: units,
//                      miners, buildings, and what they destroyed and lost. Most of the state's size
//                      and making, so left out unless asked for. False to stop.
//   {"type":"subscribe", "events": true}
//                      events from then on, as they happen, a frame's at a time: kills,
//                      superweapons fired, players defeated, and the game's end. False to stop.
//   {"type":"hide", "sidebar": true, "bottomBar": true, "superWeaponTimers": true,
//    "keepTop": 0.04, "keepRight": 0.16, "keepBottom": 0}
//                      any of them: the parts of the screen the overlay replaces, hidden while it is
//                      connected (the sidebar and bottom bar for observers), and with the sidebar
//                      hidden, edges of the screen kept free for the overlay - a share of the
//                      screen's height or width, up to 0.4: the battlefield is drawn in the rest and
//                      the edges are black. Each overlay's request lasts until it changes it or
//                      disconnects; with several, a part is hidden if any asks, and an edge kept as
//                      far as the furthest asks. The streamer's hotkeys can still show a part.
//   {"type":"hide", "minimap": true, "minimapCorner": "topRight", "minimapSize": 0.15}
//                      with the sidebar hidden, the radar kept on the battlefield as a minimap, in
//                      a corner (topLeft, topRight, bottomLeft or bottomRight) and as wide as a share
//                      of the screen's width (0 is the radar's own size, up to 0.5); left out, the
//                      streamer's own corner and size. Shown while any overlay asks, at the corner
//                      and size of the one that asked last; the streamer's hotkey can still hide it.
// The state also says what is on the screen: "screen" is "game", "menu" (an in-game dialog open - the
// game goes on behind it) or "paused" (replay playback paused), and "over" is true once one side is
// left. When the game ends the feed sends, unasked, {"type":"screen", "screen": "score"} - the score
// screen is up - or "ended" when there is none (it is skipped, or the player left); the game answers
// nothing more after that.
//
// The state and match are made at most three times a second however often they are asked for;
// asked again sooner, the last is sent again. GET /state, /state/full (with the details) and
// /match on the same port answer the same way, for tools that poll.
//
// Types are given by their INI ID and their name in the game's language; GET /cameo/<ID>.png on the
// same port is the type's cameo (a superweapon's too).

#include "StreamerServer.h"
#include "Json.h"

#include <Main.h>
#include <Misc/GameView.h>
#include <Misc/HideInterface.h>
#include <Misc/Observers.Model.h>
#include <Misc/Observers.Cameo.h>
#include <Replay/ReplayControls.h>
#include <Replay/ReplaySeek.h>
#include <Replay/ReplaySystem.h>
#include <Spawner/Spawner.h>
#include <Utilities/Macro.h>
#include <Vendor/miniz/miniz.h>

#include <AircraftTypeClass.h>
#include <BuildingTypeClass.h>
#include <FileSystem.h>
#include <HouseClass.h>
#include <HouseTypeClass.h>
#include <ScenarioClass.h>
#include <InfantryTypeClass.h>
#include <SuperClass.h>
#include <SuperWeaponTypeClass.h>
#include <TechnoClass.h>
#include <TechnoTypeClass.h>
#include <Timer.h>
#include <UnitTypeClass.h>
#include <Unsorted.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace ObserverModel;
using Streamer::JsonWriter;

namespace StreamerFeed
{
	namespace
	{
		constexpr int Version = 1;
		constexpr double FreshSeconds = 1.0 / 3; // a state or match younger than this is sent again

		bool Started = false;
		std::string MatchSignature;
		int MatchVersion = 0;

		std::set<int> Subscribers;       // overlays that asked for the events
		std::vector<std::string> Events; // this frame's, each a JSON object
		bool GameOverSent = false;
		bool EndSent = false; // the game's end, to the overlays

		// Events are made only for an overlay that wants them.
		bool Listening() { return !Subscribers.empty(); }

		bool Enabled() { return Main::GetConfig()->StreamerTools; }

		// Everything, or only the local player's own.
		bool ObserverView() { return GameView::IsObserving(); }

		bool Visible(const HouseClass* pHouse)
		{
			return pHouse && (ObserverView() || pHouse == HouseClass::CurrentPlayer);
		}

#pragma region Names

		const char* SideName(int side)
		{
			switch (side)
			{
			case 0: return "allied";
			case 1: return "soviet";
			case 2: return "yuri";
			default: return "other";
			}
		}

		const char* KindName(const TechnoTypeClass* pType)
		{
			switch (pType->WhatAmI())
			{
			case AbstractType::BuildingType: return "building";
			case AbstractType::InfantryType: return "infantry";
			case AbstractType::AircraftType: return "aircraft";
			default: return pType->Naval ? "ship" : "vehicle";
			}
		}

		const char* SlotName(Slot slot)
		{
			switch (slot)
			{
			case Slot::Building: return "building";
			case Slot::Defense: return "defense";
			case Slot::Infantry: return "infantry";
			case Slot::Vehicle: return "vehicle";
			case Slot::Ship: return "ship";
			case Slot::Aircraft: return "aircraft";
			default: return "other";
			}
		}

		const char* RowStateName(ObserverProduction::RowState state)
		{
			using ObserverProduction::RowState;
			switch (state)
			{
			case RowState::OnHold: return "onHold";
			case RowState::NoFunds: return "noFunds";
			case RowState::Ready: return "ready";
			case RowState::Cancelled: return "cancelled";
			default: return "building";
			}
		}

		const char* DifficultyName(const HouseClass* pHouse)
		{
			// Reversed in the game: hard is 0.
			switch (pHouse->GetAIDifficultyIndex())
			{
			case 0: return "hard";
			case 1: return "medium";
			default: return "easy";
			}
		}

		void TypeFields(JsonWriter& json, const TechnoTypeClass* pType)
		{
			json.Value("id", pType->ID);
			json.Value("name", pType->UIName);
		}

		void TypeCounts(JsonWriter& json, const char* key, const std::vector<TypeCount>& groups)
		{
			json.BeginArray(key);
			for (const auto& group : groups)
			{
				json.BeginObject();
				TypeFields(json, group.Type);
				json.Value("kind", KindName(group.Type));
				json.Value("count", group.Count);
				json.Value("cost", group.Type->GetCost());
				json.EndObject();
			}
			json.EndArray();
		}

		// A Quick Match (ladder) game hides who is playing: the game shows everyone as "Player"
		// (Spawner/QuickMatch.cpp), and so does the feed.
		const wchar_t* PlayerName(const HouseClass* pHouse)
		{
			if (Spawner::Enabled && Spawner::GetConfig()->QuickMatch)
				return L"Player";

			return pHouse->UIName;
		}

#pragma endregion Names

#pragma region Messages

		bool Buildable(const char* id)
		{
			const auto pType = BuildingTypeClass::Find(id);
			return pType && pType->TechLevel >= 0;
		}

		// The superweapons as the game has them. The CnCNet client writes Superweapons=False to
		// spawn.ini and chooses them instead with map code that takes their buildings off the build
		// lists: all, the strategic ones (missile silo, weather device, psychic dominator), the
		// tactical ones (iron curtain, chronosphere, genetic mutator), or none.
		const char* SuperWeaponsSetting()
		{
			const bool strategic = Buildable("NAMISL") || Buildable("GAWEAT") || Buildable("YAPPET");
			const bool tactical = Buildable("NAIRON") || Buildable("GACSPH") || Buildable("YAGNTC");
			if (strategic && tactical)
				return "all";
			if (strategic)
				return "strategic";
			if (tactical)
				return "tactical";

			// A mod without those buildings: any building with a superweapon that can be built.
			for (const auto pType : BuildingTypeClass::Array)
			{
				if (pType && pType->TechLevel >= 0 && (pType->SuperWeapon >= 0 || pType->SuperWeapon2 >= 0))
					return "all";
			}

			return "none";
		}

		void Hello(JsonWriter& json)
		{
			json.BeginObject();
			json.Value("type", "hello");
			json.Value("version", Version);
			json.Value("game", "yr");
			json.Value("view", ObserverView() ? "observer" : "player");
			json.Value("replay", ReplaySystem::IsPlaybackRequested());
			json.Value("cameos", "/cameo/{id}.png");
			json.EndObject();
		}

		// The houses playing, as the model teams them.
		std::vector<PlayerInfo> Everyone()
		{
			std::vector<PlayerInfo> players;
			Collect(players, true);
			return players;
		}

		std::string Match(const std::vector<PlayerInfo>& players)
		{
			JsonWriter json;
			json.BeginObject();
			json.Value("type", "match");
			json.Value("version", Version);
			json.Value("matchVersion", MatchVersion);
			json.Value("view", ObserverView() ? "observer" : "player");
			json.Value("replay", ReplaySystem::IsPlaybackRequested());

			if (Spawner::Enabled)
			{
				const auto pConfig = Spawner::GetConfig();
				json.BeginObject("map");
				json.Value("name", pConfig->UIMapName);
				json.Value("file", pConfig->ScenarioName);
				json.Value("hash", pConfig->MapHash);
				json.EndObject();
				json.Value("mode", pConfig->UIGameMode);
				json.Value("quickMatch", pConfig->QuickMatch);
				if (pConfig->WOLGameID != 0xDEADBEEF) // spawn.ini's GameID; that when it has none
					json.Value("gameId", static_cast<int>(pConfig->WOLGameID));

				json.BeginObject("options");
				json.Value("credits", pConfig->Credits);
				json.Value("unitCount", pConfig->UnitCount);
				json.Value("techLevel", pConfig->TechLevel);
				json.Value("gameSpeed", pConfig->GameSpeed);
				json.Value("bases", pConfig->Bases);
				json.Value("shortGame", pConfig->ShortGame);
				json.Value("superWeapons", SuperWeaponsSetting());
				json.Value("crates", pConfig->Crates);
				json.Value("mcvRedeploy", pConfig->MCVRedeploy);
				json.Value("bridgeDestroy", pConfig->BridgeDestroy);
				json.Value("multiEngineer", pConfig->MultiEngineer);
				json.Value("buildOffAlly", pConfig->BuildOffAlly);
				json.Value("ra2Mode", pConfig->Ra2Mode);
				json.EndObject();
			}

			json.BeginArray("players");
			for (const auto& player : players)
			{
				const auto pHouse = player.House;
				json.BeginObject();
				json.Value("index", pHouse->ArrayIndex);
				json.Value("name", PlayerName(pHouse));
				json.Value("country", pHouse->Type->ID);
				json.Value("countryName", pHouse->Type->UIName);
				json.Value("side", SideName(pHouse->Type->SideIndex));
				json.BeginObject("color");
				json.Value("r", static_cast<int>(pHouse->Color.R));
				json.Value("g", static_cast<int>(pHouse->Color.G));
				json.Value("b", static_cast<int>(pHouse->Color.B));
				json.EndObject();
				json.Value("team", player.Team);
				json.Value("ai", !pHouse->IsHumanPlayer);
				if (!pHouse->IsHumanPlayer)
					json.Value("difficulty", DifficultyName(pHouse));
				if (Visible(pHouse)) // where the others start is for a player to scout
					json.Value("spawn", pHouse->GetSpawnPosition());
				json.Value("defeated", player.Defeated);
				json.Value("local", pHouse == HouseClass::CurrentPlayer);

				json.BeginArray("allies");
				for (const auto& other : players)
				{
					if (other.House != pHouse && pHouse->IsMutualAlly(other.House))
						json.Value(nullptr, other.House->ArrayIndex);
				}
				json.EndArray();
				json.EndObject();
			}
			json.EndArray();

			json.BeginArray("spectators");
			for (const auto pHouse : HouseClass::Array)
			{
				if (pHouse && pHouse->IsInitiallyObserver())
					json.Value(nullptr, PlayerName(pHouse));
			}
			json.EndArray();

			json.EndObject();
			return json.Text();
		}

		// What changes the match message: who is in, defeated, and allied with whom.
		std::string MatchSignatureOf(const std::vector<PlayerInfo>& players)
		{
			std::string signature;
			for (const auto& player : players)
			{
				signature += std::to_string(player.House->ArrayIndex) + (player.Defeated ? "d" : "a") + std::to_string(player.Team) + ",";
			}
			return signature;
		}

		// Seconds since the game started. In a game, real time: the scenario's elapsed timer runs on the
		// system timer (timeGetTime() / 16, so a tick is 16 ms), while frames / fps runs as fast or slow as
		// the game manages against its speed setting. A replay plays back at any speed: its game time.
		double ElapsedSeconds(int frame, int fps)
		{
			if (ReplaySystem::IsPlaybackRequested())
				return static_cast<double>(frame) / fps;

			const auto& timer = ScenarioClass::Instance->ElapsedTimer;
			int ticks = timer.TimeLeft;
			if (timer.StartTime != -1)
				ticks += static_cast<int>(SystemTimer::GetTime()) - timer.StartTime;

			return std::max(ticks, 0) * 16 / 1000.0;
		}

		void Supers(JsonWriter& json, const PlayerInfo& player)
		{
			json.BeginArray("superWeapons");
			for (const auto& super : player.Supers)
			{
				json.BeginObject();
				json.Value("id", super.Type->ID);
				json.Value("name", super.Type->UIName);
				json.Value("secondsLeft", super.SecondsLeft);
				json.Value("ready", super.Ready);
				json.Value("paused", super.Paused);
				json.EndObject();
			}
			json.EndArray();
		}

		std::string State(const std::vector<PlayerInfo>& players, bool details)
		{
			const int frame = Unsorted::CurrentFrame;
			const int fps = GameFramesPerSecond();

			JsonWriter json;
			json.BeginObject();
			json.Value("type", "state");
			json.Value("version", Version);
			json.Value("matchVersion", MatchVersion);
			json.Value("frame", frame);
			json.Value("fps", fps);
			json.Value("seconds", ElapsedSeconds(frame, fps));
			json.Value("screen", Unsorted::WSDialogCount > 0 ? "menu"
				: ReplaySystem::Controls::IsPlaybackPaused() ? "paused" : "game");
			// Over once those left are all on one side.
			bool anyDefeated = false;
			int sideLeft = -1;
			bool oneSide = true;
			for (const auto& player : players)
			{
				if (player.Defeated)
					anyDefeated = true;
				else if (sideLeft < 0)
					sideLeft = player.Team;
				else if (player.Team != sideLeft)
					oneSide = false;
			}
			json.Value("over", anyDefeated && oneSide);

			json.BeginArray("players");
			for (const auto& player : players)
			{
				const auto pHouse = player.House;
				json.BeginObject();
				json.Value("index", pHouse->ArrayIndex);
				json.Value("defeated", player.Defeated);
				Supers(json, player); // on everyone's screen

				if (!Visible(pHouse))
				{
					json.EndObject();
					continue;
				}

				json.Value("credits", player.Credits);
				json.Value("incomePerMinute", player.Defeated ? 0 : player.Income); // what came in before, not news
				json.BeginObject("power");
				json.Value("output", player.PowerOutput);
				json.Value("drain", player.PowerDrain);
				json.Value("low", player.PowerDrain > player.PowerOutput);
				json.EndObject();
				json.Value("kills", player.Kills);
				json.Value("owned", player.Alive);
				json.Value("armyValue", player.Army);
				json.Value("buildingValue", player.BuildingValue);
				json.Value("destroyedValue", player.Destroyed);
				json.Value("lostValue", player.Lost);
				json.Value("harvesters", player.Harvesters);
				json.Value("derricks", player.Derricks);

				// The factories by what they make.
				int barracks = 0, warFactories = 0, navalYards = 0, airfields = 0;
				for (const auto& group : player.Buildings)
				{
					const auto pBuilding = static_cast<const BuildingTypeClass*>(group.Type);
					switch (pBuilding->Factory)
					{
					case AbstractType::InfantryType: barracks += group.Count; break;
					case AbstractType::UnitType: (pBuilding->Naval ? navalYards : warFactories) += group.Count; break;
					case AbstractType::AircraftType: airfields += group.Count; break;
					default: break;
					}
				}

				json.BeginObject("factories");
				json.Value("barracks", barracks);
				json.Value("warFactories", warFactories);
				json.Value("navalYards", navalYards);
				json.Value("airfields", airfields);
				json.EndObject();
				json.BeginObject("army");
				json.Value("infantry", player.Infantry);
				json.Value("vehicles", player.Vehicles);
				json.Value("aircraft", player.Aircraft);
				json.Value("ships", player.Ships);
				json.EndObject();

				json.BeginArray("production");
				for (int slot = 0; slot < static_cast<int>(Slot::Count); ++slot)
				{
					if (!player.HasRow[slot] || !player.Rows[slot].Type)
						continue;

					const auto& row = player.Rows[slot];
					json.BeginObject();
					json.Value("queue", SlotName(static_cast<Slot>(slot)));
					TypeFields(json, row.Type);
					json.Value("state", RowStateName(row.State));
					json.Value("progress", static_cast<double>(row.Stage) / ObserverProduction::FullStage);
					TypeCounts(json, "queued", row.Queue);
					json.EndObject();
				}
				json.EndArray();

				if (details)
				{
					TypeCounts(json, "units", player.Units);
					TypeCounts(json, "miners", player.Miners);
					TypeCounts(json, "buildings", player.Buildings);
					TypeCounts(json, "destroyed", player.Killed);
					TypeCounts(json, "lost", player.LostByType);
				}
				json.EndObject();
			}
			json.EndArray();

			json.EndObject();
			return json.Text();
		}

#pragma endregion Messages

#pragma region Events

		// Not while a replay seeks: the frames it runs through to get there are not news.
		bool Quiet() { return ReplaySystem::Seek::IsSeeking(); }

		void Event(JsonWriter& json)
		{
			Events.push_back(json.Text());
		}

		void HouseRef(JsonWriter& json, const char* key, const HouseClass* pHouse)
		{
			if (pHouse)
				json.Value(key, pHouse->ArrayIndex);
			else
				json.Null(key);
		}

		// Defeats and the game's end, by comparing the houses with the last frame's: read straight off
		// the houses, as it is done every frame an overlay listens.
		std::vector<bool> WasDefeated;
		bool HaveBaseline = false;

		void CheckDefeats()
		{
			std::vector<const HouseClass*> left;
			bool anyDefeated = false;
			for (const auto pHouse : HouseClass::Array)
			{
				if (!pHouse || !Playing(pHouse))
					continue;

				const int index = pHouse->ArrayIndex;
				if (index >= static_cast<int>(WasDefeated.size()))
					WasDefeated.resize(index + 1, false);

				if (pHouse->Defeated && !WasDefeated[index] && HaveBaseline && !Quiet())
				{
					JsonWriter json;
					json.BeginObject();
					json.Value("event", "defeated");
					json.Value("player", index);
					json.EndObject();
					Event(json);
				}

				WasDefeated[index] = pHouse->Defeated;
				if (pHouse->Defeated)
					anyDefeated = true;
				else
					left.push_back(pHouse);
			}

			HaveBaseline = true;

			// Over when those left are all on one side.
			bool oneSide = true;
			for (size_t i = 1; i < left.size() && oneSide; ++i)
				oneSide = left[0]->IsMutualAlly(left[i]);

			if (!GameOverSent && anyDefeated && oneSide)
			{
				GameOverSent = true;
				JsonWriter json;
				json.BeginObject();
				json.Value("event", "gameOver");
				json.BeginArray("winners");
				for (const auto pHouse : left)
					json.Value(nullptr, pHouse->ArrayIndex);
				json.EndArray();
				json.EndObject();
				Event(json);
			}
		}

#pragma endregion Events

		template <typename TType>
		const TType* FindIn(const DynamicVectorClass<TType*>& types, const std::string& id)
		{
			for (const auto pType : types)
			{
				if (pType && _stricmp(pType->ID, id.c_str()) == 0)
					return pType;
			}

			return nullptr;
		}

		// GET /cameo/<id>.png: a unit's, building's or superweapon's cameo, made here on the game's
		// thread and handed back to the server's.
		void ServeCameos()
		{
			// A few a frame: each looks through every type, and a page may ask for any number.
			for (const auto& id : StreamerServer::TakeCameoRequests(8))
			{
				const TechnoTypeClass* pType = FindIn(BuildingTypeClass::Array, id);
				if (!pType)
					pType = FindIn(UnitTypeClass::Array, id);
				if (!pType)
					pType = FindIn(InfantryTypeClass::Array, id);
				if (!pType)
					pType = FindIn(AircraftTypeClass::Array, id);

				SHPStruct* pShape = nullptr;
				if (!pType)
				{
					if (const auto pSuper = FindIn(SuperWeaponTypeClass::Array, id))
					{
						// Loaded once a house has the superweapon; read from the mixes until then.
						pShape = pSuper->SidebarImage;
						if (!pShape && pSuper->SidebarImageFile[0])
						{
							char name[0x20];
							sprintf_s(name, "%s.SHP", pSuper->SidebarImageFile);
							pShape = FileSystem::LoadSHPFile(name);
						}
					}
				}

				std::string png;
				std::vector<uint32_t> rgba;
				int width = 0, height = 0;
				if ((pType || pShape) && ObserverCameo::CameoImage(pType, pShape, rgba, width, height))
				{
					size_t size = 0;
					if (void* const pPng = tdefl_write_image_to_png_file_in_memory(rgba.data(), width, height, 4, &size))
					{
						png.assign(static_cast<const char*>(pPng), size);
						mz_free(pPng);
					}
				}

				StreamerServer::SetCameo(id, std::move(png));
			}
		}

		// The state and match, made at most every FreshSeconds.
		struct Cached
		{
			std::string Text;
			std::chrono::steady_clock::time_point Made {};
		};

		enum class Kind { Match, State, FullState, Count };
		Cached Caches[static_cast<int>(Kind::Count)];

		// The players, collected once for whatever is asked for in the same window.
		Cached PlayersMade;
		std::vector<PlayerInfo> Players;

		bool Fresh(const Cached& cached, std::chrono::steady_clock::time_point now)
		{
			return cached.Made.time_since_epoch().count() && std::chrono::duration<double>(now - cached.Made).count() < FreshSeconds;
		}

		const std::string& Current(Kind kind)
		{
			auto& cached = Caches[static_cast<int>(kind)];
			const auto now = std::chrono::steady_clock::now();
			if (Fresh(cached, now))
				return cached.Text;

			if (!Fresh(PlayersMade, now))
			{
				Players = Everyone();
				PlayersMade.Made = now;

				const auto signature = MatchSignatureOf(Players);
				if (signature != MatchSignature)
				{
					MatchSignature = signature;
					++MatchVersion;
				}
			}

			cached.Text = kind == Kind::Match ? Match(Players) : State(Players, kind == Kind::FullState);
			cached.Made = now;
			return cached.Text;
		}

		std::set<int> DetailSubscribers; // overlays that asked for the state's lists by type

		// What each overlay asked to have hidden and kept free; the screen does what all ask.
		std::map<int, HideInterface::OverlayRequest> HideRequests;
		int MinimapAsker = -1; // the overlay that last asked for the minimap, whose corner and size are used

		void ApplyHideRequests()
		{
			HideInterface::OverlayRequest all;
			for (const auto& [client, request] : HideRequests)
			{
				for (int i = 0; i < 3; ++i)
					all.Hide[i] = all.Hide[i] || request.Hide[i];

				all.Top = std::max(all.Top, request.Top);
				all.Right = std::max(all.Right, request.Right);
				all.Bottom = std::max(all.Bottom, request.Bottom);
				all.Minimap = all.Minimap || request.Minimap;
			}

			// The corner and size of the overlay that asked last, or of any still asking.
			auto asker = HideRequests.find(MinimapAsker);
			if (asker == HideRequests.end() || !asker->second.Minimap)
			{
				asker = std::find_if(HideRequests.begin(), HideRequests.end(),
					[](const auto& entry) { return entry.second.Minimap; });
			}
			if (asker != HideRequests.end())
			{
				all.MinimapCorner = asker->second.MinimapCorner;
				all.MinimapSize = asker->second.MinimapSize;
			}

			HideInterface::SetOverlayRequest(all);
		}

		void HandleMessage(const StreamerServer::Message& message)
		{
			std::string type;
			if (!Streamer::JsonString(message.Text, "type", type))
				return;

			if (type == "state")
			{
				StreamerServer::Send(message.Client, Current(DetailSubscribers.count(message.Client) ? Kind::FullState : Kind::State));
			}
			else if (type == "match")
			{
				StreamerServer::Send(message.Client, Current(Kind::Match));
			}
			else if (type == "subscribe")
			{
				auto subscribe = [&](const char* key, std::set<int>& subscribers)
				{
					bool on;
					if (!Streamer::JsonBool(message.Text, key, on))
						return;

					if (on)
						subscribers.insert(message.Client);
					else
						subscribers.erase(message.Client);
				};

				subscribe("events", Subscribers);
				subscribe("details", DetailSubscribers);
			}
			else if (type == "hide")
			{
				using HideInterface::Part;
				auto& request = HideRequests[message.Client];
				auto hide = [&](const char* key, Part part)
				{
					bool hidden;
					if (Streamer::JsonBool(message.Text, key, hidden))
						request.Hide[static_cast<int>(part)] = hidden;
				};
				auto keep = [&](const char* key, double& share)
				{
					double value;
					if (Streamer::JsonNumber(message.Text, key, value))
						share = std::clamp(value, 0.0, 0.4);
				};

				hide("sidebar", Part::Sidebar);
				hide("bottomBar", Part::BottomBar);
				hide("superWeaponTimers", Part::Timers);
				keep("keepTop", request.Top);
				keep("keepRight", request.Right);
				keep("keepBottom", request.Bottom);

				bool minimap;
				if (Streamer::JsonBool(message.Text, "minimap", minimap))
				{
					request.Minimap = minimap;
					if (minimap)
						MinimapAsker = message.Client;
				}

				std::string corner;
				if (Streamer::JsonString(message.Text, "minimapCorner", corner))
					request.MinimapCorner = HideInterface::ParseCorner(corner.c_str());

				double size;
				if (Streamer::JsonNumber(message.Text, "minimapSize", size))
					request.MinimapSize = std::clamp(size, 0.0, 0.5);

				ApplyHideRequests();
			}
		}
	}

	void Frame()
	{
		if (!Enabled() || !HouseClass::CurrentPlayer)
			return;

		if (!Started)
		{
			Started = true;
			const int port = Main::GetConfig()->StreamerToolsPort;
			StreamerServer::Start(static_cast<unsigned short>(port > 0 && port < 65536 ? port : 7531));
		}

		if (!StreamerServer::IsRunning())
			return;

		for (const int client : StreamerServer::TakeConnected())
		{
			JsonWriter hello;
			Hello(hello);
			StreamerServer::Send(client, hello.Text());
		}

		for (const int client : StreamerServer::TakeDisconnected())
		{
			Subscribers.erase(client);
			DetailSubscribers.erase(client);
			if (HideRequests.erase(client))
				ApplyHideRequests();
		}

		for (const auto& message : StreamerServer::TakeMessages())
			HandleMessage(message);

		for (const auto& kind : StreamerServer::TakeDataRequests())
		{
			StreamerServer::Answer(kind.c_str(), Current(kind == "match" ? Kind::Match
				: kind == "state/full" ? Kind::FullState : Kind::State));
		}

		ServeCameos();

		if (!Listening())
		{
			Events.clear();
			HaveBaseline = false; // a new listener starts from the houses as they are then
			return;
		}

		CheckDefeats();
		if (Events.empty())
			return;

		JsonWriter json;
		json.BeginObject();
		json.Value("type", "events");
		json.Value("version", Version);
		json.Value("frame", static_cast<int>(Unsorted::CurrentFrame));
		json.BeginArray("events");
		for (const auto& event : Events)
			json.Raw(nullptr, event);
		json.EndArray();
		json.EndObject();
		Events.clear();

		for (const int client : Subscribers)
			StreamerServer::Send(client, json.Text());
	}

	void OnKilled(TechnoClass* pVictim, ObjectClass* pSource)
	{
		if (!Enabled() || !Listening() || Quiet() || !pVictim || !pVictim->Owner)
			return;

		const auto pType = pVictim->GetTechnoType();
		if (!pType || pType->DontScore || pType->Spawned || pType->MissileSpawn)
			return;

		if (pVictim->WhatAmI() == AbstractType::Building)
		{
			const auto pBuildingType = static_cast<const BuildingTypeClass*>(pType);
			if (pBuildingType->Wall || pBuildingType->Insignificant)
				return;
		}

		const auto pKiller = abstract_cast<TechnoClass*>(pSource);
		const HouseClass* pKillerHouse = pKiller ? pKiller->Owner : nullptr;

		// A player hears only of their own: what they lost, and what they destroyed.
		const bool observer = ObserverView();
		if (!observer && pVictim->Owner != HouseClass::CurrentPlayer && pKillerHouse != HouseClass::CurrentPlayer)
			return;

		JsonWriter json;
		json.BeginObject();
		json.Value("event", "killed");
		json.BeginObject("victim");
		HouseRef(json, "player", pVictim->Owner);
		TypeFields(json, pType);
		json.Value("kind", KindName(pType));
		json.Value("cost", pType->GetCost());
		json.EndObject();
		json.BeginObject("killer");
		HouseRef(json, "player", pKillerHouse);
		if (pKiller && (observer || pKillerHouse == HouseClass::CurrentPlayer))
		{
			if (const auto pKillerType = pKiller->GetTechnoType())
				TypeFields(json, pKillerType);
		}
		json.EndObject();
		json.EndObject();
		Event(json);
	}

	void OnSuperWeapon(SuperClass* pSuper, const CellStruct* pCell)
	{
		if (!Enabled() || !Listening() || Quiet() || !pSuper || !pSuper->Type || !pSuper->Owner)
			return;

		// The game announces superweapons to everyone; where they land, only to an observer.
		JsonWriter json;
		json.BeginObject();
		json.Value("event", "superWeapon");
		HouseRef(json, "player", pSuper->Owner);
		json.Value("id", pSuper->Type->ID);
		json.Value("name", pSuper->Type->UIName);
		if (pCell && (ObserverView() || pSuper->Owner == HouseClass::CurrentPlayer))
		{
			json.BeginObject("cell");
			json.Value("x", static_cast<int>(pCell->X));
			json.Value("y", static_cast<int>(pCell->Y));
			json.EndObject();
		}
		json.EndObject();
		Event(json);
	}

	// The game has ended: the last state, then which screen follows. Sent once, to every overlay.
	void OnEnd(const char* result, bool scoreScreen)
	{
		if (!Enabled() || !StreamerServer::IsRunning() || EndSent)
			return;

		EndSent = true;
		if (HouseClass::CurrentPlayer)
			StreamerServer::Broadcast(Current(Kind::State));

		JsonWriter json;
		json.BeginObject();
		json.Value("type", "screen");
		json.Value("version", Version);
		json.Value("screen", scoreScreen ? "score" : "ended");
		json.Value("result", result);
		json.EndObject();
		StreamerServer::Broadcast(json.Text());
	}

	void Reset()
	{
		EndSent = false;
		Events.clear();
		WasDefeated.clear();
		HaveBaseline = false;
		GameOverSent = false;
		for (auto& cached : Caches)
			cached = {};
		PlayersMade = {};
		Players.clear(); // the houses they point at are gone
	}
}

// Main_Loop, once a frame's work is done.
DEFINE_HOOK(0x55DE25, MainLoop_StreamerFeed, 0x6)
{
	StreamerFeed::Frame();
	return 0;
}

// TechnoClass::Record_The_Kill_Object, past its prologue: the object in ESI, what killed it at
// [esp+14h].
DEFINE_HOOK(0x702D46, TechnoClass_RecordTheKill_StreamerFeed, 0x8)
{
	GET(TechnoClass*, pVictim, ESI);
	GET_STACK(ObjectClass*, pSource, 0x14);

	StreamerFeed::OnKilled(pVictim, pSource);
	return 0;
}

// SuperClass::Discharged: a superweapon fired, by a player or the AI.
DEFINE_HOOK(0x6CB920, SuperClass_Discharged_StreamerFeed, 0x5)
{
	GET(SuperClass*, pSuper, ECX);
	GET_STACK(CellStruct*, pCell, 0x8);

	StreamerFeed::OnSuperWeapon(pSuper, pCell);
	return 0;
}

// The game's end: won, lost - each shows the score screen unless it is skipped - or left.
namespace
{
	bool ScoreScreenShown()
	{
		const auto pConfig = Spawner::Enabled ? Spawner::GetConfig() : nullptr;
		return !(pConfig ? pConfig->SkipScoreScreen : Main::GetConfig()->SkipScoreScreen);
	}
}

DEFINE_HOOK(0x685670, DoWin_StreamerFeed, 0x5)
{
	StreamerFeed::OnEnd("won", ScoreScreenShown());
	return 0;
}

DEFINE_HOOK(0x685DC0, DoLose_StreamerFeed, 0x5)
{
	StreamerFeed::OnEnd("lost", ScoreScreenShown());
	return 0;
}

DEFINE_HOOK(0x686570, DoAbort_StreamerFeed, 0x5)
{
	StreamerFeed::OnEnd("left", false);
	return 0;
}

// Main_Game, its loop finished: whatever else ended the game.
DEFINE_HOOK(0x48CEAF, MainGame_GameLoopFinished_StreamerFeed, 0x5)
{
	StreamerFeed::OnEnd("left", false);
	return 0;
}

// The scenario starts - a new game, or playback jumping back to the start.
DEFINE_HOOK(0x685659, ScenarioClass_ClearClasses_StreamerFeed, 0xA)
{
	StreamerFeed::Reset();
	return 0;
}

// A load - a saved game, or a replay seek restoring a keyframe - replaces every house and object.
DEFINE_HOOK(0x67E6DA, LoadGame_AfterInit_StreamerFeed, 0x6)
{
	ObserverModel::Forget();
	ObserverCameo::Forget();
	StreamerFeed::Reset();
	return 0;
}
