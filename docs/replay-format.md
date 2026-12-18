# Replay file format (`.yrrp`)

Defined in `src/Replay/ReplayFormat.h`. `ReplayFile.cpp` owns file I/O and compression-stream lifetime;
`ReplayFile.Metadata.cpp` captures the header and embeds the launch INIs.
`ReplayFrameCodec.cpp` encodes and decodes frame records and gameplay events through the file API.
`ReplayCanonical.cpp` builds the canonical form and its seals. `ReplaySystem.cpp` coordinates engine
capture and applies playback state. The hooks that drive it live in `src/Replay/ReplaySystem.Hook.cpp`.

Three readers outside the game mirror parts of this by hand, with no compile-time link to it:

- the CnCNet client, `DXMainClient/Domain/YRReplayGame.cs`: the header and the two embedded INIs;
- the replay analyser, `yrrp-analyser`: everything, including the canonical hash;
- the Quick Match ladder, `app/Http/Services/Replay/` in cncnet-ladder-api: the header, the embedded
  INIs, the frame stream, the statistics section and the canonical hash (not the checkpoint archive).

**Any change here must be made in all of them in the same change.** A size mismatch does not error;
it silently mis-parses every field after the point of divergence.

`GetReplayFPSFromGameSpeed` is duplicated the same way, as `YRReplayGame.GetFramesPerSecond`. The
client uses it to turn `TotalFrames` into a displayed duration, so the two have to agree.

The client does not hide a replay it cannot read. A file with the right magic and a version outside
its supported range is listed greyed out, with the Watch button disabled and the details pane saying
the game needs updating. Dropping it from the list instead - which is what happens to anything
without the magic number - would look to the player like the update had deleted their recordings.

## Layout

```
[ReplayHeader]        HeaderSize bytes (1096 today), #pragma pack(1), uncompressed
[spawn.ini]           SpawnIniSize bytes, raw deflate of SpawnIniRawSize bytes
[spawnmap.ini]        SpawnMapSize bytes, raw deflate of SpawnMapRawSize bytes
--- start of the raw deflate frame stream ---
[frame records]       repeated, one per recorded frame, monotonic
[end-of-stream]       a single zero byte
--- end of the raw deflate frame stream ---
[checkpoint archive]  optional; independent compressed saves and sidecars
[statistics section]  optional; raw deflate of StatisticsRawSize bytes of chunks
```

Both trailing sections are located by their header offset and size, never by position: each is
stamped into the header only once all of it is on disk, and either can be absent.

The header is never compressed, so a reader gets everything it needs to find the rest with a plain
read. The two INIs are each deflated on their own, so the client - which reads only the header and
spawn.ini to list a replay, and both INIs to launch one - inflates them with `DeflateStream` and needs
nothing of the frame stream.

Readers seek to the embedded spawn.ini by the header's own `HeaderSize`, never by their compiled
`sizeof(ReplayHeader)`. The two are equal for a file this build wrote and differ the moment a later
build appends a header field, which is the whole point of the field.

## Changing the format

During private development, update the spawner and every reader together without bumping the format
version or maintaining compatibility with older recordings.

For a future public release, three mechanisms can preserve existing recordings. All three only work
because the *reading* side of them shipped before anything used them. They cost nothing until then.

| Want to add | Use | Version |
|---|---|---|
| A header field | append and grow `HeaderSize` | stays |
| Per-frame data | a new frame block tag | stays |
| A statistics section chunk | a new chunk tag | stays |
| Anything that changes the meaning or position of an existing field | — | bump |

An **additive** change keeps `Version` at 1. Older readers skip what they do not recognize: header
bytes past their own `sizeof`, a frame block whose tag they do not know (every block carries its own
length), and a statistics chunk likewise. They keep playing the file.

After a public release, an **incompatible** change would bump `ReplayVersion`. The client rejects
unsupported versions before launching playback; the spawner does not check version compatibility.

The first twelve bytes - `Magic`, `Version`, `HeaderSize` - are fixed. Nothing may be inserted
ahead of them. The client uses `Version` to decide whether it can read the remaining layout.

None of this has anything to do with whether a replay will play back *correctly*. A version 1 file
that this build parses perfectly will still diverge if the rules, the engine, Ares, Phobos or the
mixes moved underneath it; that is what the client's per-file `[ReplayFileHashes]` check is for, and
the two questions are answered separately and independently.

## ReplayHeader

| Offset | Size | Field | Notes |
|---:|---:|---|---|
| 0 | 4 | `Magic` | `0x50525259` (`YRRP` in file order) |
| 4 | 4 | `Version` | `1` |
| 8 | 4 | `HeaderSize` | bytes from the start of the file to the embedded spawn.ini; what readers seek by |
| 12 | 4 | `GameMode` | `SessionClass::GameMode` — Campaign 0, LAN 3, Internet 4, Skirmish 5 |
| 16 | 4 | `UniqueIDCounter` | `ScenarioClass::UniqueID` at recording start |
| 20 | 4 | `Seed` | `Game::Seed` |
| 24 | 4 | `RandomNext1` | |
| 28 | 4 | `RandomNext2` | |
| 32 | 1000 | `RandomizerTable[250]` | full RNG table snapshot |
| 1032 | 4 | `SpawnIniSize` | bytes of embedded spawn.ini on disk |
| 1036 | 4 | `SpawnMapSize` | bytes of embedded spawnmap.ini on disk |
| 1040 | 4 | `RecordedGameSpeed` | 0–6; validated on load |
| 1044 | 8 | `RecordedUnixTime` | `time()` at recording start |
| 1052 | 4 | `TotalFrames` | last frame that carried a record |
| 1056 | 4 | `Flags` | bit 0 = `CleanShutdown`; see below |
| 1060 | 8 | `CheckpointArchiveOffset` | absolute offset of the [checkpoint archive](#optional-checkpoint-archive); 0 when there is none |
| 1068 | 4 | `CheckpointArchiveSize` | archive bytes; 0 when there is none |
| 1072 | 8 | `StatisticsOffset` | absolute offset of the [statistics section](#statistics); 0 when there is none |
| 1080 | 4 | `StatisticsSize` | section bytes on disk; 0 when there is none |
| 1084 | 4 | `SpawnIniRawSize` | spawn.ini inflated; 0 exactly when `SpawnIniSize` is |
| 1088 | 4 | `SpawnMapRawSize` | spawnmap.ini inflated; 0 exactly when `SpawnMapSize` is (a campaign) |
| 1092 | 4 | `StatisticsRawSize` | the statistics section inflated |

The map name and the game client version are deliberately not header fields: the client already
writes both into the embedded spawn.ini (`UIMapName`, `GameClientVersion`) and reads them back from
there for display, the same way it already does for `UIGameMode` (which was never in the header
either). Duplicating them into the fixed, hand-mirrored header would just be more fields the
readers have to keep in step for no benefit.

`TotalFrames` counts the last frame a record was *written* for. Every simulated frame carries a
record now that each one records a hash (see [Frame records](#frame-records)), so the two are the
same in practice. It is only ever used to show a duration.

`Flags` bit 0 is set by `StopReplaySystem` when it stamps `TotalFrames`, so a recording that died
with the process leaves both fields zero. That flag - not `TotalFrames > 0` - is what tells a
truncated recording apart from one that was quit on frame 0.

`ClassifyReplayHeader` checks the magic, minimum header size, RNG cursors, object ID counter,
embedded file size limits (stored and inflated, and that the two agree on whether a file is there),
and game speed. A larger `HeaderSize` is accepted and the surplus is skipped. Playback also checks
that `HeaderSize + SpawnIniSize + SpawnMapSize` fits the file before seeking. Version compatibility
belongs to the client.

`ClassifyReplayHeader` keeps distinct errors for unreadable input, a non-replay file, and malformed
headers. Playback failure is fatal because `StartScenario` has already skipped `CreateConnections`.

`ReplayFormat.h` static-asserts `sizeof(ReplayHeader) == 1096`, `sizeof(HouseStatsSample) == 84`,
`sizeof(MoneyInRecord) == 12`, `sizeof(StatisticsHouseRecord) == 282`, `sizeof(StatisticsGameRecord)
== 20` and `sizeof(SealRecord) == 36`, **and** the individual `offsetof` of every header field the
client hardcodes. Size alone does not pin a layout: swapping two fields of the same width, or
shortening one array while lengthening another, leaves `sizeof` untouched and mis-parses everything
from the point of divergence onward. The per-field asserts are what catch that. None of them can
see the readers outside the game - the messages point at them, but keeping them in step is still manual.

## Compression

Everything compressed in the file is raw deflate (RFC 1951, no zlib wrapper), produced by upstream
miniz 3.0.2, vendored byte-identical in `src/Vendor/miniz/` and configured through the `MINIZ_NO_*`
defines on its `ClCompile` entry in `Spawner.vcxproj` (deflate and inflate only). The frame stream is
driven by `Replay::DeflateWriter` / `Replay::InflateReader` in `src/Replay/ReplayStream.{h,cpp}`; the
INIs and the statistics section are each compressed in one call, at miniz's level 6. See
`src/Vendor/miniz/README.md` for provenance and how to verify it.

zstd was measured and is not worth a second codec. It wins on padded data - the frame stream as it
used to be, 111 bytes an event - but once records only hold what they carry, deflate at level 6
comes out level with zstd at 3 to 12 and costs the game about 50 ms over a 40-minute recording. Only
zstd at 19 does clearly better, around a fifth, at seconds of CPU per game.

A truncated stream is detected by clearing `TINFL_FLAG_HAS_MORE_INPUT` once the file runs out and
treating the resulting `TINFL_STATUS_FAILED_CANNOT_MAKE_PROGRESS` as end of data. Do not reinstate
the pre-1.16 behavior of leaving the flag set: older miniz zero-padded the input and decoded
plausible-looking garbage past the end of a cut-short recording.

The stream is sync-flushed every 60 game frames (`SyncFlushFrameInterval`). A sync flush ends the
current deflate block without resetting the dictionary, so everything written before it decodes on
its own. That is what keeps a recording a crash cut short usable: the reader inflates up to the last
bytes that reached the disk and then reports a short stream. At most 60 frames of play are lost - one
second at the fastest game speed, more at slower ones - and the header's `CleanShutdown` flag stays
clear, which is how a reader knows the recording is incomplete.

Independent per-block compression bounded to the same 60 frames of loss needs 16 KB blocks, which
compress about 8% worse than the single stream because each block restarts the dictionary.

`TotalFrames` and `Flags` are stamped together by `StopReplaySystem()`, which seeks back to
`offsetof(ReplayHeader, TotalFrames)` just before the file is closed. A game that crashes or is killed never reaches that, so both
stay 0 — the `CleanShutdown` flag is the only signal a reader has that the frame stream is
complete.

## Embedded spawn.ini

The spawner embeds spawn.ini byte for byte, deflated, and sets `SpawnIniSize` and `SpawnIniRawSize`.
It does not rewrite addresses or other values. Sanitization is the client's responsibility.

## Campaigns: one mission per recording

**A campaign recording covers the mission that was launched, and nothing after it.** Finish a
mission and the game moves straight on to the next one; that next mission is not recorded, and the
replay already on disk is the one that was just played.

The chain is the reason. `Do_Win` (0x685670) reads `[Basic] NextScenario` / `AltNextScenario` out of
the mission's own map, hands it to `Map_Select_Advance`, and calls `Start_Scenario` itself - all
without `Main_Game`'s frame loop exiting, and without the client or spawn.ini ever hearing about it.
A replay file, though, is built around the `spawn.ini` and `spawnmap.ini` the client wrote *before
the game started*, and those describe the launched mission only: its scenario name, its map, its
player. Recording the second mission would either need a second file the client knows nothing about,
or would leave the second mission's events sitting behind the first mission's scenario - which is
what used to happen, and plays back as the first mission's map driven by events that mean nothing on
it.

So `FinishRecordingAtMissionEnd` closes the recording out from the `Do_Win` hook - stamping
`TotalFrames` and `CleanShutdown` at the moment the mission ended, so quitting at the score screen
still leaves a complete file - and latches recording off for the rest of the launch
(`RecordingFinishedForSession`). `ReplaySystem::OnGameStartReset`, which runs once per game started
out of `Select_Game`, clears the latch.

Losing or restarting a mission is not the same case and is not hooked: both re-enter the *same*
scenario, whose spawn.ini is still the right one, so the retry records over the previous attempt and
the file describes the attempt the player actually finished with.

Loading a saved game from the in-game menu is the same case as winning, though: the game it loads
goes on from a state no spawn.ini describes, and `Load_Game` reaches the same `Clear_Scenario` hook
that starts a recording, which used to start a new one over the file from the loaded state. So
`FinishRecordingAtSaveLoad` closes the recording out from `Load_Game` (0x67E653, after the save has
opened and before `Decode_All_Pointers`) and latches recording off exactly as a won mission does.

### Difficulty

A campaign's difficulty is not in the map or the scenario: `Read_Scenario_INI` and
`HouseClass::Read_INI` read `OptionsClass::Difficulty`, which the game loads from RA2MD.INI's
`[Options] Difficulty`, and that holds whatever the player last picked in the campaign screen. The
client writes the mission's difficulty to spawn.ini as well, as `DifficultyModeHuman` and
`DifficultyModeComputer`, and the spawner applies `Difficulty = 2 - DifficultyModeComputer` before
the scenario starts. `DifficultyModeComputer` and not `DifficultyModeHuman`, because the latter is
pinned to normal for a mission with `PlayerAlwaysOnNormalDifficulty`, while the engine has always
used the slider for both sides. The embedded spawn.ini carries the key, so playback starts the
mission on the difficulty it was recorded on, whatever the viewer played last - recordings made
before this was applied included.

### Playback ends when the mission does

The same chain is why **watching** a campaign replay ends the game when the mission does. The score
screen still shows, and `Continue` is the way out of the replay - but `Continue` normally means
`Start_Scenario` for the next mission, a mission the replay has no events for and whose houses do
not match the ones playback set up. There is no Exit button to offer instead: the screen assumes a
campaign always continues. The victory and defeat movies are skipped; the score screen is the
mission's result and worth watching, minutes of full-screen video are not.

Three hooks handle it, all gated on `ReplayFile` being set:

| Hook | Site | Effect |
|---|---|---|
| `DoWin_SkipWinMovieDuringPlayback` | `loc_685915` | jumps to `0x68593A`, past `Play_Movie(WinMovie)` |
| `DoWin_EndGameAfterScoreScreen` | `loc_685965` | jumps to `0x685B2D` once the score screen is done |
| `DoLose_EndGameAfterPlayback` | `loc_686060` | jumps to `0x6863C3`, past the defeat movie and the replay prompt |

`loc_685965` is where the two score-screen branches meet - the one that presented it and the one a
map with `[Basic] SkipScore` takes past it - so playback leaves whether or not the mission wanted a
score screen. A campaign defeat has no score screen at all, which is why `Do_Lose` leaves at the
movie.

The two exit addresses are the functions' own tails, the ones vanilla takes for a one-time-only
mission and for a declined replay prompt. Both clear `GameActive`, which is what `Aux_Loop` returns,
so `Main_Game`'s loop breaks, `Spawner::StartGame` returns false on the next `Select_Game` call, and
the process exits back to the client. `StopReplaySystem` still runs on the way out, so the
divergence summary is still logged.

The gate is the `ReplayFile` key rather than `ReplayState.Playback`: a session launched to watch a
replay must not chain into another scenario even if playback itself stopped early on a read error,
or was taken over (see *Taking over*).

## Frame records

The frame writer owns the previous viewport, selection, and speed values used to omit unchanged
state. The frame reader owns the last decoded frame number and camera position and resets them when
the stream rewinds. Frame metadata is read in the main loop; gameplay events remain unread until the
queue hook consumes them, or seeking skips them. The codec checks block sizes and ordering;
engine-dependent side-channel checks are supplied by the caller.

All integers are little-endian. A *varint* is LEB128 - seven bits a byte, low first, the top bit set
on every byte but the last - and a *zigzag* varint maps 0, -1, 1, -2 ... to 0, 1, 2, 3 ... first.

A record:

```
varint  (frameDelta << 1) | hasHash   frameDelta >= 1 from the previous record (the first from -1);
                                      a single 0 instead is the end of the stream
uint16  hash                          when hasHash: the low 16 bits of the engine's state hash
varint  eventCount
blocks                                varint tag, varint length, that many bytes; tag 0 ends them
events                                eventCount of them
```

The blocks, in the order the writer emits them. Every one is optional, and a reader skips a tag it
does not know by its length, which is what lets a block be added later without invalidating
recordings made before it:

| Tag | Block | Contents |
|---:|---|---|
| 1 | TacticalPos | zigzag dx, zigzag dy: the change in `TacticalCoord1` since the last one recorded (from 0, 0) |
| 2 | Selection | varint count (max 4096), then that many varint unique IDs |
| 3 | SideChannel | varint count (max 64), then that many side-channel records, below |
| 4 | GameSpeed | uint8 game speed index, on the frames it changes |
| 5 | SelectionTriggers | varint count (1-4096), then that many varint unique IDs |
| 6 | HouseStats | varint count (1-32), then that many `HouseStatsSample` (84 bytes); every `HouseStatsIntervalFrames` (60) |
| 7 | MoneyIn | varint count (1-1024), then that many `MoneyInRecord` (12 bytes) |
| 8 | Seal | a `SealRecord` (36 bytes); see [Canonical hash](#canonical-hash). One block per seal |
| 9 | DroppedHouses | varint count (1-32), then per house varint house index and varint the `Frame` it was flagged on; see [Players dropped outside the event stream](#players-dropped-outside-the-event-stream) |
| 10 | SidebarTab | uint8 `SidebarClass::ActiveTabIndex` (0-3), on the frames it changes; see [The sidebar tab](#the-sidebar-tab) |

Playback reads the first five, DroppedHouses and SidebarTab, and skips the rest, which are for readers outside the game.

### The sidebar tab

Which tab the sidebar shows is the player's own screen, like the camera and the selection: no event
carries it. Each frame's capture reads `SidebarClass::ActiveTabIndex`, and the writer puts a block in
only when it differs from the last one written - which, from -1, includes the first frame - so it
costs nothing while the player leaves the tab alone. The comparison is the writer's, not the
capture's: captures run a frame or two ahead of the writes, so a capture comparing against the last
written tab sees a change again until it has been written. Any tab change the game makes itself is
recorded the same way, as the player saw it.

Playback calls `SidebarClass::SetTab` (`Change_Tab`, 0x6A7590: buttons and a redraw, nothing more)
on each recorded change, and once more after a seek with the last tab the skipped records carried.
Only from the recording player's own seat: from another seat the sidebar is that player's build
options, and the spectator seat's is the observer's. A tab the viewer clicks stays until the
recording's next change.

The block was added without a version bump, as an additive change is: a recording made before it has
none and playback leaves the tab alone, and a reader that predates it skips it by its length.

### Players dropped outside the event stream

`Destroy_Connection` (0x5DA750) normally removes a player by queueing `E_REMOVEPLAYER`, which the
stream records like any event. Twice it flags the house to die itself instead, and nothing in the
events says so: on frame 0, which is how `Scenario_Load_Wait` (0x684370) drops a player whose load
never reached 100% ("Player %s failed to make it into the game"), and for a player leaving an
Internet game with `bTournament` set. Without a record, playback keeps that house alive and diverges
from the first frame - the house is blown up by its first `HouseClass::AI`.

Both are `mov ecx, ebx; call Flag_To_Die` (0x5DA873 and 0x5DA90D, 7 bytes), hooked to make the call
and note the house and `Frame`. The note goes into the next frame captured at `Main_Loop` 0x55D878,
which is before that frame's logic, and playback calls `Flag_To_Die` at the same point and sets the
house's `BorrowedTime` to start on the recorded frame. The block is not part of the
[canonical hash](#canonical-hash): only the machines that dropped the player have it, and a split at
load leaves the others with a different game.

A side-channel record: uint8 type, zigzag house, zigzag aux, zigzag X, Y and Z, a varint length and
that many bytes of UTF-8 sender name, the same for the text, then for a chat message a uint8 of flags -
bit 0 a salt, bit 1 recipients, no others - followed by the 16-byte salt of its
[fingerprint](#chat-fingerprints) when bit 0 is set, and by a uint8 label and a uint8 recipient mask
when bit 1 is (see [Chat recipients](#chat-recipients)).

An event: uint8 type, uint8 house, zigzag (`Frame` - the record's frame), then its payload:

- for a vanilla type, the `EventClass::EventLength` (0x8208EC) bytes the network carries for it -
  `VanillaEventLength` in `ReplayFormat.h`;
- for the spawner's own types, `EventExt::GetDataSize`;
- for `FRAMEINFO`, `CommandCount` (2 bytes), `Delay` (1) and a `FrameInfoCheck` (1) in place of the
  CRC: whether the peer's hash of the frame matched the recorder's own (`LatestFramesCRC`), the check
  `Execute_DoList` makes with it at 0x64C6F2, or 2 where it was not comparable - including while
  `Queue_AI_Multiplayer`'s skip-CRC timer (0xAFA450) has time left, when the game makes no check. The CRC itself is
  the recorder's own hash unless that peer was out of sync, which is what the flag keeps;
- for any other type - another module's, whose length is not known here - a varint length and the
  whole 104-byte union.

Only the payload bytes go in because they are the only ones an event has. A received event's union
is zeroed before the network bytes are copied in (`Breakup_Receive_Packet`, 0x64BDD0), but the
`EventClass` constructors never clear it, so the recording player's own events carry leftover stack
past their payload. Nothing reads it - a receiver never has it - and storing it would make each
player's copy of the same order different bytes. Playback rebuilds the event zeroed, with `Frame`
put back from the delta. For a gameplay event that delta is always 0: `Execute_DoList` runs an event
only on the frame it is stamped with.

Every simulated frame carries a record, because every frame records a hash. Frame numbers are
still only guaranteed monotonic rather than contiguous: a reader must not assume it can index them.

### Which events a frame holds

Recording an event on the frame its `Frame` field names would be wrong, because `Execute_DoList`
(0x64C380) rewrites that field before it executes anything: any event sitting between
`NewMaxAheadFrame1` and `NewMaxAheadFrame2` is moved to the latter and left in the queue unexecuted,
to run on that later frame instead. The engine logs each one as `DoList: Moving event from frame %d
to frame %d`.

So the frame an event belongs to is decided by the engine, and recording takes it from the one
instruction that decides it. `ExecuteDoList_RecordConsumedEvent` hooks `0x64CAC0`, where
`Execute_DoList` sets `IsExec` on a queue entry - the single point every path through the function
converges on. `EAX` there holds the engine's own scaled slot index, so the entry is at
`DoList.List + EAX * 3` (`sizeof(EventClass)` is 111, and the instruction addresses the flag as
`[eax + eax*2 + &DoList.List.IsExec]`). Each event is copied out as it is consumed, in the order the
engine consumed it. The two post-execute sites - `0x648234` for multiplayer, `0x6475B3` for campaign
and skirmish - then write the frame's collected events once the frame is known to be complete.

`MEGAMISSION` - what an ordinary unit order is - is the one type recorded elsewhere, by
`ExecuteDoList_RecordAcceptedMegaMission` at `0x64C75D`. It never runs in place: `Execute_DoList`
copies it into a second queue (`MegaMissionList`, `EventClass::MegaMissionList` in YRpp), marks the
original consumed, and runs the copy later, after `Queue_256_Sort` has reordered the batch. Reaching
the mark therefore does not mean the engine kept it - when that queue is already full at 256 entries
the copy is skipped and `0x64C743` jumps straight to the mark, so the order never happens. Recording
from the accept path instead keeps a dropped order out of the file; recording it would make playback
carry out an order the recorded game never did.

Three kinds of event are therefore absent from a frame that a naive capture would have put there:
one the engine rescheduled, which is recorded on the frame it finally runs on; one it discarded as
`Packet received too late!`, which is never recorded because it never ran; and a `MEGAMISSION`
dropped for want of room in `MegaMissionList`.

**Do not record by comparing `IsExec` before and after `Execute_DoList`.** That approach - take the
address of every unconsumed entry at the event pump, then copy out the ones marked afterwards -
looks equivalent and is not, because on RA2 the flag does not mean "ran". A `MEGAMISSION`, which is
what an ordinary unit order is, never executes in place: `Execute_DoList` copies it into a second
queue (`DoList_256`), marks the original consumed immediately, and runs the copy later, after
`Queue_256_Sort` has reordered the batch. The marked original stays in `DoList` until `Clean_DoList`
reaches it, so any later frame's scan sees it already-marked and skips it - and the event is lost
from the recording entirely. Measured on one recording, four of the five frames that carried an
event wrote nothing at all. Playback then runs a game where an order was never given, and diverges
one frame later.

Tiberian Sun has no `DoList_256` and executes every due event inline, so a design checked against
that source reads as correct. It is not; check `Execute_DoList` in the RA2 binary.

Hooking `EventClass::Execute` (0x4C6CB0) is the other trap, in the opposite direction:
`Execute_DoList` handles `FRAMEINFO`, and `EXIT` and `OPTIONS` belonging to another player, inline
and never calls `Execute` for them, so that recording would lose every network timing sample and
every remote quit. `0x64CAC0` is reached by all of them.

`SideChannelRecord` carries chat, beacons and taunts, which travel over the game's global channel
rather than the deterministic event queue and so are reproduced directly rather than re-injected.
`Type` is `1 = ChatMessage, 2 = BeaconPlace, 3 = BeaconDelete, 4 = BeaconText, 5 = Taunt`; `Aux` is
overloaded per type (colour scheme index for chat, beacon slot 0–2 for beacons, raw command byte
for taunts).

The three do not reach the recording player the same way, and that is what decides how much of
each a replay can hold.

Chat is filtered by the *sender*. `Message_Input` (0x55E420) picks a scope from the key that opened
the prompt - `0x0D`, `0x08` and `0x5C` set the scope global at 0xABCE18 to 1, 2 and 3 - and the
send loop at 0x55EF48 then walks `HouseClass::Array` and keeps only the houses that scope selects:
those whose `ChatMask` byte (0xA8D108) is set, mutual allies, or everyone. Each surviving house
gets its own `Send_Global_Message`, addressed to the connection whose `Connection_Name` matches
that house's `UIName`. Taunts do the same through `ChatMask` alone
(`TauntCommandClass::Process`, 0x536350).

Beacons do not. `BeaconManagerClass::Place` (0x430BA0) sends to every player node with no ally
check at all; the ally test on the receiving side only gates the radar ping and the EVA line, and
the `BeaconClass` is created in `Beacons[house][slot]` either way. Visibility is decided at draw
time by `Beacon_canbeseen` (0x4308B0), against `PlayerPtr`.

So a recording holds every beacon placed in the game, but only the chat and taunts the recording
player sent or was addressed to receive. A message between two other players never touched the
recording machine and is absent from the file rather than filtered on read.

Replays get shared, so these records are treated as untrusted on read.
`SideChannels::ValidateRecord` (`ReplaySideChannels.cpp`) terminates `SenderName` and `Text` - the
codec decodes them from untrusted UTF-8 into fixed arrays - and then checks each type:

- chat: `House` within the 8 houses `BeaconManagerClass::Beacons[8][3]` allows for. An `Aux` outside
  `ColorScheme::Array` is not a reason to drop the line; it falls back to scheme 0;
- beacon place: `House`, `Aux` from -1 (the engine picks a free slot, which is how a local placement
  is recorded unless it replaces the oldest beacon) to 2, and X and Y inside the 512x512-cell map;
- beacon delete and beacon text: `House`, and `Aux` a slot from 0 to 2;
- taunt: `Aux` a valid taunt command (`VoxClass::IsValidTauntCommand`). The house is not checked.

Records that fail are still read, to keep the stream aligned, and then dropped.

## Desync detection

Playback is the recorded simulation re-run from a file instead of from the wire, so it can drift
off the recording exactly the way two network peers desync - a difference in game files, a rules
change, an engine change between spawner versions. Before this, that showed up only as a replay
that quietly stopped matching what happened, with nothing saying so.

The engine already computes the hash needed to catch it. `Compute_Game_CRC` (0x64DAB0) folds every
infantry, unit and building's coordinates and facings, every house's tally byte, the display layers
and the logic queue into `GameCRC` (0xAC51FC), and `Queue_AI_Multiplayer` calls it once per frame
and stores the result into `CRC[Frame & 0xFF]` for the network sync check. In a multiplayer
recording the replay system reads that same value and never hashes anything itself.

`Queue_AI_Multiplayer_ReplayGameCRC` (0x647689) sits on the instruction straight after that call.
Recording stores the hash on the frame's pending capture; playback compares its low 16 bits against
what the recording wrote for the same frame. Both modes read it at that one site, which is what makes the
two values comparable: it is the same instant in the frame, after `LogicClass::AI` and before
`Execute_DoList` (0x64822F) applies the frame's events.

That site, and not the event pump at 0x64820E, because 0x64820E does not run every frame. With
`PacketProtocol` 2 the function services the connection and returns at 0x647F63 on every frame that
is not a multiple of `FrameSendRate`, long before reaching it. The hash site is ahead of that
return, so it is reached on every frame in both modes.

Campaign and skirmish never reach `Queue_AI_Multiplayer`, and `Queue_AI`'s own branch for them never
computes the hash. There `Queue_AI_Singleplayer_ReplayGameCRC` (0x6475B3) calls `Compute_Game_CRC`
itself, through `ComputeAndCaptureGameCRCForCurrentFrame`, once per frame while recording or playing
back. That site is after `Execute_DoList` has run the frame's events, not before it as in
multiplayer; recording and playback both read it there, so the two values are still comparable.

On a mismatch, playback logs the frame and both hashes and prints *"Replay playback has diverged
from the recording."* in-game, then **keeps playing**. A diverged replay is wrong, not broken, and
stopping would take away the only view of what actually went wrong.

The in-game message is shown once, on the first mismatch, but the comparison keeps running to the
end of playback. Whether a mismatch persists or clears up on the next frame is the difference
between the simulation having actually come apart and something being off for a moment in a value
that only the hash reads, and stopping at the first one throws that distinction away. The first ten
divergences are logged with their frame and both hashes, a return to matching is logged with the
range it covered, and a total is written when playback ends.

`Compute_Game_CRC`'s last act is to draw from `ScenarioClass::Random` **and fold the drawn number
into the hash**, which makes it part of the simulation. In multiplayer nothing in this path may call
it: an extra call would pull the RNG out of step with the recording and cause the very divergence
it is there to report. The single-player call above is safe only because it is made exactly once a
frame in recording and in playback alike, so its draw is part of the recorded game. A campaign or
skirmish that is recorded therefore takes a different random course from the same game unrecorded,
which matters to nothing. Any new call - or a frame where only one of the two modes makes it - breaks
playback.

### What the hash reads

`Compute_Game_CRC` folds in every infantry, unit and building's coordinates and facings, the
`DisplayClass::Layer` and logic-queue objects' coordinates and types, that RNG draw - and, once per
house, the single byte at `HouseClass+0x241`, which is `MapIsClear`.

That last one is a trap for anything playback does to the local view, because `MapClass::Reveal`
(0x577D90, `Clear_Shroud`) sets `house->MapIsClear = 1` as its very first statement, ahead of every
guard in it, and `MapClass::Reset_Shroud` (0x577AB0) clears it at 0x577ACA. The viewer's reveal
never calls either function (see "Showing the whole map" below), so the flag is left where the
recorded simulation put it. Nothing plays off it in any case: `MapIsClear` is read by exactly three
functions - `Compute_Game_CRC` (0x64DCCA), `HouseClass::Compute_CRC` (0x502FFF) and
`Print_CRCs_Current_Player` (0x64E250) - all hashes or diagnostics.

`MakeObserver` is clear of the hash too; it only sets `HouseClass::Observer`. Anything added here
that writes house state must be checked against `HouseClass+0x241` specifically.

Only the low 16 bits of the hash are stored. A hash does not compress, so on a long game they were the
largest single part of the file at 32 bits, and 16 lose nothing that matters: a simulation that has
come apart stays apart, so a frame that matches by chance - one time in 65,536 - cannot hide it, and
the first divergent frame is found exactly with the same odds. Comparing costs the same either way.

## Statistics

A recording carries the game's statistics in two places, both written by
`src/Replay/ReplayStatistics.cpp`: a per-house sample in the frame stream every
`HouseStatsIntervalFrames` frames, which is what an end-of-game timeline is drawn from, and a
statistics section after the frame stream with the end-of-game counts. Unlike `stats.dmp` they are
recorded in every mode a recording covers - multiplayer, skirmish and campaign - whether or not the
spawner writes `stats.dmp`, which only the Quick Match client asks for (`WriteStatistics`).

Everything is a plain read of engine state. Nothing calls into the simulation, so recording
statistics cannot change what a game does. The sample is taken at the frame's hash site
(`Queue_AI_Multiplayer_ReplayGameCRC`, 0x647689, and the single-player equivalent), for the same
reason the hash is: that site is reached on every frame, after `LogicClass::AI`.

### HouseStatsSample

Every house whose `HouseTypeClass::MultiplayPassive` is clear - so not Special, Neutral or the
civilians - up to 32. 21 little-endian `int32`s:

| Field | Source |
|---|---|
| `HouseIndex` | `HouseClass::ArrayIndex` |
| `Credits` | `Balance` (0x30C) |
| `StoredOreValue` | `OwnedTiberium.GetTotalValue()` (0x6C9600): ore waiting in refineries and silos |
| `CreditsSpent` | `CreditsSpent` (0x2DC) |
| `HarvestedCredits` | `HarvestedCredits` (0x2E0) |
| `PowerOutput`, `PowerDrain` | 0x53A4, 0x53A8 |
| `Units`, `Infantry`, `Aircraft`, `Buildings` | `OwnedUnits` (ships included), `OwnedInfantry`, `OwnedAircraft`, `OwnedBuildings` |
| `ArmyValue`, `BuildingValue` | summed `TechnoTypeClass::Cost` over `TechnoClass::Array` for the house: alive, and out of limbo unless inside a transport - a factory holds what it is building as a limbo object |
| `UnitsKilled`, `BuildingsKilled` | sums of `KilledUnitsOfHouses[20]` / `KilledBuildingsOfHouses[20]` |
| `UnitsLost`, `BuildingsLost` | the fields YRpp calls `TotalKilledUnits` / `TotalKilledBuildings` - see below |
| `UnitsBuilt`, `BuildingsBuilt` | sums of the `Built*Types` trackers |
| `Score` | `PointTotal` (0x54E8) |
| `Flags` | `HouseStatsFlags`: defeated, winner, loser, observer, human, lost connection, resigned, recording player |

Total income is deliberately not a field. `HouseClass::Spend_Money` (0x4F9790) adds everything it
takes, cash or stored ore, to `CreditsSpent`, and every other way money arrives goes through
`Refund_Money` (0x4F9950), which only adds to `Balance`. So the change in money on hand plus the
change in credits spent is exactly the money gained from any source. A reader works it out.

### Income by source

`HarvestedCredits` is useless in YR: the only instruction that writes it is the `HouseClass`
constructor, so the packet's `HRV` is always 0. Since all income passes through `Refund_Money`,
`HouseClass_RefundMoney_ReplayIncome` (0x4F9950, stealing `mov eax, [esp+4]; mov edx, [ecx+30Ch]`)
records each payment with the address it returns to, as a `MoneyIn` record.

The recorder records the raw caller and **never** decides what it was. Most of the income that
matters does not come from gamemd's own call sites: Ares takes over harvester and slave unloading
(0x73E4A2, 0x522D75 into its `DepositTiberium`) and oil derricks and capture bonuses (0x43FD2C,
0x4482BD into `TransactMoney`), and pays through its `GiveMoney` stub; Phobos does the same for
selling units, warhead `TransactMoney` and passenger-deletion refunds. Those call sites move with
every Ares or Phobos build, so classifying them in the recorder would tie the replay format to one
build of each. Instead the statistics section carries a module table (`MODS`, below), and a reader
resolves each caller to a module and offset and looks it up in a table of its own - the analyser's
`IncomeClassifier`, which a user can extend with an `income-callers.json` next to it without
touching the recorder. The `GiveMoney` stubs in both DLLs restore the stack before jumping to
`Refund_Money`, so a DLL caller is the DLL's own call site + 5, not an address inside the stub.

The gamemd callers, for reference (return address = call + 5): `FactoryClass::Abandon` 0x4CA046 and
`BuildingClass::Grand_Opening` 0x446E8F/0x446EDD are refunds of cancelled or unplaceable production;
the `Per_Cell_Process` sites 0x73A0B7, 0x73A0FB, 0x73A125, 0x73A157 and 0x51987B are grinders, not
harvesting; `Mission_Deconstruction` and `Sell_Back` are selling; `Goodie_Check` 0x4824D4 is a money
crate; `BuildingClass_Infiltrate` 0x45745B and the money drain 0x6FA1C0 are stealing.

A refund is money that was spent and came back, so a reader should take it off `CreditsSpent` and
leave it out of income. Any income that never passed through `Refund_Money` - vanilla
`Harvested_Ore` (0x4F9610) without Ares, or ore held in storage - shows up as the difference between
the derived income and the recorded payments. A human's starting credits are set directly, not
paid. An AI house also gets a bonus on frame 0, paid through `Refund_Money` by `Read_Scenario_INI`
(return address 0x686A78): its starting credits × `MultiplayerAICM` (Rules +0x1308) for its
`AIDifficulty` (+0x184), as a percentage - 400,000 on top of 100,000 for a Brutal AI. A reader
should count that as starting money, not income.

### Losses by type

The engine keeps only `UnitsLost`/`BuildingsLost` totals. Both functions that increment them -
`TechnoClass::Record_The_Kill_Object` (0x702D40) and `Record_The_Kill_House` (0x703230) - are hooked
on their first six bytes (`push ecx; push ebp; push esi; mov esi, ecx; push edi`), and count the
object by type on the engine's own condition: any vehicle, infantry or aircraft; a building only
when it is not `Insignificant` and its `OwnerCountryIndex` (+0x53C) is not -1; and, for
`Record_The_Kill_Object`, whose whole tally sits inside the test, only a type without `DontScore`.

### Tech buildings destroyed

`Record_The_Kill_Object` and `Record_The_Kill_House` credit the killer with a building only when its
type is not `Insignificant`, and every tech building is - so destroying an oil derrick, outpost,
airport and so on counted nowhere, not in `KilledBuildingTypes`, `KilledBuildingsOfHouses` or
`stats.dmp`. The same two hooks count them, crediting the killer's house (the `source` techno's owner,
or the `source` house) by type, for a building whose type is `Insignificant`, without `DontScore`, not
`CanBeOccupied` (the civilian houses), and either `Capturable` (the stock tech buildings) or owned by
a house that is not `MultiplayPassive` when it dies (map-made precaptured derricks such as
`CAOILD6` are not `Capturable`). The count is added into the written `KilledBuildings` array, where
the engine can never have put anything for an `Insignificant` type; a reader that wants only the
engine's count skips the entries whose type has the `Insignificant` flag. The house record's
`KilledBuildingsOfHouses`, and the samples' `BuildingsKilled` summed from it, stay the engine's own.

`KilledUnitsOfHouses`/`KilledBuildingsOfHouses` are not only kills: `TechnoClass::Captured`
(0x7014A0) increments the new owner's entry for the old owner on every capture or mind control,
`Insignificant` buildings included - so a map's precaptured tech buildings show there as buildings
"killed" of the neutral house at the start of the game. The capture runs `Record_The_Kill_Object`
with no source, so it is not counted as a tech building kill.

### The statistics section

Written by `StopReplaySystem` after the checkpoint archive, as one raw deflate block of
`StatisticsRawSize` bytes. Inflated, a list of chunks, each `uint32 tag`, `uint32 length`, then that
many bytes; tags are four ASCII characters with the first in the low byte (`MakeChunkTag`). A reader
skips tags it does not know.

- **`TYPE`** - `uint32 listCount`, then per list `uint32 AbstractType` (BuildingType, InfantryType,
  UnitType, AircraftType), `uint32 count`, and per type: `char ID[24]`, `char Cameo[25]` (art
  `CameoFile`), `uint16 nameLength` and that many UTF-16 characters of `UIName` (the string table
  entry, as the game showed it), `int32 Cost`, `uint32 flags` (naval, `DontScore`, `Insignificant`).
  This is the exact type order every heap index in the file refers to - the events' Produce/Place
  indices as well as the counts below - so a reader needs no rules file. Captured at the first
  sample, after the map has appended its own types.
- **`HOUS`** - `uint32 houseCount`, then per house a `StatisticsHouseRecord` (282 bytes: index,
  `UIName`, country ID, colour scheme, spawn position, allies, flags, money, power, units and
  buildings lost, score, `KilledUnitsOfHouses`/`KilledBuildingsOfHouses`),
  then `uint32 arrayCount` and per array `uint32 n` and `n` `int32`s, trailing zeros trimmed, in
  `StatisticsHouseArray` order: built aircraft/infantry/units/buildings, killed
  aircraft/infantry/units/buildings, captured buildings, collected crates (indexed by `Powerup`),
  what is left at the end of aircraft/infantry/units/buildings, and the recorder's lost
  aircraft/infantry/units/buildings.
- **`GAME`** - a `StatisticsGameRecord` (20 bytes): `time()` at close (with the header's
  `RecordedUnixTime`, the wall-clock length, and so the average frame rate), the last frame, the
  first frame the game's own `OutOfSync` flag (0xA8B8C2, the packet's `OOSY`) was seen set, and
  `OutOfSync` and `SawCompletion` (0xA8B8C1, the packet's `FINI`) at close.
- **`MODS`** - `uint32 count`, then per loaded module `uint32 Base`, `uint32 Size`, `uint32
  TimeDateStamp` (from its PE header: which build it is), `uint16 nameLength` and that many UTF-16
  characters of the file name. Taken with a Toolhelp32 snapshot at close. This is what turns a
  `MoneyIn` caller back into a module and offset, since Ares.dll and Phobos.dll are relocated.
- **`SEAL`** - `uint32 count`, then that many `SealRecord`: every seal of the
  [canonical hash](#canonical-hash), the last one over whatever followed the final full interval.
- **`STAT`** - the game's own statistics packet, byte for byte what `stats.dmp` holds, when the game
  built one. Captured in `SendStatisticsPacket_WriteStatisticsDump` (0x6C856C) whether or not
  `stats.dmp` is written.

### When the end-of-game snapshot is taken

The `HOUS` records are a snapshot of every house, taken - never between samples - at:

- **`Send_Statistics_Packet` starting** (0x6C6F50), then frozen, because the packet rewrites the built
  trackers as it runs.
- **The recording closing**, in `WriteSection`, whenever `HouseClass::Array` still holds the houses.
- **`Clear_Scenario` starting** (0x6851F0), while a recording is open: the last moment the houses exist.

The last is a safety net. Every path that closes a recording runs while the houses still exist:
`Main_Game`'s loop exit (0x48CEAF, before anything clears the scenario), `Disconnect_Gracefully`
(network shutdown only), the Aux_Loop abort, `Do_Win`, and `Game_Exit` (which never clears the
scenario). Houses are only deleted by `Clear_Scenario`, whose callers - `Read_Scenario_INI` for a new
game, the random map generator and savegame loading - run after `Select_Game`'s reset (0x52DAEF) has
already closed any recording. The per-sample `UnitsBuilt`/`BuildingsBuilt` are summed from the
trackers directly, and from the frozen snapshot once the packet has started.

### What the engine's counters actually mean

Verified in the binary; worth writing down because the names mislead.

- **Built** is every object that joins the house: `HouseClass::Tracking_Add` (0x4FF700) increments
  the `Built*Types` trackers for anything produced, deployed, captured, mind controlled or placed at
  the start. No game mode check.
- **Killed** is credited to the killer by `TechnoClass::Record_The_Kill_Object` (0x702D40): the
  `Killed*Types` tracker by type, and `KilledUnitsOfHouses[victim]` / `KilledBuildingsOfHouses[victim]`
  by the victim's house. No game mode check.
- **Lost** is the same function incrementing, on the *victim's* house, the fields at 0x5434 and 0x5488
  that YRpp names `TotalKilledUnits` and `TotalKilledBuildings`. They are losses, not kills.
- **UNL/INL/PLL/BLL in `stats.dmp` are what was *left*, not what was lost.** `Send_Statistics_Packet`
  (0x6C6F50) clears the four built trackers and refills them from the house's current objects
  (0x6C7D98-0x6C7EA8) before packing them under those tags - which is why `BLL` includes captured
  buildings. There is no per-type loss count anywhere in the engine.
- That refill destroys the built counts, and `To_Network_Format` (0x749100) leaves the trackers
  byte-swapped. So `SendStatisticsPacket_ReplayFinalSnapshot` (0x6C6F50, the function's first
  instruction, `mov eax, 8394h`) takes the recording's end-of-game snapshot first and freezes it, and
  every tracker read goes through the tracker's `InNetworkFormat` flag.
- **Captured buildings and crates** are only counted in an Internet game: `cmp Session, 4` at
  0x448524 (`BuildingClass::Captured`) and 0x481D6B (`CellClass::Goodie_Check`). `Statistics.cpp`
  already opened the first for `WriteStatistics`; both now also count while a replay is recording,
  so LAN, skirmish and campaign recordings have them. The trackers are score keeping only -
  `Send_Statistics_Packet` is their one reader - so counting them changes nothing a game does.

## Canonical hash

Every player who records a game writes a different file: their own camera and selection, the chat
and taunts addressed to them, the network events their own peers sent them. But underneath all of
that, every copy holds the same game. The *canonical form* is that shared part, and the recorder seals
a SHA-256 chain over it as it goes. Two copies of one game carry the same seals; a copy that was
edited carries different ones, however carefully the edit was made, because the seals of the other
copies - and any the ladder or a replay site kept - do not move with it.

The seals do not stop anyone editing a file: the algorithm is public, and someone who edits the game
and recomputes the chain gets a file that passes its own check. What they cannot do is make it agree
with anyone else's copy. That is the point of comparing seals between copies, and of keeping just the
seals of an old game once its files are gone.

It is built in `src/Replay/ReplayCanonical.cpp` and mirrored in the analyser's `Canonical.cs`, which
`yrrp --verify` (a file against itself) and `yrrp --compare-seals` (two files) use.

### Why every copy is the same

- **Events run in the same order everywhere.** `Execute_DoList` (0x64C380) walks the houses in
  `HouseClass::Array` order and runs each house's events in the order that house sent them. The
  recorder captures them in exactly that order (see [Which events a frame holds](#which-events-a-frame-holds)).
- **The state hash is the same everywhere** - that is what the game's own sync check relies on.
- **The start state is the same everywhere**: the header's seed, randomizer and object ID counter, and
  the map, which the client writes byte for byte the same for every player.

Two things are not, and the canonical form leaves them out or normalises them:

- **The network's own events.** Each peer sees its own set - the local `FRAMEINFO` never even enters
  `DoList` - so `EMPTY`, `FRAMESYNC`, `MESSAGE`, `RESPONSE_TIME`, `FRAMEINFO`, `ADDPLAYER`, `TIMING`,
  `PROCESS_TIME`, `PAGEUSER`, `REMOVEPLAYER`, `LATENCYFUDGE`, `MEGAFRAMEINFO`, `PACKETTIMING`,
  `ABOUTTOEXIT`, `FALLBACKHOST`, `ADDRESSCHANGE` and `ResponseTime2` are not part of it, nor is any
  type whose length this build does not know. A `ChatFingerprint` is.
- **Two bytes of a `MEGAMISSION`.** A group order travels as one full order followed by the other
  units' `Whom` alone, so every receiver gives the rest of the group the first order's `Follow`
  (payload bytes 17-21) while the sender has each unit's own; and payload byte 6 is the receiving
  side's unit-list slot (0x64BE75), which the sender's own copy never has. The canonical form zeroes
  byte 6 of every `MEGAMISSION`, and the `Follow` of every one that continues a group: same house,
  immediately after another `MEGAMISSION`, and equal to it in payload bytes 5-16 and 22.

Measured on a pair of copies of the same Quick Match game, raw events differed on 108 of 5,645 shared
frames and the canonical form on none.

### The descriptor

The chain starts from SHA-256 of a description of the game:

```
"YRRPSEAL"                   8 bytes
uint32 1                     descriptor version
uint32 GameMode, int32 UniqueIDCounter, int32 Seed, int32 RandomNext1, int32 RandomNext2,
uint32 RandomizerTable[250], uint32 RecordedGameSpeed      as in the header
SHA-256 of the map           the inflated spawnmap.ini; of zero bytes for a campaign
uint32 count, then that many player entries, sorted as byte strings
```

A player entry is uint8 human, uint8 observer, int32 colour, int32 country, int32 difficulty, uint32
name length and the UTF-8 name. Each copy's spawn.ini lists its own player first and the others
after, so the entries are sorted to make the order nobody's. They are read from spawn.ini with a
deliberately small INI reader, so that a reader outside the game can reproduce it exactly: `[section]`
and `key=value` lines, section and key names without case, values trimmed of spaces, tabs and
carriage returns, the first occurrence of a key kept. For each of `[Settings]`, `[Other1]` ...
`[Other7]` with a non-empty `Name`: human, `IsSpectator` (true when it starts with 1, t, T, y or Y),
`Color` and `Side` (read as `strtol` does, -1 when absent), difficulty -1. Otherwise an AI slot from
`[HouseColors]`, `[HouseCountries]` and `[HouseHandicaps]` `Multi1` ... `Multi8`, left out when all
three are absent.

### The chain

A frame belongs to the canonical form when it has a hash or at least one canonical event - which the
file always records, so the chain can be rebuilt from the file alone. Its bytes are:

```
varint frame number, uint8 hasHash, uint16 hash (when there is one),
varint count, then per canonical event: uint8 type, uint8 house, the normalised payload
```

The chain runs in intervals of `SealIntervalFrames` (900) frames of game time: the first is frames 0
to 899. With H0 = SHA-256(descriptor), each interval's seal is SHA-256 of the previous seal followed
by the bytes of every canonical frame in the interval. An interval with no frames in it is still
sealed, over the previous seal alone. A `SealRecord` is the interval's last frame and its hash.

Each seal is written as a `Seal` block on the record of the first frame after its interval, so a
recording cut short by a crash keeps every seal up to the last sync flush. When the recording closes
cleanly the chain is finished with one more seal, over whatever followed the last full interval and
through the last frame recorded, and the statistics section's `SEAL` chunk lists them all.

Two copies of a game disagree only on that final seal, because each player's recording ends on its
own frame. Every full interval both reached is the same.

### What it is for

- **Telling which copy is genuine.** Copies that agree are the same unedited game; the first interval
  where two disagree is where one was changed, or where the two machines desynced.
- **Keeping evidence cheaply.** A replay site or the ladder can keep a game's seals - 36 bytes per 15
  seconds of game at full speed, under 10 KB for an hour - long after the files are deleted, and check
  any copy someone produces later against them.
- **A canonical file.** A tool can strip a recording down to the header, the INIs and its canonical
  frames, dropping the camera, selection, chat, statistics and checkpoints, and still verify it.

## Chat fingerprints

Chat does not go through the game's lockstep at all: each message goes to its recipients over the
global channel (`Message_Input`, 0x55E420), so it is in nobody's event stream and on no fixed frame,
and nothing in a replay could tell a real line from an edited one. A fingerprint puts a trace of every
message into the lockstep stream, where every player's copy holds it on the same frame.

When a player sends a message, `MessageSend_DisableChat` (0x55EF38, just before the send loop) gives
it a fresh 16-byte random salt and puts it in the chat packet after the vanilla fields, behind a
`YRC2` magic: at offset 280 the magic, the salt, a uint8 saying whether there is one, then the
[recipients](#chat-recipients). The vanilla fields end with two dwords, the sender's colour at 272 and
at 276 a checksum the receiver recomputes (0x48D8F0) and drops the message on a mismatch, so nothing
of the spawner's may start before 280. The packet goes out at the full `GlobalPacketType` size (455 bytes)
and arrives whole in `GPacket` (0xA8D638, 456 bytes long), so all of it reaches every recipient. When the message is
printed locally (`MessageInput_Print`, 0x55F0A8), the sender queues a `ChatFingerprint` event
(`EventTypeExt` 0x31) holding the first 16 bytes of

```
SHA-256("YRCHAT1" || salt || uint8 sender house || the message's UTF-16LE code units)
```

Both sides record the message with its salt: the sender in `MessageInput_Print`, each recipient in
`NetworkCallBack_NetMessage_Print` (0x48D92B). A recording's chat line can then be checked against the
fingerprint in anyone's copy of the game, and against the canonical seals. An enemy's copy holds the
fingerprint of a team message but not the salt, so it cannot be used to guess what was said.

The event is part of the simulation. When it executes, on every peer on the same frame, it draws
1 to 4 numbers from `ScenarioClass::Random`, the count taken from the fingerprint. Remove or alter one
in a replay and every later roll of the dice moves, so playback no longer matches the recording's
hashes and says so. That is what makes a fingerprint more than a note in the file: deleting a line of
chat cannot be done quietly. The salt makes the count unpredictable, so no player can steer the game
by what they type, and the draws change nothing else.

The fingerprint is sent whether or not the game is being recorded, because another player may be.

### Chat recipients

Nothing in a vanilla chat packet says who it was sent to, so a message to the team and one to everyone
look the same to the people who get them. The sender works it out as the message goes, the way
`Message_Input`'s send loop (0x55EE8B-0x55F03F) picks recipients from the key that opened the prompt
(`ChatScope`, 0xABCE18): Enter sends to the houses ticked in `ChatMask`, Backspace to allies, `\` to
everyone - every multiplayer house but the sender's own, and only a human player has a connection to
receive it. It sends the result in the packet alongside the salt:

- a label: 1 *All* (every other player, observers aside), 2 *Team* (the sender's allies, or the
  Backspace key), 3 *Private* (any other set), 0 when the sender did not say;
- the recipients, a bit per house index.

The game shows the label after the sender's name, "Name (Team): ...", on the sender's screen and the
recipients'; the replay records both and playback shows the label the same way. The label strings are
`TXT_CHAT_LABEL_ALL`, `TXT_CHAT_LABEL_TEAM` and `TXT_CHAT_LABEL_PRIVATE`, defaulting to the English.
It is not sent while watching a replay, nor for a message `DisableChat` refused or that had no
recipients.

## Relevant spawn.ini keys

All in `[Settings]`. Recording and playback are mutually exclusive — a non-empty `ReplayFile` wins.

| Key | Default | Meaning |
|---|---|---|
| `EnableReplayRecording` | `false` | Record this game. |
| `ReplayFileOut` | `replay.yrrp` | Where the recording is written. Relative to the game directory; missing directories are created. |
| `ReplayFile` | *(empty)* | Non-empty switches the session to playback of that file. |
| `ReplayShroudEnabled` | `false` | Keep the recording player's shroud instead of revealing the map. |
| `ReplayFreeCamera` | `true` | Let the viewer move the camera instead of pinning it to the recorded position. |
| `ReplayShowSelections` | `false` | Reproduce the recorded unit selection. |
| `ReplaySpectator` | `false` | Watch from an observer's seat rather than a player's. See below. |
| `ReplayShowChatAndBeacons` | `true` | Playback only; recording of this data is unconditional. |
| `ReplayPlaybackSpeed` | `0` | Playback frame rate in FPS. `0` uses the recorded speed. |
| `ReplayViewPlayer` | `-1` | Which player's screen to watch the recording from. See below. |
| `ReplayRenderAtDisplayRate` | `true` | When playback runs faster than the monitor refreshes, simulate every frame but only draw at the refresh rate. Never applies while paused, seeking, or at or below the refresh rate. |
| `ReplayControlBar` | `true` | Draw the on-screen playback controls during playback. Hidden by the bar's own hide button or the hotkey; when hidden, hovering where the bar sits shows a tab that brings it back. No client UI sets this. |
| `ReplayKeyframeInterval` | `750` | Frames between playback-generated keyframes. `0` still permits embedded checkpoints. |
| `ReplayKeyframeStorageLimitMB` | `512` | Maximum temporary keyframe storage in MB. `0` disables the limit. |

Playback speed is deliberately kept out of `OptionsClass Options.GameSpeed` (0xA8EB60): simulation
code reads that through `GetAnimSpeed`, so during playback it holds what the recording had and only
the recording changes it. It starts at `RecordedGameSpeed`, `RestoreFrameState` writes it from each
frame's `GameSpeed` block (and the seek's record scan does the same for the frames it skips), and a
recorded `GameSpeed` event is injected and executed like any other order.

The viewer's own speed changes go to the playback rate instead. The in-game options dialog binds its
speed slider to `Options.GameSpeed`, so three hooks in `ReplaySystem.Hook.cpp` (0x4E209E, 0x4E1E1B,
0x4E1EBA) show the dialog the playback speed and, in campaign and skirmish, take the new value in
place of the dialog's direct write. In multiplayer the dialog queues a `GameSpeed` event instead;
`RemoveReplayGameplayEventsFromDoList` takes its speed as the new playback rate and then strips it
from `DoList` with the viewer's other local orders, before the frame's recorded events are injected.

## Seeking, and the playback controls

Playback is a deterministic recurrence: the state at frame N follows from the state at frame 0 and
the events up to N. Seeking forward is therefore just running the simulation without drawing it,
but seeking backwards needs an earlier state to restart from, and there is no way to run a frame
in reverse.

Recordings can embed up to four checkpoints from successful saves that already happen during
play. Recording never calls `SaveGame` to obtain them. Each checkpoint pairs the existing save
with a serialized simulation sidecar, and playback imports them before its first frame so the
seek bar can offer forward jumps immediately. Playback also creates temporary checkpoints every
`ReplayKeyframeInterval` frames using `ScenarioClass::SaveGame` (0x67CEF0). Setting the interval
to zero disables those periodic saves while leaving embedded checkpoints available.

Nothing is compressed or held in memory while the game runs. Each eligible save is staged on disk:
the `.SAV` is copied with `CopyFileW` (autosaves reuse their slots, so it cannot be referred to in
place) and its sidecar - which has to be captured then, from the live simulation - is written next
to it, both under `SavedGameDir\Replay Checkpoints\<process id>\`. That costs the game thread a file
copy and the sidecar capture. Measured on a 55-minute, 8-player recording, the compression this
replaces took 93-124 ms per save on a fast machine, every autosave.

At most eight saves stay staged (`MaxStagedCheckpoints`). When a ninth arrives, the one whose
removal leaves the smallest gap is deleted - the first measured from frame 0 - but never the
newest, since the game may end at any point after it. That keeps the staged saves close to evenly
spread over however long the game has run, whatever its length.

When the recording closes, `FinishRecordingCheckpoints` knows the length and embeds up to four:
for each of 37.5%, 57.5%, 72.5% and 87.5% of the last recorded frame
(`RecordedCheckpointTargetsPerMille`), the unused staged save nearest it. A frame costs more to
simulate the more there is on the map, so a seek is cheap early and dear late; with a frame's cost
growing with the frame number, those points minimise the expected cost of a seek to anywhere.
Over games of 10 to 120 minutes with autosaves every two minutes, the eight staged saves let the
chosen ones come within about 7% of that ideal on average. Saves after the last recorded frame are
never chosen.

The chosen saves are compressed straight from their files into the replay (6 dictionary probes: about
2.5 times faster than 128 for about 4% more bytes, and it runs as the game closes), so a payload is
never held whole in memory. The archive's budget is 16 MiB, or less when that would take the whole
file past 19,000,000 bytes (`MaxReplayFileBytes`, with 256 KB kept back for the statistics section):
the checkpoints are the one optional part of a recording, so they give way to keep it under the
20 MB that Discord accepts without Nitro and that the ladder takes as an upload. An entry whose files
cannot be read, or that would take the archive past the budget, is truncated off again and the rest
still written; a set that could not fit even at half its raw size loses its earliest saves first. The staging folder is deleted once the archive is
written, and also when a recording starts, together with any left by a process that is no longer
running. A process crash before finalization loses these optional checkpoints; already-flushed event
frames keep their existing recovery behavior. Repeated saves at the same frame are ignored.

The save hook at `0x67D2F1` sits on `Save_Game`'s success epilogue, after `IStorage::Release`. It
reads the UTF-16 filename at `ESP + 0x2C` (after `SaveGame_SGInSubdir` has prefixed
`SavedGameDir`) and checks `BL` for the `Put_All` result before capturing. The existing
`0x55DC99` hook, just ahead of `LogicClass::AI`, marks the start of the simulation update;
returning from `Game::MainLoop` clears the mark before `After_Main_Loop` runs spawner saves.
Saves made during the update (for example by a trigger) are excluded because they cannot resume
at a frame boundary. Everything else is eligible: saves from the in-game menu (`Special_Dialog`,
which `Main_Game` calls between `Main_Loop` iterations), keyboard quicksaves (`Keyboard_Process`
runs before the logic tick), the campaign's first-frame save at `0x55DC92`, and spawner autosaves.
Multiplayer save events only set `Spawner::DoSave` mid-frame; the save itself runs in
`After_Main_Loop()`.

For scale, four sample `.SAV` files compressed with the vendored miniz at its default 128 probes - not
the 6 (`RecordedCheckpointProbes`) the recorder uses now, which comes out about 4% larger:

| Save | Original bytes | Deflated bytes | Remaining |
| --- | ---: | ---: | ---: |
| SAVE2CD6.SAV | 1,559,809 | 931,486 | 59.7% |
| SAVE5F90.SAV | 1,726,544 | 1,055,052 | 61.1% |
| SAVE6952.SAV | 1,694,217 | 1,027,926 | 60.7% |
| SAVE72AE.SAV | 1,728,756 | 1,053,256 | 60.9% |

That is about 3.88 MiB for four compressed saves, before their sidecars - comfortably inside the
16 MiB archive budget, which is why four (`MaxRecordedCheckpoints`) are embedded. At 128 probes each
took about 98-108 ms on the test machine; 6 probes is about two and a half times faster.

### What must run before a checkpoint can resume

The game still performs normal scenario initialization when playback opens. It does not need to
simulate the preceding frames: `CaptureAfterSave()` samples the live state once when the save
completes, and the recording embeds that entire sidecar. None of the snapshot capture helpers
accumulates a playback history. Object references are resolved against the loaded save's IDs.

Seeking scans and decompresses preceding replay records without executing their gameplay events.
That rebuilds the last recorded camera position, selection IDs, and game speed. The snapshot
restores simulation state, including RNG, timers, object order, planning routes, map state, and
Ares particles. Beacons, their text and placement order are also captured in the sidecar and restored directly,
without placement sounds or network messages. Chat and taunts from skipped frames are not played.
CRC comparison counters describe only the frames actually simulated; they are diagnostics, not
inputs to resuming simulation.

Checkpoint import runs after the replay file has opened. A fresh playback can therefore import
and use saved points without first creating any playback checkpoints. In-game CRC validation is
still needed to verify the engine's reconstructed state across real matches and supported mods.

### Optional checkpoint archive

The header's `CheckpointArchiveOffset` is the absolute offset just past the finished frame deflate
stream, and `CheckpointArchiveSize` is the archive's length. The statistics section may follow the
archive, so a reader checks that the archive fits in the file rather than that it runs to EOF. Both
fields are stamped only after the entire archive has been appended, and stay zero when no saves were
captured or recording was interrupted before finalization. There is one checkpoint format, with no legacy
format detection or per-block version tags. The client does not read either field.

All archive integers are little-endian. The archive begins with `uint32 checkpointCount`.
Each entry contains, in order:

| Field | Encoding |
| --- | --- |
| Frame | `int32`, strictly increasing, at most the final recorded frame |
| Uncompressed payload size | `uint32`, at most 32 MiB |
| Payload CRC-32 | `uint32`, over the uncompressed payload |
| Compressed payload | `uint32 byteCount` followed by that many raw-deflate bytes |

The uncompressed payload contains `uint32 saveBytes`, the save bytes, `uint32 sidecarBytes`,
and the sidecar bytes. The sidecar field order is
specified by the explicit visitors in `ReplayKeyframeState.Serialization.cpp`. Vectors have
32-bit element counts; fixed arrays omit counts. Scalars use their game ABI widths, including
one-byte checked bools. Existing fixed byte blobs (RNG, event packets, locomotor state, Ares
particle records) retain their game ABI layout. STL objects and live object pointers are never
serialized; object references remain IDs or the existing normalized type indices.

Invalid bounds, truncated data, and checksum failures are
ignored without disabling ordinary event playback. The archive and each inflated payload are
bounded to 32 MiB; sidecar decoding also bounds aggregate vector allocations. Imported saves
use generated filenames under `Replay Keyframes`, not filenames supplied by the replay. They
share playback's temporary storage limit and cleanup. CRC checks detect corruption; they do not
make arbitrary engine savegames safe to load.

Run `scripts\test_replay_checkpoints.bat` for standalone serialization, compression, staging and placement,
recordings without saves, corrupt-input, buffered-read, and rewind tests. In-game validation
should record normal saves, restart playback, seek to checkpoints and between them before
watching those frames, and check the replay CRC log for divergence. Repeat with
`ReplayKeyframeInterval=0` to exercise embedded checkpoints alone.

A seek runs in two halves, in `src/Replay/ReplaySeek.cpp`:

1. **Land on a keyframe.** The newest keyframe at or before the target is loaded whenever it is
   behind the current frame, or whenever it can skip forward over frames already watched.
   Otherwise playback is already closer and no load is needed. Loads go through
   `LoadOptionsClass::LoadMission` (0x559D60), the engine's own in-game load.
2. **Run to the target.** Frames go by with the pacing off (`Controls::ApplyFramePacing` zeroes the
   engine's frame timers and returns without waiting), the drawing mostly off
   (`MainLoop_Render_RenderSkip` at 0x55D8F2, in `src/Spawner/RenderSkip.cpp`, keeps one frame in
   241 so it reads as progress rather than as a hang) and the sound off (`VocAllowed` at
   0x8464AC, which every `VocClass::Play` path tests, is cleared for the duration).

Pause/resume (the hotkey or the overlay button) during a seek stops it: `Seek::CancelSeek` ends the
seek on whatever frame it has reached and playback carries on at normal speed, unpaused, even for a
seek that was meant to land paused. A keyframe load still queued for the next frame is dropped, so a
seek cancelled that early stays on the current frame instead of jumping to the keyframe.

The temporary savegame's in-memory sidecar is owned by
`ReplaySystem::KeyframeState::Snapshot`. Its implementation is split into
`ReplayKeyframeState.cpp` for capture/restore coordination and collection order,
`.Serialization.cpp` for on-disk sidecars,
and `.Objects.cpp`, `.Map.cpp`, `.Planning.cpp`, and `.AresParticles.cpp` for the
individual state repairs. Snapshot data definitions stay in
`ReplayKeyframeState.Internal.h`; the seek controller only includes the public header.

The order in `ReplaySeek.cpp` is significant: `CaptureAfterSave()` runs after
`SaveGame` succeeds. After `LoadMission` and transient event-queue cleanup,
`RestoreBeforeResume(frame)` restores the frame counter and simulation state.
The seek controller then restores the temporary surface, resumes the session,
and reapplies the spectator seat before calling `RestoreAfterResume(frame)` for
house repair state, reset timers, slave managers, and in-playfield flags.
Keyframe storage and eviction stay with the seek controller; snapshot destruction
releases the associated sidecar memory.

### What a savegame load does to the state a replay depends on

Several things, all verified in the binary, and all of which the seek has to undo.

**The synchronised randomiser is reset.** `ScenarioClass::Load` (0x689470) reads the saved struct
back over `Scen` and then runs `ScenarioClass::ScenarioClass` (0x683560) over the top of it, whose
first act is `Random2Class::Random2Class(&RandomNumber, 0)`. So every savegame load re-seeds the
randomiser to a fixed seed and discards what the file held. Playback puts the whole struct back
from the keyframe.

**The unique-ID counter is inflated.** `Load_Game` -> `Decode_All_Pointers` (0x67E730) runs
`Clear_Scenario` (which sets `Scen->UniqueID` to 1,000,000), then `ScenarioClass::Load` restores the
saved counter, and *then* constructs every object the file holds. Each constructor calls
`AbstractClass::Create_ID` (0x410230) -> `ScenarioClass::Increment_UniqueID` (0x68BCB0), so the
counter ends up at the saved value plus one per object loaded. `CellClass::CellClass` (0x47BBF0) is
among them and `MouseClass::Save` writes every valid cell, which is why the inflation is tens of
thousands rather than the object count, and why it is a different amount for every save. Each
object's own ID is overwritten from the stream afterwards, so only the counter is wrong; playback
restores it from the keyframe.

**The planning routes are dropped entirely.** A unit given a route to follow carries a
`PlanningTokenClass` holding the nodes it has still to visit. `TechnoClass::Planning_6385C0`
(0x6385C0) reads it every time the unit is asked what to do: with nodes left the unit goes to
`MISSION_PARA_WAIT` and carries on with the plan, and with none it falls through to
`InfantryClass::Enter_Idle_Mode` and goes back to guarding. Neither path draws a random number,
so losing the token changes what an army does while leaving every hash and every randomiser check
perfectly in step - which is what made this the last and hardest of the five to find.

The savegame carries none of it: `PlanningTokenClass` is a plain class with no vtable and no
unique ID, and the savegame only serialises the `AbstractClass` graph through `IPersistStream`.
This is the same loss players see when a save forgets every waypoint after the first.

The graph has to be captured when the keyframe is written. Preserving the live graph immediately
before a backwards load is wrong: it grafts routes from the current (future) frame onto the older
world. Each keyframe therefore keeps an out-of-band snapshot of:

- tokens, their scalar state, owner IDs, and ordered node references;
- each shared node once, including its 111-byte planning event, members, and branches;
- each member's owner ID and 111-byte event, and each branch's event and counters;
- the planning manager's three ordered node lists, active-route owner list, and per-house counts;
- the ordered `PlannedEvents` queue at `0xAC4B48`.

That last queue is a separate, easy-to-miss half of route execution. When
`TechnoClass::Planning_6385C0` takes the next command from a token, it sets the token's
`field_1C` in-flight flag and puts a heap-allocated copy of the event in `PlannedEvents`.
`PlanningManager_637550` sends and frees those packets later in the main loop. Neither the
savegame loader nor `PlanningManager::Init_0` clears this vector. A backwards load therefore
used to retain pending commands from the future while omitting commands that were pending at the
keyframe; the affected token then stalled or skipped a later waypoint. Restoring the packets and
their order keeps the in-flight flags and the work that clears them paired.

IDA pins the native layouts at `0x9C` for a token, `0xB8` for a node, `0x78` for a branch,
and `0x10` for a member. After the savegame load has rebuilt the `TechnoClass` objects, playback
uses the game's own token/node constructors and allocator to rebuild that frame's graph, resolves
world pointers by unique ID, and then immediately recaptures and compares the graph with the
snapshot. A mismatch stops the seek rather than allowing a delayed divergence.

**Some locomotor Load methods erase state they just read.** The common
`LocomotionClass::Load` (0x55AAC0) reads the complete derived locomotor object from the stream.
Several derived Load methods then construct or reset a value-type member over those restored
bytes:

- `HoverLocomotionClass::Load` (0x5170B0) calls the `FacingClass` constructor on its steering
  facing at offset 0x30, zeroing the desired/start facing, rotation timer, and ROT;
- `TunnelLocomotionClass::Load` (0x72A150) resets its dig `RateTimer` at offset 0x28;
- `TeleportLocomotionClass::Load` (0x719CA0) resets its phase timer at offset 0x3C;
- `RocketLocomotionClass::Load` (0x663410) resets its trailer timer at offset 0x34.

The first is particularly deceptive: the techno's own position and facing can remain correct
until a moving hover unit reaches a later path cell and consults its locomotor steering again.
At that point it chooses a different body turn without using the randomiser. Keyframes retain
these four vulnerable value members by owner ID and put back only the bytes the derived Load
routine discarded. The per-frame drift watcher also includes the hidden locomotor heading,
full 24-entry path buffer, and path timers so another movement-state loss is reported at its
first changed frame.

The whole path buffer is compared, terminator and leftovers included. `Build_Final_Path` writes
the facings followed by a `FACING_NONE` terminator and `Basic_Path` copies exactly that many
entries, so everything past the terminator is left over from routes the unit finished long ago -
but that is not dead state. `AStarClass::Apply_Path_Collision_Avoidance` reads a blocking unit's
`Path[0]` and `Path[1]` (and `Path[2]` for infantry) to decide whether it is about to stop and so
worth routing around, without caring whether those entries belong to a live route. The buffer is
saved whole - `FootClass::Serialize` writes all 24 - so a difference anywhere in it is real, and
one unit's stale tail can change another unit's route.

**The object arrays come back in a different order.** The load rebuilds every object and refills
the arrays as it goes, and the order it ends up with is not the order it started from -
`TechnoClass::Array` was observed holding a different object at a given index straight after a
load. None of those arrays is hashed by `Compute_Game_CRC`, so a shuffle leaves the frame hash
clean and the objects all doing the same things; what changes is who gets asked first, and every
"find me the best target" loop in the engine settles a tie by taking whichever candidate it
reached first. That is a decision made without drawing a single random number, which is why it
stays silent for hundreds of frames and then surfaces as a targeting call landing on the wrong
frame. A keyframe records the order of each array and puts it back.

**The map border becomes walkable.** `CellClass::Passability` is the one value the zone builder
and the pathfinder work from - the cell's terrain, overlay and occupiers boiled down to one of
eight cases, indexed straight into `MapClass::MovementAdjustArray`. The savegame does not carry it,
and the Tiberian Sun source says so in as many words, in the middle of `CellClass::Serialize`:

```
// Passability -- no save has ever carried it either; derived from the terrain and whatever
// is standing here.
```

It is meant to be recomputed by `CellClass::Recalc_Passability` whenever something that could block
or unblock the cell changes. Nothing recomputes it after a load, so every cell comes back holding
what its constructor left - `Passable`, zero - until something happens on that cell to make the
engine work it out again.

Over most of the map that is invisible, because the terrain says the same thing anyway. The border
is not: `Recalc_Passability` opens with

```
if (!Map.In_Local_Radar(CellID)) { Passability = PASSABLE_OUTSIDE; return; }
```

so every cell outside the playable rectangle carries `OutsideMap` while the game runs and comes back
from a load as `Passable`. On the map this was found on that is 3,956 cells of the 262,144 in the
array - the whole border ring. The pathfinder then believes a route may run off the edge of the
world, and units near the border take different ones, which is how a keyframe load ends up changing
step twenty of a twenty-four step route more than a thousand frames later without touching the
randomiser once.

A keyframe records the value for every cell and puts it back. It records rather than recalculates
because what has to be matched is the recording, not what a fresh calculation would arrive at.

**The ore growth and spread queues are rebuilt in map order.** Each `TiberiumClass` owns two
priority queues naming the cells waiting to change and when. `TiberiumClass::Grow` (0x722F00)
pops the top of the growth heap, thickens that cell, and pushes it back scored
`Frame + rand() % 50`, so the order the ore field evolves in is something the game builds up over
its whole length. `Load_Game` (0x67E440) finishes with `Tiberium_Init_Growth_Data` (0x722D00) and
`Tiberium_Init_Spread_Data` (0x722240), which throw both queues away and rebuild them through
`TiberiumClass::Recalc_Growth_Data` (0x7233A0) - a walk of the map with the cell iterator, pushing
every eligible cell scored `0.0`. The *set* of cells survives that; the order does not.

So after a load the ore thickens in map-scan order instead of the order the recording had reached.
Different cells grow, harvesters pick different ore, and the units driving around them take
different paths - and not one step of that draws an extra random number, which is why it stayed
invisible to every randomiser check and surfaced hundreds of frames later as a tank following a
different route. A keyframe records both heaps and the per-cell "already queued" flags behind them,
and writes them back over what the load rebuilt. The node pool underneath is a bump allocator the
engine only appends to and only ever resets wholesale, and nothing reads an entry the heap does not
point at, so the live nodes are put back compacted at the front of it.

This is the same loss an ordinary save/load has always had; it is only visible here because a
replay has something exact to be compared against.

**The hierarchical subzone graph is rebuilt without its history.** Above the cell grid RA2 keeps
three increasingly coarse graphs which the long-range A* search walks before it searches individual
cells. Each graph entry contains an ordered adjacency vector, its parent at the next coarser level,
its passability, and its threat-map region. The per-cell subzone IDs are indices into those vectors.

`MapClass_LevelAndPassability_567110` clears all three graphs and rebuilds them through
`MapClass_subzone_581F90`. Gameplay does not keep doing full rebuilds: walls, rubble, cliffs,
overlays, terrain and bridge changes call the incremental updater at 0x584550, which removes and
appends subzones in the affected block. The resulting numbering and connection order therefore
encode the map's history. A load with the same cells can still build a different graph. In the
failing replay, keyframe 1500 had 4,942 fine subzones while the load built 4,936, and 2,820 of the
4,936 shared indices already differed. This was not an append-only shortfall; the IDs themselves
had shifted.

Keyframes now carry every graph entry and every directed 8-byte connection in order, the 10-byte
per-cell records whose first three words index those graphs, and the three entry counters at
`MapClass+0x74..+0x7C`. Keeping both halves matters: restoring the recorded graph while leaving
the cells holding the load-built numbering makes a hierarchical search index unrelated nodes.
Restore first grows all engine-owned vectors, then writes the complete graph back and calls A*'s
subzone-table reset at 0x42C1C0. That last call is required because the visit and cost arrays were
sized for the smaller graph made by the load.
The adjacent hash tables are not retained state: both RA2's incremental updater and the matching
Tiberian Sun source clear every bucket before using them as duplicate-removal scratch.

**The session is taken out of its in-game state.** `LoadOptionsClass::Load_File` runs
`SessionClass`'s in-game teardown (0x69BB40) on the way into the load, which clears the flag at
`SessionClass+0x30D8` that says the game is in play, releases and hides the mouse, and drops the
audio level. The engine sets all of that back up on the way out of a load screen; a seek never
goes through one. Leaving the flag clear is what made Escape crash after a load: the options
dialog reads it (0x69BBE0) and lays itself out for the shell when it is false, dereferencing a
menu-only shape pointer that is null in game - the fault at 0x60B3B5, `movsx` from `[0xB0FAC4]`.
The seek calls the engine's own counterpart to the teardown (0x69BAB0) after every load, before
re-pinning the game speed, because the teardown and the counterpart each have their own opinion
about what the speed should be.

**`DSurface::Temp` is left dangling.** `Decode_All_Pointers` calls `Allocate_Surfaces` (0x533FD0),
which deletes and reallocates the composite, tile, sidebar, hidden and alternate surfaces and
updates each of those globals - but not `DSurface::Temp` (0x887314), which is an alias that
`WWMouseClass::PrepareScreen` normally points at the hidden surface. Nothing in a frame notices,
because the two places that use it overwrite it before reading it, but Ares walks every surface
global and calls a virtual on each non-null one before opening an in-game dialog - so pressing
Escape after a load faulted in `Ares.dll+0x6258A`. The seek re-points it after every load.

Keyframes live in `<SavedGameDir>\Replay Keyframes`, are deleted after playback, and the oldest are removed when the configured storage limit is exceeded.


## Playback controls

Ten replay `CommandClass` commands, defined and registered in `src/Commands/ReplayCommands.cpp` from
the `Init_Commands` hook (0x533066, `src/Commands/Commands.cpp`); the actions they call are in
`Replay/ReplayControls.{h,cpp}`. They show up in the in-game keyboard options under a `Replay`
category and are bound from there, or by hand in `KEYBOARDMD.INI`:

```ini
[Hotkey]
ReplayTogglePause=48            ; '0'
ReplaySpeedUp=187               ; VK_OEM_PLUS, the '='/'+' key
ReplaySpeedDown=189             ; VK_OEM_MINUS, the '-' key
ReplayStepFrame=190             ; VK_OEM_PERIOD, the '.' key
ReplayToggleControlBar=72       ; 'H'
ReplayToggleViewportLock=86     ; 'V'
ReplayToggleSelection=85        ; 'U'
ReplayTakeOver=84               ; 'T'
```

They ship unbound on purpose. `Init_Commands` runs once per process rather than once per session, so
a default would apply to normal games too, and every plausible key is already spoken for by vanilla
(`0` is `TeamSelect_10`).

The hook sits at the same address Phobos registers its own commands from, so the two agree on where
in `CommandClass::Array` third-party commands land.

Their names and descriptions come from the string table, each with an English fallback, so a client
package can translate them by adding these labels to its CSF. Without them the fallbacks are used
and nothing breaks:

| Label | Fallback |
|---|---|
| `TXT_REPLAY_CATEGORY` | Replay |
| `TXT_REPLAY_PAUSE` | Pause/Resume |
| `TXT_REPLAY_PAUSE_DESC` | Freezes replay playback. The map can still be scrolled while paused. |
| `TXT_REPLAY_SPEED_UP` | Speed Up |
| `TXT_REPLAY_SPEED_UP_DESC` | Plays the replay back faster, past the speed a live game allows. |
| `TXT_REPLAY_SLOW_DOWN` | Slow Down |
| `TXT_REPLAY_SLOW_DOWN_DESC` | Plays the replay back slower. |
| `TXT_REPLAY_STEP_FRAME` | Advance One Frame |
| `TXT_REPLAY_STEP_FRAME_DESC` | Runs a single frame and freezes again. Pauses playback first if it is running. |
| `TXT_REPLAY_CONTROL_BAR` | Show/Hide Controls |
| `TXT_REPLAY_CONTROL_BAR_DESC` | Shows or hides the on-screen playback controls. |
| `TXT_REPLAY_VIEWPORT_LOCK` | Lock/Unlock Viewport |
| `TXT_REPLAY_VIEWPORT_LOCK_DESC` | Toggles following the viewport recorded in the replay. |
| `TXT_REPLAY_SELECTION` | Follow/Free Unit Selection |
| `TXT_REPLAY_SELECTION_DESC` | Toggles reproducing the unit selection recorded in the replay. |
| `TXT_REPLAY_TAKE_OVER` | Take Over |
| `TXT_REPLAY_TAKE_OVER_DESC` | Ends playback and gives you control of the player you are watching, from this moment on. |
| `TXT_REPLAY_TAKEN_OVER` | You have taken over. Replay playback has ended. |

The numeric assignments above are examples, not built-in defaults.

### Speed

Playback paces off its own target frame rate rather than a game-speed index, because the ladder runs
past what any index can express:

    10  12  15  20  30  45  60  90  120  180  240  300  500  1000  2000 FPS

The first seven rungs are exactly the rates the game-speed slider produces (index 6 down to index
0), so the slider and the hotkeys agree wherever they overlap; above 60 FPS the slider reports its
fastest position, so opening the options dialog and leaving it alone cannot silently slow playback
back down.

The engine's own pacing is not used. `Game::Network::RequestedFPS` stays at the 60 the spawner sets
(`Spawner.cpp`) for every game, playback included, and nothing in the replay code writes it.
Instead `Controls::ApplyFramePacing`, from the hook `SyncDelay_PaceReplayPlayback` (0x55E160), waits
for the next frame on its own clock - `QueryPerformanceCounter` in fractional milliseconds, so a rung
of 0.5 ms is as real as one of 100 ms - sleeping with `Sleep(1)` for the bulk and `Sleep(0)` for the
last two milliseconds. It then zeroes `GameFrameTimer` and `NetFrameTimer`, so `Sync_Delay` finds
no time left and adds no wait of its own. A frame that runs late does not build up a debt: once
playback is more than a frame behind, the schedule restarts from now. This works the same in
campaign, skirmish and multiplayer recordings, and a speed change takes effect at the next
`Sync_Delay`.

The top rungs are limited by the machine, not the pacing. Above the monitor's refresh rate
`ReplayRenderAtDisplayRate` draws only as often as the display refreshes (`MainLoop_Render_RenderSkip`,
0x55D8F2), but every frame is still simulated, so 1000 and 2000 FPS mean "as fast as the simulation
goes" on most maps.

Playback speed does not reach the simulation. The only place `Game::Network::RequestedFPS` feeds
anything deterministic is `HouseClass::Begin_Production` (0x4FA661), and it is pinned to 60 in any
case. That site sets a starting
`FactoryClass::Production.Value` of `min(53, 54 * (RequestedFPS * MaxAhead / 60) / Time_To_Build)` —
the head start compensating for the frames a live game takes to get a produce event executed. That
write is gated on a per-category `HouseClass` flag (0x53D0-0x53D8) whose only setter is
`SidebarClass::StripClass::SelectClass::Action` (0x6AB4E3, 0x6AB737), a local sidebar cameo click on
`PlayerPtr`. Playback injects recorded produce events straight into `EventClass::DoList` and nobody
clicks the sidebar, so the flag is never set and the branch is never taken — `RequestedFPS` and
`MaxAhead` both stay out of the simulation no matter what speed the viewer picks.

### Pause

Pausing has to hold the simulation while the rest of `Main_Loop` carries on, so that the viewer can
still scroll, drag-select, open the options dialog and press the unpause key. The engine's own pause
(`Scen->someloopcount_62C`, honoured at 0x55D821) cannot do that — it is campaign/skirmish only,
locks user input and never reaches `Keyboard_Process`, so nothing could unpause it. Standing in for
the whole function the way Phobos's frame-step mode does at 0x55D360 loses the dialog and scroll
handling with it.

Instead three hooks cut exactly the three things that advance the game out of an otherwise normal
iteration:

| Hook | Instruction | Skips |
|---|---|---|
| 0x55DC99 → 0x55DCA3 | `mov ecx, offset Logic` | `LogicClass::AI` (0x55DC9E) |
| 0x55DE3A → 0x55DE45 | `mov ProcessingFrames, ecx` | `Queue_AI` (0x55DE40) |
| 0x55DE73 → 0x55DE9A | `mov edx, Frame` | `++Frame` (0x55DE7E) |

Each hooks a position-independent instruction rather than the relative `call` next to it. That was
originally a hard requirement — the not-paused path returns 0, which re-executes the stolen bytes
from the trampoline, and a relative `call` copied verbatim to a different address lands somewhere
else entirely. SyringeEx removed the requirement by rebuilding relative branches instead of copying
them, so returning 0 over a `call` is safe now and several hooks in the tree rely on it. These three
stay where they are regardless: the instructions above are the ones that need skipping, so hooking
them is what the change means, not a workaround for the loader.

Skipping `LogicClass::AI` takes panning with it, so the last hook puts it back — as a pair, not a
single call. `Tactical::AI` (0x6D2540) commits `_DesiredTacticalCoord` — where the arrow-key
`Scroll_Map` calls (0x55DD32-0x55DD96) and mouse edge scrolling reached through
`GScreenClass::Input` → `ScrollClass::Scroll_AI` both record the viewer's scrolling — into the
`_TacticalCoord` that gets drawn, and `LogicClass::AI` is its only per-frame caller (0x55B667).
`GScreenClass::Render` is then what consumes the redraw state that commit leaves behind: it clears
`GScreenClass::Bitfield` as it goes (0x4F44A8) and takes its scroll-blit delta off the coordinate
pair `Tactical::AI` just wrote. Both sequences the engine gets a paused frame out of run the two
back to back in that order — its own pause branch (0x55D835-0x55D854) and the extra pass
`Sync_Delay` makes (0x55E253-0x55E271) — which is why the hook sits at 0x55DE73, after `Main_Loop`'s
own `Render` has come and gone, rather than at the skip itself.

Paused panning cannot lean on that `Sync_Delay` pass. `Sync_Delay` only makes it while more than
10 ms of the frame budget is left, and `ApplyFramePacing` zeroes the frame timers before `Sync_Delay`
looks at them, so during playback the pass never happens at any speed. Before playback paced
itself, the pass kept paused panning alive at 60 FPS and stopped above it, which is why this once
looked speed-dependent.

A paused frame reaches `Tactical::AI` with `LastAIFrame == Frame` already, so all that runs is the
commit — not the waypoint animation or the `SpecialFlag` camera lerp ahead of it.

The three move together, and `RestoreFrameState` is held with them (0x55D878). Leaving `Queue_AI` in
would replay the current frame's events once per paused iteration; leaving the frame counter in
would walk `Frame` past the record `RestoreFrameState` is holding, which it reports as a frame
mismatch and stops playback over; and running `RestoreFrameState` again would clear
`ExpectedEventsThisFrame` for a frame whose events are still sitting unread in the file, so every
later frame would parse the wrong bytes. Held together, a paused iteration touches no replay state
at all.

Everything ahead of those three still runs — input, keyboard commands, rendering, arrow-key and edge
scrolling, the message list — and `ApplyFramePacing` still paces the loop, so a paused replay does not spin
the CPU.

### Cutscenes

A mission's cutscene locks input: `Lock_Input` (0x684240), called by the Lock Input trigger action
(46), the chronosphere screen effect and a win or loss, sets both `Scen->UserInputLocked` and the global
`UserInputLocked` (0xA8ED9C), and hides the cursor. While the global is set, `Put_Key_Message` drops
every key but Escape, `Put_Mouse_Message` drops every click, `Keyboard_Process` runs no command, and
the map does not scroll. In playback that would take the hotkeys and the control bar away for the
length of the cutscene.

The global is only ever read by input and drawing code; the simulation and a save use the scenario's
flag. So playback clears the global, and shows the cursor as `Unlock_Input` would, at the frame start
(0x55D878, after `Main_Game` or a load has copied the scenario's flag back into it) and straight after
`LogicClass::AI` (0x55DCA3, after a trigger has run and before `Sync_Delay` pumps the window
messages). The scenario's flag is left set, so the trigger's own Unlock Input finds the cursor shown
and clears both as usual. A zoom in (trigger action 49) sets only the global; its cursor stays hidden
until the zoom out shows it.

What the lock does not cover still holds: while a radar movie or the chronosphere effect pauses the
game (`Pause_Game_For`, 0x684060), `Main_Loop` takes its short path and runs no input at all, and
`Put_Key_Message` drops every key while the chronosphere effect plays.

A take over during a cutscene sets the global again from the scenario's flag and hides the cursor, as
`Lock_Input` would have, so the viewer waits for the cutscene to end like the player did.

## Order feedback

When a player gives an order, some of what they see and hear comes from the click itself rather
than from the order, and a replay has the orders but not the clicks.

**Action lines** are reproduced. `Tactical::Render` (0x6D473F) draws `Draw_Action_Lines` for every
selected unit the local player controls while the option is on (`ActionLinesEnabled`, 0x843108),
but only for 25 frames after the global timer at 0xB0EA80 was last restarted
(`TechnoClass::Reset_Action_Line_Timer`, 0x70D150, `TacticalClass::StartDrawActionLineTimer` in
YRpp). Live, the restart comes from `Mouse_Left_Release` - after an order (0x4ABFAE) and after a
band-box or click selection (0x4ABCF0, 0x4ABE83) - and from the team-select hotkey (0x731385).
Playback restarts it when the watched house's `MEGAMISSION` or `MEGAMISSION_F` is injected and when
a recorded selection changes what is selected. An order restarts it on the frame it runs rather than
the frame it was clicked, so the lines show the new destination instead of the old one for the
length of the latency.

**Order acknowledgements** are reproduced. `Player_Assign_Mission` (0x6FFBE0) plays the clicked
unit's response from a switch on the mission it sends - `Response_Move` for a move or attack move,
`Response_Attack` with the target, `Response_Enter`, `Response_Capture`, `Response_Harvest`,
`Response_Deploy` for an unload, and a random `VoiceSpecialAttack` for anything else - and
`AllowVoice` (0x822CF2) lets only the first unit of a click answer. Nothing else sends a
`MEGAMISSION`, so every ordinary one in a recording was a click that spoke. Playback runs the same
switch on the recorded mission, which is the one the click sent after its own conversion to attack
move, for the first of the watched house's orders on a frame. Planned orders are left silent, both
the ones added to a route and the ones carried out from it: the function stores them before it
reaches the voices. The responses only pick a voice with `NonCriticalRandomNumber` and store it in
`TechnoClass::QueuedVoice`, through `Queue_Voice`'s own check that the house is the local player's,
which is why multiplayer only ever plays them on the machine that clicked.

**Sidebar EVA lines** are reproduced where an order says what the click spoke.
`StripClass::SelectClass::Action` (0x6AAD00) speaks before it sends its event, and decides from the
house's factories as they stand then, which is also how they stand when the recorded event is
injected - before any of the frame's events run. Playback applies its tests to the factory
`HouseClass::Fetch_Factory` (0x500510, `GetPrimaryFactory`) returns for the order's type:

| Order | Line | When |
|---|---|---|
| `PRODUCE` | Training for infantry, Building for anything else | the factory is idle - none, or stopped with nothing on it or queued - or it is stopped on this type, which the click resumes |
| `SUSPEND` | On hold | always: every suspend the click sends is a running item put on hold |
| `ABANDON`, `ABANDON_ALL` | Cancelled | the factory is stopped on this type - paused, or finished and waiting to be placed |

Adding to a queue that is already running, or taking an item off it, only plays the click sound,
and so does nothing here. At most one line is spoken a frame. Select target is not reproduced, as it
sends no event, and nor is Unable to comply, which mostly sends none either. The one case that does -
a left click on a finished item nothing can build any more, which abandons it - speaks Cancelled
here.

**Planned routes** are reproduced. Planning mode is local: holding the key calls
`Start_Planning_Mode` (0x6379C0), which sets `InPlanningMode` (0xAC4CF4) and plays
`StartPlanningModeSound` but sends nothing, and releasing it calls `End_Planning_Mode` (0x637A10),
which sends `PLANCOMMIT` and plays `EndPlanningModeSound`. Each click in between sends a
`MEGAMISSION` with `PlanningState` Adding, which every machine runs, so the route's nodes are in the
simulation and in a replay. Only drawing them depends on the key: `Tactical::Render` asks
`Is_In_Planning_Mode` once (0x6D46DD) and, when the answer is yes, draws the routes and nodes of every
house allied to `PlayerPtr` (0x6D46EA, 0x6D46EF, 0x6D491A) in place of the selected units' action
lines.

Playback takes the watched player to be planning from their first Adding order until their
`PLANCOMMIT`, playing the two sounds at those points, and a hook on that one call in render answers
yes for that time as well as when the viewer's own key is down. `InPlanningMode` itself is not
touched. The nodes only appear as the Adding orders run, so this draws what the player saw, ending a
latency later than they released the key; a plan begun with the key and given no clicks draws nothing
here, where live it would show allies' existing routes for that time. Orders carried out along a
route (`PlanningState` Executing) arrive without a commit and do not open the window. Render's
planning branch is only ever taken on the one machine whose player holds the key, so nothing in it
reaches the simulation; it does rebuild `PlanningNodeClass::Unknown2` (0xAC4C18), the display list
the planning keyframe state carries. A seek that repositions the stream skips the events in between,
so the window is closed then and opens again with the next Adding order.

None of this plays while seeking, or for the spectator seat, which watches the recording player's
house as an observer and shows their lines but neither speaks for them nor shows their planned
routes - an observer has no planning mode. The engine's own planning feedback is kept from it too:
`PlanningManager_638120`, which runs each Adding order, plays `AddPlanningModeCommandSound` (0x6385AE)
and shows the reason an order was refused, with `ScoldSound`, when the order's house is `PlayerPtr`
(the `setz` at 0x63814C). The spectator seat keeps the recording player's house as `PlayerPtr`, so a
hook there answers no for it, as every other machine in the game would. It all lives in
`ReplayOrderFeedback.cpp`, fed each event as `PlaybackFrameEvents` injects it, apart from the render
hook in `ReplaySystem.Hook.cpp`.

Not reproduced: the move flash. `FootClass::Active_Click_With` creates it as an `AnimClass`, which
would advance the object ID counter off the recording's, so it is skipped while recording and
playing (hook 0x4D7EBA). Multiplayer already skips it.

The select voices and the target flash need nothing. `TechnoClass::Select` speaks when playback
reproduces a recorded selection, and `EventClass::Execute` flashes the target itself (0x4C739F) when
the ordering unit is allied to `PlayerPtr`.

## Taking over

`ReplayTakeOver` hands the viewer the house on screen and ends playback: from the next frame the
game is an ordinary one, driven by the viewer's own input, at the game speed the recording had
reached. What is handed over is the simulation on screen, not the recorded one, so a replay that
has diverged from its recording can still be taken over.

The command only asks. `ServiceTakeOver` acts from the `Main_Loop` frame-start hook (0x55D878),
after the seek has had its turn and before `RestoreFrameState` reads the frame's record, so the frame
that was running when the key was pressed finishes as playback and nothing of the next one comes out
of the file. That frame's recorded events are not injected: they were the recording player's
orders, and the viewer is that player now.

It is refused with a notice while a seek is running - asked again at the frame start, since a seek
can begin in between - when watching as a spectator, from an observer seat, and once the house being
watched has been defeated. The spectator seat is the recording player's own house made
`HouseClass::Observer` and hidden from the simulation only while each frame runs (see *Watching as a
spectator*); undoing that would mean rebuilding the sidebar, so the viewer switches to a player's
view instead. Watching from another player (`ReplayViewPlayer`) takes over that player.

What it does, in order:

1. Removes the viewer's own unrun gameplay orders from `EventClass::OutList` and `DoList`. Playback
   strips them on their frame, but one issued for a later frame would otherwise run the moment
   control passes. Timing events and the local `Options`, `Exit` and `SaveGame` events stay.
2. `StopReplaySystem`: the stream is closed, the keyframes deleted, and pacing, pause and the control
   bar reset. Every hook gated on `ReplayState.Playback` goes back to vanilla - the viewer's orders
   reach the `DoList`, selection triggers spring, the move flash shows, the options dialog's speed
   slider is the game's again, and the map reveal ends.
3. Latches `ReplayState.TakenOver` for the rest of the launch.
4. Redraws what the reveal left behind. The radar only redraws a cell when it changes, so all of its
   pixels are recomputed from the cells (0x657CE0, which `Load_Game` calls after a load), and the map
   is flagged for a complete redraw, as `Reveal_All_Map` does.

What it leaves alone is what the launch never had. `CreateConnections` was skipped because
`ReplayFile` is set, so the hooks standing in for the network - the `Main_Loop` pump (0x55D8E3),
`Queue_AI_Multiplayer`'s wait for other players (0x64806E) and its sync-check timer (0x647866), and
the load-time wait (0x69AF0F) - are keyed on `ReplayFile` as well, not on playback running. A
multiplayer recording taken over carries on as a session with no peers: the other human houses stop
receiving orders and stand idle. `FrameSendRate` and `MaxAhead` stay pinned to 1, so the viewer's
orders run on the next frame.

The rest of the launch still belongs to a replay:

- `stats.dmp` is not written - `IsStatisticsEnabled` checks `ReplayFile` - so a game taken over
  cannot overwrite the last real game's statistics.
- A campaign mission still ends the game after its score screen (see *Playback ends when the
  mission does*).
- A scenario started after the take over, such as a saved game loaded from the in-game menu, goes
  through `Clear_Scenario` (0x685659) from `Decode_All_Pointers` and does not reopen the replay.


## Showing the whole map

`ReplayShroudEnabled = false`, and spectating, both ask playback to reveal the map. Doing that the
obvious way - calling `MapClass::Reveal` on the local house - **breaks campaign playback**, and the
reason is worth stating plainly because it is not obvious: *in a campaign the local player's shroud
is simulation state.*

Two separate mechanisms make it so.

1. `HouseClass::Visionary` (`HouseClass+0x240`), which `Clear_Shroud` sets, is read at the top of
   four trigger actions, each of which returns immediately while it is set:
   `TActionClass::Reveal_Around_Waypoint` (0x6E0FE0), `Reveal_Zone_Of_Waypoint` (0x6E11C0),
   `Reveal_All_Map` (0x6E1330) and `Reshroud_Map_At` (0x6E1A70).
2. Those actions exist to call `MapClass::Sight_From` (0x5678E0), and revealing a cell is what
   discovers the objects standing on it:
   `Sight_From` -> `DisplayClass::Map_Cell2` (0x4A9CA0) -> `MapClass::reveal_check` (0x5865F0) ->
   `TechnoClass::Revealed` (0x6F4960) -> `TagClass::RaiseEvent(TEVENT_DISCOVERED, techno)`.
   `Map_Cell2` only reaches `reveal_check` when the cell's visibility actually *changed*, so a
   pre-revealed map produces no discovery callbacks at all.

`TechnoClass::Revealed` is simulation code: besides that tag spring it assigns `MISSION_HUNT` to an
AI unit sitting on `MISSION_AMBUSH`. And the spring is not merely a reordering - a trigger whose
event is already satisfiable fires the moment anything springs its tag, so a discovery can fire a
trigger *in the middle of another trigger's action list*. Allied Mission 1 does exactly this: the
`Create Thugs` action list enables `Change House 5` (elapsed-time-0) and then reveals waypoint 68,
and the GI discovered by that reveal springs `Change House 5` on the same frame. With the map
already revealed it waits for the next global tag pass instead, one frame later, and the campaign
drifts from there.

So the viewer must not touch the shroud the simulation sees - and the cleanest way to honour that
is to never write to it at all. The reveal is a lie told at draw time: every cell keeps exactly the
shroud the simulation gave it, and five hooks make the *drawing* behave as though the map were
clear. Nothing has to be restored, so no ordering between the render and the logic has to hold, and
a playback that stops mid-frame cannot leave a revealed map behind.

The shroud only ever becomes visible through two places, both of them pure render code:

- `CellClass::Cell_Shadow_Update` (0x4801F0) is the only caller of `CellClass::Draw_Shroud`
  (0x47EFE0) and `CellClass::Draw_Fog` (0x47F250), and is itself only reached from
  `Tactical::Render_Shroud` (0x6D3660) and `Render_Shroud2` (0x6D71E0), both only from
  `Tactical::Render`. Nothing else paints the black. The two hooks at 0x48022B and 0x480249 skip the
  shroud blit and the fog blit respectively, and deliberately leave the `Tactical::Cell_Shadow`
  (0x6D8700) calls above them in place, so the cell's `Visibility` and `Foggedness` caches are
  refreshed exactly as they would be in an untouched game. That matters: those two fields are inputs
  to the `changed?` test in `Map_Cell`, so writing them - as an earlier attempt did - is itself a
  way to lose a discovery.
- `CellClass::Is_Shrouded` (0x487950) is the cull each object draw performs on itself. All nine
  callers are `AnimClass::Draw_It`, `BuildingClass::Draw_It`, `Draw_Door_And_Turret`,
  `InfantryClass::Draw_It`, `Tactical::Draw_Pixel_Effects`, `TechnoClass::Draw_Extras`,
  `Techno_Draw_Object` and `UnitClass::Draw_Object` - every one a draw routine - so the hook at
  0x487950 shows every object on the revealed map.

Terrain needs no hook: `Tactical::Render_Tiles`, `Render_Layers`, `Render_Buildings`,
`Render_Terrain_Objects` and `Render_Cell` read no cell shroud state at all. Unexplored ground is
drawn like any other and then covered by the shroud shape, so not painting the shape is the whole
job.

Do **not** be tempted to hook `MapClass::Is_Mapped` (0x586360), the function
`CellClass::Is_Shrouded` wraps. It has around twenty-five other callers and a good half of them are
simulation code - `TechnoClass::Fire_At`, `AircraftClass::Fire_At`, `FootClass::Per_Cell_Process`,
`Tiberium_Check`, `Weed_Check`, `JumpjetLocomotionClass::Process`, `AircraftClass::Can_Enter_Cell`
and `DisplayClass::Passes_Proximity_Check2` among them. The `CellClass` wrapper is the chokepoint
that is draw-only; the `MapClass` one is not.

### The minimap

Each minimap pixel is blacked out by the same `MapClass::Is_Mapped` test, in
`RadarClass_draw_655C50` (0x655C50) - which is also why only player-controlled units show through
shroud there. The routine resolves the cell into two stack locals, `[esp+0x44]` (shrouded) and
`[esp+0x13]` (covered by a gap generator), and reads neither until 0x655D87. The hook there clears
both during a revealing playback, so the pixel is copied from the terrain image instead of blacked
out and enemy blips are let through.

Being a per-pixel lie rather than a cell edit, this needs no cache management of its own. The
minimap is a cached surface that `RadarClass::Draw_It` only repaints where something called
`Push_Cell`, but the full repaint it gets from `Read_Scenario_INI` (`RadarClass::Update_Map`
0x657CE0, called at 0x687C84) already runs with the hook live - `StartReplayPlayback` happens
earlier, in `Clear_Scenario` - and every later engine-driven full repaint (`Reset_Shroud`,
`Create_Gap`, `Delete_Gap`) goes through the same hooked routine.

Blips are gated once more, separately. `TechnoClass::Radar_Tracking_AI` (0x70D990) only calls
`Radar_Track_Object` when the object's virtual `Is_Visible_On_Radar` says so, and that test is
shroud-based - see `BuildingClass::Is_Visible_On_Radar` (0x457020). It runs inside the logic frame,
so the hook at 0x70DA48 forces the answer during full-map playback, for anything not flagged
`Invisible` or `RadarInvisible`.

Note `MapClass::Is_Mapped` is named backwards in the IDB: it returns `(AltFlags & Mapped) == 0`, so
it is true when a cell is *shrouded*.

### Clicking on what the reveal shows

`ScrollClass::Coords_To_Click_Info` (0x692300) resolves the cursor into a cell, then writes a
`shrouded` flag and a `fogged` flag for its caller and only picks an object when both are clear:

```
*shrouded = MapClass::Is_Mapped(coord) && MainWindow;
*fogged   = <building IsFogged, else MapClass::Is_Location_Fogged(coord)>;
if (!*shrouded && !*fogged) *object = Tactical::Select_At(point);
```

The hook at 0x6924FC clears both flags during a revealing playback and then re-implements the two
tests, so the viewer can click and hover anything the reveal has drawn. It composes with the
`Is_Shrouded` hook rather than duplicating it: `Tactical::Select_At` (0x6DA380) picks out of
`TacticalSelectables`, which is filled during the draw pass, so an object only becomes clickable
because it was drawn in the first place.

Letting local clicks through cannot reach the simulation. `RemoveReplayGameplayEventsFromDoList`
strips every locally generated gameplay event from `EventClass::DoList` before it executes, so a
click can change what this machine has selected and nothing else. Cloaked units stay unpickable
either way - `Select_At` and `Coords_To_Click_Info` both test `CellClass::SensedByHouses`, which the
reveal does not touch, and revealing the map is not the same as detecting cloak.

Two things the reveal deliberately does not change. Buildings that the recording player left under
fog still draw from their `FoggedObjectClass` snapshot rather than live, because `Tactical::
Draw_Buildings` skips a building whose `IsFogged` flag is set and that flag is written by logic, not
by drawing - it is the remembered building, which is also what the state-swapping version showed.
And the cursor's *action* over unexplored ground still comes from the shroud-based tests in
`FootClass::What_Action` and friends; playback discards the resulting orders regardless, so only the
cursor glyph is affected.

## Watching as a spectator

`ReplaySpectator` hands the local screen to the engine's own observer - the same
`HouseClass::Observer` a spectator in a live match gets - so the whole presentation follows without
a hook per symptom: the observer sidebar with every player's score, the full map, cloaked and
disguised units visible, pips on everything, and no "you have been defeated" message. All of it is
presentation. The recording player's house is left exactly as the recording has it, so the
simulation is unchanged and the frame hashes still match.

The pointer itself is not presentation, because gameplay code reads it. `Main_Loop` hides it during
the three steps that change the game: `LogicClass::AI`, `Queue_AI` and `Remove_All_Inactive`. The last
one is easy to miss. `~BuildingClass` (0x43BEF0) updates its house's superweapons when its type has
`SuperWeapon` or `SuperWeapon2`, and Ares' status check (hook at 0x50AF10) treats an observer as having
none. With the pointer visible, selling or losing such a building, or placing such an upgrade (its
temporary building is removed at 0x440A20), takes away every superweapon the watched house has. The next
`HouseClass::AI` gives them back with full recharge timers, and `SuperClass::Discharged` (0x6CB920)
then drops a launch the recording made in the meantime.

Two things about the timing, both in `ReplaySystem::ApplyPlaybackSpectator`:

- It runs **after** the scenario has loaded. The observer sidebar's player list is built during the
  load and leaves out whichever house is the observer, so setting this earlier would drop the
  player being watched out of their own scoreboard.
- `Game::ObserverMode`, which the loading screen reads, is set **before** the scenario starts, next
  to where a real observer's slot sets it.

It is applied from `Spawner::StartGame` rather than from inside `Spawner::StartScenario`, which is
what it took to make it work for a skirmish replay: `StartScenario` returns from a different branch
for each session type, and the spectator setup used to sit in the multiplayer one. It has to happen
after house assignment either way, since that clears the observer itself.

EVA is silenced while spectating (the `Speak` hook). Those lines - "construction complete", "our
base is under attack" - are addressed to the player who recorded the game, and were the loudest
remaining sign that playback was still sitting in that player's seat.

A campaign replay can be spectated too. `Misc/Observers.cpp` otherwise refuses the observer sidebar
outright for a campaign - a mission has no observers - so that one hook now makes an exception for a
replay being watched from an observer's seat, and the scoreboard lists the mission's AI houses,
which are all it has to list. The rest of the campaign-gated observer hooks are loading-screen
cosmetics and are left alone.

The shroud setting has nothing to act on while spectating: an observer sees the whole map by
definition, and `PlaybackWantsFullMapReveal` reveals it whether or not `ReplayShroudEnabled` is set.
The client greys the "Shroud enabled" box out when Spectator is chosen in the "Watch as" drop-down,
and launches with no perspective, rather than leaving a control that does nothing.

### Observe from the in-game menu

Viewers who did not know about "Watch as" reached for the game's own Observe instead (Options, Quit,
Observe). Live, that button queues a resign for the local house and clears the flag that lets the
in-game menu open in multiplayer (0x822CFC, set by `Main_Game` at 0x48CE7E); the defeat the resign
brings sets it again (`Special_Dialog`, 0x48C911). Playback drops the viewer's resign, so the flag
stayed clear and Escape did nothing for the rest of the replay - there was no way out but killing
the game.

During playback Observe instead takes the spectator seat, as if the replay had been launched with
`ReplaySpectator` (`ReplaySystem::SwitchToSpectatorView`, from a hook on the dialog's result at
0x48CAB2). No resign is queued and the menu flag is left alone. It sets `ReplaySpectator` in the live
config, so every spectator hook follows and a keyframe load takes the seat again. From another
player's seat the view first goes back to the recording player's house (`SwitchSeat`), so the seat
is the one a launch takes; the camera and selection stay as the viewer has them. The observer
scoreboard was built at load with no observer, so the watched player is still on it. Two things a
launch does are left out: the command bar is not closed (toggling it mid-game is what the
`MPlayer_Defeated` hook at 0x4FC591 guards against), and the switch is one-way, since Take Over is
refused from the observer seat. Once spectating, the dialog no longer offers Observe (0x4F19C4).

## Watching from another player

`ReplayViewPlayer` names a spawn.ini player slot by index: `0` is `[Settings]`, which is always the
player who made the recording, and `N` is `[OtherN]`. `-1` and `0` both mean the recording player,
which is the default. Anything that is not a human slot - an AI, an empty slot, an out of range
index, or any value at all in a campaign recording - falls back to the recording player and logs
why. The client's dropdown writes the index; nothing else about the spawn.ini changes.

`ReplaySystem::ApplyPlaybackViewPlayer` resolves the slot to a house and points
`HouseClass::CurrentPlayer` (`PlayerPtr`, 0xA83D4C) at it, moving `IsInPlayerControl` across with
it. Slot to house goes slot -> `NodeNameType` -> `NodeNameType::HouseIndex`, which `Assign_Houses`
stamps: `StartScenario` creates one node per human slot in slot order, and `Assign_Houses` orders
`HouseClass::Array` by player colour. That ordering is a pure function of the spawn.ini, so it is
the same on every peer - which is also why the recorded events' house indices mean the same thing
here as they did on the recording machine.

This does not put the simulation at risk of drifting off the recording. `PlayerPtr` is the engine's
*local* viewpoint: it decides what is rendered, what the shroud covers (`MapClass::Sight_From`
resolves a sighting house to `PlayerPtr` before clearing any cell), whose sidebar is built, and
which EVA lines play. The one caveat is the shroud, which is not purely local in a campaign - see
"Showing the whole map" - but `ReplayViewPlayer` only ever resolves to another *human* slot, so a
campaign recording, which has one, always falls back to the recording player. A live multiplayer game already runs the identical simulation on every peer
with `PlayerPtr` pointing at a different house, so anything that leaked from it into the simulation
would desync ordinary games. The recorded event stream is house indexed and is replayed unchanged.

Timing is the part that is not free to choose. The call sits in `Spawner::AssignHouses`, straight
after `ScenarioClass::AssignHouses` (0x687F10) - which is both what creates the houses and what
stamps `HouseIndex` - and before `Read_Scenario_INI` reads the map's objects. Every piece of state
the engine derives from the local player at object creation time (ownership flags, shroud, the
sidebar's buildables, the initial camera position from `DisplayClass::Compute_Start_Pos`) is then
computed once, for the right house. It is also ahead of the observer handling in the same function,
so `MakeObserver()` - which only acts on the current player - sees the house being watched from.

The viewport lock is forced off (`ReplayFreeCamera` forced to `true`) and `ReplayShowSelections` is
forced off whenever the view player is not the recording player. Both reproduce the recording
player's own screen, and neither means anything from someone else's seat: the camera would be
pinned to a base you are not watching, and the selection would be units the house you are watching
does not own and mostly cannot see. The recorded sidebar tab is not applied either, for the same
reason (see [The sidebar tab](#the-sidebar-tab)). What comes from the orders - action lines,
acknowledgements, EVA lines and planned routes - follows the house being watched, since every house's
orders are in the file.

`Game::PlayerColor` and `Game::ObserverMode` follow the view slot rather than slot 0, so chat
colouring and the observer loading screen match who is being watched.

Beacons follow the viewpoint on their own, without anything here having to help: they are recorded
for every house, and `Beacon_canbeseen` re-tests each one against the new `PlayerPtr`, so another
seat shows that player's allies' beacons and hides their enemies'.

### When the player being watched quits

`Execute_DoList` sends an event of the local house's to `EventClass::Execute` (the house test at
0x64C8E0), and an `EXIT` there sets `PlayerAborts` (0x4C7917): the game ends. From another player's
seat that player's recorded quit is the local house's, so playback stopped the moment they left,
with the rest of the game unseen. The same happened on the whole map when the spectator seat had
been taken on such a house, which stepping through the players always did - the whole map comes
after the last of them.

A hook at 0x64C8E4, the first instruction of the local branch, sends such a quit down the branch for
another player's (0x64C91B) instead, which is how every other machine in the game ran it. It only
does so for an `EXIT` out of the recording: `PlaybackFrameEvents` notes the houses of the ones it
puts in for the frame (`RecordedExitHouses`), since the viewer's own quit from the in-game menu is
queued as the same house and has to end the game. The recording player's own quit is left alone
too - that is where the recording ends.

The view then moves at the next frame start (`ServiceWatchedPlayerQuit`, after a seek has finished)
to the next player in stepping order who is still in the game - not defeated, and not gone
(`HouseClass::IsGiverUpper`, which `Execute_DoList` sets on a house that quits, 0x64C7E7). With
nobody left to watch, the quit is left to end playback as before. On the whole map nothing moves.

Chat and taunts cannot follow it, and no amount of work on this side would change that - the sender
decided who received them, so a message between two other players is not in the file to begin with.
Playback shows what the recording player sent and received, whoever is being watched. See
[Frame records](#frame-records).
