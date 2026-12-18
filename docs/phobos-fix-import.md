# Fixes from Phobos for the spawner

CnCNet YR ships Phobos release 0.4.0.2 with Ares 3.0p1. This is a catalogue of the fixes Phobos develop has made since 0.4.0.2, and which of them the spawner re-implements so players get them without a Phobos update.

It was made by going through every changelog entry after 0.4.0.2 in `docs/Whats-New.md` (vanilla fixes, Phobos fixes, fixes to interactions with other extensions, and new features screened for exploit closures), plus a sweep of `src/Misc/Hooks.BugFixes.cpp` for fixes with no changelog entry. Each record was checked against the Phobos develop source, the 0.4.0.2 source, the hook tables of the shipped `Phobos.dll` and `Ares.dll`, and the spawner's own hooks. Addresses and hook sizes should still be checked against `gamemd.exe` before a port.

Verdicts: **import** = ported in this branch; **consider** = real, but minor, a balance change, risky or larger; **skip** = cannot happen with CnCNet rules, campaign or map editor only, or already handled. Sync: `changes-simulation` fixes alter synced game state, so every player must run the same spawner build.

IDs refer to the analysis chunks: `vanilla-*` (Vanilla fixes), `phobosfix-*` (Phobos fixes), `interop-*` (Ares interactions), `new-*` (New), `extra-*` (no changelog entry).

## Imported (13)

| ID | Fix | Kind | Sync | Effort | Phobos source |
|---|---|---|---|---|---|
| interop-01-21 | Ares moves non-limboed parasite onto victim on every SetLocation | crash | changes-simulation | S | 0.5 Fixes / interactions with other extensions |
| vanilla-01-10 | Sonic wave crash when drawn near top edge of screen | crash | local-only | S | 0.6 Vanilla fixes |
| vanilla-01-11 | Wave draw crash/heap corruption when firer and target share horizontal position | crash | local-only | S | 0.6 Vanilla fixes |
| vanilla-10-10 | Vehicles overlapping walls can be sold (sell-unit exploit) | exploit | changes-simulation | S | 0.4.0.3 Vanilla fixes |
| interop-01-09 | Deployed infantry: zero damage when above ground, plus stray memory writes | gameplay-bug | changes-simulation | S | 0.6 Fixes / interactions with other extensions |
| vanilla-01-09 | Units keep attacking ground after target wall is destroyed indirectly | gameplay-bug | changes-simulation | S | 0.6 Vanilla fixes |
| vanilla-04-08 | Infantry crossing a tree cell leaves it blocked for other houses | gameplay-bug | changes-simulation | M | 0.5 Vanilla fixes |
| vanilla-07-01 | ChronoSphere teleports units to cell 0,0 when no free cell found | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-08-06 | Units crashing off-map are never cleaned up | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-09-06 | Unit stuck after owner change inside a tunnel | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-09-08 | Spawned aircraft and slaves obey player commands | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-01-04 | Observers can see Ivan bombs attached by any house | ui-visual | local-only | S | 0.6 Vanilla fixes |
| vanilla-06-04 | Cursor update interval lowered from 16ms to 1ms | ui-visual | local-only | S | 0.5 Vanilla fixes |

### Where the spawner's versions differ from Phobos develop

Each fix is in its own `src/Misc/Bugfixes.*.cpp` (the observer Ivan bomb one is in `Observers.Visibility.cpp`). Most are straight copies. These are not:

- **Wall sell (vanilla-10-10)**, `Bugfixes.SellOnWall.cpp`: the sell event asks the unit's own `CanBeSold()`, the check the sell cursor makes and where Ares applies `UnitsUnsellable`, `Unsellable` and `UnitSell`, instead of reading those keys through Phobos's INI parsing, which the spawner doesn't have.
- **Chronosphere cell 0,0 (vanilla-07-01)**, `Bugfixes.ChronoNoRoom.cpp`: Phobos reads `TeleportLocomotionClass::MakeRoom`'s coords argument at `STACK_OFFSET(0x5C, 0x4)`, but the function's frame there is 0x38 bytes (`sub esp, 28h` and four pushes; the function reads that argument as `[esp+3Ch]` itself), so that reads the caller's stack. The spawner reads it at `STACK_OFFSET(0x38, 0x4)`.
- **Tree cell (vanilla-04-08)**, `Bugfixes.TreeCellInfantryOwner.cpp`: Phobos counts infantry per cell in its cell extension, which is saved with the game. The spawner has neither, so it resets the owner when every spot bit still set belongs to the trees in the cell (their bits come from the type's `TemperateOccupationBits` / `SnowOccupationBits`, as `TerrainClass::Set_Occupy_Bit` sets them). Nothing to save, same result.
- **Spawned and slave commands (vanilla-09-08)**, `Bugfixes.SpawnedCommands.cpp`: Phobos's owner test is left out, since it compares the unit's house with itself. The berserk test Phobos has is kept, so berserk units ignore these commands too.
- **Deployed infantry (interop-01-09)**, `Bugfixes.DeployedInfantryDamage.cpp`: Phobos 0.4.0.2's jump at `0x517FF5` is put back to the original bytes while WinMain loads settings, after Phobos applied it in its ExeRun hook, and only if it is that exact jump.
- **Cursor interval (vanilla-06-04)**, `Bugfixes.MouseInterval.cpp`: a 4-byte patch of the `mov` immediate at `0x7B853C` instead of a hook.

## Worth considering (66)

| ID | Fix | Kind | Sync | Effort | Phobos source |
|---|---|---|---|---|---|
| extra-02 | AI team jumpjet members never count as arrived (3D distance check) | ai | changes-simulation | S | FIL Bugfixes bullet 'in air team members will use the 2D distance'; develop Whats-New lists it under 0.4 but it is absent from 0.4.0.2 docs and code |
| new-03-49 | Restore AI auto-deploy for GI-like infantry | ai | changes-simulation | S | 0.5 New |
| vanilla-01-12 | Crashing or sinking units can be recruited into AI teams | ai | changes-simulation | S | 0.6 Vanilla fixes |
| vanilla-02-07 | AI trigger reachability check wrongly rejects amphibious/flying transport teams | ai | changes-simulation | S | 0.6 Vanilla fixes |
| vanilla-02-08 | AI triggers run reachability check for guard/wait-only teams | ai | changes-simulation | S | 0.6 Vanilla fixes |
| vanilla-03-05 | AI does not pick a new enemy after defeating or allying its enemy | ai | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-04-10 | AI enters combat state from friendly or zero damage on its buildings | ai | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-05-07 | Auto-targeting ignores jumpjets (AIAirTargetingFix) | ai | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-07-05 | AI occupier infantry auto-target garrisonable buildings in regular scans | ai | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-09-02 | AI team recruitment check made consistent (underfilled teams) | ai | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-10-07 | AI attack script: Engineers/Spies fail to enter target buildings | ai | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-01-05 | Crashes and freezes from Tiberium/ore growth and spread queues | crash | changes-simulation | L | 0.6 Vanilla fixes |
| vanilla-08-04 | Divide-by-zero crash (EIP 007120F7) when Strength < RepairStep | crash | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-10-03 | WalkRate=0 divide-by-zero crash when unit starts moving | crash | local-only | S | 0.5 Vanilla fixes |
| vanilla-09-01 | Visual-only anims and particles excluded from frame CRC | desync | changes-simulation | M | 0.5 Vanilla fixes |
| extra-01 | Unit entering a transport overlaps it when the radio link is cancelled | gameplay-bug | changes-simulation | S | No changelog entry; develop src/Misc/Hooks.BugFixes.cpp region UntetherFix |
| extra-03 | Wave (sonic/magnetron) loses its target on non-removal pointer invalidation | gameplay-bug | changes-simulation | S | No changelog entry; develop src/Misc/Hooks.BugFixes.cpp region PointerExpired |
| new-03-06 | Harvesters rescan for nearer ore after unloading | gameplay-bug | changes-simulation | S | 0.5 New |
| new-06-01 | Berzerk: clear destination when unit goes berzerk (jumpjet fix) | gameplay-bug | changes-simulation | S | 0.5 New (Fixed-or-Improved-Logics: Enhanced berzerk behavior) |
| phobosfix-01-27 | Jumpjet vehicles keep flying when given an in-range target | gameplay-bug | changes-simulation | S | WN:0.5:Phobos fixes (docs/Whats-New.md line 2504; also docs/Fixed-or-Improved-Logics.md line 250 as a vanilla fix) |
| phobosfix-01-28 | Jumpjet infantry stop wrongly when given an out-of-range target | gameplay-bug | changes-simulation | S | WN:0.5:Phobos fixes (docs/Whats-New.md line 2505; also docs/Fixed-or-Improved-Logics.md line 251 as a vanilla fix) |
| phobosfix-02-21 | Aircraft field-landing direction wrong under vanilla PoseDir (faces north, not east) | gameplay-bug | changes-simulation | S | 0.5 Phobos fixes |
| phobosfix-04-22 | Boomer SecondSpawnOffset ignored (UnitClass GetFLH drops offset) | gameplay-bug | changes-simulation | S | 0.4.0.3 Phobos fixes |
| vanilla-01-01 | Buildings with passengers cannot unload via Deploy hotkey/command bar | gameplay-bug | local-only | S | 0.6 Vanilla fixes |
| vanilla-01-02 | Vehicle turret finishes resetting before turning to new target | gameplay-bug | changes-simulation | S | 0.6 Vanilla fixes |
| vanilla-01-06 | Tiberium types ignore overrides in map and game mode INIs | gameplay-bug | changes-simulation | S | 0.6 Vanilla fixes |
| vanilla-01-08 | HealBase crate scatters full-health objects | gameplay-bug | changes-simulation | S | 0.6 Vanilla fixes |
| vanilla-02-02 | Deploy on bunkered unit also runs its deploy function | gameplay-bug | changes-simulation | S | 0.6 Vanilla fixes |
| vanilla-02-04 | Orders dropped when more than 128 events queued (128 unit command limit) | gameplay-bug | local-only | M | 0.6 Vanilla fixes |
| vanilla-02-06 | Repair/Sell mode cannot be toggled without a significant building | gameplay-bug | local-only | S | 0.6 Vanilla fixes |
| vanilla-04-06 | Units head to a building's dock when not docking | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-04-07 | Jumpjet vehicles cannot stop correctly after going berserk | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-05-05 | Effects targeting a unit not cleared on owner change | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-05-09 | Naval ships sink even when destroyed in the air | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-05-11 | Units go to farthest spot when target is inside MinimumRange | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-05-12 | Trigger-created units promoted despite Trainable=false | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-06-02 | Rockets ignore destination altitude while climbing | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-06-03 | Object removed from LogicClass during Update skips next object | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-06-08 | IsLocomotor warhead can affect vehicles inside a Tank Bunker | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-06-12 | Retaliation flips between attackers of equal threat | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-07-06 | Jumpjet Move mission never ends after arriving | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-07-08 | Damaged MCV/ConYard can lose 1 HP on deploy/undeploy | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-07-09 | Units must finish current movement before accepting next mission | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-07-10 | Paradropped units die on landing if bridge below was destroyed | gameplay-bug | changes-simulation | M | 0.5 Vanilla fixes |
| vanilla-08-05 | Non-teleporting miners stay idle after ore regrows | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-08-07 | Infantry EnterIdleMode re-queues Attack/Capture/Sabotage on stale target | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-08-08 | BalloonHover units use ground passability for move destinations | gameplay-bug | changes-simulation | M | 0.5 Vanilla fixes |
| vanilla-08-12 | Area Guard units re-acquire targets slowly after a kill | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-09-04 | Low-altitude aircraft take double area damage | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-10-01 | IsLocomotor warhead ignores deploying units and moving jumpjets | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-10-08 | Enslaved slaves respond to cheer events | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-10-09 | ApproachTarget does not account for weapon MinimumRange | gameplay-bug | changes-simulation | S | 0.5 Vanilla fixes |
| vanilla-10-12 | Miners resume harvesting after ore regenerates | gameplay-bug | changes-simulation | S | 0.4.0.3 Vanilla fixes |
| vanilla-02-05 | Planning mode limits raised: 16 nodes and 128 units to 256 | other | local-only | S | 0.6 Vanilla fixes |
| vanilla-09-12 | Lag from repeated radiation-site light updates | performance | local-only | M | 0.5 Vanilla fixes |
| phobosfix-04-08 | RealTimeTimers uses wrong game speed table in multiplayer | ui-visual | local-only | M | 0.4.0.3 Phobos fixes |
| vanilla-02-01 | Briefing text clipped by fixed-size text box | ui-visual | local-only | S | 0.6 Vanilla fixes |
| vanilla-02-10 | Sidebar queue count not refreshed while production is on hold | ui-visual | local-only | S | 0.5 Vanilla fixes |
| vanilla-03-06 | Airstrike flare line clips when target is at lower elevation | ui-visual | local-only | S | 0.5 Vanilla fixes |
| vanilla-03-07 | Damage particles stay after engineer repairs a building | ui-visual | unclear | S | 0.5 Vanilla fixes |
| vanilla-03-10 | Barrel recoil data overwritten by turret recoil data | ui-visual | local-only | S | 0.5 Vanilla fixes |
| vanilla-04-04 | Hovered planning node not refreshed after hotkey selection | ui-visual | local-only | S | 0.5 Vanilla fixes |
| vanilla-04-05 | Cloaked jumpjet infantry still draw their ground shadow | ui-visual | local-only | S | 0.5 Vanilla fixes |
| vanilla-04-09 | Units disguised as terrain or overlay drawn with Iron Curtain / airstrike tint | ui-visual | local-only | S | 0.5 Vanilla fixes |
| vanilla-08-09 | Sidebar not refreshed when a unit dies in limbo | ui-visual | local-only | S | 0.5 Vanilla fixes |
| vanilla-09-05 | Voxel projectile and voxel animation lighting | ui-visual | local-only | S | 0.5 Vanilla fixes |

## Analysed and rejected (72)

| ID | Fix | Kind | Why not |
|---|---|---|---|
| interop-02-15 | Ares EMP does not suspend AI factory production | ai | No EMP weapons exist in vanilla YR rules; EMP.Duration appears only in 2_/4_eclipsed_horizons Survival maps, and the effect is limited to AI-owned factories. |
| vanilla-06-05 | AI sets anger towards allied houses | ai | Affects games with AI players, especially AI allied with humans or other AIs; no effect in human-only matches. |
| vanilla-06-06 | AI picks first house in array instead of nearest | ai | Decides which player an AI attacks first in games with AI players; no effect in human-only matches. |
| vanilla-07-07 | AI garrison scripts re-pick target if building cannot be garrisoned | ai | Only affects AI team garrison scripts; no effect on human players' units. |
| vanilla-07-12 | Units dropped by IsLocomotor warhead play crashing voice/sound | audio | The only IsLocomotor=yes warhead in the shipped rules is LocomotorBeam (Magnetron, cncnet.pack/rulesmd.ini; absent in ra2mode.pack). Tanks and ships have no VoiceCrashing/CrashingSound, so nothing is heard for them; it could only be heard if a Magnetron lifts a grounded jumpjet vehicle that defines them (landed Nighthawk SHAD, Siege Chopper SCHP). Purely cosmetic. |
| vanilla-05-06 | Reveal crate works for player-controlled houses in campaign | campaign-only | The changed branch is campaign-only by an explicit check in the code. |
| vanilla-10-06 | Crash on mission restart with cached-SHP TerrainTypes | campaign-only | Mission restart is a single-player campaign action. |
| phobosfix-04-24 | Crash when a spawner-owner type has MissileSpawn=yes | crash | Cannot happen with the shipped rules (checked cncnet.pack, ra2mode.pack and INI/Map Code/SFJ.ini: MissileSpawn=yes only on V3ROCKET/DMISL/CMISL, none of which has Spawns=). Only a custom map with rule overrides could trigger it. |
| vanilla-10-11 | Desync from GapGenerator and SpySat shroud interaction | desync | A real multiplayer desync reachable with stock Allied units and buildings, but the spawner branch already neutralises it by disabling the cheat-cell check. |
| phobosfix-04-06 | Tree-disguised vehicles show veterancy insignia | exploit | Gives away disguised Mirage Tanks in every stock match; already fixed in the spawner branch. |
| extra-05 | Ares survivor spawning: survivors fail to spawn or vehicle passengers land in wrong spot | gameplay-bug | Crew and passenger survivors do occur in unmodded YR, but I could not determine from the code which exact vanilla-rules situation triggers the failure, and the fix is tied to Ares internals. |
| interop-01-20 | Ares blocks passengers of cloaked OpenTopped transport from firing | gameplay-bug | Needs a cloaked OpenTopped transport; in the CnCNet rules the only source is the Cloak crate, whose share is 0 in [Powerups] (cncnet.pack/rulesmd.ini:30991), so it only occurs on maps that re-enable it. |
| interop-02-02 | OpenTopped transport passengers from InitialPayload/Full=yes teams cannot fire | gameplay-bug | Needs Ares InitialPayload on an OpenTopped transport or a map-trigger reinforcement team with Full=yes in an OpenTopped transport. InitialPayload appears only in five Survival maps and Extreme AI Beta.ini in the package; never in vanilla competitive games. |
| new-03-05 | Player miners can perform area guard | gameplay-bug | Opt-in unit-control change, not a bug or exploit closure |
| new-03-13 | Self-heal from allied houses' hospitals and machine shops | gameplay-bug | Optional balance change for team games, not a fix; shipped Phobos already owns both hook addresses and replaces the vanilla logic there |
| new-04-09 | Aircraft without an airport hover in area guard instead of crashing | gameplay-bug | Off by default in Phobos (UnlandDamage=-1 returns to vanilla code) and it alters an intended vanilla mechanic that competitive play relies on: aircraft die when their airfields are destroyed. It closes no exploit, crash or desync. |
| new-05-12 | More precise repair step cost (FixRepairStepCost) | gameplay-bug | Real vanilla rounding error that applies to unmodded rules, but the money difference is tiny and it would change established repair economics for all players; not an exploit, crash or desync. |
| new-05-17 | Disable close-range early-out in auto-target selection | gameplay-bug | Not a bug or exploit: an opt-in change to how every unit auto-acquires targets, which would alter competitive unit behaviour and add scan cost. Phobos itself leaves it off by default. |
| phobosfix-04-12 | Deactivated units' turrets frozen, not only under EMP | gameplay-bug | Only offline Robot Tanks are affected in stock YR and the difference is the turret angle of a unit that cannot act; no competitive impact. |
| vanilla-03-01 | AmphibiousDestroyer/AmphibiousCrusher units cannot enter water structures | gameplay-bug | Only practical effect in vanilla rules is letting Robot Tanks repair at Naval Yards (ROBO is the only non-infantry AmphibiousDestroyer/Crusher type in the cncnet rulesmd.ini); nobody perceives the current behaviour as a bug and it slightly changes balance. |
| vanilla-04-11 | AA-only weapons do not auto-target falling units (paratroopers) | gameplay-bug | The behaviour exists in unmodded play, but enabling the fix is a balance change (AA defences would shoot paratroopers in the air) that Phobos itself leaves off by default. |
| vanilla-05-02 | Vehicle falling on infantry removes all cell content | gameplay-bug | The situation is rare, and the Phobos authors disabled the fix because it caused a worse multiplayer bug. |
| vanilla-05-03 | Owner change during buildup skips buildup | gameplay-bug | Already active for every CnCNet player through the shipped Phobos 0.4.0.2. |
| vanilla-06-01 | Non-repair units need sensors to attack cloaked friendly units | gameplay-bug | The stated benefit is only force-firing on a friendly cloaked unit, which has almost no use in competitive play. |
| vanilla-06-07 | Weapon selection ignores IsLocomotor on secondary and bunkered targets | gameplay-bug | The secondary-IsLocomotor half needs a modded unit. The bunker half only changes which weapon a Magnetron picks against a bunkered vehicle, and the game already has a check at detonation that stops the beam taking over a bunkered unit in the usual case. |
| vanilla-07-02 | Move-click on enemy object makes unit chase it (attack-move related) | gameplay-bug | Only changes what units do when ordered to move onto an enemy object they cannot attack; a behaviour quirk, not an exploit or crash. |
| vanilla-08-03 | Jumpjet locomotor warhead drops BalloonHover target onto firer | gameplay-bug | Needs a Magnetron to lock a BalloonHover vehicle while it is on the ground (e.g. a Kirov just leaving the War Factory); practically never happens. |
| vanilla-08-11 | ElectricAssault units auto-charge allies' overpowerable defences | gameplay-bug | Only matters for Soviet players in team games with Tesla Troopers standing next to an ally's Tesla Coil; a convenience/behaviour change, not a bug that harms play. |
| vanilla-09-09 | Deactivated technos keep their link to a building | gameplay-bug | Only Robot Tanks (ROBO, the one PoweredUnit in the CnCNet rules) losing power while docking (e.g. on a Service Depot) hit this in unmodded rules; rare. |
| vanilla-10-05 | IsLocomotor lift interrupted when victim is deactivated/reactivated | gameplay-bug | Needs a Magnetron lifting a Robot Tank exactly when its control centre powers down or up; very rare. |
| vanilla-02-03 | LimboLaunch infantry weapon with Ammo never starts ReloadTimer | modder-only | No vanilla/CnCNet infantry has Ammo (checked rulesmd.ini and rules_cncnet.ini), so the code path is never reached. |
| vanilla-02-11 | Units with problematic locomotors blocked from Tank Bunker | modder-only | No vanilla/CnCNet vehicle with an affected locomotor can pass the existing vanilla bunker checks; the three rules_cncnet.ini Bunkerable entries all set it to no. |
| vanilla-02-12 | Spawner buildings larger than 1x1 fail to recycle spawns | modder-only | There are no spawner buildings in vanilla or CnCNet rules. |
| vanilla-03-02 | Laser/EBolt/RadBeam ignore Inviso FlakScatter scatter position | modder-only | No vanilla weapon combines a beam effect with an Inviso FlakScatter projectile (checked both rulesmd.ini files in the client package). |
| vanilla-03-03 | Separate AirstrikeClass pointer for attacker and target | modder-only | Needs units as airstrike targets or buildings as airstrike owners, neither of which exists in vanilla rules. |
| vanilla-03-04 | Buildings always tinted as airstrike owner | modder-only | Requires a building with an airstrike weapon. |
| vanilla-03-08 | Vertical=true projectiles fired by aircraft drop straight down | modder-only | No vanilla AircraftType fires a Vertical projectile ([AircraftTypes] is APACHE, ORCA, HORNET, V3ROCKET, ASW, DMISL, PDPLANE, BEAG, CARGOPLANE, BPLN, SPYP, CMISL). |
| vanilla-03-09 | Immobile vehicles no longer chase out-of-range targets | modder-only | No stationary vehicles exist in vanilla rules, and naval units restricted to water never leave it (ASW/HORNET also have MovementRestrictedTo=Water but are AircraftTypes, which CannotMove does not test). |
| vanilla-03-11 | BalloonHover simple deployers with DeployToLand=false forced to land | modder-only | No vanilla unit combines IsSimpleDeployer, BalloonHover=yes and DeployToLand=no. |
| vanilla-03-12 | DeployingAnim shadow drawn on ground when unit is airborne | modder-only | Only reachable with DeployToLand=no deployers or Phobos's extended deploy options; the Siege Chopper deploys on the ground. |
| vanilla-04-01 | DeployingAnim supports Normalized=true and Reverse=true | modder-only | Only the Siege Chopper has a unit DeployingAnim (cncnet.pack/rulesmd.ini:11368) and SCHPDEPL (cncnet.pack/artmd.ini:16390-16394) has only Layer, Shadow, Rate and StartSound. |
| vanilla-04-03 | Jumpjets in air can spawn missiles | modder-only | No section in cncnet.pack/rulesmd.ini has both Spawns= and JumpJet=yes / the Jumpjet locomotor CLSID (scripted check returned nothing). |
| vanilla-04-12 | Iron Curtain / custom tint support for SHP turreted vehicles | modder-only | The only Voxel=no vehicles in cncnet.pack/artmd.ini are DLPH, DRON and SQD, none of which has a turret. |
| vanilla-05-01 | Reactivate unused trigger events 2, 53 and 54 | modder-only | Only affects maps scripted with events that have never worked in the vanilla game; no effect on ordinary multiplayer matches. |
| vanilla-05-04 | Subterranean harvesters cannot find docks in enclosed areas | modder-only | No MovementZone=Subterannean unit exists in the CnCNet cncnet.pack or ra2mode.pack rulesmd.ini; the only match for the word is the AllowShroudedSubteranneanMoves setting. |
| vanilla-05-08 | Persistent triggers with events 2, 53, 54 fire unconditionally | modder-only | Depends on vanilla-05-01; without that reactivation the events never fire, and no standard multiplayer map uses them. |
| vanilla-06-09 | Miners with Passengers or DeployFire cannot unload ore | modder-only | CMIN, HARV and SMIN in the CnCNet rulesmd.ini have neither Passengers nor DeployFire. |
| vanilla-06-10 | Miners cannot move after leaving a Tank Bunker | modder-only | CMIN, HARV and SMIN all have Bunkerable=no in the CnCNet rulesmd.ini (and rules_cncnet.ini only sets Bunkerable=no), so a miner never enters a Tank Bunker. |
| vanilla-07-03 | AI scripts 56/57 launch superweapon indices 3 and 4 by enum | modder-only | Both shipped rules files list 4=ChronoSphereSpecial, 5=ChronoWarpSpecial under [SuperWeaponTypes] (cncnet.pack/rulesmd.ini:3115ff and ra2mode.pack/rulesmd.ini), i.e. zero-based indices 3 and 4, so the hardcoded values are already correct. AI-only in any case. |
| vanilla-07-04 | Neutral NeedsEngineer tech buildings get threat value 0 | modder-only | All NeedsEngineer=yes buildings in both shipped rules files have no ThreatPosed key (cncnet.pack: CAOUTP, CAAIRP, CAOILD, CAPOWR, CAMACH, CATHOSP, CAHOSP, CASLAB; ra2mode.pack: CAOUTP, CATHOSP, CAHOSP, CAAIRP, CAOILD), so their threat is already 0 and the fix is a no-op. |
| vanilla-08-01 | Crashable technos killed mid-paradrop land as undead | modder-only | No Crashable type can be paradropped under CnCNet rules (AmerParaDropInf/AllyParaDropInf=E1, SovParaDropInf=E2, YuriParaDropInf=INIT); only a custom map with a scripted paradrop of a jumpjet unit could reach it. |
| vanilla-08-02 | NotHuman infantry killed mid-paradrop crash to ground | modder-only | NotHuman types in CnCNet rules are dogs, animals and dolphins; none is paradropped in unmodded YR or CnCNet rules. |
| vanilla-08-10 | Sidebar movie trigger actions enabled outside campaign | modder-only | Feature enablement for map makers, not a bug fix; action 117 pauses the game, which is undesirable and untested in networked play. |
| vanilla-09-10 | OmniFire ignored on buildings with Turret=yes | modder-only | OmniFire=yes in the shipped rulesmd.ini is only on unit/aircraft weapons (ASWLauncher, BEAG, BlackHawkCannon(E), BlimpBomb(E), BlimpBombEffect, ChaosAttack, CruiseLauncher, DiskDrain, DiskLaser(E), DredLauncher, HornetLauncher, Medusa(E), MultipleMindControlTank, ORCA); no entry of [BuildingTypes] uses any of them as Primary/Secondary/Elite/OccupyWeapon. |
| vanilla-09-11 | Setting a factory as Primary also queues Unload | modder-only | No factory building in the CnCNet rules has DeployFire, InfantryAbsorb, UnitAbsorb or Passengers (checked by script), so the Unload order is never issued alongside Primary. |
| vanilla-10-04 | Parachute anim honours ShouldUseCellDrawer=no and inherits owner | modder-only | Requires a modded parachute animation; neither CnCNet rules/art pack sets ShouldUseCellDrawer in rulesmd.ini and the stock anim is unaffected. |
| new-06-21 | New exception handler: crash dialog, except.txt, minidumps | other | Diagnostics only. Ares already writes crash snapshots today and the spawner already owns the funclet entry. Re-implementing it in the spawner would duplicate what a future Phobos release brings by itself. |
| vanilla-01-03 | Computer player record not logged in non-English mode | other | Only matters for non-English game builds with AI players, and only affects the end-of-game score/stat record, not the match itself. |
| new-03-42 | Stagger techno target scanning across frames | performance | Performance-only gain, mainly for AI-heavy or survival maps with many units; adds an extra synced random draw per created techno |
| phobosfix-04-26 | Voxel shadow cache dropped for all airborne units | performance | Hits every stock match with airborne voxel units; already worked around in the spawner branch. |
| vanilla-07-11 | Voxel renderer skips sections with zero scale | performance | Zero-scaled HVA sections are a modder technique for hiding voxel parts; stock YR voxels are not known to use it, so there is nothing to skip in unmodded play. |
| extra-04 | Passengers of erased/destroyed transport deleted without UnInit | phobos-internal | The documented symptom only exists inside Phobos tracking used by modded tags (AutoDeath, SW aux technos); unmodded CnCNet rules do not use them. |
| vanilla-09-03 | Tint colour RGB mode conversion fix (Phobos helper) | phobos-internal | Tint colour error only; the faulty code lives in shipped Phobos.dll, not in the game. |
| new-06-08 | Auto-remove earliest beacon when all 3 slots are used | ui-visual | Already implemented in the spawner branch with its own, more thorough design. Nothing to import. |
| phobosfix-02-15 | Combat light ignores vanilla framerate/detail checks | ui-visual | Always-on in 0.4.0.2 and reachable in unmodded play, but purely a local drawing difference (extra flashes when FPS is low); no gameplay, exploit or sync consequence. |
| vanilla-01-07 | Sidebar radar horizontal offset fix | ui-visual | Cosmetic 2-3 pixel alignment; no gameplay effect. Flag not set anywhere in the CnCNet package. |
| vanilla-02-09 | Wrong lighting after loading a saved game | ui-visual | Only after loading a saved game (multiplayer saves are rare and the spawner has a DisableSaveLoad option); purely visual, mostly visible on maps with tinted lighting. |
| vanilla-04-02 | DeployingAnim drawn with unit drawer now tints with the unit | ui-visual | Only the Siege Chopper has a DeployingAnim, and the missing tint lasts only for the deploy animation. |
| vanilla-05-10 | MPDebug timer drawn when debug display is off | ui-visual | The spawner branch already removes the stray number, in a stronger form than the Phobos fix. |
| vanilla-06-11 | Selection lost when mind control becomes permanent or Dominator fires | ui-visual | Needs your own Psychic Dominator to hit units you already mind-control and have selected; MindControl.Permanent warheads are not in unmodded rules. |
| vanilla-09-07 | Shadow position for Fly-locomotor units and dragged aircraft | ui-visual | Main case (non-aircraft with Locomotor=Fly) needs modded rules - no VehicleType in the CnCNet rules uses the Fly locomotor; the remaining case is a rare cosmetic shadow offset on a magnetron-lifted aircraft. |
| vanilla-10-02 | AI ConYard does not play ProductionAnim when placing building | ui-visual | Cosmetic, AI-owned construction yards only; no effect on human-versus-human play. |

## Details

Imported and worth-considering fixes only.

### interop-01-21: Ares moves non-limboed parasite onto victim on every SetLocation

- **Verdict:** import (medium relevance). Terror Drones and Giant Squids are normal unmodded units, so ParasiteEatingMe is set in real matches. Which situation leaves the parasite un-limboed while attached was not established from code, so how often the crash can occur in unmodded play is unknown.
- **Bug:** Ares' hook at 0x4DB87E calls SetLocation on FootClass::ParasiteEatingMe with the victim's location whenever the victim's location is set, without checking whether the parasite is in limbo. If the parasite is on the map at that moment it is moved without the normal remove/place steps; the Phobos changelog says this happens under specific circumstances and is highly crash-prone. Phobos restricts the update to limboed parasites and bypasses the Ares hook.
- **Phobos hooks:** `0x4DB874 FootClass_SetLocation_Extra (hook, 0xA), returns 0x4DB88F`
- **INI gate:** always on
- **Depends on:** none (self-contained): uses FootClass::ParasiteEatingMe, InLimbo, SetLocation, GetTechnoType()->OpenTopped and UpdatePassengerCoords, all plain YRpp members
- **Nearby hooks:** Ares 3.0p1: 0x4DB87E FootClass_SetLocation_Parasite (6) - adjacent, not overlapping (the port hook covers 0x4DB874-0x4DB87D); deliberately skipped by returning 0x4DB88F
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Correction to the analyst: the claim that the Giant Squid stays on the map while grappling (and that Terror Drones are unaffected) is an unsupported inference. Phobos docs (Fixed-or-Improved-Logics.md:2306) describe Naval=true parasites as unlimboing after a kill, which suggests squids are limboed while attached too; the un-limboed window is more likely a transition such as infecting or exiting. Neither reading is confirmed. Ares side re-verified from the export bytes in Game/Ares.dll: reads [ESI+0x694], and if non-null calls vtable+0x1B4 with this+0x9C, no InLimbo check. Vanilla bytes at 0x4DB870: test bl,bl; jz 0x4DB88F; then at 0x4DB874 mov eax,[esi]; mov ecx,esi; call [eax+84h] (10 bytes, GetTechnoType), then the OpenTopped test and UpdatePassengerCoords call. So both the Ares hook and this one only run when BL is non-zero, and the port must redo the OpenTopped/UpdatePassengerCoords part itself. For limboed parasites behaviour is identical to Ares, so the port is low-risk. Crash mechanism is from the changelog, not reproduced. Develop source: src/Misc/Hooks.BugFixes.cpp:3079-3096. Whether YRpp in the spawner declares these members could not be checked (YRpp submodule absent from the snapshot).

### vanilla-01-10: Sonic wave crash when drawn near top edge of screen

- **Verdict:** import (medium relevance). Dolphins are a stock Allied naval unit (SonicZap/SonicZapE IsSonic=Yes, cncnet.pack rulesmd.ini:24306, 25737), so the path is reachable on any naval map; the crash is rare but drops the affected player. Drawing-only change (margin 2 -> 3 px), no simulation impact.
- **Bug:** IsSonic wave drawing reads pixels up to 3 ahead in the wave direction, but the loops used when the Z-buffer wraps only keep a 2-pixel margin from the clip rectangle, so a sonic wave near the top of the viewport can read above the surface buffer and crash the game. In unmodded YR the Dolphin's SonicZap/SonicZapE are IsSonic=Yes.
- **Phobos hooks:** `0x75FD24 DEFINE_PATCH 0x03`; `0x75FD33 DEFINE_PATCH 0xFD`; `0x75FD54 DEFINE_PATCH 0xFD`; `0x75FD78 DEFINE_PATCH 0x03`; `0x760035 DEFINE_PATCH 0x03`; `0x760044 DEFINE_PATCH 0xFD`; `0x760069 DEFINE_PATCH 0xFD`; `0x76007C DEFINE_PATCH 0x03`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained, eight single-byte patches, src/Misc/Hooks.BugFixes.cpp:1895-1903)
- **Nearby hooks:** none within 16 bytes of the 8 patched bytes in Ares 3.0p1 / Phobos 0.4.0.2 / spawner / 0.4.0.2 patches. Elsewhere in wave drawing: Ares 0x75FA29 WaveClass_Draw_Colors, 0x7601C7 WaveClass_Draw_Magnetron; Phobos 0.4.0.2 0x75EE49 WaveClass_DrawSonic_CrashFix; Ares 0x75EE57 WaveClass_Draw_Sonic
- **In spawner already:** no
- **Sync:** local-only. **Effort:** S.
- **Notes:** The original bytes at the 8 patch sites were reported by the first analyst (displacements 02/FE) and were not re-dumped in this pass. Shipped 0.4.0.2 already has the older, different sonic fix at 0x75EE49 (color index clamp); this one is additional.

### vanilla-01-11: Wave draw crash/heap corruption when firer and target share horizontal position

- **Verdict:** import (medium relevance). Same exposure as the other sonic crash: Dolphins on naval maps. Heap corruption can surface later as an unrelated crash. Only skips drawing the wave for that frame; no simulation effect.
- **Bug:** When a non-magnetron wave's firer is at the same horizontal position as its target, WaveClass::Draw_NonMagnetic divides by a zero distance, the polygon points collapse, and the polygon rasterizer walks the same edge twice and writes past its span buffer - crash or silent heap corruption. Reachable with Dolphin sonic waves in unmodded YR.
- **Phobos hooks:** `0x63F080 WaveClass_RasterizePolygon_NonMonotoneFix (hook, 5; skips to 0x63F2D9 for polygons not monotone in Y) - src/Misc/Hooks.BugFixes.cpp:1911`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained; reads {int Count; Point2D* Points} from ECX, plain arithmetic)
- **Nearby hooks:** none at or within 16 bytes of 0x63F080 in Ares 3.0p1 / Phobos 0.4.0.2 / spawner / 0.4.0.2 patches
- **In spawner already:** no
- **Sync:** local-only. **Effort:** S.
- **Notes:** Bytes re-checked: 0x63F080 = '83 EC 24 / 53 / 55' (function prologue, 5 bytes). Pairs naturally with vanilla-01-10. Whether 0x63F080 has callers other than wave drawing was not checked; the hook only skips rasterizing a degenerate polygon, so any other caller would lose at most a drawn shape. Requires the exact zero-horizontal-distance condition, so rare.

### vanilla-10-10: Vehicles overlapping walls can be sold (sell-unit exploit)

- **Verdict:** import (high relevance). A refund exploit available with the shipped CnCNet rules in any multiplayer match; it is the example named in the request.
- **Bug:** With the sell cursor over a cell holding a player-owned Wall=true overlay, ChooseAction returns Sell even when another object (a vehicle) is under the cursor, bypassing the normal can-be-sold check; the Sell event handler then only verifies ownership and that the unit/aircraft stands on a cell containing any building before calling Sell(-1). A player can therefore sell and get a refund for vehicles even though CnCNet rules disable unit selling (UnitsUnsellable=yes, UnitSell=no).
- **Phobos hooks:** `0x692AD6 ScrollClass_ChooseAction_SellWall (hook, 6) - src/Misc/Hooks.BugFixes.cpp:3285; returns 0x692AFE (no sell) when an object is under the cursor`; `0x4C6F55 EventClass_Execute_Sell (hook, 5) - src/Misc/Hooks.BugFixes.cpp:3321; only calls Sell(-1) if CanBeSold, then 0x4C6FA8`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on (the event check consults Phobos-parsed [General] UnitsUnsellable, default no; TechnoType Unsellable; BuildingType UnitSell, default = UnitRepair)
- **Depends on:** 0x692AD6 is self-contained. 0x4C6F55 uses TechnoTypeExt::Unsellable, RulesExt::UnitsUnsellable and BuildingTypeExt::UnitSell (src/Ext/Rules/Body.cpp:536, src/Ext/TechnoType/Body.cpp:1458, src/Ext/BuildingType/Body.cpp:889); a port must replace these, e.g. read [General] UnitsUnsellable / UnitSell from the rules INI itself, or reject every Unit/Aircraft sell at event level.
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Decoded from gamemd.exe: at 0x4C6F3B the handler checks the techno's owner against the event's house, at 0x4C6F55 'cmp eax,6; je 0x4C6F9C' (Building sells directly), Unit (1) and Aircraft (2) continue to GetCenterCoords -> GetCellAt -> GetBuilding and sell only if a building is on that cell; 0x4C6F9C-0x4C6FA7 is the Sell(-1) call. So vanilla is not unchecked: what is missing is any Unsellable/UnitSell test, which Ares enforces only on the cursor side (0x4D9EBD FootClass_CanBeSold_SellUnit, 0x4D9EE1 FootClass_CanBeSold_Dock, 0x6929FC DisplayClass_ChooseAction_CanSell). The wall branch at 0x692AD6 bypasses that cursor check. Ares 0x4C6DDB Networking_RespondToEvent_Selling (8) is ~0x17A bytes earlier in the event switch and does not overlap; what it validates was not determined. Both CnCNet packs set [General] UnitsUnsellable=yes and UnitSell=no on three buildings; both key names are strings in the shipped Ares.dll and absent from shipped Phobos.dll. The 0x692AD6 hook is cursor-only (local); 0x4C6F55 is the part that stops a modified client or the wall trick and it changes the simulation. Develop additionally hooks 0x4C6F12 (EventClass_RespondToEvent_CheckControllability, Sell) for a different entry; not required here but a port must not collide with it if Phobos is later updated. How exactly a vehicle comes to be under the cursor on a wall cell while standing on a building was not reproduced.

### interop-01-09: Deployed infantry: zero damage when above ground, plus stray memory writes

- **Verdict:** import (medium relevance). The broken path runs on every non-IgnoreDefenses hit on a deployed GI/Guardian GI with the shipped Ares 3.0p1 + Phobos 0.4.0.2 pair, so the stray writes are certain. The visible symptom (zero damage) needs GetHeight()>0 on a deployed infantry, and neither I nor the analyst established where that happens on real maps (bridge or slope are candidates, untested).
- **Bug:** Shipped Phobos 0.4.0.2 overwrites 0x517FF5-0x517FF9 with a 5-byte JMP, but Ares' hook at 0x517FC1 resumes at 0x517FF9 (the JMP's last byte) whenever a deployed infantry (GI, Guardian GI, any Deployer=yes) takes a non-IgnoreDefenses hit. The CPU then runs misdecoded bytes: `add [WH+0x120],bh` (warhead InfDeath), `or [WH+0x14],esi` (warhead field OR'd with the infantry pointer), then the vanilla GetHeight()>0 check that zeroes the damage. Result: a deployed infantry with height above 0 takes no damage from any warhead, and every such hit writes into the warhead type object.
- **Phobos hooks:** `0x518000 DEFINE_PATCH(0x518000, 0xEB) (JNE -> JMP to 0x518016); replaces the 0.4.0.2 DEFINE_JUMP(LJMP, 0x517FF5, 0x518016)`
- **INI gate:** always on
- **Depends on:** none (self-contained): one byte patch at 0x518000, plus restoring the original 5 bytes at 0x517FF5 (85 ED 74 1D 83) that shipped Phobos overwrites
- **Nearby hooks:** Phobos 0.4.0.2: DEFINE_JUMP(LJMP, 0x517FF5, 0x518016) in src/Misc/Hooks.BugFixes.cpp:1010 (source patch list, not in the DLL hook table; the constant 0x517FF5 occurs once in Game/Phobos.dll) - this patch causes the bug and must be undone; Ares 3.0p1: 0x517FC1 InfantryClass_ReceiveDamage_DeployedDamage (6) - returns 0x517FF9 for deployed infantry, 0x518016 for null warhead, 0 otherwise
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Re-verified from raw bytes. Game/gamemd.exe 0x517FF5: 85 ED (test ebp,ebp), 74 1D (jz 518016), 0x517FF9: 83 BD 20 01 00 00 09 (cmp [ebp+120h],9), 0x518000: 75 14 (jne 518016), then GetHeight (vtable+0x1C8) and mov [edi],0. With Phobos' E9 1C 00 00 00 at 0x517FF5 the bytes from 0x517FF9 decode as 00 BD 20 01 00 00 (add [ebp+120h],bh) and 09 75 14 (or [ebp+14h],esi). Ares export body: IgnoreDefenses (BL) set -> return 0; IsDeployed (vtable+0x554) -> scale damage, return 0x517FF9. EBX is loaded as a full dword from the IgnoreDefenses stack argument (function prologue at 0x517FA0), so BH depends on the caller; how often InfDeath actually changes was not traced. The value OR'd into WH+0x14 is a heap pointer, so it differs between players; I found no evidence anything in the simulation reads that field on a warhead, but did not prove it. Not tested in game. Port ordering: Phobos 0.4.0.2 applies static patches from its ExeRun hook at 0x7CD810 (src/Phobos.cpp:106-108, 161), the same address where the spawner applies its own (spawner-branch/src/Main.Hook.cpp:31, Main.cpp:32). The spawner must write its bytes from a later hook, e.g. its existing 0x6BC0D7 WinMain_LoadSettings (Main.Hook.cpp:48), not via DEFINE_PATCH. A DEFINE_HOOK at 0x517FF9 would not work, because Phobos' JMP would overwrite its first byte. Target state: original bytes at 0x517FF5-0x517FF9 and 0xEB at 0x518000. Develop source: src/Misc/Hooks.BugFixes.cpp:1047-1048.

### vanilla-01-09: Units keep attacking ground after target wall is destroyed indirectly

- **Verdict:** import (medium relevance). Walls are built and attacked in normal unmodded matches (tanks crushing walls, splash killing neighbours, Dolphin/Magnetron waves). Units stuck shooting dirt waste time until re-ordered. Not an exploit, but a clear vanilla targeting bug with a small fix.
- **Bug:** A wall cell only gets BecomeUntargetable() called when it is destroyed through the direct DamageArea path. If the wall dies from adjacent-wall damage, being crushed, or wave (sonic/magnetron) damage, units that were targeting it keep firing at the empty cell.
- **Phobos hooks:** `0x480EF6 CellClass_DamageWall_BecomUntargetable (hook, 6) - src/Misc/Hooks.BugFixes.cpp:2873`; `0x4808A9 Sub_480630_BecomUntargetable (hook, 0xA; also sets WallOwnerIndex=-1) - :2886`; `0x4808D8 Sub_480630_BecomUntargetable (hook_again, 0xA)`; `0x4808FF Sub_480630_BecomUntargetable (hook_again, 0xA)`; `0x48092B Sub_480630_BecomUntargetable (hook_again, 0xA)`; `0x480952 Sub_480630_BecomUntargetable (hook_again, 0xA)`; `0x4896B2 -> 0x4896BF (DEFINE_JUMP LJMP; removes the now-redundant vanilla 'if overlay==-1 cell->BecomeUntargetable()' in DamageArea) - :2871`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained; AbstractClass::BecomeUntargetable (AbstractClass.h:144) and CellClass::WallOwnerIndex (CellClass.h:422) from YRpp, both present in the local yrpp-spawner/YRpp checkout)
- **Nearby hooks:** no hook at any of the 7 addresses. Adjacent, non-overlapping: Phobos 0.4.0.2 0x4896BF DamageArea_DamageItemsFix1 (6) is exactly the jump target of the 0x4896B2 patch (patch writes 0x4896B2-0x4896B6)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Bytes re-checked in gamemd.exe: 0x480EF6 = '89 77 50 / 89 77 44' (6 bytes); 0x4808A9 = '89 6E 44 / C6 86 1E 01 00 00 00' (10 bytes, call follows at 0x4808B3); 0x4896B2 = '83 7B 44 FF / 75 07 / 8B CB / E8 ..' (13 bytes up to 0x4896BF). The 0x4896B2 jump lands on an address shipped Phobos hooks (0x4896BF), which is fine. Develop also has 0x480EA8 CellClass_DamageWall_AdjacentWallDamage (RulesExt AdjacentWallDamage) - separate feature, not needed. The other four hook_again sites were not byte-checked for the 10-byte size.

### vanilla-04-08: Infantry crossing a tree cell leaves it blocked for other houses

- **Verdict:** import (medium relevance). Stock trees in cncnet.pack/rulesmd.ini mostly use TemperateOccupationBits=4 (56 entries; snow values 1-6 also present), i.e. they occupy only some infantry sub-cells, so infantry do share tree cells in normal matches and the stale owner index then blocks other players' infantry there.
- **Bug:** When infantry leave a cell, vanilla resets the cell's InfantryOwnerIndex only if the infantry occupation bits are then empty. A tree permanently holds one of those sub-cell bits, so after any infantry walks through a tree cell the cell stays owned by that player's house and other houses' infantry treat it as impassable. Applies to every map with trees, because stock trees leave sub-cells free for infantry.
- **Phobos hooks:** `0x52182A InfantryClass_MarkAllOccupationBits_SetOwnerIdx (hook, 6) - CellExt InfantryCount++`; `0x5218C2 InfantryClass_UnmarkAllOccupationBits_ResetOwnerIdx (hook, 6) - writes OccupationFlags, InfantryCount--, then goes to 0x5218CC (reset owner) if (newFlag & 0x1C) == 0 or InfantryCount == 0, else 0x5218D3`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`, `src/Ext/Cell/Body.h`, `src/Ext/Cell/Body.cpp`
- **INI gate:** always on
- **Depends on:** CellExt::InfantryCount (per-cell int, saved and loaded with the cell extension). The spawner has no CellExt, so a port needs its own per-cell counter (side table keyed by cell, cleared at scenario start, saved if multiplayer saves are supported) or an equivalent test that scans the cell's object list for remaining infantry at unmark time.
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** M.
- **Notes:** Hooks.BugFixes.cpp:2933-2956; CellExt Body.h:48. The counter (or an equivalent infantry-present test) cannot be dropped: the tree occupies one of the 0x1C bits vanilla tests. The count must be identical on all clients (driven only by synced mark/unmark calls) and must start at zero before any infantry is placed, including preplaced map infantry; the spawner branch has save/load code (Bugfixes.SaveLoad.cpp), so persistence must be considered. Nearest shipped hook is Phobos 0.4.0.2 0x5218F3 InfantryClass_WhatWeaponShouldIUse_DeployFireWeapon, different function, no overlap. Register use (ESI = cell, ECX = new flags) is taken from the Phobos source, not disassembly. The exact scope of the block (all other houses vs non-allied) was not verified.

### vanilla-07-01: ChronoSphere teleports units to cell 0,0 when no free cell found

- **Verdict:** import (medium relevance). Chronosphere is a core Allied superweapon in unmodded MP and the result (unit lost to the map corner) is severe, but it only triggers when the nearby-cell search finds no free cell at all; how often that happens in real matches was not measured.
- **Bug:** When a chronoshifted unit lands on an occupied spot, TeleportLocomotionClass::MakeRoom searches for a nearby free cell; if none is found the search returns cell 0,0 and the unit is warped to the map corner (effectively lost). The fix keeps the unit at its current location instead and corrects the cell used for the movement check.
- **Phobos hooks:** `0x7184CE TeleportLocomotionClass_MakeRoom_GetMovement_CellFix (hook, 7)`; `0x7185DA TeleportLocomotionClass_MakeRoom_DestFix (hook, 6)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp:1182-1205`
- **INI gate:** always on
- **Depends on:** none (self-contained; YRpp MapClass::GetCellAt, CellStruct::Empty, LocomotionClass::LinkedTo, TechnoClass::ChronoDestCoords)
- **Nearby hooks:** none at 0x7184CE / 0x7185DA in Ares 3.0p1, Phobos 0.4.0.2 (hook table and patch list) or spawner branch; nearby, not overlapping: Phobos 0.4.0.2: 0x71872C TeleportLocomotionClass_MakeRoom_OccupationFix (9); nearby, not overlapping: Ares: 0x7187DA TeleportLocomotionClass_Unwarp_PreventSelfCrush (6)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Hook sizes checked against gamemd.exe bytes: 0x7184CE covers cmp ebx,-1 + mov [esp+18],al (7 bytes); 0x7185DA covers mov edx,[eax] + lea eax,[esp+3C] (6 bytes), EAX = returned CellStruct*. The first hook overwrites the cell pointer the game stored at esp+0x20 just before (STACK_OFFSET(0x38,-0x18)) with the cell of the coords argument (STACK_OFFSET(0x5C,0x4)); copy both offsets exactly. 0x7185DA returns 0x71878F when the found cell is 0,0. 0x71872C OccupationFix in the same function is a separate fix that already ships in 0.4.0.2 (0.4.0.2 src/Misc/Hooks.BugFixes.cpp:1146).

### vanilla-08-06: Units crashing off-map are never cleaned up

- **Verdict:** import (high relevance). Harriers, Black Eagles, Rocketeers, Kirovs and similar are regularly shot down near map edges in normal matches; a stuck airframe keeps an airfield slot and an owned-unit count.
- **Bug:** Fly and Jumpjet locomotors stop updating position when the unit is outside the playable map, so an aircraft or jumpjet shot down beyond the map edge never reaches the ground and never runs its death cleanup. The dead-but-present unit keeps counting as owned: per the changelog it permanently blocks its production/dock slot and counts towards unit limits.
- **Phobos hooks:** `0x4CD797 FlyLocomotionClass_CrashDescent_OffMap (hook, 5) - if LinkedTo->IsCrashing and coords are outside MapClass::IsWithinUsableArea, jump to ground-touch cleanup at 0x4CD7AA`; `0x54CC16 JumpjetLocomotionClass_CrashDescent_OffMap (hook, 8) - if off-map, zero the stack flag at STACK_OFFSET(0x34, -0x23) and jump to the IsCrashing check at 0x54CC36`
- **INI gate:** always on
- **Depends on:** none (self-contained; FlyLocomotionClass, JumpjetLocomotionClass, MapClass::IsWithinUsableArea from YRpp, the last already used in the spawner's Bugfixes.FreeUnitPlacement.cpp)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** The changelog mentions Rocket locomotors too, but the Rocket hook (0x662FD5 RocketLocomotionClass_Process_OffMap) is commented out in develop (Hooks.BugFixes.cpp:3144) because it broke normal out-of-bounds missile cruise; do not port it. No hooks at or within the surrounding bytes of either address in Ares 3.0p1, shipped Phobos 0.4.0.2 or the spawner branch. Game bytes confirm both hook sizes land on instruction boundaries and that 0x54CC19 is mov byte [esp+11h],0 (the stolen stack init the hook replicates). The in-match symptoms are taken from the changelog and code comments, not reproduced.

### vanilla-09-06: Unit stuck after owner change inside a tunnel

- **Verdict:** import (low relevance). Needs a map with tunnels and an ownership change at the moment the unit is inside; only 1 of the 582 maps in the client package has a [Tubes] section (blitz_minden_2v2.map).
- **Bug:** TechnoClass::SetOwningHouse decides whether to take the object off and put it back on the map by reading InLimbo. A unit travelling through a map tunnel (tube) is not in limbo but is also not on the map, so if its owner changes while inside (mind-controller dies or releases it, Psychic Dominator, house hand-over) the map bookkeeping is done on a unit that is not placed and it ends up stuck. The fix treats 'in a tube' (FootClass::TubeIndex != -1) like InLimbo at both checks.
- **Phobos hooks:** `0x701664 TechnoClass_SetOwningHouse_TunnelFix (hook, 6) - returns Origin+6`; `0x701681 TechnoClass_SetOwningHouse_TunnelFix (hook again, 6) - returns Origin+6`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp:3773-3779`, `docs/Fixed-or-Improved-Logics.md:316`
- **INI gate:** always on
- **Depends on:** none (self-contained): only TechnoClass::InLimbo and FootClass::TubeIndex.
- **Nearby hooks:** none at 0x701664/0x701681. Same function, non-overlapping: Ares 0x7014D5 TechnoClass_ChangeOwnership_RadarJammer (6), Phobos 0.4.0.2 0x7015C9 TechnoClass_Captured_UpdateTracking (6), Ares 0x7015EB TechnoClass_ChangeOwnership_Prereqs (7)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Byte check of gamemd.exe: both sites are the 6-byte `mov al,[esi+0x81]` (InLimbo) followed by test/jnz, so the hook only replaces the read with `InLimbo || in tube`. Cheap and low risk, but very low frequency on the shipped map pool.

### vanilla-09-08: Spawned aircraft and slaves obey player commands

- **Verdict:** import (medium relevance). Reproducible in any unmodded match with Aircraft Carriers, Destroyers or Slave Miners: HORNET, ASW and SLAV have no Selectable=no in the CnCNet rulesmd.ini (unlike BPLN/V3ROCKET/DMISL/CMISL), so the owner can select them and issue stop/scatter-type commands to units that are meant to be autonomous.
- **Bug:** In unmodded rules slaves (SLAV) and carrier/destroyer spawns (HORNET, ASW) are selectable, and while the mouse cursor refuses most orders, keyboard/sidebar commands still produce events the game executes on them (stop, scatter, deploy, mega-mission, etc.). A player can therefore interrupt or redirect his own Hornets/Ospreys or make slaves stop working. The fix drops PowerOn, PowerOff, MegaMission, Idle, Scatter, Deploy and Sell events whose subject is a Spawned=yes type, has a SlaveOwner, or is berserk.
- **Phobos hooks:** `0x4C6CF0 EventClass_RespondToEvent_CheckControllability (hook, 8) - PowerOn; skip target 0x4C6D42`; `0x4C6D4D (hook again, 8) - PowerOff`; `0x4C6F12 (hook again, 8) - Sell`; `0x4C71CA (hook again, 8) - MegaMission`; `0x4C74CB (hook again, 8) - Idle`; `0x4C76BC (hook again, 8) - Deploy`; `0x4C7859 (hook again, 8) - Scatter`
- **Phobos files:** `src/Ext/Techno/Hooks.Misc.cpp:1164-1189 (region Controllability)`, `src/Ext/Techno/Body.cpp:1239-1256 (CanReceiveEvent)`, `docs/Fixed-or-Improved-Logics.md:320`
- **INI gate:** always on
- **Depends on:** none (self-contained): TechnoExt::CanReceiveEvent is a static helper using only YRpp (TechnoClass::Berzerk, TechnoTypeClass::Spawned, TechnoClass::SlaveOwner, HouseClass::IsCurrentPlayer/IsControlledByCurrentPlayer, EventClass::MegaMission.Whom.As_Techno()).
- **Nearby hooks:** none at the seven addresses or within 12 bytes of them. Same function, non-overlapping: Ares 0x4C6CCD Networking_RespondToEvent, Ares 0x4C6DDB Networking_RespondToEvent_Selling (8), Phobos 0.4.0.2 0x4C7512 EventClass_Execute_StopUnitDeployFire (6), 0x4C75DA EventClass_RespondToEvent_Stop (6), 0x4C77E4 EventClass_Execute_UnitDeployFire (6); spawner-branch 0x4C6CC8 (Networking_RespondToEvent in src/Ext/Event/Body.cpp:98, EventClass_Execute_SkipEmpty, PendingToggles, PlanningPreview; all size 5), 0x4C7225 EventClass_Execute_RefusedPlannedOrderLeavesWait (5)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Byte check of gamemd.exe: all seven sites are the same 8 bytes `lea ecx,[esi+7]; call <resolve target>` at the start of a handler, and 0x4C6D42 is the function epilogue (pop edi/esi/ebp/ebx; add esp,0x370; ret), so skipping there from any of the handlers is safe. The helper also rejects events for berserk units (pThis->Berzerk) - in unmodded YR that is units under Chaos Drone gas / psychic chaos; decide whether to keep that part, since it goes beyond this changelog line. The helper's owner check is a no-op as called (the hook passes the techno's own house, so the first comparison short-circuits and the local-player calls are never reached), so this does NOT validate that the event's sender owns the unit; a port should drop that clause rather than copy local-player checks into synced event code. It also ends the event when Whom does not resolve to a techno. The 'Sell' label on 0x4C6F12 is Phobos's comment; Ares names 0x4C6DDB as its Selling hook, so which of the two is Sell vs SellCell was not confirmed.

### vanilla-01-04: Observers can see Ivan bombs attached by any house

- **Verdict:** import (medium relevance). CnCNet matches are routinely observed/streamed and the spawner branch already carries observer visibility hooks (src/Misc/Observers.Visibility.cpp: cloak/disguise); Ivan bombs are not covered there (no BombClass/BombList reference in the branch). Visibility is computed per local player, so nothing synced changes.
- **Bug:** In vanilla the Crazy Ivan bomb icon on a unit/building is only drawn for the bomb owner's side or when a local bomb detector is in range, so an observer never sees planted bombs. The fix makes every bomb visible when the local player is an observer.
- **Phobos hooks:** `0x438D44 BombListClass_AI_Visibility (hook, 5; skips to 0x438E2B with AL=visible) - src/Ext/WeaponType/Hooks.Bomb.cpp:33`
- **Phobos files:** `src/Ext/WeaponType/Hooks.Bomb.cpp`
- **INI gate:** always on for the observer branch (the rest of the hook implements IvanBomb.Visibility, a separate modder feature)
- **Depends on:** Observer branch: none (HouseClass::CurrentPlayer->IsObserver(), set AL=true, return 0x438E2B). The remainder of the hook needs WeaponTypeExt::BombExtMap, RulesExt IvanBomb_Visibility and EnumFunctions - not needed for a port.
- **Nearby hooks:** none at 0x438D44 (+-16 bytes) in Ares 3.0p1 / Phobos 0.4.0.2 / spawner / 0.4.0.2 patches
- **In spawner already:** no
- **Sync:** local-only. **Effort:** S.
- **Notes:** Port only the observer branch: if observer -> R->AL(true); return 0x438E2B; else return 0. Use HouseClass::IsCurrentPlayerObserver() as the spawner's other observer hooks do (it null-checks CurrentPlayer). Bytes re-checked: 0x438D44 = 'E8 A7 29 0D 00' (5-byte call) followed by test al,al / jz / mov al,1 / jmp. If Phobos is later upgraded past 0.4.0.2 both DLLs will hook this address; the spawner hook returning 0 for non-observers keeps that harmless.

### vanilla-06-04: Cursor update interval lowered from 16ms to 1ms

- **Verdict:** import (medium relevance). Affects every player's cursor responsiveness in every match, with no simulation effect.
- **Bug:** The game's mouse thread refreshes the cursor every 16 ms, which caps cursor movement at about 60 updates per second. The fix sets the interval to 1 ms so the cursor follows the mouse more smoothly.
- **Phobos hooks:** `0x7B8536 StartMouseThread_AdjustMouseInterval (hook, 0xA; returns 0x7B8540)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained); writes Game::MouseThread.Interval, the dword at 0xB78148
- **In spawner already:** no
- **Sync:** local-only. **Effort:** S.
- **Notes:** Confirmed in gamemd.exe: 0x7B8536 is C7 05 48 81 B7 00 10 00 00 00 (10 bytes). No hook within 8 bytes in shipped Phobos, Ares or the spawner. Game::MouseThread exists in YRpp (Unsorted.h, reference at 0xB78138, so Interval is at +0x10). The result also depends on the DirectDraw wrapper in use (for example cnc-ddraw), which was not tested; a 1 ms mouse thread may raise CPU use slightly.

### extra-02: AI team jumpjet members never count as arrived (3D distance check)

- **Verdict:** consider (low relevance). Only matters in games with AI players, and only for AI teams containing jumpjet infantry/vehicles.
- **Bug:** TeamClass checks whether members have reached the script destination using 3D distance, so a jumpjet hovering above a building or cliff is never close enough and the AI team script stalls. Develop swaps the call for a 2D distance (doubled) for in-air non-aircraft members. Affects AI opponents that build Rocketeer-type teams; no effect on human-controlled units.
- **Phobos hooks:** `0x6EBCC9 Check2DDistanceInsteadOf3D (DEFINE_FUNCTION_JUMP CALL, replaces a 5-byte call)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained): ObjectClass::IsInAir, WhatAmI, DistanceFrom, DistanceFrom3D
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Aircraft are deliberately excluded (code comment says including them broke return-to-airfield scripts). No hook within 12 bytes in the Ares, shipped Phobos or spawner tables. Spawner needs a CALL-patch macro equivalent to Phobos' DEFINE_FUNCTION_JUMP(CALL, ...); the spawner branch already uses DEFINE_FUNCTION_JUMP(CALL, ...) in src/CnCNetYR/AppIcon.cpp.

### new-03-49: Restore AI auto-deploy for GI-like infantry

- **Verdict:** consider (low relevance). Affects AI opponents only according to the docs; irrelevant to human-vs-human competitive games
- **Bug:** In RA2, AI-controlled GIs deployed automatically when engaging enemies; an early return in InfantryClass::ApproachTarget broke this in Yuri's Revenge. The hook skips that return. Per the Phobos docs it only shows in matches with AI players, whose GIs / Guardian GIs would deploy in combat.
- **Phobos hooks:** `0x522373 InfantryClass_ApproachTarget_InfantryAutoDeploy (hook, 5)`
- **Phobos files:** `src/Ext/Infantry/Hooks.cpp`, `src/Ext/InfantryType/Body.h`, `src/Ext/Rules/Body.h`
- **INI gate:** [General] InfantryAutoDeploy=false in rulesmd.ini (per-InfantryType override of the same name); default off, not set in the CnCNet package
- **Depends on:** Only the INI flag (InfantryTypeExt / RulesExt); the hook is a single conditional jump to 0x522378, self-contained
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** The AI-only claim comes from the Phobos docs (Fixed-or-Improved-Logics.md:1580); the hook itself has no owner check and the vanilla code after 0x522378 was not disassembled, so whether human-owned infantry are excluded is unverified. Shipped Phobos 0.4.0.2 hooks 0x5223B3 InfantryClass_Approach_Target_DeployFireWeapon in the same function (64 bytes later, no overlap). No hook in any table within 8 bytes of 0x522373.

### vanilla-01-12: Crashing or sinking units can be recruited into AI teams

- **Verdict:** consider (low relevance). Only matters in games with AI players (co-op/comp-stomp); irrelevant to human-vs-human competitive play. Effect is a slightly more robust AI, not a crash or exploit.
- **Bug:** The AI's team recruitment checks do not exclude aircraft/jumpjets that are crashing or ships/vehicles that are sinking, so a dying unit can be added to a TaskForce team, which is then short a member that is about to vanish. Only affects computer-controlled houses.
- **Phobos hooks:** `0x6EA661 TeamClass_CanAddMember_CrashOrSinking (hook, 6; false exit 0x6EA856) - src/Misc/Hooks.BugFixes.cpp:3826`; `0x6F1E54 TeamTypeClass_CanRecruitUnit_CrashOrSinking (hook, 6; false exit 0x6F1F1A) - :3835`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained; TechnoClass::IsCrashing (TechnoClass.h:781), TechnoClass::IsSinking (TechnoClass.h:757), FootClass::IsAttackedByLocomotor (FootClass.h:217) from YRpp - present in the local yrpp-spawner/YRpp checkout)
- **Nearby hooks:** none at or within 16 bytes of 0x6EA661 or 0x6F1E54 in Ares 3.0p1 / Phobos 0.4.0.2 / spawner / 0.4.0.2 patches
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Bytes re-checked: 0x6EA661 = '8B 86 1C 02 00 00' (6 bytes), 0x6F1E54 = '8A 86 81 00 00 00' (6 bytes). Condition: (IsCrashing && !IsAttackedByLocomotor) || IsSinking -> return false. AI team composition is synced state, so all players must run the same build.

### vanilla-02-07: AI trigger reachability check wrongly rejects amphibious/flying transport teams

- **Verdict:** consider (low relevance). Only matters in games with computer players (skirmish, co-op vs AI); changes which vanilla AI teams get built, never affects human-only competitive matches.
- **Bug:** AITriggerTypeClass::ConditionMet checks whether the team can reach the enemy. For teams flagged as transport teams whose combined TaskForce MovementZone is Amphibious, AmphibiousCrusher, AmphibiousDestroyer or Fly, vanilla demands a separate transport route (different zones) and rejects bases that are actually connected. Result: computer players never pick some amphibious/air transport teams on maps where they should.
- **Phobos hooks:** `0x41FF2C AITriggerTypeClass_ConditionMet_NavalTransports (hook, 6); returns 0x41FF32`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained): TeamTypeClass::field_F1 and the MovementZone in ESI
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** gamemd.exe bytes at 0x41FF2C are 'mov al, [edi+0F1h]' (6 bytes), matching the hook. AI team selection is synced simulation, so all players need the same build. The neighbouring develop hook 0x6F1FEF TeamTypeClass_ProcessTaskForce_MovementZone belongs to a different changelog entry (InitialPayload, needs TechnoTypeExt) and is not needed. No hook within 12 bytes in shipped 0.4.0.2, Ares or the spawner branch. It changes AI behaviour on existing maps (AI may send more amphibious/air transport attacks).

### vanilla-02-08: AI triggers run reachability check for guard/wait-only teams

- **Verdict:** consider (low relevance). Only games with computer players, and only AI teams with pure guard/wait scripts on maps where the enemy is unreachable by that team's movement zone (island/naval maps).
- **Bug:** The same AI trigger reachability test is applied even to teams whose script never moves toward or attacks an enemy (guard, wait, auxiliary actions), so such teams are rejected when the enemy base is unreachable although they never needed to reach it. Phobos scans the team's ScriptType and skips the check unless it contains an attack/move/scout/change-script type action.
- **Phobos hooks:** `0x41FF00 AITriggerTypeClass_ConditionMet_ScriptReachability (hook, 8); returns 0x41FFC0 for 'condition met'`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`, `src/Ext/Script/Body.cpp`, `src/Ext/Script/Body.h`
- **INI gate:** always on
- **Depends on:** ScriptExt::RequiresTargetReachability (src/Ext/Script/Body.cpp) - a static scan over ScriptTypeClass::ScriptActions; portable after replacing the PhobosScripts enum values with literals (10000-10049 range, MoveToEnemyCloser family from 10050, PickRandomScript 16004, JumpBackToPreviousScript 16005)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** gamemd.exe bytes at 0x41FF00 are two 4-byte instructions (8 bytes), preceded by 'test esi, esi; jz 0x41FFC0', so 0x41FFC0 is the existing skip-the-check exit. Vanilla action IDs treated as needing reachability: 0, 1, 3, 4, 15, 16, 46, 47, 48, 53, 59, 17, 18 and action 11 with mission Attack/Move/QMove/Hunt/Patrol/AttackMove. Shipped 0.4.0.2 uses the same Phobos script IDs (MoveToEnemyCloser = 10050, PickRandomScript = 16004), so a port should keep treating them as 'needs reachability'. Changes synced AI behaviour. Pairs with vanilla-02-07 (same function, 0x41FF00 hook ends at 0x41FF07, no overlap with 0x41FF2C).

### vanilla-03-05: AI does not pick a new enemy after defeating or allying its enemy

- **Verdict:** consider (medium relevance). Only matters in games with AI players, and the spawner branch already makes an enemy-less AI find the closest non-allied house on its next Expert_AI run.
- **Bug:** HouseClass::MakeAlly (0x4F9BFC) and Expert_AI (0x4FD772) just write EnemyHouseIndex = -1 (10-byte mov [reg+0x5600],-1, confirmed in gamemd-spawn.exe) when the current enemy becomes an ally or is defeated, without choosing another. In a match with AI players the AI can sit with no enemy until something attacks it. Phobos calls UpdateAngerNodes(0, pThis) at both spots so the highest-anger house is picked at once.
- **Phobos hooks:** `0x4FD772 HouseClass_ClearForceEnemy (hook, 0xA) - HouseClass_UpdateAI / Expert_AI`; `0x4F9BFC HouseClass_ClearForceEnemy (hook_again, 0xA) - HouseClass_MakeAlly`; `0x5047D0 HouseClass_UpdateAngerNodes_SetForceEnemy (hook, 6) - ForceEnemy map-action feature, not needed for the fix`
- **Phobos files:** `src/Ext/House/Hooks.ForceEnemy.cpp`, `src/Ext/House/Body.cpp`
- **INI gate:** always on
- **Depends on:** HouseExt::ForceEnemyIndex (map action feature) is mixed into the hook; the fix itself is only pThis->UpdateAngerNodes(0, pThis), YRpp only
- **Nearby hooks:** Phobos 0.4.0.2: 0x4FD77C HouseClass_ExpertAI_Superweapons (size 5) - directly after the 0x4FD772 hook's 10 bytes, which is its return address; adjacent, not overlapping; Spawner branch: 0x4FD538, 0x4FD616, 0x4FD635 in the same function, no byte overlap; Ares 3.0p1: 0x504796 HouseClass_AddAnger_MultiplayPassive (size 6) - inside UpdateAngerNodes, relevant only if 0x5047D0 were ported; no overlap
- **In spawner already:** partial: src/Misc/Bugfixes.AIEnemySelection.cpp (hooks 0x4FD538, 0x4FD616, 0x4FD635 fix the Expert_AI closest-house loop that runs while EnemyHouseIndex is -1, skip allies and re-check periodically)
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** With the branch's AIEnemySelection fix the AI already recovers on its next Expert_AI run (every 106-112 frames per that file's comment). Porting this as well changes who is picked right after a defeat/alliance (highest remaining anger, immediately, instead of closest house). A port would set EnemyHouseIndex = -1, call UpdateAngerNodes(0, pThis) and return Origin+0xA, without the ForceEnemy part; this is in the hook chain before the branch's own logic takes over, so the two interact and need testing together. HouseClass::UpdateAngerNodes is declared in YRpp (HouseClass.h:272 in the local yrpp-spawner checkout); the YRpp folder in the branch snapshot is empty.

### vanilla-04-10: AI enters combat state from friendly or zero damage on its buildings

- **Verdict:** consider (medium relevance). Affects co-op and skirmish-style CnCNet games with AI players; little or no effect in human-only competitive matches.
- **Bug:** BuildingClass::ReceiveDamage records the owner's last-attack time and last attacker (LATime, LAEnemy) and calls BaseIsAttacked before it knows whether the hit did anything or who fired. An AI player therefore reacts as if its base were under attack when an ally's shot or splash touches its building or when the damage is zero or negative, and records the ally as its last attacker. Only matters in games that include AI players.
- **Phobos hooks:** `0x44227E -> 0x4422C1 (DEFINE_JUMP LJMP) - skips the vanilla LATime/LAEnemy/BaseIsAttacked code`; `0x44242A BuildingClass_ReceiveDamage_SetLATime (hook, 8) - sets LATime/LAEnemy and calls BaseIsAttacked only if the attacker house exists, DamageState != Unaffected, the building is not IsStrange() and the owner is not allied with the attacker`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained: HouseClass::LATime / LAEnemy, BuildingClass::BaseIsAttacked, IsStrange, IsAlliedWith, Unsorted::CurrentFrame)
- **Nearby hooks:** Phobos 0.4.0.2: 0x442290 BuildingClass_ReceiveDamage_Nonprovocative1 (size 6) lies inside the skipped range 0x44227E-0x4422C1; no byte overlap with the 5-byte jump, but that hook becomes unreachable (it only acts on warheads with Nonprovocative=yes, which unmodded rules do not use); Phobos 0.4.0.2: 0x44224F BuildingClass_ReceiveDamage_DamageSelf (size 5, ends at 0x442253; no overlap); Ares 3.0p1: 0x4423E7 BuildingClass_ReceiveDamage_FSW (size 5) and 0x4424EF BuildingClass_ReceiveDamage_PrismForward (size 6): same function, no overlap with 0x44242A-0x442431
- **In spawner already:** no (Bugfixes.AIEnemySelection.cpp exists but has no hook in BuildingClass::ReceiveDamage)
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Hooks.BugFixes.cpp:2972-3002. Not disassembled: that nothing else lives in 0x44227E-0x4422C1, that EBP = attacker, EAX = DamageState and stack 0x9C+0x1C = attacker house at 0x44242A, and whether BaseIsAttacked also drives anything for human houses (e.g. base-under-attack notification); if it does, the fix would also change that for humans. If the Ares FSW hook at 0x4423E7 returns past 0x44242A for firestorm walls, LATime would not be set for those hits.

### vanilla-05-07: Auto-targeting ignores jumpjets (AIAirTargetingFix)

- **Verdict:** consider (low relevance). Off by default in Phobos and an AI-behaviour change; it matters only in games with AI players.
- **Bug:** The changelog describes vanilla script targeting ignoring jumpjet units. The fix skips one loop in the threat-scan routine and replaces a ground-layer-only check in the following loop so that airborne targets count when the scan allows air targets. In a match this changes which Rocketeers, Kirovs and other jumpjets AI units pick as targets.
- **Phobos hooks:** `0x6F9B7E TechnoClass_SelectAutoTarget_AIAirTargetingFix1 (hook, 5)`; `0x6F9D13 TechnoClass_SelectAutoTarget_AIAirTargetingFix2 (hook, 7)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`, `src/Ext/Rules/Body.cpp`, `src/Ext/Rules/Body.h`
- **INI gate:** [General] AIAirTargetingFix in rulesmd.ini, default false; not set anywhere in the CnCNet client package
- **Depends on:** RulesExt::Global()->AIAirTargetingFix only (the flag); the hook bodies are otherwise self-contained
- **Nearby hooks:** none at 0x6F9B7E or 0x6F9D13 in Phobos 0.4.0.2, Ares 3.0p1 or the spawner branch; Phobos 0.4.0.2: 0x6F9C67 TechnoClass_GreatestThreat_MapZoneSetContext (5) - same function, 17 bytes after the first hook's jump target 0x6F9C56, so it still runs; no byte overlap
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Flag default confirmed at src/Ext/Rules/Body.h:892 (false) and read at src/Ext/Rules/Body.cpp:457; no occurrence in the 0.4.0.2 tree or the client package. A port would have to enable it unconditionally or through a spawner setting. Vanilla bytes at 0x6F9B7E load a global array count from 0xA8E3A0 and loop up to 0x6F9C56; I believe that array is AircraftClass::Array but could not confirm (YRpp folder is empty). The first hook skips that whole loop, and the second replaces 'cmp [target+0x94], 2' (LastLayer == Ground) in the next loop. Both loops walk global object arrays, which suggests the map-wide scan used by hunt/AI scripts rather than the range-limited guard scan, but that is an inference from the bytes, not a full disassembly. Shipped Phobos names the function GreatestThreat. Phobos keeping it opt-in suggests it changes established AI behaviour.

### vanilla-07-05: AI occupier infantry auto-target garrisonable buildings in regular scans

- **Verdict:** consider (low relevance). AI-only: the vanilla block is entered only after HouseClass::IsControlledByHuman (call at 0x6F8298) returns false for the scanning unit's owner, so human players' infantry are never affected. Matters only in games with AI players.
- **Bug:** In TechnoClass::CanAutoTargetObject, in skirmish/multiplayer, infantry of a non-human house treat a neutral (MultiplayPassive-owned) building they can garrison as a valid auto-target even during ordinary guard-range scans, so AI infantry wander off into buildings. The fix only allows this during full-map scans (Hunt / team scripts) or attack-move.
- **Phobos hooks:** `0x6F833E TechnoClass_CanAutoTargetObject_Garrisonable (hook, 6)`; `0x6F845D TechnoClass_CanAutoTargetObject_Garrisonable (hook_again, 6)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp:3403-3413`
- **INI gate:** always on
- **Depends on:** none (self-contained; reads AL, ThreatType argument at STACK_OFFSET(0x3C,0x4), TechnoClass::MegaMissionIsAttackMove)
- **Nearby hooks:** none at or near 0x6F833E / 0x6F845D in Ares 3.0p1, Phobos 0.4.0.2 or spawner branch; same function, far away: Ares: 0x6F826E TechnoClass_CanAutoTargetObject_CivilianEnemy (5) - ends 0x6F8272, 0xCC bytes before the first hook
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Traced in gamemd.exe 0x6F8270-0x6F8360: session mode != campaign, target owner type MultiplayPassive, scanning owner not human (0x6F8298 call 0x50B730, jnz out), target is a building, scanner is infantry, then Assaulter/Occupier checks produce BL/AL; the hook masks AL. Makes skirmish AI garrison less opportunistically, which is a visible AI behaviour change; low priority versus exploit fixes.

### vanilla-09-02: AI team recruitment check made consistent (underfilled teams)

- **Verdict:** consider (low relevance). AI-only: affects skirmish/co-op games against AI houses, not player-vs-player matches.
- **Bug:** FootClass::CanBeRecruited (0x4DA230), which the AI uses to count units it could pull into a new team, only checks owner, InLimbo, no current team, a recruitable mission and one Recruitable flag. Actual recruitment rejects more units, so the AI believes it has enough free units, skips building them, and then launches teams with missing members. Phobos replaces the function with a stricter check (alive, Health > 0, not in limbo, not sinking, both RecruitableA and RecruitableB, not entering an absorber/occupiable/garrison, not draining, not bunkered, not locomotor-controlled). Only shows in games with AI players.
- **Phobos hooks:** `0x4DA230 FootClass_CanBeRecruited (hook, 5) - full replacement, returns to 0x4DA294`
- **Phobos files:** `src/Ext/Techno/Hooks.cpp:2091-2101`, `src/Ext/Foot/Body.cpp:1037-1071 (CanBeRecruitedFix)`, `src/Ext/Foot/Body.h:95`
- **INI gate:** always on
- **Depends on:** none (self-contained): FootExt::CanBeRecruitedFix is a static helper using only YRpp fields (Team, IsAlive, Health, InLimbo, IsSinking, Owner, RecruitableA/B, ShouldEnterAbsorber, ShouldEnterOccupiable, ShouldGarrisonStructure, DrainTarget, BunkerLinkedItem, LocomotorSource) and MissionClass::IsRecruitableMission.
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** No hook at or within 12 bytes of 0x4DA230 in Ares, shipped Phobos or the spawner. The vanilla flag at +0x81 is InLimbo (the same byte the game reads at 0x701664, which Phobos names InLimbo), so vanilla already checks limbo; the new parts are IsAlive/Health/IsSinking, the second Recruitable flag and the entering/draining/bunker/locomotor checks. Shipped 0.4.0.2 only calls the vanilla function (src/Ext/House/Body.cpp:80). The spawner's YRpp submodule is empty in the snapshot, so field names were not checked against the spawner's YRpp fork. Related but separate develop hooks (other changelog entry): 0x6EA661 TeamClass_CanAddMember_CrashOrSinking, 0x6F1E54 TeamTypeClass_CanRecruitUnit_CrashOrSinking (Hooks.BugFixes.cpp:3826, 3835) - no conflicts at either. Changes AI behaviour for all clients identically.

### vanilla-10-07: AI attack script: Engineers/Spies fail to enter target buildings

- **Verdict:** consider (low relevance). Only AI-controlled teams run these scripts; no effect on human-versus-human matches, but it applies to games with computer players.
- **Bug:** In TeamClass attack-focus handling the team keeps re-issuing the attack order to Engineers and Spies, which restarts their animation and can leave them standing next to the building instead of capturing or infiltrating it. It only affects AI team scripts (computer players in skirmish/co-op).
- **Phobos hooks:** `0x6EB5B0 TeamClass_AttackFocus_CaptureAndInfiltrate (hook, 5) - src/Ext/Script/Hooks.cpp:200; skips to 0x6EB5D9 when the leader is an Engineer/infiltrating Agent already on Mission::Capture at the focus`; `0x6EB7FC TeamClass_AttackFocus_CaptureAndInfiltrate2 (hook, 5) - src/Ext/Script/Hooks.cpp:221; sets target, then SetDestination + Mission::Capture for Engineer vs Capturable / Agent+Infiltrate vs Spyable, returns 0x6EB807`
- **Phobos files:** `src/Ext/Script/Hooks.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Byte boundaries confirmed in gamemd.exe (0x6EB5B0: mov ecx,[edi+40h]; mov esi,[ebx]; 0x6EB7FC..0x6EB806 is the SetTarget virtual call the hook replaces). Nearest foreign hook is Ares 0x6EB432 TeamClass_AttackedBy_Retaliate (9), not overlapping. 0x4D4B43 (Mission_Capture) is hooked in shipped 0.4.0.2 but is not needed for this entry.

### vanilla-01-05: Crashes and freezes from Tiberium/ore growth and spread queues

- **Verdict:** consider (medium relevance). Ore growth/spread runs in every unmodded match (Riparius Growth/Spread=2200, 6% in cncnet.pack rulesmd.ini:31024-31027), so the code path is always active; a crash ends the match for that player. How often the overflow actually triggers on CnCNet maps was not measured.
- **Bug:** TiberiumClass keeps growth and spread priority queues sized from the map surface; per the Phobos code comments vanilla can push more entries than the buffer holds (duplicate entries, no capacity check), can dereference bad queue nodes, and the spread loop can spin on a cell that cannot spread. Would show up as a random crash/hang in long games on ore-heavy maps.
- **Phobos hooks:** `0x7235CE TiberiumClass_Queue_Growth_At_Cell_CapacityGuard (hook, 5)`; `0x72302E TiberiumClass_Grow_RequeueGuard (hook, 6)`; `0x722FF2 TiberiumClass_Grow_NodeSanityCheck (hook, 8)`; `0x722B48 TiberiumClass_Queue_Spread_At_Cell_CapacityGuard (hook, 6)`; `0x72252E TiberiumClass_Spread_NodeSanityCheck (hook, 8)`; `0x722586 TiberiumClass_Spread_RequeueGuard (hook, 6)`; `0x722574 TiberiumClass_Spread_StallFix (hook, 5)`; `0x7225AB TiberiumClass_Spread_RequeueScore (hook, 8)`; `0x72311E TiberiumClass_GrowthAI_MaxStageSpread (hook, 7)`
- **Phobos files:** `src/Ext/Tiberium/Hooks.cpp`
- **INI gate:** always on
- **Depends on:** No Ext data for the 9 hooks (src/Ext/Tiberium/Hooks.cpp:132-304), but they need YRpp definitions: TiberiumClass::GrowthLogic/SpreadLogic (Count, CellIndexesWithTiberium), TiberiumClass::RegisterForSpread, PriorityQueueClassNode::SurfaceDataCount()/ToSurfaceIndex(), plus raw calls to 0x7233A0 (reindex growth) and 0x7228B0 (reindex spread). Present in the local yrpp-spawner/YRpp checkout (PriorityQueueClass.h:136-137, TiberiumClass.h:17-78), and the branch source already uses TiberiumClass::SpreadLogic/GrowthLogic/TiberiumLogic (src/Misc/Bugfixes.SaveLoad.cpp:67-70, src/Replay/ReplayKeyframeState.Map.cpp:426-433).
- **Nearby hooks:** none: no Ares 3.0p1 / Phobos 0.4.0.2 / spawner hook or 0.4.0.2 patch within 16 bytes of any of the 9 addresses
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** L.
- **Notes:** Not purely defensive: Spread_StallFix changes when a cell is re-queued, Spread_RequeueScore draws ScenarioClass::Instance->Random.RandomRanged(1,50) (synced RNG) for the re-queue delay, and GrowthAI_MaxStageSpread registers full-grown cells for spread. That alters ore spread patterns and the RNG stream, so all players must run the same build and older replays will not match. The spawner branch snapshots/restores these same queues for replay keyframes and save/load (ReplayKeyframeState.Map.cpp, Bugfixes.SaveLoad.cpp), so a port must be checked against that code. Nine interdependent hooks with hand-replicated stolen instructions - port as a unit and test on a long ore-heavy game. Do not port the ramp hooks in the same file (0x48399C, 0x47D36E, 0x483650, 0x4836CF, 0x483738, 0x4837BB, 0x4873A7, 0x47F87D, 0x47FBE5: ramp-art support using TiberiumExt). 0x4872A0 CellClass_IncreaseTiberium_Germinate_RegisterSpread (:442) sits in the ramp region but uses no Ext data and also registers max-stage cells for spread; it is unclear whether it belongs to this changelog entry.

### vanilla-08-04: Divide-by-zero crash (EIP 007120F7) when Strength < RepairStep

- **Verdict:** consider (low relevance). All player-buildable types have Strength >= 8; only reachable through custom maps that hand low-Strength civilian props to a repairing house.
- **Bug:** TechnoTypeClass::GetRepairStepCost divides cost by (Strength / RepairStep) using integer division; if Strength is below RepairStep (8 in CnCNet rules) the divisor is 0 and the game crashes at 0x7120F7 when a house starts repairing that object. In CnCNet rules only civilian props have Strength below 8 (CAMISC01/02, CAURB01-03, CASIN01*/03* at 5; park/beach/lunar props and AMMOCRAT at 1), so it needs a map that gives such a prop to a player or AI house and has it repaired.
- **Phobos hooks:** `0x7120DD TechnoTypeClass_GetRepairStepCost (hook, 6) - recomputes the cost with the divisor clamped to at least 1, returns 0x71210C`
- **INI gate:** Crash fix is always on. The same hook also carries [General] FixRepairStepCost=false (rulesmd.ini), an optional more precise cost formula that a port should leave out.
- **Depends on:** RulesExt::Global()->FixRepairStepCost only; the clamped vanilla formula needs YRpp only (TechnoTypeClass::Strength, RulesClass RepairStep/RepairPercent).
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Game bytes confirm the fault: idiv esi sits at 0x7120F7 (and an earlier idiv by RepairStep at 0x7120EC, which the hook also replaces). With the clamp, results are identical to vanilla whenever Strength >= RepairStep, so normal games are unaffected; simulation only differs where vanilla would have crashed. Cheap crash guard, but low exposure.

### vanilla-10-03: WalkRate=0 divide-by-zero crash when unit starts moving

- **Verdict:** consider (low relevance). Cannot happen with stock rules; only reachable through a custom map that sets WalkRate=0 on a type, in which case every player crashes at the same moment.
- **Bug:** FootClass::AI computes Frame % WalkRate (idiv at 0x4DA90E); WalkRate=0 crashes the game as soon as such an object moves. No stock unit has WalkRate=0 (none in either CnCNet rulesmd.ini), so it needs a modded rules entry or a map that overrides the tag.
- **Phobos hooks:** `0x4DA90E FootClass_AI_WalkRateZeroProtect (hook, 6) - src/Misc/Hooks.BugFixes.cpp:3798; sets EDX=1 and continues at 0x4DA914 when WalkRate==0`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained)
- **In spawner already:** no
- **Sync:** local-only. **Effort:** S.
- **Notes:** Bytes confirmed in gamemd.exe: 0x4DA90E = f7 b9 94 02 00 00 (idiv [ecx+294h]), followed by test edx,edx at 0x4DA914. Nearby but not overlapping: Ares 0x4DA8B2 FootClass_Update_AnimRate (6), shipped Phobos 0x4DA9C1 FootClass_AI_DeployToLand (6). With valid data the hook changes nothing; it is hardening against broken maps only, so skipping it is equally defensible.

### vanilla-09-01: Visual-only anims and particles excluded from frame CRC

- **Verdict:** consider (low relevance). No known vanilla false desync from cosmetic anims; value is only as protection against local-only anims created by other DLLs/features. Changes the CRC value every client reports.
- **Bug:** The per-frame sync CRC hashes every object in the five display layers and the logic list, including purely cosmetic animations and particles. Phobos develop reimplements the CRC routine and leaves out anims/particles that cannot affect the simulation (no Damage, Bouncer, IsMeteor, IsTiberium, TiberiumChainReaction, IsAnimatedTiberium, MakeInfantry, CreateUnit; particles without Damage, following Next/NextParticle chains), so a client-side difference in a cosmetic anim no longer raises a false out-of-sync. In unmodded YR all clients normally create the same anims, so this is hardening rather than a fix for a known vanilla desync.
- **Phobos hooks:** `0x64731C ComputeGameCRC (DEFINE_FUNCTION_JUMP CALL, 5 bytes, call site in Queue_AI)`; `0x647684 ComputeGameCRC (DEFINE_FUNCTION_JUMP CALL, 5 bytes, call site in Queue_AI multiplayer)`
- **Phobos files:** `src/Misc/SyncLogging.cpp:546-682 (#pragma region FrameCRC)`, `docs/Fixed-or-Improved-Logics.md:312`
- **INI gate:** always on
- **Depends on:** Mostly self-contained (YRpp: EventClass::CurrentFrameCRC, DisplayClass::GetLayer, LogicClass, Game::LogFrameCRC). One Phobos Ext use: AnimTypeExt::CreateUnitType in the anim filter - not reachable from the spawner; can be dropped for unmodded rules (no CreateUnit anims).
- **Nearby hooks:** spawner-branch: 0x647689 Queue_AI_Multiplayer_ReplayGameCRC (src/Replay/ReplaySystem.Hook.cpp:249) - directly after the 0x647684 call, no byte overlap, but it captures the CRC this patch changes; spawner-branch: direct callers of Game::ComputeFrameCRC() that bypass both call-site patches: src/Spawner/V5/V5.cpp:120 (Compute_Game_CRC, used at :1531) and src/Replay/ReplaySystem.cpp:992
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** M.
- **Notes:** Does not change game state, but changes the value compared between players, so every player must run the same build (true for CnCNet) and CRCs recorded in older spawner replays will not match. Verified in gamemd.exe: both patched sites are E8 calls to the same function 0x64DAB0 and they are the only two callers in the executable; no hook exists at or near 0x64DAB0 in Ares, shipped Phobos or the spawner. A spawner port should therefore replace the function at 0x64DAB0 itself rather than the two call sites, so the spawner's own Game::ComputeFrameCRC() calls (V5 netcode, replay system) use the same hash. The whole function is a reimplementation of the vanilla CRC (infantry/unit/building facings, House MapIsClear, layers, logic, Random) - any mistake becomes a guaranteed desync report, so it needs a parity test against the vanilla routine with the filter disabled. Verified in the vanilla bytes: the layer and logic loops already skip anims whose ID is -2 (cmp eax,-2 / je), which Phobos mirrors as UniqueID == -2 (MoveFlash click anim).

### extra-01: Unit entering a transport overlaps it when the radio link is cancelled

- **Verdict:** consider (medium relevance). Boarding transports is common in unmodded YR; how often the link is cancelled mid-enter in real play was not measured, and the trigger conditions come from the code comment, not from a reproduced case.
- **Bug:** When a foot unit is on Mission::Enter towards a passenger-carrying techno and that techno drops the radio link (NotifyUnlink), the unit keeps walking into the transport's cell and ends up stacked on top of it. Develop converts the pending Enter into a Move to the transport's cell so normal occupation rules apply. In a match this would show as infantry/vehicles standing inside an IFV, Battle Fortress or Nighthawk they failed to board.
- **Phobos hooks:** `0x6F4C50 TechnoClass_ReceiveCommand_NotifyUnlink (hook, 6)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained): uses only TechnoClass/FootClass members, SetDestination, QueueMission, NextMission
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Shipped 0.4.0.2 has a different hook with the same function name at 0x6F4BB3 (size 7, the tether-flag fix); it does not overlap 0x6F4C50. Develop renamed that one to TechnoClass_ReceiveCommand_RequestUntether. No hook within 12 bytes of 0x6F4C50 in the Ares, shipped Phobos or spawner tables. Stack offset used: STACK_OFFSET(0x18, 0x4) for the caller.

### extra-03: Wave (sonic/magnetron) loses its target on non-removal pointer invalidation

- **Verdict:** consider (low relevance). Dolphins and Magnetrons exist in unmodded YR, but I did not establish from code which concrete in-match situations hit this path, so the visible effect is unconfirmed.
- **Bug:** WaveClass::PointerExpired clears the wave's Target even when the invalidation is not a real removal (removed=false, e.g. the target only disappears from the map). Develop skips the reset unless removed is true, matching the sibling fixes for SpawnOwner, bullet Owner and C4 that 0.4.0.2 already ships. In a match this would affect Dolphin sonic and Magnetron beams whose target is announced as invalid without being destroyed.
- **Phobos hooks:** `0x75F635 WaveClass_PointerExpired_TargetFix (hook, 6)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** Hook itself is self-contained (reads one stack bool). Its practical effect depends on Phobos' Disappear context hooks (0x5F530B, 0x5F57A9, 0x6FCD95, already in shipped 0.4.0.2), which change how often removed=false is announced.
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Stack offset: STACK_OFFSET(0x0, 0x10); skip target is 0x75F643. No hook within 12 bytes in the Ares, shipped Phobos or spawner tables. Separate from the two wave drawing crash fixes already covered (vanilla-01-10, vanilla-01-11).

### new-03-06: Harvesters rescan for nearer ore after unloading

- **Verdict:** consider (medium relevance). Changes harvesting economy for every player; a balance/QoL decision, not an exploit or crash fix
- **Bug:** Vanilla miners remember the cell where they filled up and return to it after unloading, so they drift deeper into the ore field and ignore closer ore. The Phobos option makes the miner run a long-range tiberium scan after unloading and go to the nearer cell if one is found. It would apply to every ore miner in an unmodded match, but it is a behaviour change rather than a fix of something broken.
- **Phobos hooks:** `0x73E730 UnitClass_MissionHarvest_HarvesterScanAfterUnload (hook, 5)`
- **Phobos files:** `src/Ext/Unit/Hooks.Harvester.cpp`, `src/Ext/UnitType/Body.h`, `src/Ext/Rules/Body.cpp`
- **INI gate:** [General] HarvesterScanAfterUnload=false in rulesmd.ini (per-VehicleType override of the same name); default off, not set anywhere in the CnCNet package
- **Depends on:** Only the INI flag (UnitTypeExt / RulesExt). Hook body uses YRpp only (UnitClass::ScanForTiberium, MapClass::TryGetCellAt, DistanceFrom, RulesClass::TiberiumLongScan); self-contained if enabled unconditionally or via spawner config
- **In spawner already:** no (src/Misc/ChronoHarvDetour.cpp hooks other addresses in the same function: 0x73EB4F, 0x73EB84, 0x73ECD0)
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Verified: the 0.4.0.2 tree contains src/Ext/Unit/Hooks.Harvester.cpp with this hook, but Phobos.vcxproj does not compile that file (only Hooks.Crushing/DeployFire/DisallowMoving/DeploysInto/Jumpjet/Unload under Ext\Unit) and 0x73E730 is absent from the shipped DLL hook table. Nearest hooks in the function are Ares 0x73E66D UnitClass_Mi_Harvest_SkipDock and 0x73E772 UnitClass_Mi_Harvest_LongScan, and the 0.4.0.2 source patch LJMP 0x73E844 -> 0x73E793; none overlap 0x73E730..0x73E734. Interaction with the spawner's ChronoHarvDetour was not tested.

### new-06-01: Berzerk: clear destination when unit goes berzerk (jumpjet fix)

- **Verdict:** consider (low relevance). Only Chaos Drone gas applies berzerk in unmodded YR. The stated symptom is limited to jumpjet-locomotor vehicles; in the CnCNet rulesmd.ini those are Kirov (ZEP), Nighthawk (SHAD), Siege Chopper (SCHP) and Floating Disc (DISK), which a ground gas cloud rarely reaches. For every other unit, clearing the destination only changes what a berzerked unit does first, which is a behaviour change rather than a fix.
- **Bug:** When a Psychedelic warhead (unmodded YR: Chaos Drone gas, warheads PsychGasCreate and PsychGas) makes a unit berzerk, the game only queues Mission::Hunt and leaves the old destination in place. The Phobos docs say this makes jumpjet-locomotor vehicles misbehave if they were moving when hit. The hook replaces the vanilla QueueMission(Hunt) with SetDestination(null) + QueueMission(BerzerkMission); the mission is a modder option whose default Hunt equals vanilla.
- **Phobos hooks:** `0x701DAE TechnoClass_ReceiveDamage_Berzerk (hook, 6) - returns 0x701DBA to skip the vanilla QueueMission`
- **Phobos files:** `src/Ext/Techno/Hooks.ReceiveDamage.cpp`, `src/Ext/Rules/Body.cpp`
- **INI gate:** Destination clearing is always on. [CombatDamage] BerzerkMission=Hunt (default = vanilla mission) only picks the mission; the CnCNet package does not set it.
- **Depends on:** RulesExt::Global()->BerzerkMission only; a port can hardcode Mission::Hunt, otherwise self-contained (YRpp only).
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Verified: the only develop hook for this entry is at C:/Users/RAZER/AppData/Local/Temp/claude/s/654722168585/scratchpad/phobos/src/Ext/Techno/Hooks.ReceiveDamage.cpp:562-572. No hook in shipped Phobos 0.4.0.2, Ares 3.0p1, the spawner branch or the 0.4.0.2 patch list touches 0x701DA6-0x701DBC (nearest: Phobos 0.4.0.2 0x701DFF TechnoClass_ReceiveDamage_FlyingStrings). The jumpjet symptom was not reproduced; the claim comes from docs/Fixed-or-Improved-Logics.md:634.

### phobosfix-01-27: Jumpjet vehicles keep flying when given an in-range target

- **Verdict:** consider (medium relevance). Affects stock units used in multiplayer (Kirov, Floating Disc, Siege Chopper, Nighthawk); it is a control/responsiveness fix rather than an exploit, and it changes how those units behave on attack orders.
- **Bug:** Filed under 'Phobos fixes' but it is a vanilla jumpjet-locomotor bug: a Jumpjet-locomotor vehicle that is moving and is ordered to attack a target already within weapon range does not stop, it keeps flying toward its old destination. In the CnCNet rulesmd.ini the Jumpjet-locomotor vehicles are Kirov (ZEP), Floating Disc (DISK), Nighthawk/Hind (SHAD/HIND) and Siege Chopper (SCHP/SCHD); ra2mode.pack has only ZEP, SHAD and HIND.
- **Phobos hooks:** `0x741A66 UnitClass_SetDestination_JJVehFix (hook, 5)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp (region JumpjetSetDestFix, lines 2831-2869; hook at 2857-2867)`
- **INI gate:** always on
- **Depends on:** none (self-contained). Uses only locomotion_cast<JumpjetLocomotionClass*> (Phobos utility template; replace with a CLSID/vtable check on pThis->Locomotor), TechnoClass::IsCloseEnoughToAttack and FootClass::StopMoving from YRpp.
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Verified: the hook exists only in develop (Hooks.BugFixes.cpp:2857); no JJVehFix/0x741A66 in the 0.4.0.2 source, the shipped hook table, the Ares table, the 0.4.0.2 patches file or the spawner branch. Nearest hooks in the same function do not overlap bytes 0x741A66-0x741A6A: Phobos 0.4.0.2 0x741970 UnitClass_AssignDestination_SyncLog (6) and 0x741AA7 UnitClass_Assign_Destination_DisallowMoving (6); Ares 0x741BDB UnitClass_SetDestination_DockUnloadCell (7). Develop also has 0x741A96 UnitClass_SetDestination_ResetFiringFrame (unrelated, not in 0.4.0.2). The hook body calls IsCloseEnoughToAttack(pThis->Target) with no null check on Target; a port should add one. NOT verified by me: the analyst's claimed vanilla bytes at 0x741A66 (`8B 45 00 6A 01`) and the description of the surrounding branch - I did not read gamemd.exe; confirm the instruction boundary before porting. Behaviour not tested in game.

### phobosfix-01-28: Jumpjet infantry stop wrongly when given an out-of-range target

- **Verdict:** consider (medium relevance). Rocketeers are a common Allied unit in competitive play; the fix changes their attack-order behaviour for everyone but closes no exploit.
- **Bug:** Filed under 'Phobos fixes' but it is a vanilla bug: a BalloonHover jumpjet infantry that is moving and has a target out of range gets its destination cleared and stops in the air instead of continuing to close in. In the CnCNet rules this is the Rocketeer (JUMPJET, Jumpjet locomotor + BalloonHover=yes, in both cncnet.pack and ra2mode.pack); LUNR also matches but is not a normal multiplayer unit.
- **Phobos hooks:** `0x51AB5C InfantryClass_SetDestination_JJInfFix (hook, 6)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp (region JumpjetSetDestFix, lines 2831-2869; hook at 2834-2854)`
- **INI gate:** always on
- **Depends on:** none (self-contained). Uses locomotion_cast<JumpjetLocomotionClass*> (replace with a CLSID/vtable check), InfantryTypeClass::BalloonHover, TechnoClass::IsCloseEnoughToAttack, FootClass::StopMoving, MissionClass::ForceMission from YRpp.
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Verified: the hook exists only in develop (Hooks.BugFixes.cpp:2834); no JJInfFix/0x51AB5C in the 0.4.0.2 source, the shipped hook table, the Ares table, the 0.4.0.2 patches file or the spawner branch. Hook reads EBP = InfantryClass*, EBX = new destination; when the destination is null, the type is BalloonHover and the unit has both Destination and Target, it calls StopMoving only if already in range, forces Mission::Attack and returns to 0x51B1D7, skipping the rest of the function. Nearest hooks do not overlap bytes 0x51AB5C-0x51AB61: Phobos 0.4.0.2 0x51AA40 InfantryClass_AssignDestination_SyncLog (5, plus a raw patch of the same 5 bytes in Phobos.cpp:278); Ares 0x51ABD7 InfantryClass_SetDestination_Doggie (6). Develop also has 0x51AA84 InfantryClass_AssignDestination_DisallowMoving (not in 0.4.0.2). The early return skips the Ares Doggie hook at 0x51ABD7 for this case only (BalloonHover jumpjet infantry, so not dogs). NOT verified by me: the analyst's claimed vanilla bytes at 0x51AB5C (`8B 85 74 06 00 00`) - I did not read gamemd.exe; confirm the instruction boundary and the 0x51B1D7 epilogue before porting. Behaviour not tested in game.

### phobosfix-02-21: Aircraft field-landing direction wrong under vanilla PoseDir (faces north, not east)

- **Verdict:** consider (low relevance). Reachable in every unmodded game (PoseDir=2 in cncnet.pack and ra2mode.pack rulesmd.ini, no LandingDir set anywhere), but the effect is only the resting facing of landed Nighthawks/Siege Choppers; no exploit, crash or desync since all players run the same Phobos.
- **Bug:** Phobos 0.4.0.2 replaced the fly-locomotor landing-direction code and casts [AudioVisual] PoseDir (an 8-direction value, 2 = east in both CnCNet rulesmd.ini files) straight to a 256-step DirType, so 2 becomes about 3 degrees off north. In a match, aircraft that land in the open field (Nighthawk, Siege Chopper) settle facing north instead of east as in vanilla YR. Docked aircraft on airfields are not changed by the develop fix (both versions return the raw PoseDir as DirType for the docked case).
- **Phobos hooks:** `0x4CF31C FlyLocomotionClass_FlightUpdate_LandingDir (hook, 9) - the only one a port needs; develop returns 0x4CF351 (SetSecondaryFacing) or 0x4CF3D0 (locked)`; `0x446F57 BuildingClass_GrandOpening_PoseDir_SetContext (hook, 6) - docking/production path, not needed for the field case`; `0x446F67 AircraftClass_PoseDir_Wrapper (DEFINE_FUNCTION_JUMP CALL) - not needed`; `0x443FC7 BuildingClass_ExitObject_PoseDir1 (hook, 8) - not needed`; `0x44402E BuildingClass_ExitObject_PoseDir2 (hook, 5) - not needed`
- **Phobos files:** `src/Ext/Aircraft/Body.cpp`, `src/Ext/Aircraft/Hooks.cpp`, `src/Ext/Rules/Body.cpp`
- **INI gate:** always on. Develop computes field direction as [AudioVisual] PoseDir.Field, default PoseDir*32 (new key, absent in 0.4.0.2); 0.4.0.2 has only per-aircraft LandingDir (default = raw PoseDir). CnCNet package sets neither (only PoseDir=2).
- **Depends on:** Develop version uses AircraftExt::GetLandingDir with BuildingTypeExt (AircraftDockingDirs, AircraftDockingDir.DefaultToPoseDir), AircraftTypeExt (LandingDir) and RulesExt (PoseDir_Field/Production). For unmodded rules all of those are unset, so a spawner port can be self-contained: YRpp only (RulesClass::Instance->PoseDir, AircraftClass, DirStruct).
- **Nearby hooks:** Phobos 0.4.0.2: 0x4CF31C FlyLocomotionClass_FlightUpdate_LandingDir (same address, size 9 - this is the buggy hook to pre-empt); Ares 3.0p1: 0x4CF3D0 FlyLocomotionClass_sub_4CEFB0_HunterSeeker (nearby, no overlap; it is develop's 'locked' return target); Phobos 0.4.0.2: 0x446F57 BuildingClass_GrandOpening_PoseDir_SetContext, 0x443FC7 BuildingClass_ExitObject_PoseDir1, 0x44402E BuildingClass_ExitObject_PoseDir2, and source patch DEFINE_FUNCTION_JUMP(CALL, 0x446F67) - same addresses as develop's docking/production hooks; only matter if those are ported too (not needed)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Buggy code: phobos-0402/src/Ext/Aircraft/Body.cpp:80-119 (`static_cast<DirType>(RulesClass::Instance->PoseDir)` then `LandingDir.Get((int)poseDir)` clamped 0..255), called from phobos-0402/src/Ext/Aircraft/Hooks.cpp:281-300. Develop fix: phobos/src/Ext/Aircraft/Body.cpp:128-193 (`PoseDir_Field.Get((int)poseDir * 32)`), hook at phobos/src/Ext/Aircraft/Hooks.cpp:383-407. The develop hook also changed its condition: 0.4.0.2 sets dir=0 unless CurrentMission==Enter or the unit is on its locomotor destination cell, while develop reads IFlyControl from STACK_OFFSET(0x48,-0x38), returns 0x4CF3D0 when Is_Locked(), and uses Landing_Direction()<<13 for non-aircraft. Suggested spawner patch: hook 0x4CF31C (size 9) ahead of Phobos; when *ESI is an AircraftClass with no SpawnOwner and no radio link and 0.4.0.2's own condition holds, write DirStruct(DirType(PoseDir*32)).Raw into STACK_OFFSET(0x48, 0x8) and return 0x4CF351; otherwise return 0 so Phobos handles the rest. This relies on the spawner hook running before Phobos's at the same address and a non-zero return pre-empting it; not verified here, check in the two-player local test. Facing is synced state, so all players need the same spawner build. Vanilla behaviour (east) is taken from Phobos's migration note (phobos/docs/Whats-New.md:71), not from disassembly. No hooks from Ares or the spawner branch within 8 bytes of 0x4CF31C.

### phobosfix-04-22: Boomer SecondSpawnOffset ignored (UnitClass GetFLH drops offset)

- **Verdict:** consider (low relevance). Reachable in stock YR (Boomer only; ra2mode.pack has no SecondSpawnOffset), always on, but the effect is a 70-lepton shift in the second missile's launch point: cosmetic and practically no gameplay difference.
- **Bug:** Phobos 0.4.0.2 replaces the UnitClass GetFLH vtable entry with a wrapper that calls TechnoClass::GetFLH (0x6F3AD0) with CoordStruct::Empty instead of the caller's offset. SpawnManagerClass::AI passes the owner type's SecondSpawnOffset through that argument when the owner's CurrentBurstIndex is non-zero, so it is discarded. In stock CnCNet YR the only user is the Boomer ([BSUB] SecondSpawnOffset=-70,0,0 in cncnet.pack/artmd.ini): both cruise missiles launch from the same point instead of the second one 70 leptons further back.
- **Phobos hooks:** `Phobos develop: 0x7F5D20 UnitClassFake::_GetFLH (DEFINE_FUNCTION_JUMP VTABLE) - now forwards `offset``; `Phobos develop: 0x6F3AEB TechnoClass_GetFLH (hook, 6) - consolidated FLH hook, does `flh += offset` (not needed for a port)`; `Suggested spawner port: 0x6B7473 (6 bytes, FF 93 B0 00 00 00 = call [ebx+0xB0]) in SpawnManagerClass::AI - the SecondSpawnOffset call site`
- **Phobos files:** `src/Ext/Techno/Hooks.Firing.cpp (develop lines 1056-1089 wrapper, 1092 consolidated hook; 0.4.0.2 lines 697-729)`
- **INI gate:** always on
- **Depends on:** none (self-contained). Develop's fix is a one-argument change inside Phobos's own wrapper; a spawner port only needs YRpp (call 0x6F3AD0 directly with the offset for UnitClass owners).
- **Nearby hooks:** Phobos 0.4.0.2: 0x7F5D20 VTABLE patch GetFLHTemp::UnitClassFake::_GetFLH (the buggy code itself; src/Ext/Techno/Hooks.Firing.cpp:729); none at 0x6B7473 or within 8 bytes (nearest: Ares 0x6B752E SpawnManagerClass_Update_CustomMissileTakeoff, Phobos 0x6B73BE SpawnManagerClass_AI_SpawnTimer, Phobos 0x6B75AC SpawnManagerClass_AI_SetDestinationForMissiles)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Verified. Buggy line in 0.4.0.2 (Hooks.Firing.cpp:723): `TechnoClass_GetFLH(pThis, outBuffer, weaponIdx, CoordStruct::Empty);`; develop line 1083 passes `offset`. The spawner cannot re-patch vtable slot 0x7F5D20 because Phobos loads later and overwrites it. Workable port: replace the virtual call at 0x6B7473 with a function that, for a UnitClass owner not InOpenToppedTransport, calls 0x6F3AD0 with the real offset and otherwise dispatches virtually (callee pops 0x14 bytes of arguments). Bytes re-read from the local gamemd.exe: 0x6B743B mov ecx,[esi+24h]; 0x6B743E mov eax,[ecx+3B8h]; 0x6B7446 jz 0x6B747B; 0x6B744A call [ebx+84h]; 0x6B7450 add eax,0DB0h; 0x6B7473 call [ebx+0B0h]. BoomerTorpedo and CruiseLauncher both have Burst=2. Other vanilla callers that pass a non-zero offset to UnitClass GetFLH were not searched; they would be affected by the same wrapper bug. Not runtime-tested.

### vanilla-01-01: Buildings with passengers cannot unload via Deploy hotkey/command bar

- **Verdict:** consider (low relevance). Pure input convenience for one building (Bio Reactor); the hook only runs on the local player's keypress and issues a normal ClickedMission, which goes through the usual networked event path. No exploit, crash or desync involved.
- **Bug:** The Deploy key / command-bar Deploy button does nothing for selected buildings that hold passengers; they can only be emptied by clicking the building with the deploy cursor. In unmodded YR the only such building is the Yuri Bio Reactor (YAPOWR).
- **Phobos hooks:** `0x730B09 DeployCommandClass_Execute_BuildingDeploy (hook, 5) - src/Ext/Building/Hooks.Unload.cpp:83`
- **Phobos files:** `src/Ext/Building/Hooks.Unload.cpp`, `src/Ext/Building/Body.cpp`
- **INI gate:** always on
- **Depends on:** Light: BuildingTypeExt::Fetch(pType)->Tunnel (Ares-tunnel case, can be dropped for vanilla) and BuildingExt::BuildingOnline (src/Ext/Building/Body.cpp:571, a YRpp-only check: mission not Construction/Selling, EMPLockRemaining==0, WasOnline, no BunkerLinkedItem). Rest is YRpp only (ObjectClass::CurrentObjects, ClickedMission(Mission::Unload)).
- **Nearby hooks:** none at 0x730B09 (+-16 bytes) in Ares 3.0p1 / Phobos 0.4.0.2 / spawner / 0.4.0.2 patches
- **In spawner already:** no
- **Sync:** local-only. **Effort:** S.
- **Notes:** Bytes re-checked in Game/gamemd.exe: 0x730B09 = 'A1 BC EC A8 00' (5 bytes). The hook skips buildings with Factory!=None or GapGenerator, requires IsControlledByCurrentPlayer, also covers DeployFire buildings (none in vanilla) and returns 0 so vanilla deploy handling still runs. The spawner's PendingToggles.cpp hooks the deploy-key event path at 0x6FFE55 (TechnoClass::ClickedEvent), a different function from the ClickedMission used here; no address conflict.

### vanilla-01-02: Vehicle turret finishes resetting before turning to new target

- **Verdict:** consider (medium relevance). Occurs in ordinary unmodded play, but it is a responsiveness/balance change (tanks acquire targets slightly faster), not an exploit or crash. Turret facing gates firing, so it alters synced combat timing for all players equally.
- **Bug:** Per the Phobos changelog, a turreted vehicle whose turret is rotating back to its rest position ignores a newly assigned target until the reset finishes, delaying its first shot. With the fix the turret turns toward the new target immediately. Affects turreted vehicles in a normal match.
- **Phobos hooks:** `0x7369A5 -> 0x7369B3 (DEFINE_JUMP LJMP, UnitClass::UpdateRotation) - src/Ext/Techno/Hooks.cpp:2478`
- **Phobos files:** `src/Ext/Techno/Hooks.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained)
- **Nearby hooks:** no hook on 0x7369A5-0x7369B2. Same function, non-overlapping: Phobos 0.4.0.2 0x736990 UnitClass_UpdateRotation_TurretFacing_EMP (6, ends 0x736995; returns 0 or 0x736C0E) and 0x736BA3 UnitClass_UpdateRotation_TurretFacing_Jumpjet
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Bytes re-checked in gamemd.exe: 0x7369A5 '8A 8E AF 06 00 00 / 84 C9 / 0F 85 DB 00 00 00' (14 bytes, ends 0x7369B3) = test of the byte at object+0x6AF, skipping the turn-to-target code when set. YRpp names that field only FootClass::unknown_bool_6AF (FootClass.h:219), so what the flag means is taken from the changelog, not confirmed from code. One 5-byte jump; trivial to port, but it changes competitive unit behaviour and needs an explicit decision.

### vanilla-01-06: Tiberium types ignore overrides in map and game mode INIs

- **Verdict:** consider (low relevance). Megawealth is the only file in the package that overrides these sections (no .map does), and the same INI makes every refinery and miner unbuildable (HARV, CMIN, SMIN, GAREFN, NAREFN, YAREFN TechLevel=11; HARV/CMIN/SMIN CrateGoodie=no), so ore growth there has no economic effect - only whether ore visually keeps growing. The fix would also start honouring such sections in player-made custom maps, where they are silently ignored today.
- **Bug:** [Riparius]/[Cruentus]/[Vinifera]/[Aboreus] values are only read from rulesmd.ini; the same sections in a map or game-mode INI are ignored. CnCNet's Megawealth mode (package/INI/Map Code/Megawealth.ini) sets GrowthPercentage=0 and SpreadPercentage=0 on all four types, which currently has no effect.
- **Phobos hooks:** `0x668BF0 RulesClass_Addition (hook, 5) -> RulesExt::LoadFromINIFile, which loops TiberiumClass::Array and re-reads Spread, SpreadPercentage, Growth, GrowthPercentage, Value, Power from the INI being added - src/Ext/Rules/Body.cpp:34-55, hook at :1320`
- **Phobos files:** `src/Ext/Rules/Body.cpp`
- **INI gate:** always on
- **Depends on:** The tiberium loop itself is YRpp only (CCINIClass::GetSection/GetInteger/GetDouble on TiberiumClass fields). In Phobos it lives inside RulesExt::LoadFromINIFile and also calls TiberiumExt::LoadFromINIFile (Phobos-only keys, not needed). A port needs its own hook on the rules-addition path.
- **Nearby hooks:** Ares 3.0p1: 0x668BF0 RulesClass_Addition (5); Phobos 0.4.0.2: 0x668BF0 RulesClass_Addition (5)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** 0x668BF0 is already hooked by both Ares and shipped Phobos (both return 0 and coexist), so a third stacked hook is feasible; the spawner branch also already hooks the same function further in at 0x668EF5 RulesClass_Process_PadAIDifficultyLists (src/Misc/Bugfixes.AIDifficultyRules.cpp:53), which is an alternative attachment point. 0.4.0.2's RulesExt::LoadFromINIFile (src/Ext/Rules/Body.cpp:26-29) has no TiberiumClass loop. Behaviour change to flag: any map/mode INI carrying these sections changes ore Value/Growth/Spread for all players once ported.

### vanilla-01-08: HealBase crate scatters full-health objects

- **Verdict:** consider (low relevance). Only when crates are enabled and a HealBase crate is collected (cncnet.pack rulesmd.ini has HealBase=10,HEALALL,yes; 23 package map/INI files set its share to 0). Annoyance rather than exploit; scattering is synced movement, so the fix changes simulation.
- **Bug:** The HealBase crate heals by applying (Health - Strength) damage to the collector's objects; for objects already at full health that is 0 damage, which triggers the scatter-when-hit reaction, so idle units move off their positions when the crate is picked up. The fix makes the damage negative for full-health objects too.
- **Phobos hooks:** `0x482C61 CellClass_CollectCrate_HealBaseNoScatter (hook, 6; returns 0x482C67) - src/Misc/Hooks.Crates.cpp:110`
- **Phobos files:** `src/Misc/Hooks.Crates.cpp`, `src/Ext/Rules/Body.cpp`
- **INI gate:** [CrateRules] HealBaseNoScatter (rulesmd.ini), default true (Rules/Body.h:757)
- **Depends on:** Only the RulesExt flag; hook body is YRpp only (ObjectClass::Health, ObjectTypeClass::Strength).
- **Nearby hooks:** none at 0x482C61 (+-16 bytes) in Ares 3.0p1 / Phobos 0.4.0.2 / spawner / 0.4.0.2 patches
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Bytes re-checked: 0x482C61 = '8B 90 A0 00 00 00' (mov edx,[eax+0A0h], 6 bytes), preceded by mov ecx,[edi+6Ch] (Health). Port unconditionally: R->EDX(health < Strength ? Strength : health + 1); return 0x482C67.

### vanilla-02-02: Deploy on bunkered unit also runs its deploy function

- **Verdict:** consider (low relevance). Only the IFV and Flak Track qualify in vanilla rules (Turret=yes, Bunkerable default, Passengers); Battle Fortress has no Turret tag and cannot bunker. Tank Bunkers holding loaded IFVs/Flak Tracks are rare in competitive play.
- **Bug:** Pressing Deploy on a vehicle inside a Tank Bunker is the way to leave the bunker, but vanilla UnitClass::Mission_Unload empties the bunker and then carries on into the normal deploy/unload code. In unmodded YR the only bunker-capable vehicles with a deploy function are the IFV (FV) and Flak Track (HTK), which would also eject their passengers when told to leave the bunker.
- **Phobos hooks:** `0x73D63B UnitClass_Mission_Unload_TankBunker (hook, 6) in src/Ext/Building/Hooks.cpp; returns to 0x73E289`; `0x73D63B UnitClass_Mi_Unload_Subterranean (hook, 6) in src/Ext/Unit/Hooks.Unload.cpp: second develop hook at the same address that keeps the vanilla-like path (EmptyBunker then jump 0x73D694); not needed for this fix`
- **Phobos files:** `src/Ext/Building/Hooks.cpp`, `src/Ext/Unit/Hooks.Unload.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained) for the Starkku hook: BunkerLinkedItem, GetCell()->GetBuilding()->EmptyBunker(), ForceMission(Mission::Guard). The other hook at the same address needs UnitTypeExt and is not required.
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Checked against gamemd.exe bytes: 0x73D63B is 'cmp [esi+2E4h], ebx' (BunkerLinkedItem, 6 bytes) followed by 'je 0x73D6E6'; the bunkered path calls GetBuilding/EmptyBunker and then falls through 0x73D676 (harvester/weeder checks) into the rest of the function. Shipped 0.4.0.2 hooks 0x73D6E6 UnitClass_Unload_Subterranean (6), which is the not-bunkered branch target, so there is no byte overlap and the port returns to 0x73E289 before reaching it. I did not trace the vanilla code far enough to prove by disassembly that passengers are ejected; that rests on the Phobos changelog and hook comment. It changes what a Deploy order does (synced), so all players need the same build (they have). A player who today uses Deploy to pop the passenger out while leaving the bunker would lose that.

### vanilla-02-04: Orders dropped when more than 128 events queued (128 unit command limit)

- **Verdict:** consider (medium relevance). Happens in real matches whenever a player orders more than ~128 units at once (large late-game armies, mass infantry/dogs); part of the army just does not react.
- **Bug:** EventClass::OutList holds 128 events; every call site checks 'cmp OutList.Count, 80h' and silently drops the order when full. A command to a large selection creates one event per unit, so with more than ~128 units selected the rest ignore the order. Phobos parks the oldest queued event in a side vector before each add and re-feeds parked events into OutList once per main-loop pass.
- **Phobos hooks:** `EventClass_OutList_MakeRoom (hook, 0xA) at 0x6FFE55, 0x443499, 0x4435AD, 0x4437F5, 0x4439D2, 0x443B1C, 0x48CA48, 0x48CAC9, 0x48CBC5, 0x4ABB5A, 0x4AC18C, 0x4AC1B7, 0x4AC23F, 0x4D7633, 0x4E1E59, 0x55CFFE, 0x5DA898, 0x646EF5, 0x646FD2, 0x647079, 0x647129, 0x6471F1, 0x64A306, 0x6641AC, 0x6A8EED, 0x6AA7EC, 0x6AA8D2, 0x6AB02F, 0x6AB130, 0x6AB204, 0x6AB236, 0x6AB34E, 0x6AB401, 0x6AB516, 0x730F71, 0x73188F, 0x7319A1`; `EventClass_OutList_MakeRoom (hook, 0x5) at 0x4C7D5B, 0x64778F, 0x647DED, 0x647ECE, 0x6521C9`; `0x55DE40 UpdateFrame_EventOutQueue_Replay (hook, 5)`; `0x6AB773 deliberately NOT hooked by Phobos (Ares hook there)`; `raw data: OutList head 0xA802CC, OutList array 0xA802D4`
- **Phobos files:** `src/Ext/Event/Hooks.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained): EventClass::OutList, EventClass::MAX_EVENTS and two raw addresses
- **Nearby hooks:** CnCNet-Spawner (branch): 0x6FFE55 TechnoClass_ClickedEvent_SkipRepeatedToggle (0xA, src/Misc/PendingToggles.cpp) - same address; CnCNet-Spawner (branch): 0x4AC18C DisplayClass_MouseLeftRelease_SkipRepeatedToggle (0xA, src/Misc/PendingToggles.cpp) - same address; CnCNet-Spawner (branch): 0x443499 BuildingClass_ActiveClickWithCell_SkipRepeatedToggle (0xA, src/Misc/PendingToggles.cpp) - same address; CnCNet-Spawner (branch): 0x4439D2 BuildingClass_SetRallypoint_DrawAhead (0xA, src/Misc/PendingToggles.cpp) - same address; CnCNet-Spawner (branch): 0x55DE3A MainLoop_ReplayPause_SkipQueueAI (6) and 0x55DE45 MainLoop_Spectator_RestoreObserverAfterQueueAI (5) sit directly before/after 0x55DE40 (adjacent, no byte overlap; the pause hook jumps to 0x55DE45 and would skip the replay step); CnCNet-Spawner (branch): 0x647DF2 QueueAIMultiplayer__ProtocolZero3 (5) directly after 0x647DED (adjacent, no overlap); CnCNet-Spawner (branch): 0x6521D5 QueuePlanningOrder_Preview (5) 12 bytes after 0x6521C9 (no overlap); Ares.dll: 0x6AB773 SelectClass_ProcessInput_ProduceUnsuspended (10) - the one call site Phobos leaves alone
- **In spawner already:** no
- **Sync:** local-only. **Effort:** M.
- **Notes:** Address list re-counted against develop: 36 DEFINE_HOOK_AGAIN at size 0xA plus the 0x6FFE55 base hook, 5 at size 0x5, plus 0x55DE40; nothing missing. Events are only local input until they are sent, so the sim logic is unchanged, but more orders reach the wire: check the spawner's own network/event code (ProtocolZero, replay recording, ProductionQueue) and packet size limits with bursts above 128 events. MakeRoom parks the OLDEST event and lets the new one in, so parked events run after newer ones (possible reordering of a player's own commands). The three spawner PendingToggles hooks at 0x6FFE55/0x4AC18C/0x443499 test 'OutList.Count >= MAX_EVENTS' to pass the dropped-order case through, and 0x4439D2 tests '< MAX_EVENTS'; if MakeRoom runs first the list is never full, so the hooks at these four addresses must be merged deliberately. No shipped 0.4.0.2 or Ares hook at or within 12 bytes of any hooked address.

### vanilla-02-06: Repair/Sell mode cannot be toggled without a significant building

- **Verdict:** consider (medium relevance). Occurs in normal matches when Short Game is off or a player is reduced to tech buildings/walls: the sell and repair buttons do nothing.
- **Bug:** Vanilla only lets the player enter repair or sell mode while the house owns at least one building without Insignificant=yes. In unmodded YR the capturable tech buildings (CAOILD, CAAIRP, CAHOSP, CATHOSP, CAMACH, CAOUTP, CAPOWR, CASLAB) and walls are Insignificant=yes, so a player who lost the base but still holds oil derricks or other tech buildings cannot sell or repair them. Phobos replaces the check with 'house not defeated and not observer'.
- **Phobos hooks:** `0x4AC92A DisplayClass_RepairModeControl_OwnedBuildingsOverride (hook, 6)`; `0x4AC6CA DisplayClass_SellModeControl_OwnedBuildingsOverride (hook, 6)`; `0x4F8B14 HouseClass_AI_OwnedBuildingsOverride (hook, 8)`
- **Phobos files:** `src/Ext/House/Hooks.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained): HouseClass::Defeated and IsObserver()
- **Nearby hooks:** CnCNet-Spawner (branch): 0x4AC664 DisplayClass_SellModeControl_SpectatorOff (0xA) - same function as 0x4AC6CA, no byte overlap; CnCNet-Spawner (branch): 0x4AC8C4 DisplayClass_RepairModeControl_SpectatorOff (0xA) - same function as 0x4AC92A, no byte overlap; Ares.dll: 0x4F8B08 HouseClass_Update_DamageDelay (6) - 12 bytes before 0x4F8B14, no byte overlap
- **In spawner already:** no (src/Replay/ReplaySystem.Hook.cpp has 0x4AC664 DisplayClass_SellModeControl_SpectatorOff and 0x4AC8C4 DisplayClass_RepairModeControl_SpectatorOff in the same two functions, different purpose)
- **Sync:** local-only. **Effort:** S.
- **Notes:** Confirmed from gamemd.exe bytes that the third hook is local-only: 0x4F8B08 is 'cmp [CurrentPlayer], esi; jne' so the block only runs for the local player's house; 0x4F8B14 is 'cmp [esi+2F0h], ebp; jnz 0x4F8B30' (8 bytes with the jump), then it tests byte 0x880999 (the sell-mode flag, display instance 0x87F7E8 + 0x11B1) and calls 0x4AC660 (SellModeControl) to switch the mode off. No synced state is written. 0x4AC6CA is 'mov eax, [ecx+2F0h]' with ECX = CurrentPlayer, matching the hook. The spawner's spectator-off hooks must still win for observers; Phobos's IsObserver() test covers that case too.

### vanilla-04-06: Units head to a building's dock when not docking

- **Verdict:** consider (low relevance). Reachable in unmodded play whenever a unit's destination is a building it will not enter, but which orders are affected and how visible the difference is could not be established from source; it changes long-standing movement behaviour for every such order.
- **Bug:** FootClass::SetDestination turns a building destination into that building's docking coordinate even when the unit is not going to dock, so a unit whose destination is a building it cannot enter paths toward the dock cell instead of the building itself. The fix sends it to the centre of the cell at the building's coordinates unless the building answers RadioCommand::QueryCanEnter positively.
- **Phobos hooks:** `0x4D962B FootClass_SetDestination_RecycleFLH (hook, 5) - the dock fix is the else-if branch of this hook; the first branch is the unrelated Spawner.RecycleCoord feature`
- **Phobos files:** `src/Ext/Techno/Hooks.Misc.cpp`
- **INI gate:** always on
- **Depends on:** The dock branch is self-contained (FootClass::Destination, GetTechnoType()->MissileSpawn, SendCommand(RadioCommand::QueryCanEnter), write to the CoordStruct* in EAX). The other branch of the same hook needs TechnoTypeExt (Spawner_RecycleCoord, Spawner_RecycleOnTurret) and would be dropped in a port.
- **In spawner already:** no (Bugfixes.AlliedDocking.cpp at 0x73FD67 and Bugfixes.ClickDestination.cpp at 0x4DE4BD / 0x4D7B5E are different fixes)
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Hooks.Misc.cpp:324-352. The hook sends a QueryCanEnter radio message to the destination building from inside SetDestination for every non-missile unit; the develop code does not null-check pDest before pDest->WhatAmI() in the else-if, so a port must (or confirm from disassembly that Destination is non-null and a building-typed path at 0x4D962B). Not disassembled: side effects of the radio query and which orders (capture, infiltrate, C4, garrison, attack approach) get a non-positive answer and so change approach point. Needs in-game testing before shipping. No hook from Ares, shipped Phobos or the spawner lies in 0x4D95xx-0x4D96xx.

### vanilla-04-07: Jumpjet vehicles cannot stop correctly after going berserk

- **Verdict:** consider (low relevance). Needs a jumpjet vehicle hit by Chaos Drone gas, which normally only reaches landed Nighthawks or deployed Siege Choppers.
- **Bug:** A jumpjet vehicle that was berserk (put into Hunt) does not settle properly when the effect ends. The fix makes UnitClass::ReadyToNextMission skip one check while the current mission is Hunt. In unmodded YR berserk comes only from Chaos Drone gas at ground level, and the jumpjet vehicles are airborne almost all the time, so it is rarely reachable.
- **Phobos hooks:** `0x74431F UnitClass_ReadyToNextMission_HuntCheck (hook, 6) - returns 0x744329 when GetCurrentMission() == Mission::Hunt`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Hooks.BugFixes.cpp:2927. The hook is not restricted to jumpjets: it changes ReadyToNextMission for every UnitClass in Mission::Hunt (AI hunt scripts, berserk ground vehicles), so the simulation side effect is wider than the changelog line suggests. 0x74431F-0x744329 was not disassembled, so which check is skipped is unknown. Nearest hook is Ares 0x744216 UnitClass_UnmarkOccupationBits, no overlap.

### vanilla-05-05: Effects targeting a unit not cleared on owner change

- **Verdict:** consider (medium relevance). Mind control, engineers, chrono legionnaires and carriers are all core unmodded YR units, so the stale-target case is reachable in normal play.
- **Bug:** When the game clears references to an object (the changelog ties this to a unit changing owner, e.g. mind control or capture), the vanilla routine leaves some behind: temporal (chrono legionnaire) weapons locked on it, spawn managers (carrier/destroyer aircraft) targeting it, and LastTarget/LastDestination. In a match, a chrono legionnaire keeps erasing, or spawned aircraft keep attacking, a unit that has just changed sides.
- **Phobos hooks:** `0x70D4A0 AbstractClass_ClearTargetToMe_ClearManagerTarget (hook, 5)`; `0x70D4FD AbstractClass_ClearTargetToMe_ClearLastTarget (hook, 6)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained); needs TemporalClass::Array / LetGo, SpawnManagerClass::Array / ResetTarget, TechnoClass::LastTarget and FootClass::LastDestination from YRpp
- **Nearby hooks:** none found in Phobos 0.4.0.2, Ares 3.0p1 or the spawner branch (no 0x70D4xx or 0x70D5xx hooks in any table)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** The routine at 0x70D4A0 is not owner-change-only. Scanning gamemd.exe for direct calls to it finds 12 call sites: 0x70167C (inside TechnoClass owner change, between the 0x7015C9/0x7015EB ChangeOwnership hooks), 0x44205A (building destruction, after 0x441F12 BuildingClass_Destroy hooks), 0x7193C7 (TeleportLocomotion warp-out, before 0x7193F6), 0x4896BA plus 0x48A044/0x48A1C8/0x48A265/0x48A2BF/0x48A319 (DamageArea), 0x4FD018, 0x5814D4 and 0x581BE6 (not identified). The entry hook therefore also releases temporal locks and resets spawner targets when the object is a destroyed building or a unit that chrono-teleports, and it runs its two array scans on every DamageArea call. Develop separately removes the 0x4896BA call with DEFINE_JUMP(LJMP, 0x4896B2, 0x4896BF) at src/Misc/Hooks.BugFixes.cpp:2871, which is not in 0.4.0.2; a port should decide whether to take that too. Because owner change goes through this routine, capturing or mind-controlling something being erased cancels the erasure regardless of whether the new owner is still an enemy of the legionnaire. Phobos deliberately leaves airstrike targets alone (commented out). Worth a two-player test before importing. YRpp submodule folders are empty in both snapshots, so the availability of LetGo and ResetTarget in the spawner's YRpp was not checked.

### vanilla-05-09: Naval ships sink even when destroyed in the air

- **Verdict:** consider (low relevance). Needs a sinkable unit killed while lifted off the water, which is uncommon, and the visible difference is the death sequence of a unit that is dying anyway.
- **Bug:** A ship that is destroyed while held above the water still plays the sinking death instead of exploding. Shipped 0.4.0.2 already forces the explode path when the ship is on a bridge; develop adds the in-air case (hover-locomotor units being held by a locomotor weapon, or any other unit with height above zero).
- **Phobos hooks:** `0x737E2A UnitClass_ReceiveDamage_Sinkable_BridgeOrHeight (hook, 6)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained); uses locomotion_cast<HoverLocomotionClass*>, IsAttackedByLocomotor and GetHeight() from YRpp
- **Nearby hooks:** Phobos 0.4.0.2: 0x737E2A UnitClass_ReceiveDamage_Sinkable_Bridge (6) - same address; it is the older bridge-only version of this hook
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Verified: develop src/Misc/Hooks.BugFixes.cpp:2215; 0.4.0.2 src/Misc/Hooks.BugFixes.cpp:1954 has only 'return pThis->OnBridge ? Explode : 0' and the shipped table lists it at line 969. Only the height/held-in-air condition is new. A spawner hook at the same address would chain with the shipped Phobos hook: both return 0x737E63 for the cases they handle and 0 otherwise, so they should be compatible, but hook order with Phobos needs a test. The earlier record's example of a Magnetron lifting a ship is plausible (MagneticBeam is in the CnCNet rules) but I did not confirm that it can target naval units. A sinking unit lingers as an object while an exploding one is removed at once, hence the simulation change.

### vanilla-05-11: Units go to farthest spot when target is inside MinimumRange

- **Verdict:** consider (medium relevance). The cncnet.pack rulesmd.ini gives mobile units' weapons a MinimumRange: V3Launcher 5, DredLauncher 8, MagneticBeam 3, HowitzerGun 2, so the behaviour is reachable in ordinary matches.
- **Bug:** When a unit's target is closer than its weapon's MinimumRange, the approach-target search starts from maximum range and works inward, so the unit drives out to the far edge of its range before firing. The fix starts the search one cell out and works outward so the unit backs off only as far as needed. It applies only when the target is not a mobile unit, so in a match it affects V3 launchers, Dreadnoughts and Magnetrons ordered to attack a building or force-fire ground that is too close.
- **Phobos hooks:** `0x4D5FBD FootClass_ApproachTarget_BeforeSearching (hook, 0xA)`; `0x4D6874 FootClass_ApproachTarget_NextRadius (hook, 0xC)`
- **Phobos files:** `src/Ext/Techno/Hooks.WeaponRange.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained); two static variables shared between the hooks
- **Nearby hooks:** none at 0x4D5FBD or 0x4D6874 in Phobos 0.4.0.2, Ares 3.0p1 or the spawner branch; spawner branch: 0x4D63D0 FootClass_ApproachTarget_CandidateZoneBridge (6) and 0x4D669E FootClass_ApproachTarget_NeighbourZoneBridge (6) - same function, inside the search loop between the two new hooks, no byte overlap
- **In spawner already:** no (Bugfixes.ApproachTargetBridge.cpp hooks the same function for a different fix)
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Verified at src/Ext/Techno/Hooks.WeaponRange.cpp:279 and :320; neither address is in the 0.4.0.2 source or any hook table. The new path only triggers when the unit is not in range, the target is not a FootClass (so buildings and cells only), and the weapon's Range is not -512. It changes where units reposition, which competitive players may notice. The first hook re-implements the overwritten instructions (loads MovementZone into ESI, redoes the searchRange <= 204 check) and rewrites the loop step at 0x4D6874, so it must be tested together with the spawner's existing bridge hooks in the same loop.

### vanilla-05-12: Trigger-created units promoted despite Trainable=false

- **Verdict:** consider (low relevance). Needs a scripted map (co-op or mission-style) that spawns veteran teams with untrainable units; standard skirmish-style multiplayer maps do not.
- **Bug:** Units created as team members by map trigger actions receive the team's veterancy even if their type has Trainable=no. The fix skips the veterancy assignment for untrainable types. It only shows on maps whose triggers spawn veteran teams containing untrainable units (dogs, engineers, harvesters and similar).
- **Phobos hooks:** `0x65DE82 TeamTypeClass_CreateTeamMembers_Veterancy (hook, 6)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained)
- **Nearby hooks:** none found in Phobos 0.4.0.2, Ares 3.0p1 or the spawner branch (no 0x65DExx hooks in any table)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Verified at src/Misc/Hooks.BugFixes.cpp:3273; absent from 0.4.0.2. Vanilla bytes at 0x65DE82 read the team type's veteran level and switch on it, and the skip target 0x65DEC0 lands just past the three veterancy calls, so the one-line hook is safe to copy. The CnCNet rules have 82 Trainable=no entries, so the affected unit types exist, but the trigger path is rare in competitive play.

### vanilla-06-02: Rockets ignore destination altitude while climbing

- **Verdict:** consider (medium relevance). V3 launchers and Dreadnoughts are standard units and maps with cliffs are common, but the effect is limited to uphill shots.
- **Bug:** RocketLocomotionClass decides it is high enough to cruise from the rocket's height above the ground beneath it only. A V3 or Dreadnought missile fired from low ground at a target on a cliff can level off too low. The fix uses the smaller of height above own ground and height above the destination, less bridge height if the destination cell has a bridge.
- **Phobos hooks:** `0x66295A RocketLocomotionClass_Process_IsHighEnoughForCruise (hook, 8; returns origin+8)`
- **Phobos files:** `src/Ext/Aircraft/Hooks.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained); needs YRpp RocketLocomotionClass::MovingDestination, locomotion_cast and CellClass::BridgeHeight
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Confirmed in gamemd.exe: 0x66295A is 8B 01 / FF 90 C8 01 00 00 (8 bytes), followed by cmp eax,[edi+1C]. ECX is the linked aircraft, ESI the ILocomotion. No hook within 8 bytes; the Ares CustomMissile hooks in the same function are at 0x6622E0, 0x66238A, 0x662512, 0x6627E5 and 0x662D85. MovingDestination, locomotion_cast and CellClass::BridgeHeight all exist in the YRpp of the local clone at C:/Users/RAZER/Desktop/EJ Spawner Stuff/yrpp-spawner/YRpp (that clone is on another branch; the snapshot's YRpp folder is empty). It changes rocket flight paths, so all players need the same build.

### vanilla-06-03: Object removed from LogicClass during Update skips next object

- **Verdict:** consider (medium relevance). Occurs in every game but the visible effect is a single skipped frame for one object, so players will not notice it.
- **Bug:** LogicClass::AI walks its object array by index. When an object at or before the current index is removed during an Update call, the array shifts down and the following object misses its update for that frame. This happens in any match (units dying, entering transports, limboing), so some object loses one logic frame each time.
- **Phobos hooks:** `0x55B5FF LogicClass_AI_UpdateObjects (hook, 5; replaces the loop, returns 0x55B61B)`; `0x55BB09 LogicClass_RemoveObject_FixIndex (hook, 6)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained); one static index variable shared by the two hooks
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Confirmed in gamemd.exe: the loop at 0x55B5FF-0x55B61A keeps the index in ESI and calls vtable+0x5C (Update); RemoveObject at 0x55BB09 decrements Count and shifts the array. No hook within 8 bytes of either address. Same function, not overlapping: 0x55B4E1 is hooked by both shipped Phobos (LogicClass_Update_BeforeAll) and the spawner (LogicClass_Update_RepairFPState), and the spawner has 0x55B68D LogicClass_AI_ExitCompletedProducts. The change is deterministic but alters update timing in every game, so replays recorded on earlier builds would diverge. When Phobos 0.5 ships with the same two hooks, only one loop hook runs and the other DLL's index stays -1, so the pair is harmless together.

### vanilla-06-08: IsLocomotor warhead can affect vehicles inside a Tank Bunker

- **Verdict:** consider (low relevance). A Yuri Magnetron attacking a tank in a Soviet Tank Bunker is possible in unmodded multiplayer, but the game already blocks the takeover in the normal case; the fix covers only the case where the game's own lookup fails.
- **Bug:** A locomotor warhead (the Magnetron beam) can take over the locomotor of a vehicle that is linked to a Tank Bunker. The game already has a check for this at detonation, but it relies on a building looked up from the target; Phobos adds a direct test of the unit's bunker link, and also makes firing an IsLocomotor weapon at a bunkered unit illegal.
- **Phobos hooks:** `0x46954C BulletClass_Logics_IsLocomotor_Bunker (hook, 6; jumps to 0x4695E6, which sets the game's own 'do not imbue' flag)`; `0x6FC3AE TechnoClass_CanFire_TankInBunker_LocomotorWarhead (hook, 6; returns 0x6FC86A)`
- **Phobos files:** `src/Ext/Bullet/Hooks.DetonateLogics.cpp`, `src/Ext/Techno/Hooks.Firing.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained)
- **Nearby hooks:** Phobos.dll 0.4.0.2: 0x6FC3A1 TechnoClass_CanFire_InBunkerRangeCheck (size 5, ends 8 bytes before 0x6FC3AE; no byte overlap, but it always returns 0x6FC3C5 or 0x6FC86A, so code at 0x6FC3AE is never reached while Phobos is loaded)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Corrections to the earlier record. (1) The 0x6FC3AE hook is about the TARGET being bunkered, not the firer: at this point EBP is the target techno (Phobos's 0x6FC339 hook reads pTargetTechno from EBP), and the game code at 0x6FC393-0x6FC3C4 tests the target's BunkerLinkedItem (+0x2E4), WhatAmI == Unit and weapon range against a constant before returning illegal. The Magnetron's Bunkerable=no is therefore irrelevant. (2) That hook is still dead while Phobos is loaded, in 0.4.0.2 and in develop, because the Phobos hook at 0x6FC3A1 never returns 0. A port wanting the CanFire half would have to hook earlier, for example the 6-byte mov at 0x6FC397, which no DLL hooks. (3) The game already protects bunkered units at detonation: 0x469552-0x4695EA fetches a building from the target, tests a bool at type+0x16BD and compares it with the building on the target's cell, then sets the byte at [esp+0x33]; 0x469610 skips the locomotor takeover when that byte is set. Phobos's hook simply jumps to the instruction that sets it. I could not confirm without a disassembler that the fetched building is the radio contact or that +0x16BD is Bunker, so when the game's check fails is unknown. At 0x46954C the original instruction is mov edi,[esi+0x10C]; ECX still holds the target only because UnitClass::WhatAmI does not clobber it. No hook within 8 bytes of 0x46954C (nearest is Ares 0x469467). Only 0x46954C is worth porting, as cheap hardening; test first whether a Magnetron can lift a bunkered tank in the current build.

### vanilla-06-12: Retaliation flips between attackers of equal threat

- **Verdict:** consider (medium relevance). Groups of identical tanks fighting each other are common, but the flip needs two attackers with exactly equal threat values; how often that holds once units take damage was not measured.
- **Bug:** TechnoClass::CanRetaliate lets a unit that already has a target switch to a new attacker unless that attacker's threat value is strictly lower than the current target's. When attackers have exactly the same threat value the unit changes target each time it is hit. The fix makes equal threat count as no switch, matching the auto-target code.
- **Phobos hooks:** `0x708A81 TechnoClass_CanRetaliate_CheckThreat (hook, 5; returns 0x708B17 or 0x708AAA)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained); uses TechnoClass::ThreatCoeffients from YRpp
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Confirmed in gamemd.exe: 0x708A81 is push offset 0xB0EA90 (5 bytes); the two ThreatCoeffients calls, fcomp, test ah,1 and jnz 0x708B17 follow, ending at 0x708AAA. ESI is the unit, EBP the attacker; the game only reaches this when the unit has a Target that is an object. No hook within 8 bytes. Same function, further on and not overlapping: Phobos 0.4.0.2 0x708AEB TechnoClass_ReplaceArmorWithShields and 0x708B0B TechnoClass_AllowedToRetaliate_Nonprovocative, Ares 0x708AF7 TechnoClass_ShouldRetaliate_Verses; the 0x708AAA return runs into them as the original code does. I lowered relevance from high to medium: the threat value is a floating-point sum of effectiveness, strength and distance terms (rulesmd.ini lines 504-508), so exact ties between two different attackers are likely only for identical units in the same state, and a tie ends once one of them is damaged. The equal case also covers the attacker already being the current target. It changes combat behaviour that experienced players are used to, so it stays the user's call.

### vanilla-07-06: Jumpjet Move mission never ends after arriving

- **Verdict:** consider (medium relevance). Jumpjet units are common in unmodded MP; staying in Move after arrival affects idle behaviour (target acquisition, turret facing). Shipped Phobos 0.4.0.2 already works around the visible turret-facing symptom at 0x736BA3 (UnitClass_UpdateRotation_TurretFacing_Jumpjet).
- **Bug:** FootClass::Mission_Move only ends the move when Destination is null and the locomotor is not Is_Moving; a hovering jumpjet (Rocketeer, Kirov, Nighthawk, Siege Chopper, Floating Disc) keeps both set, so it stays in Mission::Move after reaching its destination instead of entering idle mode. The fix treats a jumpjet within one cell of its destination as arrived and uses Is_Moving_Now instead of Is_Moving.
- **Phobos hooks:** `0x4D4203 FootClass_MissionMove_EndCheckFix1 (hook, 6)`; `0x4D4221 FootClass_MissionMove_EndCheckFix2 (hook, 6)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp:3415-3429`, `src/Ext/Unit/Hooks.Jumpjet.cpp:137-151 (0x736BA3 workaround whose comment describes the bug)`
- **INI gate:** always on
- **Depends on:** none (self-contained; locomotion_cast<JumpjetLocomotionClass*>, FootClass::Destination, DistanceFrom, ILocomotion::Is_Moving_Now, all in YRpp)
- **Nearby hooks:** none at or near 0x4D4203 / 0x4D4221 in Ares 3.0p1, Phobos 0.4.0.2 or spawner branch
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Byte check: 0x4D4203 is mov eax,[esi+5A4] (6 bytes) followed by test eax,eax at 0x4D4209; 0x4D4221..0x4D422D is the Is_Moving virtual call (vtbl+0x10). EndCheckFix2 applies to every FootClass in Mission_Move, not only jumpjets, so it changes mission-end timing for all units; needs a two-player sync test. Develop has a second, unrelated hook at the same address (0x4D4203 FootClass_Mission_Move_DisallowMoving, src/Ext/Foot/Hooks.DisallowMoving.cpp:215) that is not part of this fix and not in 0.4.0.2. The DEFINE_JUMP 0x51CBE5 -> 0x51CC1F that follows these hooks belongs to a different changelog entry and must not be bundled here.

### vanilla-07-08: Damaged MCV/ConYard can lose 1 HP on deploy/undeploy

- **Verdict:** consider (low relevance). MCV deploy/undeploy happens in every match, but the effect is at most 1 HP per cycle out of 1000-2000 and only for some health values: every DeploysInto/UndeploysInto pair in both shipped rules files has equal Strength on both sides (AMCV/GACNST, SMCV/NACNST, PCV/YACNST 1000; SMIN/YAREFN 2000), so the loss comes purely from x87 rounding.
- **Bug:** The deploy (unit -> building, 0x73992B) and sell/undeploy (building -> unit, 0x44A010) paths transfer health as percentage * Strength and truncate the result, and ObjectClass::SetHealthPercentage truncates the same way, so a damaged MCV, construction yard or Slave Miner can come out 1 HP lower after a deploy or pack-up when the floating-point product lands just under the integer. The fix rounds to nearest (minimum 1) and routes both transfers through the corrected function.
- **Phobos hooks:** `0x5F5C80 ObjectClass_SetHealthPercentage_Round (hook, 0xA)`; `0x44A010 BuildingClass_Mission_Selling_SetUnitHealthPercentage (hook, 0xA)`; `0x73992B UnitClass_TryToDeploy_SetBuildingHealthPercentage (hook, 7)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp:3434-3470 (#pragma region SetHealthPercentageFix)`
- **INI gate:** always on
- **Depends on:** none (self-contained; Game::F2I, ObjectClass::SetHealthPercentage/GetHealthPercentage, EstimatedHealth, all in YRpp)
- **Nearby hooks:** none at 0x5F5C80, 0x44A010 or 0x73992B themselves; Ares: 0x44A03C BuildingClass_Mi_Selling_Transfer (6) - the address the 0x44A010 hook returns to (not overlapping; still runs); Phobos 0.4.0.2: 0x44A03C BuildingClass_Mi_Selling_Transfer (6) - same return address; Ares: 0x739956 UnitClass_Deploy_Transfer (6) - return address of the 0x73992B hook (not overlapping); Phobos 0.4.0.2: 0x739956 UnitClass_Deploy_Transfer (6) - same return address; Phobos 0.4.0.2: 0x739920 UnitClass_TryToDeploy_DisableRegroupAtNewConYard (6) - bytes 0x739920-0x739925, not overlapping; its skip path returns to 0x73992B, i.e. straight onto the new hook, which is compatible; nearby, not overlapping: Ares: 0x449FF8 BuildingClass_Mi_Selling_PutMcv (7)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Byte check: 0x5F5C80 fld/fcomp (10 bytes), vanilla body multiplies Strength by the percentage, calls the truncating float-to-int and clamps to 1; 0x44A010 and 0x739932 do the same inline, then store Health and EstimatedHealth before 0x44A03C / 0x739956. With plain double arithmetic h/1000*1000 truncates back to h for every h, so whether the loss shows up depends on the FPU precision mode the game runs in; this was not reproduced here. 0x5F5C80 replaces SetHealthPercentage for every caller (returns 0x5F5CBA), so rounding changes wherever the engine sets health by percentage. Sell-path stack offset: STACK_OFFSET(0xD0,-0xAC).

### vanilla-07-09: Units must finish current movement before accepting next mission

- **Verdict:** consider (medium relevance). Affects order responsiveness of Rocketeers, Kirovs, Nighthawks, discs and hover units in unmodded MP, but the hook is not limited to them: it changes mission hand-over for every infantry and vehicle.
- **Bug:** InfantryClass/UnitClass::ReadyToNextMission refuses a newly queued mission while the locomotor reports Is_Moving_Now, which for jumpjets and hover units delays or blocks reacting to new orders. The fix drops that check except when the queued mission is Unload or the current mission is Enter, Capture, Eaten or Sabotage.
- **Phobos hooks:** `0x7442D6 FootClass_ReadyToNextMission_MovingCheck (hook, 6; Unit)`; `0x521BA7 FootClass_ReadyToNextMission_MovingCheck (hook_again, 6; Infantry)`; `0x7442AB UnitClass_ReadyToNextMission_FallingDown (hook, 6; companion safety check)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp:3472-3498`, `src/Ext/Rules/Body.cpp:657`, `src/Ext/Rules/Body.h:549, 1072 (flag, default false)`
- **INI gate:** [General] ReadyToNextMission.MovingCheck in rulesmd.ini, default false (false = fix active; true restores vanilla). Not set anywhere in the CnCNet package.
- **Depends on:** Only RulesExt::ReadyToNextMission_MovingCheck (one bool); otherwise self-contained (ILocomotion::Is_Moving_Now, FootClass::QueuedMission/CurrentMission, IsFallingDown)
- **Nearby hooks:** none at or near 0x7442D6 / 0x521BA7 / 0x7442AB in Ares 3.0p1, Phobos 0.4.0.2 or spawner branch; same function, not overlapping: Ares: 0x744216 UnitClass_UnmarkOccupationBits (6)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Docs (Fixed-or-Improved-Logics.md:293) say 'techno controlled by human player' but the code has no owner check. Each hook returns Origin+0xF with AL set (0x7442E5 / 0x521BB6, both 'test al,al' in gamemd.exe). This is a broad change to unit control feel in competitive play; a port must hardcode the flag or expose it via spawner config, and be tested for cell-occupation side effects (the vanilla check exists so units do not start a mission between cells). Related develop hook 0x74431F UnitClass_ReadyToNextMission_HuntCheck (Hooks.BugFixes.cpp:2927) belongs to a different changelog entry.

### vanilla-07-10: Paradropped units die on landing if bridge below was destroyed

- **Verdict:** consider (low relevance). Possible in unmodded MP (American / tech-airport paradrop over a bridge that is destroyed mid-descent) but a rare coincidence.
- **Bug:** A unit descending by parachute over a bridge cell is killed when it touches down if the bridge was destroyed during the descent: the landing code at 0x5F4021 kills any falling object flagged IsABomb, the same flag given to things that fall with a bridge. Phobos marks paradropped technos and lets them land normally (they still die if the landing cell is impassable for them, e.g. water).
- **Phobos hooks:** `0x5F4021 ObjectClass_Update_FallingDown_ToDead (hook, 6)`; `0x7EB140 FootClass_Paradrop (DEFINE_FUNCTION_JUMP VTABLE, InfantryClass; sets the OnParachuted flag)`; `0x7F5D58 FootClass_Paradrop (DEFINE_FUNCTION_JUMP VTABLE, UnitClass)`
- **Phobos files:** `src/Ext/Techno/Hooks.cpp:1020-1136 (0x5F4021)`, `src/Ext/Techno/Hooks.cpp:1899-1925 (FootClass_Paradrop)`, `src/Ext/Techno/Body.h:80 (OnParachuted)`, `src/Ext/Foot/Body.cpp:770-785`
- **INI gate:** always on (the same hook also carries FallingDownDamage / HoverDrownable / ParadropMission options; FallingDownDamage defaults to 1.0 = vanilla death)
- **Depends on:** TechnoExt::OnParachuted flag (set in FootClass_Paradrop, Ext/Foot/Body.cpp:784, Ext/TechnoType/Body.cpp:705, Ext/Bullet/Hooks.DetonateLogics.cpp:610), TechnoExt::HoverShutdown, TechnoTypeExt/RulesExt FallingDownDamage*, ParadropMission/AIParadropMission. The 0x5F4021 hook is a full rewrite of the landing branch shared by several Phobos features.
- **Nearby hooks:** none at 0x5F4021 or the two vtable slots in Ares 3.0p1, Phobos 0.4.0.2 (hooks and patch list) or spawner branch; same function, not overlapping: Ares: 0x5F3FB2 ObjectClass_Update_MaxFallRate (6)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** M.
- **Notes:** gamemd.exe at 0x5F4021: mov al,[esi+8F] (IsABomb); if set and Health > 0 the object takes its full health as C4Warhead damage. The changelog entry is not tied to one named hook; the OnParachuted handling inside ObjectClass_Update_FallingDown_ToDead is what implements it (identified by reading; shallow clone has no history). A spawner port needs its own per-object 'is parachuting' marker (no TechnoExt in the spawner) or a narrower check, and should not copy the fall-damage customisation. Phobos itself calls the flag a temporary patch (Body.h:80).

### vanilla-08-05: Non-teleporting miners stay idle after ore regrows

- **Verdict:** consider (medium relevance). Affects every Soviet economy (and any War Miner) once ore runs low, but it changes long-standing harvester behaviour that competitive players manage manually, so it is a balance-relevant change rather than a pure fix.
- **Bug:** When the ore field is exhausted, War Miners and other non-Teleporter harvesters drop out of the Harvest mission and sit idle; only Teleporter=yes miners (Chrono Miner) are re-checked in UnitClass::Mission_Guard and go back to work when ore regrows. In a match this is the familiar case of War Miners parked at the refinery that must be re-ordered by hand after ore regrows.
- **Phobos hooks:** `0x740943 -> 0x740957 (DEFINE_JUMP LJMP) - skips the Teleporter check in UnitClass::Mission_Guard`; `0x73EEA6 UnitClass_MissionHarvest_AllOreGathered (hook, 6) - keeps the miner in Harvest: moves it off the refinery cell and retries in 15 frames, otherwise resets MissionStatus and retries in 100 frames; returns 0x73EFA4`
- **INI gate:** always on
- **Depends on:** none (self-contained; MapClass, UnitClass::NearbyLocation, SetDestination from YRpp)
- **Nearby hooks:** Ares 3.0p1: 0x73EE40 UnitClass_Mi_Harvest_TooFarDistance2 (same function, 0x66 bytes earlier, no overlap); Phobos 0.4.0.2: 0x73ED66 UnitClass_Mission_Harvest_PathfindingFix (same function, no overlap); Ares 3.0p1: 0x74081F UnitClass_Mi_Guard_KickFrameDelay (same function as the 0x740943 jump, no overlap); spawner branch: 0x73EB4F / 0x73EB84 / 0x73ECD0 ChronoHarvDetour hooks (same function, no overlap)
- **In spawner already:** no (src/Misc/ChronoHarvDetour.cpp hooks the same function at 0x73EB4F, 0x73EB84, 0x73ECD0 for a different purpose)
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Game bytes at 0x740943 confirm the patched code reads TechnoTypeClass+0xCD4 (Teleporter) and bails if false (jz at 0x740951, next instruction 0x740957). Phobos develop also has a hook inside the jumped-over range (0x740949 UnitClass_Mission_Guard_SubterraneanHarvester), not present in 0.4.0.2 and not needed. Interaction with the spawner's ChronoHarvDetour hooks and Ares's harvest scan hooks should be tested (idle miners now re-scan every 100 frames).

### vanilla-08-07: Infantry EnterIdleMode re-queues Attack/Capture/Sabotage on stale target

- **Verdict:** consider (low relevance). Applies to all infantry in unmodded play, but the concrete in-match effect is undocumented; it alters mission flow for every infantry unit that goes idle with a target.
- **Bug:** In InfantryClass::EnterIdleMode, if the infantry still has a Target, vanilla queues Mission::Attack again (or keeps Sabotage/Capture if that is the current mission) instead of going through normal idle handling. Phobos skips that block; the changelog does not say what a player sees, and the visible symptom could not be established from code alone.
- **Phobos hooks:** `0x51CBE5 -> 0x51CC1F (DEFINE_JUMP LJMP) - skips the Target != null mission re-queue block`
- **INI gate:** always on
- **Depends on:** none (5-byte jump patch)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Decoded from game bytes: mov eax,[esi+2B4h]; test; jz 0x51CC1F; edi=1 (Attack); if current mission == 0x11 (Sabotage) keep it; if == 8 (Capture) keep it; then jump to the queue-mission tail. Needs in-game testing of engineer capture, C4/Tanya and attack orders before shipping, since those paths ran through the removed block. The spawner's Bugfixes.PlanningMode.cpp calls EnterIdleMode, so that path would be affected too.

### vanilla-08-08: BalloonHover units use ground passability for move destinations

- **Verdict:** consider (medium relevance). Kirovs and Rocketeers are core units, but Phobos itself ships this off by default because it changes how air-unit move orders resolve.
- **Bug:** Units with BalloonHover=yes (Kirov, Rocketeer, Floating Disc and the CnCNet rules additions) have move destinations recalculated and group-move cells distributed as if they were ground units, and IsCellOccupied/ApproachTarget checks consider ground obstacles. In a match, Kirovs or Rocketeers ordered over buildings, cliffs or blocked ground are redirected or spread out by terrain they fly over.
- **Phobos hooks:** `0x64D592 Game_PreProcessMegaMissionList_CheckForTargetCrdRecal1 (hook, 6)`; `0x64D575 Game_PreProcessMegaMissionList_CheckForTargetCrdRecal2 (hook, 6)`; `0x64D5C5 Game_PreProcessMegaMissionList_CheckForTargetCrdRecal3 (hook, 6)`; `0x51BFA2 InfantryClass_IsCellOccupied_Start (hook, 6)`; `0x73F0A7 UnitClass_IsCellOccupied_Start (hook, 9)`; `0x4D62C0 FootClass_ApproachTarget_CheckArcCell (hook, 6)`
- **INI gate:** [General] BalloonHoverPathingFix=false (rulesmd.ini), default off; when off, Phobos::ApplyOptimizations restores the original bytes at all six addresses. Not set anywhere in the CnCNet package, so a port must enable it unconditionally or via spawner config.
- **Depends on:** RulesExt flag and Phobos::Optimizations un-patching only; the hook bodies are self-contained (TechnoTypeClass::BalloonHover, IsInAir).
- **Nearby hooks:** spawner branch: 0x4D63D0 FootClass_ApproachTarget_CandidateZoneBridge (6) - inside the range 0x4D62C0..0x4D6425 that the ApproachTarget hook jumps over for airborne BalloonHover units; no byte overlap, but the spawner's bridge fix is bypassed for those units; Ares 3.0p1: 0x51C325 InfantryClass_IsCellOccupied_C4Ability, 0x51C4C8 InfantryClass_IsCellOccupied (same function, after the early MoveOK return; bypassed for airborne BalloonHover infantry); Ares 3.0p1: 0x73F606 UnitClass_IsCellOccupied_Tunnel, 0x73F7B0 UnitClass_IsCellOccupied, 0x73F7DD UnitClass_IsCellOccupied_Bib (same function, bypassed for airborne BalloonHover units)
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** M.
- **Notes:** Six hooks across four functions, including the networked mega-mission pre-processing; all players need the same build. No hooks at the same or overlapping bytes in Ares 3.0p1, shipped Phobos 0.4.0.2 or the spawner branch; the entries under hook_conflicts are same-function hooks that the early returns skip.

### vanilla-08-12: Area Guard units re-acquire targets slowly after a kill

- **Verdict:** consider (medium relevance). Guard mode is used constantly in competitive play; this makes guarding units respond faster, which is a real combat-timing change for everyone.
- **Bug:** When a unit's target expires, units on the Area Guard mission wait out the mission's long update timer before looking for a new target, much longer than in other missions. In a match, units put in guard mode pause noticeably between kills compared with units that are idle-guarding or attack-moving.
- **Phobos hooks:** `0x707A2E TechnoClass_PointerExpired_TargetExpired (hook, 5) - if current mission is Area_Guard, UpdateTimer has more than 10 frames left and ScenarioInit is 0, restart UpdateTimer with TargetingTimer's remaining time`
- **INI gate:** always on
- **Depends on:** none (self-contained; MissionClass::UpdateTimer, TechnoClass::TargetingTimer, Unsorted::ScenarioInit from YRpp)
- **Nearby hooks:** Ares 3.0p1: 0x707A47 TechnoClass_PointerGotInvalid_LastTarget (10) - same function, 0x19 bytes later, no byte overlap
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Game bytes at 0x707A2E are mov eax,[esi]; push ebx; mov ecx,esi (5 bytes, clean instruction boundary). Single small hook, but it shifts unit responsiveness, so it is a balance decision as much as a fix.

### vanilla-09-04: Low-altitude aircraft take double area damage

- **Verdict:** consider (medium relevance). Happens in ordinary unmodded matches whenever splash damage hits air units that are taking off or landing; it halves that damage, which is a balance change against long-standing behaviour.
- **Bug:** MapClass::DamageArea first damages flying objects found through the AircraftTracker and then walks the objects in the affected cells. An air unit at low altitude (taking off or landing: Harriers/Black Eagles at an airfield, Rocketeers, Nighthawks, Kirovs lifting off or settling) is found by both passes and receives the same explosion's damage twice. The fix skips, in the cell pass, any techno that is registered in the AircraftTracker once the air pass has run.
- **Phobos hooks:** `0x489286 MapClass_DamageArea_BeforeAll (hook, 6) - clears flag`; `0x4893C3 MapClass_DamageArea_DamageAir (hook, 6) - sets flag when the AircraftTracker pass runs`; `0x489710 MapClass_DamageArea_LowAirFix (hook, 7) - skips object, jumps to 0x4899B3`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp:2352-2373 and 2484-2499 (region DamageAreaItemsFix)`, `docs/Fixed-or-Improved-Logics.md:313`
- **INI gate:** always on
- **Depends on:** none (self-contained): one static bool plus TechnoClass::GetLastFlightMapCoords() != CellStruct::Empty as the 'is in AircraftTracker' test. In develop the flag lives in the DamageAreaTemp namespace shared with the bridge DamageItemsFix hooks, but it is independent of them.
- **Nearby hooks:** Phobos 0.4.0.2: 0x489286 MapClass_DamageArea (6) - same address, stacks; Ares 3.0p1: 0x4893BA DamageArea_DamageAir (9) - covers 0x4893BA-0x4893C2, ends exactly where the 0x4893C3 hook starts (no byte overlap; the flag is only set if Ares returns to 0x4893C3); Phobos 0.4.0.2: 0x4899B3 DamageArea_DamageItemsFix2 (5) is at the jump target of the LowAirFix skip (intended: continues to next object); Phobos 0.4.0.2: 0x4896BF DamageArea_DamageItemsFix1, 0x4896EC Explosion_Damage_DamageSelf are nearby in the same loop, no overlap with 0x489710
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Upstream PR referenced in source: Phobos-developers/Phobos pull 2146. Byte check of gamemd.exe confirmed: 0x4893BA is `cmp eax,[edi+8]; jge` (9 bytes, the Ares hook), 0x4893C3 is a 6-byte fld that starts the tracker pass, 0x489710 is the 7-byte WhatAmI call on the cell object (ESI). Develop also has a second hook at 0x489710 (MapClass_DamageArea_CheckHeight_2, src/Ext/WarheadType/Hooks.cpp:173) and its own 0x489286 MapClass_DamageArea - not needed. Decide deliberately: competitive players are used to the double damage (e.g. flak on landing aircraft), so this changes unit matchups even though it is clearly a bug.

### vanilla-10-01: IsLocomotor warhead ignores deploying units and moving jumpjets

- **Verdict:** consider (low relevance). Only Magnetron versus a Siege Chopper that is deploying/undeploying, or a jumpjet vehicle moving at ground level; rare, but possible with stock rules (CnCNet rulesmd.ini has [LocomotorBeam] IsLocomotor=yes and SCHP/SCHD IsSimpleDeployer=yes).
- **Bug:** A Magnetron-type warhead (IsLocomotor=yes) imbues its piggyback locomotor even when the target vehicle is mid deploy/undeploy (UnitClass Deploying/Undeploying, or IsSimpleDeployer in Mission::Unload) or is a JumpJet vehicle whose locomotor is currently moving, leaving the victim in a broken state. In unmodded YR the only IsLocomotor warhead is the Magnetron's [LocomotorBeam]; the realistic target is the Siege Chopper (SCHP/SCHD, the only IsSimpleDeployer vehicles) caught while deploying/undeploying or moving near the ground.
- **Phobos hooks:** `0x4696CE BulletClass_Detonate_ImbueLocomotor (hook, 6) - src/Ext/WarheadType/Hooks.cpp:25; returns 0x469AA4 to skip the imbue (the develop hook always returns 0x469AA4 because it re-does the ImbueLocomotor call itself)`
- **Phobos files:** `src/Ext/WarheadType/Hooks.cpp`
- **INI gate:** always on
- **Depends on:** Almost none. The develop hook wraps the ImbueLocomotor call with WarheadTypeExt::LocomotorWarhead (context for a separate Phobos jumpjet-on-warhead feature); a port only needs the two early-out checks and can return 0 otherwise. YRpp only.
- **In spawner already:** no
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Verified against gamemd.exe bytes: 0x4696CE is a 6-byte instruction (mov eax,[esi+128h]). No hook within 24 bytes in shipped Phobos 0.4.0.2, Ares 3.0p1 or the spawner branch. Ares hooks the callee at 0x7101CF FootClass_ImbueLocomotor (7) and shipped Phobos at 0x710352; neither overlaps. The exact vanilla symptom was not reproduced; the broken-state wording comes from the changelog.

### vanilla-10-08: Enslaved slaves respond to cheer events

- **Verdict:** consider (low relevance). Happens in any Yuri game when the player cheers, but the effect is small: slaves briefly play a cheer animation.
- **Bug:** InfantryClass::CanCheer does not check SlaveOwner, so Slave Miner slaves play the cheer sequence when their house cheers, although they are enslaved workers.
- **Phobos hooks:** `0x522BDF InfantryClass_CanCheer_SlaveOwner (hook, 6) - src/Ext/Infantry/Hooks.cpp:9; returns 0x522BF8 (cannot cheer) when SlaveOwner is set, otherwise restores EAX=SequenceAnim and continues at 0x522BE5`
- **Phobos files:** `src/Ext/Infantry/Hooks.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained)
- **In spawner already:** no (src/Misc/SilentCheer.cpp hooks 0x50C8F4 HouseClass_Cheer_RespectTauntSetting for the cheer sound only, a different function)
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Bytes confirmed: 0x522BDF = mov eax,[esi+6C4h] (6 bytes), 0x522BF8 = xor al,al; pop esi; ret. Marked changes-simulation because the infantry sequence is part of simulation state; whether the cheer measurably delays slave harvesting was not established.

### vanilla-10-09: ApproachTarget does not account for weapon MinimumRange

- **Verdict:** consider (medium relevance). Changes where artillery-type units reposition when a structure target is inside minimum range, which happens in normal matches.
- **Bug:** FootClass::ApproachTarget searches for a firing cell starting from the weapon's maximum range and working inwards, so a unit whose target is inside its MinimumRange drives to the farthest firing position instead of just outside minimum range. The develop code only changes the search when the unit is out of firing range and the target is not a mobile object (building, terrain, cell). In stock YR this affects V3 (MinimumRange=5), Dreadnought and Boomer (8) and Magnetron (3) ordered to attack a structure that is too close.
- **Phobos hooks:** `0x4D5FBD FootClass_ApproachTarget_BeforeSearching (hook, 0xA) - src/Ext/Techno/Hooks.WeaponRange.cpp:279; exits 0x4D6892 or 0x4D5FE0`; `0x4D6874 FootClass_ApproachTarget_NextRadius (hook, 0xC) - src/Ext/Techno/Hooks.WeaponRange.cpp:320; exits 0x4D5FE0 or 0x4D68E7`
- **Phobos files:** `src/Ext/Techno/Hooks.WeaponRange.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained): two static temporaries plus YRpp calls (GetWeapon, DistanceFrom, DistanceFrom3D).
- **In spawner already:** no (src/Misc/Bugfixes.ApproachTargetBridge.cpp hooks the same function at 0x4D63D0 and 0x4D669E for an unrelated bridge fix)
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** Byte boundaries confirmed in gamemd.exe (0x4D5FBD: fild + mov esi,[eax+5B4h] = 10 bytes; 0x4D6874: sub [esp+64h],100h + fild = 12 bytes; 0x4D5FE0 is the loop head). The changelog has two entries on this logic (this one and a later 'units go to the farthest location when target is closer than MinimumRange'); develop has one implementation, the two hooks above, which would be ported together. The spawner's two bridge hooks sit inside the search loop these hooks re-drive (no byte overlap), so the combination needs testing. Other hooks in the function (Ares 0x4D5782, shipped Phobos 0x4D580B) do not overlap. It alters unit movement, so it is a gameplay decision as well.

### vanilla-10-12: Miners resume harvesting after ore regenerates

- **Verdict:** consider (medium relevance). Stock rules have TiberiumGrows=yes and ore drills, so depleted fields regrow in ordinary matches and non-chrono miners stay idle; it changes economy behaviour for Soviet and Yuri players.
- **Bug:** When a field runs out, miners drop out of the Harvest mission and sit idle; only Teleporter=yes miners (Chrono Miner) on Guard near the refinery are sent back to work, so War Miners and Slave Miners stay idle after ore grows back until re-ordered. The fix keeps miners in the Harvest mission (they move next to the refinery and rescan periodically) and removes the Teleporter-only condition.
- **Phobos hooks:** `0x73EEA6 UnitClass_MissionHarvest_AllOreGathered (hook, 6) - src/Ext/Unit/Hooks.Harvester.cpp:282; returns 0x73EFA4 with mission delay 15 (moving next to the refinery) or 100 (MissionStatus reset to 0)`; `0x740943 -> 0x740957 (DEFINE_JUMP LJMP) skip Teleporter check in UnitClass::Mission_Guard - src/Ext/Unit/Hooks.Harvester.cpp:279; by its comment this is most likely the later 0.5 entry about non-Teleporter miners`
- **Phobos files:** `src/Ext/Unit/Hooks.Harvester.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained)
- **In spawner already:** no (src/Misc/ChronoHarvDetour.cpp hooks the same Mission_Harvest function at 0x73EB4F, 0x73EB84 and 0x73ECD0 for a different feature)
- **Sync:** changes-simulation. **Effort:** S.
- **Notes:** The changelog has two entries for this logic: this 0.4.0.3 one and a 0.5 one ('non-Teleporter miners would not return to work', docs/Whats-New.md:2470). With no history the split is inferred: the 0x73EEA6 hook matches this entry and the 0x740943 jump matches the 0.5 one; they would be ported together. Bytes confirmed in gamemd.exe: 0x740943-0x740956 is exactly the Type->Teleporter test and its jz; 0x73EEA6 is a 6-byte mov. Nearby, not overlapping: Ares 0x73EE40 UnitClass_Mi_Harvest_TooFarDistance2 (6); shipped Phobos 0x73ED66 UnitClass_Mission_Harvest_PathfindingFix (5) and 0x73EFD8 UnitClass_Mission_Hunt_DeploysInto (6). Develop's own 0x740949 hook (subterranean harvesters) lies inside the bytes the jump skips and is not needed. This is a balance-relevant change (idle miners restart on their own), so it is a gameplay decision, and it should be tested with the spawner's ChronoHarvDetour hooks.

### vanilla-02-05: Planning mode limits raised: 16 nodes and 128 units to 256

- **Verdict:** consider (low relevance). Waypoint mode with more than 16 nodes or more than 128 units is very rare in competitive play; nothing breaks without it.
- **Bug:** Vanilla planning (waypoint) mode refuses a 17th node on a route (MSG:NodeMaximum) and refuses a planning order for more than 128 units. Phobos raises both ceilings to 256. This is a limit raise rather than a bug fix; it only matters to players using waypoint mode with very long routes or huge groups.
- **Phobos hooks:** `0x6391A7 PlanningManager_CanAddPlanningNodes_MaxUnits (hook, 6)`; `0x6384DC TechnoClass_AddPlanningNode_MaxNodes (hook, 5)`; `0x6383B4 TechnoClass_AddPlanningNode_MaxNodesWarning (hook, 6)`
- **Phobos files:** `src/Ext/Event/Hooks.cpp`, `src/Ext/Techno/Hooks.Misc.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained, YRpp PlanningTokenClass), but the 256-unit order only actually executes with the OutList fix (vanilla-02-04, call site 0x6521C9); without it units beyond the 128-event queue are still dropped
- **In spawner already:** no (src/Misc/PlanningPreview.cpp hardcodes MaxRouteNodes = 16 and would have to be raised too)
- **Sync:** local-only. **Effort:** S.
- **Notes:** gamemd.exe bytes match the hooks: 0x6391A7 is 'cmp ebp, 80h' (6 bytes) and 0x6384DC is 'cmp eax, 10h; jnz 0x638477' (5 bytes). Both checks sit on the local planning UI path; the resulting orders travel as ordinary events, and the spawner's src/Misc/Bugfixes.PlanningMode.cpp comment states the simulation does not read the route lists. I did not prove from disassembly that node counts never enter a CRC, so treat local-only as likely rather than certain. The spawner's planning hooks (0x636CCC, 0x4C7225, 0x6521D5) do not overlap these addresses. Only worth doing together with vanilla-02-04.

### vanilla-09-12: Lag from repeated radiation-site light updates

- **Verdict:** consider (medium relevance). Desolator-heavy and nuke-heavy unmodded matches do stack rad sites quickly; the stutter is real, though the spawner branch already attacks the redraw cost.
- **Bug:** Each time radiation is added to an existing rad site (several Desolators deploying, repeated rad weapons, nukes) the site's light source is re-levelled immediately, and every relight recomputes the lit cells and forces a redraw, causing heavy stutter when many sites stack up quickly. Develop only marks the site's light dirty and applies the change once on the site's next level-delay tick. In the shipped setup the radiation code that does the immediate update is Phobos 0.4.0.2's own RadSiteExt::CreateLight.
- **Phobos hooks:** `0x65B843 RadSiteClass_AI_LevelDelay (hook, 6) - existing Phobos hook, now also applies the deferred LightSource->ChangeLevels when RadSiteExt::LightDirty is set`; `no hook: RadSiteExt::CreateLight (src/Ext/RadSite/Body.cpp:67) sets LightDirty instead of calling ChangeLevels`; `0x554AAD LightSourceClass_ChangeLevels_CheckBefore (hook, 6; exits 0x554AC0 / 0x554AE1) - related self-contained fix of the game's 'nothing changed' early-out in LightSourceClass::ChangeLevels; attribution to this changelog line is not certain`
- **Phobos files:** `src/Ext/RadSite/Body.cpp:67-112 (CreateLight, LightDirty at :102)`, `src/Ext/RadSite/Body.h:34`, `src/Ext/RadSite/Hooks.cpp:426-441`, `src/Misc/Hooks.BugFixes.cpp:3781-3795 (0x554AAD)`, `docs/Fixed-or-Improved-Logics.md:324`
- **INI gate:** always on
- **Depends on:** The deferral itself is Phobos-internal: RadSiteExt (LightDirty field, CreateLight/Add), reached from Phobos's replacement radiation hooks (0x469150 BulletClass_Detonate_ApplyRadiation etc.). The 0x554AAD hook is self-contained (LightSourceClass::LightIntensity, LightTint, TintStruct).
- **Nearby hooks:** Phobos 0.4.0.2: 0x65B843 RadSiteClass_AI_LevelDelay (6) - same address, already hooked by shipped Phobos (without the LightDirty handling); Phobos 0.4.0.2: 0x65B8B9 RadSiteClass_AI_LightDelay, 0x65BAC1/0x65BC6E/0x65BE01 RadSiteClass_UpdateLevel, 0x65BB67 RadSite_Deactivate - shipped Phobos owns the rad site logic; Ares 3.0p1: 0x65B5FB RadSiteClass_Radiate_UnhardcodeSnow; none at 0x554AAD; spawner-branch 0x554D0A LightSourceClass_Draw_RedrawLitArea (src/Perf/Perf.LightRedraw.cpp:114) is in the neighbouring function, no overlap
- **In spawner already:** src/Perf/Perf.LightRedraw.cpp (hook 0x554D0A LightSourceClass_Draw_RedrawLitArea) reduces the cost of each rad-light redraw, but does not reduce how often the light is updated - partial overlap, not equivalent
- **Sync:** local-only. **Effort:** M.
- **Notes:** The LightDirty deferral cannot be copied as-is: the immediate ChangeLevels call sits inside shipped Phobos 0.4.0.2 (phobos-0402/src/Ext/RadSite/Body.cpp:109), not in the game, and the shipped 0x65B843 hook (phobos-0402/src/Ext/RadSite/Hooks.cpp:356) has no dirty handling. A spawner-side equivalent would have to throttle/coalesce LightSourceClass::ChangeLevels calls for rad-site lights itself (new design, not a port). The only directly portable piece is the 0x554AAD hook, which replaces the game's early-out with `intensity equal && whole tint equal`; the previous analyst's reading of the vanilla comparison (red vs red, then red vs blue, green never checked) was not re-verified here. Lighting only; no synced state is involved. Measure with the spawner's existing Perf.LightRedraw before deciding whether more is needed.

### phobosfix-04-08: RealTimeTimers uses wrong game speed table in multiplayer

- **Verdict:** consider (low relevance). Off by default and the client deliberately hides the toggle; wrong only at MP speed index 1 (45 FPS), FPS-measured rather than fixed at index 0 (60 FPS, the lobby default). Fixing it would let the client re-enable the checkbox.
- **Bug:** With the user option RealTimeTimers on, Phobos 0.4.0.2 converts superweapon/mission timer frames to real seconds using the skirmish game-speed indices (1=60, 2=30 ... 6=10 FPS, 0=unlimited). Multiplayer has 0=60 and an extra 1=45 FPS, so at MP speed 1 the timer is divided by 4 instead of 3 (shows 75% of the real time left), and MP speed 0 falls into the FPS-adaptive path instead of a fixed /4. Display only.
- **Phobos hooks:** `0x6D4B50 PrintTimerOnTactical_Start (hook, 6)`; `0x6D4C68 PrintTimerOnTactical_End (hook, 8) - restores the saved value, unchanged between versions`
- **Phobos files:** `src/Misc/Hooks.Timers.cpp`, `src/Misc/PhobosToolTip.cpp (TickTimeToSeconds, not fixed in develop either)`, `src/Phobos.INI.cpp`
- **INI gate:** RA2MD.ini [Phobos] RealTimeTimers, default false (also RealTimeTimers.Adaptive, default false). The CnCNet client checkbox chkRealTimeTimers is commented out in Resources/OptionsWindow.ini (lines 30, 88-95) with the note that the implementation ignores MP game speeds, so only players who hand-edit RA2MD.ini have it on.
- **Depends on:** Phobos::Config::RealTimeTimers / RealTimeTimers_Adaptive (read from RA2MD.ini) and Phobos::Misc::CustomGS; the conversion itself is self-contained (GameOptionsClass::GameSpeed, SessionClass, FPSCounter). A spawner port would have to read the same RA2MD.ini key itself.
- **Nearby hooks:** Phobos 0.4.0.2: 0x6D4B50 PrintTimerOnTactical_Start (6); Phobos 0.4.0.2: 0x6D4C68 PrintTimerOnTactical_End (8); spawner branch: 0x6D4B50 PrintTimerOnTactical_HideTimers (src/Misc/HideInterface.cpp:456); spawner branch: 0x6D4B50 PrintTimerOnTactical_ObserverZoom (src/Misc/Observers.Zoom.cpp:1043)
- **In spawner already:** no
- **Sync:** local-only. **Effort:** M.
- **Notes:** Verified (0.4.0.2 Hooks.Timers.cpp:15-55 vs develop 11-92). The lobby dropdown confirms the MP table: Resources/MultiplayerGameLobby.ini cmbGameSpeedCapMultiplayer Items=60,45,30,20,15,12,10 FPS, written by index, DefaultIndex=0. The commented-out client checkbox has DefaultValue=true, so re-enabling it would turn the option on for everyone. Patching over Phobos is awkward: Phobos's Start hook still runs after the spawner's and divides again, and its End hook writes back a saved static. Options: (a) pre-scale the value by 4/3 in the spawner's hook only when MP, GameSpeed==1, RealTimeTimers on and Adaptive off, so Phobos's /4 yields /3 (Phobos's End hook then restores the pre-scaled value, not the original); (b) emulate the 6 prologue bytes at 0x6D4B50 (81 EC 34 06 00 00, sub esp,634h) and return 0x6D4B56 to skip Phobos, which then also requires neutralising Phobos's End hook at 0x6D4C68. Related and still unfixed in develop: PhobosToolTip.cpp:109-121 TickTimeToSeconds uses `60 / GameSpeed`, so with RealTimeTimers on the extended tooltip build time (CnCNet sets ExtendedToolTips=yes) is also wrong at MP speed 1.

### vanilla-02-01: Briefing text clipped by fixed-size text box

- **Verdict:** consider (low relevance). Drawing only; affects briefing dialog/loading screen text of mission or co-op maps, never a normal skirmish/ladder match.
- **Bug:** The briefing body painter at 0x621040 wraps text into a fixed box and stops drawing when the box height is reached, so long (localized) briefings are cut off in the briefing dialog (Game::SpecialDialog == 9) and on the loading screen. In CnCNet this can only show on co-op/mission maps with long briefing text; ordinary multiplayer matches have no briefing.
- **Phobos hooks:** `0x434CD0 BitText_DrawText_UnclipBriefing (hook, 6)`; `0x434990 BitText_UnLock_RestoreBriefingClip (hook, 7)`
- **Phobos files:** `src/Misc/Hooks.BriefingText.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained): needs only YRpp BitFont/Surface/DSurface::SidebarBounds/ViewBounds/Game::SpecialDialog; filters on return address 0x621144 on the stack; two file-local statics (pending clip restore, cached layout)
- **In spawner already:** no (src/UI/Hooks.Cooperative.cpp adds its own co-op briefing label; src/Misc/Observers.cpp 0x5539E4 LoadProgressMgr__Draw_LoadBriefing only skips the loading-screen briefing for observers)
- **Sync:** local-only. **Effort:** S.
- **Notes:** Hooks the generic BitText::DrawText entry (called for all text), so it is on a hot draw path; it bails early unless the caller return address is 0x621144 and the box is at least 400x100. No hook within 12 bytes of either address in shipped Phobos 0.4.0.2, Ares 3.0p1, the spawner branch or the 0.4.0.2 patch list. The YRpp submodule folder in the spawner snapshot is empty, so I could not confirm that the spawner's YRpp exposes Game::SpecialDialog, BitFont::Bounds and DSurface::SidebarBounds; check before porting.

### vanilla-02-10: Sidebar queue count not refreshed while production is on hold

- **Verdict:** consider (medium relevance). Happens in every kind of match when queueing or cancelling units on a held production; cosmetic (wrong number on the cameo) but visible to competitive players.
- **Bug:** When a production item is on hold and the player adds or removes queued copies, the number drawn on the cameo is not updated until something else redraws the strip. Phobos forces a sidebar redraw when a production order is queued and when one is removed from the queue.
- **Phobos hooks:** `0x4FA612 HouseClass_BeginProduction_ForceRedrawStrip (hook, 5) - sets SidebarClass::Instance.SidebarBackgroundNeedsRedraw`; `0x4FAAD8 HouseClass_AbandonProduction_RewriteForBuilding (hook, 8) - rewrite of the remove-from-queue block that also sets SidebarBackgroundNeedsRedraw; returns 0x4FAB3D / 0x4FAB64 / 0x4FAC9B`
- **Phobos files:** `src/Ext/Building/Hooks.cpp`
- **INI gate:** always on (the neighbouring hooks 0x4FA520, 0x4C9C7B and 0x6AB689 are gated by [General] BuildingProductionQueue and are not part of this fix)
- **Depends on:** none for the redraw itself (self-contained); the 0x4FAAD8 hook is shared with Phobos's building production queue feature and re-implements the vanilla block with FactoryClass::RemoveOneFromQueue
- **Nearby hooks:** CnCNet-Spawner (branch): 0x4FA5A8 HouseClass_BeginProduction_QueueOnCompletedFactory (5) - same function as 0x4FA612, no byte overlap; check that its return path still passes 0x4FA612
- **In spawner already:** no (src/Spawner/ProductionQueue.cpp reworks production orders but has no redraw fix; its hooks are 0x4FA5A8 and 0x6AB3D9)
- **Sync:** local-only. **Effort:** S.
- **Notes:** Local-only applies to a minimal port that only sets the redraw flag. The develop hook at 0x4FAAD8 is NOT a pure redraw: vanilla there is 'test ecx, ecx; jnz 0x4FABF6' (BuildCat branch for buildings), and Phobos replaces that branch with its own queue-removal flow for the building production queue feature, which runs in synced code for every house. Do not copy that rewrite; hook a point after the vanilla removal succeeds, or set the flag and return 0. 0x4FA612 is 'pop edi; pop esi; pop ebp; xor eax, eax' (5 bytes) on the function's success exit. No hook within 12 bytes of 0x4FA612 or 0x4FAAD8 in shipped 0.4.0.2 or Ares.

### vanilla-03-06: Airstrike flare line clips when target is at lower elevation

- **Verdict:** consider (medium relevance). Visible in ordinary games whenever Boris targets a building below him, but purely cosmetic.
- **Bug:** TechnoClass::DrawAirstrikeFlare draws the red designator line with separate depth values for its two ends, so when Boris stands on higher ground than the building he is lasering, part of the line is hidden behind terrain/objects. Phobos uses min(zSrc, zDest) for both ends. Happens in normal YR games on any map with cliffs.
- **Phobos hooks:** `0x7058F6 TechnoClass_DrawAirstrikeFlare_LineColor (hook, 5) - contains the depth fix (EBP/EBX) plus custom line colour, skips to 0x705976`; `0x705860 TechnoClass_DrawAirstrikeFlare_SetContext (hook, 8) - only for custom colour`; `0x70597A TechnoClass_DrawAirstrikeFlare_DotColor (hook, 6) - only for custom colour / always draw dot`
- **Phobos files:** `src/Ext/Techno/Hooks.Airstrike.cpp`, `src/Ext/Rules/Body.cpp`
- **INI gate:** always on ([AudioVisual] AirstrikeLineZAdjust, default 0, is an extra offset only)
- **Depends on:** Depth fix itself: none (self-contained, two register writes). The rest of the hook uses RulesExt::AirstrikeLineZAdjust, RulesExt/TechnoTypeExt AirstrikeLineColor
- **In spawner already:** no
- **Sync:** local-only. **Effort:** S.
- **Notes:** Minimal port: hook 0x7058F6 (5 bytes, 'push 0x10E' confirmed in gamemd-spawn.exe), set EBP and EBX to min(EBP, EBX) and return 0 so the vanilla colour code still runs. No hooks from shipped Phobos, Ares or the spawner anywhere in 0x705800-0x7059FF. The colour code uses Randomizer::Global (0x886B88, YRpp Randomizer.h:10), the global randomizer rather than ScenarioClass::Instance->Random, and the port does not touch it anyway.

### vanilla-03-07: Damage particles stay after engineer repairs a building

- **Verdict:** consider (medium relevance). Engineer-repairing your own damaged building is a normal multiplayer action and the leftover smoke/sparks are plainly visible, but it has no gameplay effect.
- **Bug:** When an Engineer enters a damaged friendly building, the vanilla repair call (virtual [vt+0x40C] at 0x519FEC, confirmed in gamemd-spawn.exe) restores health but leaves the building's DamageParticleSystem (sparks/smoke) running; per the Phobos code the damaged anims are not toggled either. Many vanilla buildings have DamageParticleSystems (power plants, war factories, con yards, tesla coils...), so a fully repaired building keeps smoking.
- **Phobos hooks:** `0x519FEC InfantryClass_UpdatePosition_EngineerRepair (hook, 0xA) - replaces the repair call, skips to 0x51A010`
- **Phobos files:** `src/Ext/Techno/Hooks.cpp`
- **INI gate:** always on
- **Depends on:** Hook also implements EngineerRepairAmount (TechnoTypeExt) and BuildingRepairedSound (BuildingTypeExt); the particle/anim fix itself needs YRpp only (ToggleDamagedAnims, DamageParticleSystem->UnInit)
- **Nearby hooks:** Ares 3.0p1: 0x519FAF InfantryClass_UpdatePosition_EngineerRepairsFriendly (size 6) - the health==Strength test that branches to 0x519FEC; the Ares function returns 0 or one of 0x519FB9 / 0x51A010 / 0x51A65D / 0x519EAA, so the normal case still reaches 0x519FEC; no byte overlap; Ares 3.0p1: 0x519FF8 InfantryClass_UpdatePosition_Saboteur (size 6) - separate branch (0x519FF6 is 'jmp 0x51A010'), no byte overlap; Phobos 0.4.0.2: 0x519F71 InfantryClass_UpdatePosition_BeforeBuildingChangeHouse and CALL patch 0x51A00B - no overlap
- **In spawner already:** no
- **Sync:** unclear. **Effort:** S.
- **Notes:** Port: hook 0x519FEC size 0xA (8B 17 / 8B CF / FF 92 0C 04 00 00 = mov edx,[edi]; mov ecx,edi; call [edx+0x40C]), note whether the building was at or below ConditionYellow, call the original virtual, then ToggleDamagedAnims(false) and UnInit the particle system if it is now above yellow, and return 0x519FF6 or 0x51A010 (equivalent). It removes a particle-system object identically on every client; whether spark/smoke particle systems draw on the synced RNG was not established, hence 'unclear' - treat it as a simulation change that all players must share. Shipped 0.4.0.2 already does the same UnInit for Phobos self-heal (Techno/Body.Update.cpp:1248) but not for engineer repair.

### vanilla-03-10: Barrel recoil data overwritten by turret recoil data

- **Verdict:** consider (low relevance). Affects only the recoil animation of the Grand Cannon (and an Easter Island statue), and only on maps whose INI contains that section without the Barrel* keys.
- **Bug:** Every time TechnoTypeClass::LoadFromINI runs, the game first copies the 20-byte TurretAnimData (type+0xCA4) over BarrelAnimData (type+0xCB8) and then reads the Barrel* keys using the turret's values as defaults (bytes at 0x715320-0x715332). When the type's section is read a second time from a map file that does not repeat the Barrel* keys, the barrel settings from rules are lost and become the turret's. In vanilla rules only GTGCAN (Grand Cannon) and CAEAST02 use TurretRecoil=yes with TurretTravel=0, BarrelTravel=8, so on such a map their barrel stops recoiling.
- **Phobos hooks:** `0x715326 -> 0x715333 (DEFINE_JUMP LJMP) in TechnoTypeClass::LoadFromINI`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained)
- **Nearby hooks:** Ares 3.0p1: 0x715320 TechnoTypeClass_LoadFromINI_EarlyReader (size 6) - occupies 0x715320-0x715325, directly before the patched jump at 0x715326; adjacent, not overlapping, and the Ares function returns 0 so execution continues into 0x715326
- **In spawner already:** no
- **Sync:** local-only. **Effort:** S.
- **Notes:** One-line patch. Side effect of the patch: Barrel* keys no longer default to the Turret* values (the skipped bytes include 'lea edi,[ebp+0xCA4]'); in vanilla rules both recoil users set BarrelTravel explicitly and leave the frame counts at defaults, so nothing changes for them. Recoil travel values only feed voxel turret/barrel drawing as far as the Phobos sources show (Hooks.MatrixOp.cpp); not every vanilla reader was traced.

### vanilla-04-04: Hovered planning node not refreshed after hotkey selection

- **Verdict:** consider (low relevance). Real in unmodded multiplayer but only touches the rarely used planning mode and only the local cursor state.
- **Bug:** In planning (waypoint) mode the node under the cursor is only re-evaluated when the mouse moves, so after changing the selection by hotkey (control group, type select) the hovered-node state is stale until the mouse is moved. Planning mode is available in multiplayer, so this can occur, but it only affects the local player's UI.
- **Phobos hooks:** `0x638F1E PlanningNodeClass_UpdateHoverNode_FixCheckValidity (hook, 5) - when PlanningNodeClass::PlanningModeActive, jumps to a naked stub that pops EDI/EBP/EBX and continues at 0x638F2A`; `0x638F70 PlanningNodeClass_UpdateHoverNode_SkipDuplicateLog (hook, 8) - only suppresses a repeated debug log line (skips to 0x638F81 when node == global at 0xAC4CCC)`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained; needs PlanningNodeClass::PlanningModeActive from YRpp and a naked trampoline)
- **In spawner already:** no (src/Misc/Bugfixes.PlanningMode.cpp fixes other planning-mode bugs at 0x636CCC and 0x4C7225, not this one)
- **Sync:** local-only. **Effort:** S.
- **Notes:** Develop source: Hooks.BugFixes.cpp:2803-2828. No hooks from Ares, shipped Phobos or the spawner in 0x638Exx-0x638Fxx. The YRpp submodule folder in the spawner snapshot is empty, so it is unconfirmed that the spawner's YRpp declares PlanningNodeClass::PlanningModeActive. Not disassembled: the stack layout the three POPs rely on is taken from the Phobos source.

### vanilla-04-05: Cloaked jumpjet infantry still draw their ground shadow

- **Verdict:** consider (low relevance). Needs a cloaked Rocketeer/Cosmonaut, which requires the cloak crate; Cloak=0,CLOAK,yes in cncnet.pack/rulesmd.ini:30991, enabled only by three Survival maps (2_coldwar, 4_loktak, 5_tvsb *_survival_rdf_dctanxman.map).
- **Bug:** InfantryClass::DrawIt draws the separate ground shadow of an airborne jumpjet infantry without checking cloak state, so a cloaked Rocketeer's shadow stays visible and gives its position away. Standard CnCNet rules have no way to cloak a Rocketeer (the Cloak crate share is 0); three Survival maps in the package enable the cloak crate, where it can happen.
- **Phobos hooks:** `0x5194EF InfantryClass_DrawIt_DrawShadow (hook, 5) - returns 0x51958A when pThis->CloakState != CloakState::Uncloaked`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp`
- **INI gate:** always on
- **Depends on:** none (self-contained)
- **In spawner already:** no
- **Sync:** local-only. **Effort:** S.
- **Notes:** Three-line hook (Hooks.BugFixes.cpp:2898), drawing only. Nearest shipped hook is Phobos 0.4.0.2 0x51946D InfantryClass_Draw_TintIntensity (6 bytes), no overlap. The hook also suppresses the shadow while the infantry is in the cloaking/uncloaking transition states (anything != Uncloaked) and for the owner's own view.

### vanilla-04-09: Units disguised as terrain or overlay drawn with Iron Curtain / airstrike tint

- **Verdict:** consider (low relevance). Needs a Mirage Tank that is both disguised and iron-curtained (Soviet teammate or captured tech), and the Iron Curtain effect already draws attention to the spot.
- **Bug:** TechnoClass::DrawShape applies the Iron Curtain and airstrike tint colour and intensity even when it is drawing the unit's terrain/overlay disguise. In unmodded YR an iron-curtained Mirage Tank disguised as a tree is drawn as a red-tinted tree, which marks it as a unit to enemies. The fix draws the disguise untinted.
- **Phobos hooks:** `0x7060D6 TechnoClass_DrawShape_DisguiseTint_SetContext (hook, 5) - sets a DisableTint flag on the disguise path`; `0x70632E TechnoClass_DrawShape_GetTintIntensity (hook, 6) - skips to 0x706389, applying IC/airstrike intensity only when the flag is clear`; `0x706389 TechnoClass_DrawObject_TintColor (hook, 6) - when the flag is set, clears it and returns 0x7063E0 (no tint colour)`
- **Phobos files:** `src/Ext/Techno/Hooks.Tint.cpp`
- **INI gate:** always on
- **Depends on:** Develop uses TechnoExt::AirstrikeTargetingMe, GetTintColor and ApplyCustomTintValues at these sites. A port needs only the flag: at 0x70632E return 0 when the flag is clear and, when set, put EAX into EBP and return 0x706389; at 0x706389 clear the flag and return 0x7063E0 when set.
- **Nearby hooks:** Phobos 0.4.0.2: 0x706389 TechnoClass_DrawObject_TintColor (same address, size 6; it ORs GetTintColor incl. Iron Curtain into the colour for units and returns 0, so the spawner hook must run first and return 0x7063E0 in the disguise case); Phobos 0.4.0.2: 0x7060A9 TechnoClas_DrawObject_DisguisePalette (size 6, ends at 0x7060AE, no overlap with 0x7060D6)
- **In spawner already:** no (src/Misc/Bugfixes.MirageInsignia.cpp hides the veterancy insignia of tree-disguised Mirage Tanks, a related but different leak)
- **Sync:** local-only. **Effort:** S.
- **Notes:** Develop Hooks.Tint.cpp:188-250; shipped 0.4.0.2 has only the 0x706389 hook (phobos-0402 Hooks.Tint.cpp:107) without the flag. The port depends on hook order at 0x706389: the spawner loads before Phobos, but how Syringe orders two hooks at one address was not confirmed. 0x7060D6 was not disassembled to confirm it is reached only on the terrain/overlay disguise path; the flag is only cleared at 0x706389, so if any path sets it without reaching 0x706389 the next draw would lose its tint.

### vanilla-08-09: Sidebar not refreshed when a unit dies in limbo

- **Verdict:** consider (medium relevance). Heroes dying inside IFVs, Flak Tracks, Nighthawks or Battle Fortresses is common; the effect is a stale local sidebar, not a simulation error.
- **Bug:** Vanilla calls SidebarClass::OnTechnoDestroyed from HouseClass::RegisterUnpresent (when a techno disappears, e.g. enters a transport) rather than when it is actually destroyed, so a unit that dies while in limbo does not refresh the sidebar. The likely in-match case is a BuildLimit=1 hero (Tanya, Boris, Yuri Prime) killed inside a transport, whose cameo stays unavailable until something else refreshes the sidebar.
- **Phobos hooks:** `0x502630 -> 0x50263B (DEFINE_JUMP LJMP) - removes the sidebar call from HouseClass::RegisterUnpresent`; `0x7015A2 TechnoClass_SetOwningHouse_RefreshSidebar (hook, 6) - calls SidebarClass::OnTechnoDestroyed on ownership change`; `0x5F6609 ObjectClass_UnInit_RefreshSidebar (hook, 9) - re-does KillPassengers(nullptr), calls OnTechnoDestroyed, returns 0x5F6612`
- **INI gate:** always on
- **Depends on:** none (self-contained; SidebarClass::OnTechnoDestroyed and TechnoClass::KillPassengers are in YRpp)
- **Nearby hooks:** Ares 3.0p1: 0x5F6612 ObjectClass_UnInit_SkipInvalidation (9) - directly adjacent: the Phobos hook covers 0x5F6609-0x5F6611 and returns to 0x5F6612, so no byte overlap but the two must be tested together; Ares 3.0p1: 0x7015EB TechnoClass_ChangeOwnership_Prereqs (same function, no overlap); Phobos 0.4.0.2: 0x7015C9 TechnoClass_Captured_UpdateTracking (same function, no overlap)
- **In spawner already:** no
- **Sync:** local-only. **Effort:** S.
- **Notes:** The hero-cameo symptom is inferred from the code, not reproduced. Game bytes confirm 0x502630 is push esi; mov ecx, 0x87F7E8; call (the sidebar call, ends at 0x50263B), 0x7015A2 is mov eax,[esi]; push 0; mov ecx,esi (6 bytes) and 0x5F6609 is push 0; mov ecx, esi; call (KillPassengers) inside an AbstractFlags-techno check whose skip target is 0x5F6612. Sidebar-only as far as the code shows, but the UnInit hook sits on a simulation path, so the replaced KillPassengers call must be kept exactly.

### vanilla-09-05: Voxel projectile and voxel animation lighting

- **Verdict:** consider (low relevance). Cosmetic brightness difference on voxel debris only; the projectile half needs a modded Voxel=yes projectile. No gameplay effect.
- **Bug:** VoxelAnimClass::DrawIt and BulletClass voxel drawing set up only single-source lighting, unlike TechnoClass voxel drawing, so voxel debris and voxel projectiles render darker than units. In unmodded rules only the voxel debris part applies (PIECE, TIRE, GASTANK, turret debris etc.); no projectile in the CnCNet rules has Voxel=yes. Drawing only.
- **Phobos hooks:** `0x749D97 VoxelAnimClass_DrawIt_LightingFix (hook, 5) - returns to 0x749DA8`; `0x46B0E1 BulletClass_DrawAVXL_LightingFix (hook, 5) - returns to 0x46B0F6`
- **Phobos files:** `src/Misc/Hooks.BugFixes.cpp:3748-3771 (region VoxelLightingFix)`, `docs/Fixed-or-Improved-Logics.md:315`
- **INI gate:** always on
- **Depends on:** none (self-contained), but needs YRpp declarations Drawing::SetupVoxelDoubleLighting, Drawing::VoxelTransformMatrix, Game::VoxelLightSource (present in Phobos's YRpp; the spawner's YRpp submodule is empty in the snapshot, so not confirmed there).
- **In spawner already:** no
- **Sync:** local-only. **Effort:** S.
- **Notes:** Checked cncnet.pack/rulesmd.ini: no weapon's Projectile has Voxel=yes; [VoxelAnims] has 10 entries used as DebrisTypes. If ported, only the 0x749D97 hook has any effect for CnCNet. Changes how the original game looks (brighter voxel debris), which some players may read as a visual change rather than a fix. Other voxel-bullet hooks in develop (0x46B19B/0x46B212/0x46B23C) belong to a different entry.

## Screened out (472)

Entries dropped before full analysis: modder features behind INI tags CnCNet does not use, or bugs in Phobos features that cannot be reached with CnCNet rules.

- `phobosfix-01-01` Crash when parsing string list with null entry: The crashing code is develop's new string_view-based list parser in Utilities/TemplateDef.h; 0.4.0.2 uses strtok_s loops there, which skip empty entries.
- `phobosfix-01-02` Ranged=true makes new Trajectory projectiles ignore BounceTimes: Needs modded Trajectory projectile tags; not used in CnCNet rules.
- `phobosfix-01-03` DiscardOn=entry AttachEffects not triggering ExpireWeapon: AttachEffect is a modded-INI feature; none defined in the CnCNet package.
- `phobosfix-01-04` Shield respawn/self heal issues: Phobos ShieldTypes need modded INI; the CnCNet rules define none.
- `phobosfix-01-05` VoiceEnter/VoiceMove wrong with NoQueueUpToEnter=yes: NoQueueUpToEnter does not exist in the 0.4.0.2 source (develop-only feature).
- `phobosfix-01-06` Tiberium trees with max SpawnsTiberium.GrowthStage fail to spread: The 0.4.0.2 hook 0x48381D has the buggy code, but it only triggers when GrowthStage equals the last ore frame; the default is 3 and the only package maps that set it (three Survival maps) also use 3.
- `phobosfix-01-07` Tiberium veins overlay used wrong palette: Veins/Veinhole Monster are a re-enabled TS feature; no veins exist in YR multiplayer maps.
- `phobosfix-01-08` Tint on Cumulative AttachEffects not stacking: AttachEffect is a modded-INI feature; not used by CnCNet.
- `phobosfix-01-09` Units with Min/MaxDebris but no DebrisTypes always spawn one MetallicDebris: Regression in develop's June 2025 rewrite of hook 0x702299; the 0.4.0.2 version returns to vanilla code at 0x7023E5, which spawns MetallicDebris only while the remaining count is above zero (checked against gamemd.exe bytes).
- `phobosfix-01-10` Inconsistent damage scaling for negative PowerPlantEnhancer.Factor: PowerPlantEnhancer is a modded-INI feature; not used by CnCNet.
- `phobosfix-01-11` Options menu reopening after frame-by-frame mode: The FrameByFrame command returns early unless SessionClass::IsSingleplayer(); it cannot be used in a CnCNet multiplayer match.
- `phobosfix-01-12` Wrong house check of DisguiseBlinkingVisibility and anim VisibleTo: 0.4.0.2 has the swapped CanTargetHouse arguments, but with the default DisguiseBlinkingVisibility=owner and VisibleTo=all the swap changes nothing; CnCNet rules set neither tag.
- `phobosfix-01-13` Non-vehicle parasites read Parasite.AllowWaterExit from invalid memory (desync): Parasite.AllowWaterExit does not exist in the 0.4.0.2 source; the bug was introduced and fixed within develop.
- `phobosfix-01-14` Wrong palette when techno is disguised as terrain or overlay: Not a bug in unmodded play: gamemd.exe at 0x70608E/0x7060A7 already sends TerrainType/OverlayType disguises (Mirage Tank trees) to the cell LightConvert path at 0x7060CC, and the 0.4.0.2 hook at 0x7060A9 only handles other disguises. The develop hook 0x706085 only adds support for custom TerrainType/OverlayType Palette= tags.
- `phobosfix-01-15` AllowAirstrike=no cannot completely prevent air strikes: Only matters when the modded AllowAirstrike tag is set; unset, the 0.4.0.2 hooks 0x6F34B7/0x51EAF2 fall back to CanC4, the same value vanilla reads there.
- `phobosfix-01-16` FireAngle not used when drawing barrel in TurretShadow: TurretShadow is a modded art tag; the CnCNet artmd.ini has it only in comments.
- `phobosfix-01-17` ExtraWarheads / anim damage / Crit.Warhead detonations moving from intended position: The affected DetonateAt callers in 0.4.0.2 are all opt-in modded features (ExtraWarheads, Crit.Warhead, anim Weapon=, Warhead.Detonate, radiation detonate); none are set in CnCNet rules.
- `phobosfix-01-18` Unit LaserTrails lag one frame behind: LaserTrails are a modded-INI feature; not used by CnCNet.
- `phobosfix-01-19` Customized WarpAway anim wrong definition: Only affects the per-TechnoType WarpAway= customization; CnCNet rules set only the [General] value.
- `phobosfix-01-20` DropPodTrailer parsing from INI: Drop pod customization needs modded INI and a drop-pod superweapon; not present in CnCNet YR.
- `phobosfix-01-21` ReturnWeapon not always firing: ReturnWeapon is a modded weapon tag; not used by CnCNet.
- `phobosfix-01-22` Anim damage invoker/owner inconsistent between weapon and warhead: Already in 0.4.0.2: src/Ext/Anim/Hooks.cpp carries the 'Jun 29, 2025 - Starkku' unified owner fallback.
- `phobosfix-01-23` Selection code crash with Veinholes: Veinhole Monster does not exist in YR multiplayer; 0.4.0.2 Selection.cpp also already handles a null TechnoType for non-techno objects.
- `phobosfix-01-24` AmbientDamage.Warhead not working for waves: AmbientDamage.Warhead is a modded weapon tag; CnCNet rules use only vanilla AmbientDamage=.
- `phobosfix-01-25` SkirmishUnlimitedColors not checked without Ares: Only applies when Phobos runs without Ares; CnCNet always loads Ares, and the flag defaults to false and is not set.
- `phobosfix-01-26` *.ApplyFirepowerMult options ignoring veterancy firepower: The ApplyFirepowerMult options belong to modded features (anim damage by invoker, crit, etc.); not used by CnCNet.
- `phobosfix-01-29` Ares trigger event 77 not functioning: The buggy code is in 0.4.0.2 (SWType/FireSuperWeapon.cpp passes the SuperClass* instead of the SuperClass+cell pair for event 77) and runs on every superweapon launch, but it only matters for a map trigger using Ares event 77; none of the 582 package maps use events 75 or 77. Player-made custom maps were not checked.
- `phobosfix-02-01` Engineer vs Ares rubble interaction: Needs Ares Rubble.Intact / Rubble.Intact.Remove on a BuildingType (modded INI); no rubble handling in 0.4.0.2 source and not set in CnCNet rules.
- `phobosfix-02-02` Selectbox projection over elevated bridge: SelectBox feature does not exist in 0.4.0.2 (no SelectBox in source).
- `phobosfix-02-03` MultiWeapon auto-targeting only used Weapon1/2: MultiWeapon=yes is a develop feature and a modded tag; not in 0.4.0.2.
- `phobosfix-02-04` Load crash with MultiWeapon.IsSecondary=-1: MultiWeapon.IsSecondary is develop-only and modded; not in 0.4.0.2.
- `phobosfix-02-05` Ares Battery.KeepOnline broken for defenses: Bug is in develop's Overpower customization hooks (no Overpower code in 0.4.0.2) and needs the Ares Battery.KeepOnline tag.
- `phobosfix-02-06` Map event 601 should require presence on map: Phobos map trigger event 601 (House owns Techno Type); only maps authored for Phobos use it, none in unmodded CnCNet play.
- `phobosfix-02-07` OverlayType ZAdjust / shield / AttachEffect save-load: Savegame serialization of modded-only features (ZAdjust art tag, shields, AttachEffect); not relevant to unmodded multiplayer.
- `phobosfix-02-08` LimboDelivery buildings cannot be selected: LimboDelivery is a modded superweapon feature; not used by CnCNet rules.
- `phobosfix-02-09` Positive Reveal value on warhead: Warhead Reveal= is a develop feature; 0.4.0.2 Detonate.cpp only has SpySat/BigGap. Modded tag anyway.
- `phobosfix-02-10` Adjacent.Disallowed not blocking placement: Code exists in 0.4.0.2 but only acts when Adjacent.Disallowed is set on a BuildingType (modded INI); not set in CnCNet rules.
- `phobosfix-02-11` AIChronoSphereSW/AIChronoWarpSW with AI scripts 56/57: Fix (develop hooks 0x6F0008/0x6F005F/0x6F02AD/0x6F0304 using SW array index) only matters when AIChronoSphereSW/AIChronoWarpSW are set or [SuperWeaponTypes] is reordered; CnCNet rules keep vanilla order (index == type) and set neither key, so aimd.ini's script 57 works as in vanilla.
- `phobosfix-02-12` No refund for parasite on infantry entering grinder: Develop-only hook 0x51986A; requires a parasite living on an infantry victim, which unmodded terror drones do not do (infantry are killed outright), plus grinding your own infected infantry. Not reachable in unmodded play (instant-kill behaviour not verified in binary).
- `phobosfix-02-13` PassengerDeletion ignores nested passengers/parasite/hijacker: PassengerDeletion is a modded TechnoType feature; not set in CnCNet rules.
- `phobosfix-02-14` Hover vehicles indestructible after shutdown on water: Regression from develop's fall-damage hook 0x5F4021 / hover shutdown hook 0x514C07; neither exists in 0.4.0.2 (not in shipped hook table).
- `phobosfix-02-16` Trajectory SubjectToGround ignores bridges: Trajectory .SubjectToGround is develop-only and a modded projectile feature; not in 0.4.0.2.
- `phobosfix-02-17` AttachEffect DisableWeapons vs Gattling rate: Requires an AttachEffect type with DisableWeapons=true (modded INI); no AttachEffects in CnCNet rules.
- `phobosfix-02-18` Stationary vehicles block externally caused movement: 0.4.0.2 hooks (e.g. 0x741AA7) only act on VehicleTypes with Speed=0; CnCNet rulesmd.ini files have no Speed=0 vehicles (only the Bomb/SuicideBomb weapons).
- `phobosfix-02-19` src/Interop/Version.cpp not compiled: Phobos build/interop internal; no Interop directory in 0.4.0.2 and no gameplay effect.
- `phobosfix-02-20` NoQueueUpToEnter clears passenger planning tokens: NoQueueUpToEnter is a develop feature and modded tag; not in 0.4.0.2.
- `phobosfix-02-22` Landing direction above 256 not converted: Only matters when LandingDir/PoseDir is set to a value above 255 (modded INI); CnCNet uses PoseDir=2 and no LandingDir. The related vanilla-config case is covered by phobosfix-02-21.
- `phobosfix-02-23` Interceptor / PassengerDeletion wrong default values: Defaults of sub-keys of modded features (Interceptor, PassengerDeletion); neither is enabled in CnCNet rules.
- `phobosfix-02-24` Mission music not remembered on load from retry dialog: Campaign-only (mission failure retry dialog, hook 0x686092 DoLose_RetryDialogForCampaigns).
- `phobosfix-02-25` Load Game list misplaced from retry dialog in windowed mode: Campaign-only retry dialog UI.
- `phobosfix-02-26` Trigger action 123 mind-controlled buildings revert on undeploy / crash: Buggy code is in 0.4.0.2 (Ext/Unit/Hooks.DeploysInto.cpp: MindControlledByHouse flag copied but new object created for GetOriginalOwner via 0x449E2E/0x7396AD) but needs a map using trigger action 123; none of the 582 maps in the CnCNet package use it. Would only matter for custom mission/co-op maps; fix would be re-hooking 0x739956 and 0x44A03C ahead of Phobos.
- `phobosfix-02-27` BunkerROFMultiplier read from wrong key: Per-building bunker multiplier keys are develop-only (no BunkerROFMult in 0.4.0.2) and modded.
- `phobosfix-02-28` Crash destroying Tank Bunker with odd foundation: Needs a Tank Bunker with odd foundation (e.g. 3x3) from develop's bunker foundation feature; CnCNet NATBNK is Foundation=2x2 and the feature is not in 0.4.0.2.
- `phobosfix-02-29` OccupyDamageMultiplier used instead of BunkerDamageMultiplier in Tank Bunker: Bug was in develop's bunker/occupy multiplier customization code; 0.4.0.2 has no BunkerDamageMultiplier/OccupyDamageMultiplier handling, so vanilla logic applies.
- `phobosfix-03-01` CreateUnit-created Jumpjet units spawned in air pathfinding: Needs CreateUnit= on an AnimType (modded INI). 0.4.0.2 has CreateUnit, but no file in the CnCNet package sets CreateUnit= (grep: 0 files).
- `phobosfix-03-02` InsigniaFrames not updated for passengers / weapon-specific insignias: Needs InsigniaFrames / Insignia.Weapon tags (modded INI); no file in the CnCNet package sets InsigniaFrames (grep: 0 files). Drawing only.
- `phobosfix-03-03` Script action 18000 Local variable set doing nothing: 0.4.0.2 has the action (src/Ext/Script/Body.cpp:863), but it only runs from a map ScriptType using action 18000; none of the 580 package maps has an 18xxx script action.
- `phobosfix-03-04` Variable comparison trigger events 512-535 not reacting: Events exist in 0.4.0.2 (src/Ext/TEvent/Body.h), but only fire from map triggers using events 512-535; my scan of the package maps' [Events] found none (only Phobos event 602 in 2_unearthed.map).
- `phobosfix-03-05` Trigger action 504 op 8 assigns second variable instead of ~: Bug is present in 0.4.0.2 (src/Ext/TAction/Body.cpp:222 `case 8: nCurrentValue = nOptValue`), but needs a map trigger using action 504; package maps only use Phobos action 506, never 504.
- `phobosfix-03-06` NoQueueUpToEnter survivors return to entry location: NoQueueUpToEnter does not exist in 0.4.0.2 source (grep: 0 files); feature added after the shipped release.
- `phobosfix-03-07` DestroyAnim default owner: Phobos code path (AnimTypeExt::ProcessDestroyAnims, called from UnitClass ReceiveDamage) only runs for UnitTypes with DestroyAnim=; in the CnCNet package DestroyAnim= appears only on civilian BuildingTypes (vanilla building logic), never on a unit.
- `phobosfix-03-08` CreateUnit spawning on wall overlays with ConsiderPathfinding: Needs CreateUnit= + CreateUnit.ConsiderPathfinding on an AnimType (modded INI); not set anywhere in the CnCNet package.
- `phobosfix-03-09` Non-queue loading: tunnels needed InfantryAbsorb/UnitAbsorb: NoQueueUpToEnter (non-queue loading) does not exist in 0.4.0.2 source.
- `phobosfix-03-10` Non-queue loading: Grinding + Absorb buildings not found as bio-reactor: NoQueueUpToEnter (non-queue loading) does not exist in 0.4.0.2 source.
- `phobosfix-03-11` HoverLocomotorMakesWake / ShipLocomotorMakesWake wrong tag names: Tags do not exist in 0.4.0.2 source (grep: 0 files).
- `phobosfix-03-12` TiberiumEater.Display.Houses wrong tag name: TiberiumEater does not exist in 0.4.0.2 source (grep: 0 files).
- `phobosfix-03-13` LaserZAdjust changes drawing endpoint coordinates: LaserZAdjust does not exist in 0.4.0.2 source (grep: 0 files).
- `phobosfix-03-14` Multi-turret shot distribution with BurstPerTurret=1: BurstPerTurret does not exist in 0.4.0.2 source (grep: 0 files).
- `phobosfix-03-15` LaserThickness ineffective on IsHouseColor lasers after refactor: Regression from a post-0.4.0.2 refactor (0.5-alpha3 pre-release note); 0.4.0.2 code sets pLaser->Thickness correctly (src/Ext/Bullet/Body.cpp:220). Also needs LaserThickness=, which no package file sets.
- `phobosfix-03-16` Weapon-level AttackFriendlies broke Sonic attack cursor on parasitized allies: The buggy code (weapon-level AttackFriendlies, hook 0x700391 TechnoClass_MouseOverObject_AttackFriendlies) is not in 0.4.0.2: no hook at 0x700391/0x6F8A92/0x6F7EF4 in the shipped hook table; 0.4.0.2 only has 0x6FA467 TechnoClass_AI_AttackFriendlies. Vanilla behaviour is intact in the shipped build.
- `phobosfix-03-17` Non-vehicle parasites reading Parasite.AllowWaterExit from invalid memory (desync): Parasite.AllowWaterExit does not exist in 0.4.0.2 source (grep: 0 files), so the invalid read and its desync cannot occur in the shipped build.
- `phobosfix-03-18` ApproachTarget.StopWhenInRange issue: StopWhenInRange does not exist in 0.4.0.2 source (grep: 0 files).
- `phobosfix-03-19` Units on Unload mission ignore ReadyToNextMission.MovingCheck: ReadyToNextMission does not exist in 0.4.0.2 source (grep: 0 files).
- `phobosfix-03-20` WeaponType parsing from special global weapon keys: 0.5-alpha2 pre-release fix for develop-only parsing code; I found no corresponding global-weapon-key parsing in 0.4.0.2 source, and it would only matter for modded INI weapon keys.
- `phobosfix-03-21` Upgrade animations on pre-placed buildings not playing: 0.4.0.2 does have the upgrade-anim gate (0x45189D BuildingClass_AnimUpdate_Upgrades, keyed on BuildingExt PoweredUpToLevel), but it needs a map with pre-placed upgraded buildings: no package map has a [Structures] entry with upgrade count > 0, and PowersUpBuilding= exists only in 5 Survival maps for buildings built in-game. Drawing only. Could not pinpoint the exact develop fix commit (shallow clone).
- `phobosfix-03-22` JumpjetSpeed not updating after type conversion: Needs technotype conversion (Ares/Phobos Convert.* tags, modded INI); no Convert.* tag in the CnCNet package.
- `phobosfix-03-23` AIBiasSpawnCell only with more than one Construction Yard: AIBiasSpawnCell does not exist in 0.4.0.2 source (grep: 0 files).
- `phobosfix-03-24` AttachEffect recalculation during transfer between technos: 0.5-alpha2 pre-release fix to develop's rewritten TransferAttachedEffects (requiresRecalc flags); 0.4.0.2 has an older, simpler version (src/New/Entity/AttachEffectClass.cpp:896) without that code. AttachEffect is modded-only (used by 5 custom maps in the package, mostly self-owned glow effects that are never transferred).
- `phobosfix-03-25` Percentage-based superweapon timer display for short recharge: Percentage SW timer feature does not exist in 0.4.0.2 source (grep: 0 files).
- `phobosfix-03-26` TypeSelectUseIFVMode not working correctly: TypeSelectUseIFVMode does not exist in 0.4.0.2 source (grep: 0 files).
- `phobosfix-03-27` Building start facing logic default value: Building start facing logic (ConstructionStartFacing, src/Ext/Building/Hooks.cpp BuildingStartFacing region) does not exist in 0.4.0.2 source.
- `phobosfix-03-28` EnemyUIName on units disguised as enemy: Needs EnemyUIName= (modded INI); no file in the CnCNet package sets it (grep: 0 files). Tooltip text only.
- `phobosfix-03-29` Fallback order of damage source house in damage calculations: Fix is to develop-only ReceiveDamage code (pAttacker->Owner vs args->SourceHouse for CombatAlert, KillWeapon, etc.); 0.4.0.2's ReceiveDamage hooks have none of that logic, and its only SourceHouse uses are modded features (Shield, ReflectDamage, unit DestroyAnim).
- `phobosfix-04-01` Sync check freeze with looping anim Next: Buggy code (ComputeGameCRC replacement at 0x64731C/0x647684 in SyncLogging.cpp) exists only in develop, not in 0.4.0.2.
- `phobosfix-04-02` Reverted AI aircraft-without-free-docks fix: The reverted fix was added and removed during the 0.5 dev cycle (0.5-alpha2 notes); no such hook in 0.4.0.2 source or shipped hook table.
- `phobosfix-04-03` Message box overlay accepts mouse when input locked: MessageColumnClass is a develop-only feature; not present in 0.4.0.2.
- `phobosfix-04-04` Infantry/aircraft with Locomotor=Tunnel crash: Needs modded infantry or aircraft with the Tunnel locomotor; no such type in stock rules.
- `phobosfix-04-05` Hover units prevented from sinking: Regression from the develop-only height check in 0x737E2A (Sinkable_BridgeOrHeight) and the Sinkable dehardcode; 0.4.0.2's hook only checks OnBridge.
- `phobosfix-04-07` Tooltip power output ignores power enhancer: Only matters with Phobos PowerPlantEnhancer.* tags; none in the CnCNet rules.
- `phobosfix-04-09` Upgrade building power-enhancer effect uses parent only: Needs Phobos PowerPlantEnhancer.* tags; none in the CnCNet rules.
- `phobosfix-04-10` Turret shadow misplaced by TurretOffset scaling: Buggy code is in 0.4.0.2 (ApplyTurretOffset in 0x73C47A shadow hook) but turret shadows are only drawn with UseTurretShadow=yes / TurretShadow / DrawTurretShadow, none of which the CnCNet art or rules enable.
- `phobosfix-04-11` Warhead anim scatter vs Inviso 32-lepton scatter: Needs Phobos AnimList.ScatterMin/Max tags (default 0); not set in CnCNet rules.
- `phobosfix-04-13` Stats not recalculated on discarding self-owned AE: AttachEffect is a modder-only feature; no AE types in CnCNet rules.
- `phobosfix-04-14` Transferred AttachEffects do not recalc stats/tint: AttachEffect is a modder-only feature; no AE types in CnCNet rules.
- `phobosfix-04-15` OpenTopped change on convert does not move passengers: Needs type conversion (Ares/Phobos Convert tags) between OpenTopped and non-OpenTopped types; not in stock rules.
- `phobosfix-04-16` Shrapnel.AffectsBuildings hits own multi-cell building: Shrapnel.AffectsBuildings defaults to false and is not set in CnCNet rules.
- `phobosfix-04-17` AI ignores CanBeBuiltOn terrain cells: TerrainType CanBeBuiltOn defaults to false and is not set in CnCNet rules.
- `phobosfix-04-18` WeaponRange.AllowWeapons only supports listed weapons: AttachEffect tag; modder-only.
- `phobosfix-04-19` LimboTracker counts wrong when transport removed: Counts are wrong in 0.4.0.2, but the only readers (AutoDeath.TechnosExist/TechnosDontExist with limbo, SW aux techno checks) need modded tags.
- `phobosfix-04-20` AttachEffect RecreationDelay=0 also checks Delay: AttachEffect is a modder-only feature.
- `phobosfix-04-21` Building interceptors target during construction/selling: Interceptor is a modder-only Phobos feature; not set in CnCNet rules.
- `phobosfix-04-23` Percentage floats multiplied by extra 0.01: Bug is in 0.4.0.2 (Parser<float>::TryParse double-applies 0.01), but it only affects Phobos float-typed tags written with '%'; the CnCNet uimd.ini percentages (HarvesterCounter/PowerDelta conditions) are read through the game's own CCINIClass::ReadDouble.
- `phobosfix-04-25` Slaves go neutral on master sold, ignoring OwnerWhenMasterKilled: Only differs from vanilla when Slaved.OwnerWhenMasterKilled is set to a non-default value; default (killer) keeps vanilla behaviour and CnCNet rules do not set it.
- `interop-01-01` SW.ShowCameo / SW.ManualFire independent of SW.AutoFire: Modder-only: Ares SW.* tags not used in CnCNet rules; implemented as jumps patched into Ares.dll memory (AresBase+0x3A0B5, +0x35810).
- `interop-01-02` Global default value for KeepAlive: New modder feature, not a fix: adds [General] KeepAlive.* defaults via Phobos RulesExt/TechnoTypeExt and replaces an Ares function (AresBase+0x229F0).
- `interop-01-03` Ares tunnel buildings cannot unload via Deploy hotkey: Modder-only: needs Ares Tunnel= buildings, none in CnCNet rules.
- `interop-01-04` Vehicles keep firing/moving after driver killed: Modder-only: needs Ares KillDriver warheads, none in CnCNet rules; relies on Ares TechnoExt layout and several Phobos hooks.
- `interop-01-05` Ares Chrono Prisons / Abductors expansion: Modder-only new feature for Ares Abductor weapons, not in CnCNet rules.
- `interop-01-06` Ares Academy country-level filters: Modder-only new feature for Ares Academy buildings, not in CnCNet rules.
- `interop-01-07` InitialPayload passengers skip transport squad reachability check: Modder-only: needs Ares InitialPayload tags, none in CnCNet rules; AI team logic only.
- `interop-01-08` TerrainType Foundation=Custom: Modder-only new feature.
- `interop-01-10` SW.AllowAI per AI difficulty: Modder-only new INI option on Ares superweapon tags.
- `interop-01-11` Taking over Ares AlphaImage respawn logic: Already in shipped 0.4.0.2: 0x5F3E78 ObjectClass_AI_UpdateAlphaShape is in the shipped hook table and DEFINE_PATCH(0x5F3E70) is in 0.4.0.2 src/Misc/Hooks.AlphaImage.cpp; also needs Ares' internal AlphaExtMap.
- `interop-01-12` Ares type conversion not resetting barrel by FireAngle: Modder-only: needs Ares type conversion, not in CnCNet rules; visual only.
- `interop-01-13` Ares Flash.Duration cannot override repair flash: Modder-only: Flash.Duration warhead tag not used; the hook at 0x5F5480 defaults to 7 frames, same as vanilla, so no change in unmodded play.
- `interop-01-14` CloningFacility + WeaponsFactory building clones stuck vehicles: Modder-only: no vanilla building is both a cloning vat and a war factory; hook 0x4440B0 needs Phobos BuildingTypeExt and a replaced Ares function (AresBase+0x11860).
- `interop-01-15` Customize Ares radar jam logic: Modder-only new feature (Ares RadarJamRadius not in CnCNet rules).
- `interop-01-16` AltCameo not shown for buildings with UndeploysInto: Sidebar cameo display only, no simulation effect; implemented by replacing an Ares function in Ares.dll memory (AresBase+0x3E210) with Phobos TechnoTypeExt code.
- `interop-01-17` Survivors fail to spawn for non-probabilistic reasons: Fix is a full rewrite of Ares' SpawnSurvivors/EjectRandomly patched into Ares.dll (AresBase+0x47030, +0x450C0); the spawner's CnCNet build already reverts Ares' survivor hooks at 0x737F97 and 0x41668B (src/CnCNetYR/Misc.cpp), so vanilla survivor code runs for units and aircraft.
- `interop-01-18` Vehicle survivor spawns at wrong position: Same Ares EjectRandomly rewrite as interop-01-17; the Ares survivor path is already disabled in the spawner's CnCNet build (src/CnCNetYR/Misc.cpp).
- `interop-01-19` Explodes=yes building with Ares rubble blocks owner defeat: Needs Ares Rubble.* tags, none in CnCNet rules. Note the hook at 0x441C76 is unconditional and would delay removal of every Explodes=yes building by one frame (C4Timer 0 -> 1), so it is not a free import.
- `interop-01-22` Initial direction of buildings placed by Ares UnitDelivery: Modder-only: needs Ares UnitDelivery superweapon, not in CnCNet rules; requires a vtable patch inside Ares.dll (AresBase+0xA9F28) plus hook 0x440580.
- `interop-02-01` Customize whether transport keeps/kills passengers when driver killed: New feature on Ares KillDriver (modded warhead tag, Phobos INI options); not a fix and not reachable with vanilla rules.
- `interop-02-03` Crash after load when AlphaImage techno/anim converts to type without it: Needs Ares type conversion or an anim with AlphaImage chaining via Next plus a save/load; no such content in vanilla/CnCNet rules (AlphaImage only on static buildings). Implemented against Ares' AlphaExtMap inside Phobos Ext code.
- `interop-02-04` BombSight not updated on techno conversion: Only on Ares/Phobos type conversion (Convert.* tags), absent from the CnCNet package; lives in Phobos FootExt conversion code.
- `interop-02-05` EVA.Tag per country, EVAIndex kept after load: Ares EVA.Tag modder feature / Phobos feature extension; UI-audio only, not used by CnCNet.
- `interop-02-06` DisableWeapons.Duration interplay fixes: Ares DisableWeapons.Duration warhead tag is not present in the CnCNet package; modder-only.
- `interop-02-07` AuxBuilding / SW.Aux/NegBuildings count building upgrades: Feature change relevant only when a superweapon's aux building is a PowersUpBuilding upgrade; the package's only SW.AuxBuildings use (Survival map, GAOREP) is a normal building. Depends on Phobos SWTypeExt/HouseExt.
- `interop-02-08` Aux technos and TechLevel requirement of superweapon: New Phobos INI feature, not a fix.
- `interop-02-09` Export interface for external call: Phobos interoperability API for other DLLs; phobos-internal, no gameplay effect.
- `interop-02-10` MindControl.Permanent warhead can mute MindClearedSound: New option on Ares MindControl.Permanent (modded tag, not in package); audio only.
- `interop-02-11` Export interface for scenario local/global variables: Phobos interoperability API; phobos-internal.
- `interop-02-12` Infantry Convert.Deploy without IsSimpleDeployer: Ares/Phobos Convert.Deploy modder feature; not used by CnCNet.
- `interop-02-13` Missile.Raise applies to custom missiles: Phobos custom missile feature; modder-only.
- `interop-02-14` InitialPayload / Full=yes passengers skip auto death logic: Fix for Phobos' own AutoDeath feature (ScenarioExt::RegisterAutoDeath); phobos-internal, nothing to port without Phobos Ext.
- `interop-02-16` Allow InfantryTypes to use InitialPayload: Feature relaxation of an Ares restriction (Ares.dll patch base+0x49E08); no infantry carriers with InitialPayload in the package.
- `interop-02-17` ProjectileRange gets weapon range modifiers: Phobos re-implementation of Ares ProjectileRange tied to Phobos range modifiers; package maps only set ProjectileRange=0 (disabled).
- `interop-02-18` Customizable default for Warhead PreventScatter: New [CombatDamage] INI default, Phobos WarheadTypeExt/RulesExt; modder-only.
- `interop-02-19` Crash: Gunner unit firing Abductor weapon with Temporal warhead: Needs an Ares Abductor weapon on a Gunner=yes unit; no Abductor weapons in vanilla or the CnCNet package (hooks 0x4694B4, 0x7464F4, 0x735780 plus Ares.dll patch base+0x4CD70, all tied to Ares TechnoExt layout).
- `interop-02-20` IvanBomb.Detachable not respected correctly: Ares weapon tag IvanBomb.Detachable is not set anywhere in the package (default yes = vanilla behaviour); only matters when a mod sets it to no. No distinct implementation could be located by keyword in develop source.
- `interop-02-21` East-west facing laser fences function incorrectly: No LaserFence/LaserFencePost buildings exist in vanilla YR or the CnCNet package; modder-only. No distinct implementation could be located by keyword in develop source.
- `interop-02-22` Spotlights and transports interaction bug: Leftover Ares HasSpotlight spotlight when a unit enters a transport (develop calls Ares SetSpotlight from 0x6F6AC4 TechnoClass_Limbo and its Deactivate reimplementation); in the package HasSpotlight is only on buildings (GASPOT, CAGARD03), which cannot enter transports. Visual only.
- `new-01-01` Customized transport plane for teams: AI TeamType modder feature, needs new INI tags
- `new-01-02` Modify ammo on impact: New warhead tag, modder-only
- `new-01-03` Customize ivan bomb visibility: New INI customization (IvanIconVisibility / IvanBomb.Visibility); default keeps vanilla behaviour, not a fix
- `new-01-04` Mind-controlled Insignificant technos auto-target toggle: INI toggle AutoTarget.InsignificantWhenMindControlled; default true equals vanilla YR behaviour
- `new-01-05` AutoDeath based on power status and credits: Modder feature on Phobos AutoDeath system
- `new-01-06` Roof production anim: New BuildingType anim tag, modder-only visual
- `new-01-07` Customize whether unit exits from the roof: Per-type tag ExitThroughRoof; default equals vanilla
- `new-01-08` Customize psychic detector detectability: Per-type tag PsychicDetectable=true default equals vanilla
- `new-01-09` Cloak Enhancement: New modder cloak tags
- `new-01-10` Trigger action 513 set mission timer properties: New map trigger action, mapper feature
- `new-01-11` CanTargetHouses neutral extension: Extends Phobos-only weapon filter tag
- `new-01-12` Customizable infantry sequence rates: Modder art/rules customization
- `new-01-13` <Player @ X> as trigger owner on skirmish/multiplayer maps: New mapper feature, not a fix (develop: src/Ext/Trigger/Hooks.cpp 0x727292, 0x72652D, 0x7265F7, 0x725FC7; needs ScenarioExt map). Only matters for maps authored to use it; the object-owner half (0x50C186) is already in shipped 0.4.0.2
- `new-01-14` RANGE, CRITIMMUNE, CRITCHANCE promotion abilities: New veteran abilities for modders
- `new-01-15` Attached animation draw offset customizations: Modder visual tags
- `new-01-16` Draw offset rules for AttachEffect animations: Phobos AttachEffect system only
- `new-01-17` Temporal warhead building anim poweroff toggle: INI toggle Temporal.KillPoweredAnim; default true equals vanilla
- `new-01-18` Country-based attached effects: Phobos AttachEffect system only
- `new-01-19` Customizable crew type per country: Modder customization
- `new-01-20` Tiberium grow/spread on slopes: Per-Tiberium tag AllowRamps=false default equals vanilla
- `new-01-21` Customize IdleActionFrequency: Per-infantry modder tag, cosmetic
- `new-01-22` Enter the grinder voice: New voice tag, modder-only audio
- `new-01-23` Customize who sees map revealed by Sight: New tag RevealHouses; default team equals vanilla
- `new-01-24` Detonate ivan bomb on impact: New warhead tag, modder-only
- `new-01-25` MissileSafetyAltitude / MissileKeepTargetCoord: Per-projectile customization; defaults equal vanilla
- `new-01-26` DefaultToGuardArea per gunner mode: Modder tag for Gunner=yes units
- `new-01-27` Attach effect when weapon fires: Phobos AttachEffect system only
- `new-01-28` Hotkey: cycle through current selection: New UI hotkey feature, not a fix; would need a keyboard command + client hotkey entry
- `new-01-29` Hotkey: cycle through types in selection: New UI hotkey feature, not a fix
- `new-01-30` Type order / selection summary for type cycle: Customization of the new hotkey feature
- `new-01-31` AttachEffect CumulativeAnimations increment: Phobos AttachEffect system only
- `new-01-32` Vanilla action script target specification: AI script authoring convenience, modder/mapper
- `new-01-33` Global default for ShouldUseCellDrawer: Modder visual default
- `new-01-34` NoAmmoWeapons tag: New modder tag
- `new-01-35` CanTarget.DriverKilled weapon filter: Needs Ares driver-killed logic + new tag, modder-only
- `new-01-36` Jumpjet vehicle crash turn rate: Modder customization, cosmetic
- `new-01-37` Customize insignias palette: Modder visual customization
- `new-01-38` Deployable infantry Convert.Deploy without deploy sequence: Relies on Ares Convert.Deploy tag, modder-only
- `new-01-39` Tag transfer to thief/pilot/passenger on unit destruction: Map tag/trigger customization (Survivors.ReplaceTagTo); affects scripted maps/campaign only, not competitive MP
- `new-01-40` Building placing and deploying logic enhancement: Large opt-in feature (ExtendedBuildingPlacing=false default) changing gameplay, heavily Ext-dependent; not a fix
- `new-01-41` Improvements to stationary unit logic: Only affects Speed=0 / MovementRestrictedTo units; no such player units in unmodded YR
- `new-01-42` Light flash toggle for particle alpha images: Local visual toggle feature
- `new-01-43` IsSimpleDeployer deploy on passable buildings toggle: Modder customization tag
- `new-01-44` Preserve whitespace in CSF: Opt-in RA2MD.INI text formatting toggle, default off; cosmetic
- `new-01-45` AltPalette anim remap invoker house fallback: Modder visual toggle
- `new-01-46` Arcing projectile building foundation rangefinding toggle: Customization; default Arcing.ConsiderBuildingFoundation=false keeps vanilla, enabling would be a balance change not a fix
- `new-01-47` Negative damage for PenetratesIronCurtain/ForceShield: Extends Phobos/Ares-only warhead tags
- `new-01-48` Power plant enhancers affect units: Phobos PowerPlantEnhancer feature only
- `new-01-49` Global defaults for Wake.Grapple / Wake.Sinking / FallingDownDamage.Water: Defaults for Phobos-only tags
- `new-01-50` Techno power overrides for AI budgeting: New AI modder tags
- `new-01-51` Control of AI base plan rebuilding: New AI modder tags
- `new-01-52` AI script action 10105 Repair Building at Waypoint: New AI script action for modders
- `new-01-53` Health bar drawing with pip transparency fade: Extension of Phobos extended health bar feature, cosmetic
- `new-02-01` Strafing weapon range check customization: Modder feature: per-weapon strafing tags, no effect on vanilla rules.
- `new-02-02` Waypoints, area guard and attack move with aircraft (ExtendedAircraftMissions): New behaviour, not a bug fix. Gated by [General] ExtendedAircraftMissions=false (default off); every hook in src/Ext/Aircraft/Hooks.cpp for it reads AircraftTypeExt/RulesExt. Large port that would change aircraft balance.
- `new-02-03` Enhanced Straight trajectory: Modder feature: Phobos trajectory system, needs Trajectory= tags.
- `new-02-04` Building production queue: QoL feature, not a fix. Gated by [General] BuildingProductionQueue=false (default off); changes build-queue gameplay.
- `new-02-05` Custom exit cell for infantry factory: Modder feature: BarracksExitCell tag, unset means vanilla behaviour.
- `new-02-06` Vehicles keep target when issued move command: Modder feature: KeepTargetOnMove=false per VehicleType by default.
- `new-02-07` Skip anim delay for burst fire: Modder feature: artmd IsAnimDelayedBurst tag.
- `new-02-08` Power drain for units: Modder feature: gated by UnitPowerDrain=false by default.
- `new-02-09` New Parabola trajectory: Modder feature: Phobos trajectory system.
- `new-02-10` Type select for buildings: QoL feature, not a fix. Gated by [General] BuildingTypeSelectable=false (default off); docs say it needs Ares.
- `new-02-11` Raise alert when technos are taking damage: New UI feature, not a fix. Gated by [AudioVisual] CombatAlert=false (default off).
- `new-02-12` Enhanced Bombard trajectory: Modder feature: Phobos trajectory system.
- `new-02-13` Toggle waypoint for building: New feature, not a fix. Gated by [General] BuildingWaypoints=false (default off).
- `new-02-14` Bunkerable checks dehardcode: Modder feature: BunkerableAnyway=false per VehicleType by default.
- `new-02-15` No turret unit turn to the target: Behaviour tweak, not a fix. Gated by NoTurret.TrackTarget=false (default off).
- `new-02-16` Damage multipliers: Modder feature: new rules tags for damage scaling.
- `new-02-17` Customizable duration for electric bolts: Modder feature: visual weapon tag.
- `new-02-18` Customizable FLH tracking for electric bolts: Modder feature: visual weapon tag.
- `new-02-19` Extended gattling rate down logic: Modder feature: RateDown.* tags, defaults reproduce vanilla.
- `new-02-20` Sell or undeploy building on impact: Modder feature: warhead BuildingSell/BuildingUndeploy tags, default false.
- `new-02-21` No rearm and reload in EMP or temporal: Modder feature: NoRearm.*/NoReload.* default false; a balance change, not a fix.
- `new-02-22` Recount burst index on weapon change: Modder feature: gated by RecountBurst=false by default.
- `new-02-23` Shield armor inheritance customization: Modder feature: needs the Phobos shield system.
- `new-02-24` Damaged unit image changes: Modder feature: visual, needs new type tags.
- `new-02-25` Customizable spawns queue: Modder feature: new spawner tags.
- `new-02-26` Initial spawns number: Modder feature: new spawner tag.
- `new-02-27` Override target under EMP attack behavior: Modder feature: ForceWeapon tags; vanilla has no EMP.
- `new-02-28` Aircraft spawner recycling improvements: Modder feature: new spawner tags (offset, animation).
- `new-02-29` Technos keep distance after firing (KeepRange): Modder feature: KeepRange=0 by default, AllowAI/AllowPlayer default false.
- `new-02-30` Projectile subject to ground check before firing: Modder feature: SubjectToLand/Water/Ground projectile tags, unset means vanilla.
- `new-02-31` Delay automatic attack on the controlled unit: Modder feature: MindControl.ThreatDelay=0 by default; a balance change, not a fix.
- `new-02-32` Parabombs: Modder feature: new weapon tag.
- `new-02-33` Sinkability and sinking speed customization: Modder feature: Sinkable/SinkSpeed tags, defaults reproduce vanilla.
- `new-02-34` Fast access vehicle: Modder feature: NoQueueUpToEnter/Unload=false by default; a balance change.
- `new-02-35` Laser, electric bolt and rad beam scatter: Modder feature: new weapon tags.
- `new-02-36` Airburst weapon coordinate and effect customizations: Modder feature: Airburst/Splits tags; not treated as a fix for vanilla CnCNet rules.
- `new-02-37` AlternateFLH on-turret toggle: Modder feature: artmd tag affecting visual firing offsets only.
- `new-02-38` Fire weapon when Warhead kills something: Modder feature: new warhead tag.
- `new-02-39` Prone speed customization: Modder feature: defaults (0.67 / 1.5) reproduce vanilla.
- `new-02-40` Damaged speed ratio customization: Modder feature: default 0.75 reproduces vanilla.
- `new-02-41` Customize overpower logic: Modder feature: defaults reproduce vanilla overpower thresholds.
- `new-02-42` Promotion animation deglobalization: Modder feature: visual, new tags.
- `new-02-43` Enhanced reveal and gap warhead: Modder feature: new warhead tags.
- `new-02-44` Forcing specific weapon by range and target type: Modder feature: ForceWeapon tags.
- `new-02-45` Jumpjet tilts while moving: Visual feature gated by [AudioVisual] JumpjetTilt=false (default off).
- `new-02-46` Spawned aircraft facing to match turret toggle: Modder feature: new spawner tag.
- `new-02-47` Removed dependency on blowfish.dll: Already in the spawner branch (src/Misc/Blowfish/Hooks.Blowfish.cpp embeds the Blowfish engine); startup-only, no gameplay effect. Shipped 0.4.0.2 still loads the DLL via 0x6BEDDD / 0x437F6E.
- `new-02-48` Warhead that can not kill: Modder feature: new warhead tag.
- `new-02-49` Customize parasite culling targets: Modder feature: new tag, unset means vanilla.
- `new-02-50` Overload characteristic dehardcoded: Modder feature: per-type Overload.* tags default to the vanilla [CombatDamage] values.
- `new-02-51` RadarInvisible for non-enemy house: Modder feature: RadarInvisibleToHouse default reproduces vanilla.
- `new-02-52` Pips.HideIfNoStrength and SelfHealing.EnabledBy for shields: Modder feature: needs the Phobos shield system.
- `new-02-53` Customize harvester dump amount: Modder feature: HarvesterDumpAmount=0.0 by default means vanilla.
- `new-03-01` Select box logic: Modder UI feature
- `new-03-02` Customize airstrike targets: Modder INI feature (AllowAirstrike / AirstrikeTargets)
- `new-03-03` Aggressive attack move mission: New opt-in modder logic
- `new-03-04` Amphibious access vehicle: New opt-in modder logic
- `new-03-07` Passenger-based insignias: Modder visual feature
- `new-03-08` InsigniaType: Modder visual feature
- `new-03-09` Tiberium eater logic: New modder logic
- `new-03-10` Customize bridge falling damage: Modder INI customisation; defaults keep vanilla behaviour
- `new-03-11` Dehardcoded 255 limit of OverlayType: Only matters for mods/maps with more than 255 overlay types; vanilla rules unaffected
- `new-03-12` Customizable airstrike flare colors: Modder visual feature
- `new-03-14` Exclusive SuperWeapon Sidebar: Opt-in UI feature
- `new-03-15` Customize aircraft attack scatter: Opt-in INI customisation; default (AircraftFiringForceScatter=true) is vanilla behaviour
- `new-03-16` Customizable garrison and bunker properties: Modder INI feature
- `new-03-17` Disable DamageSound for buildings: Modder INI feature, default off
- `new-03-18` Power plant damage factor: Modder INI feature, default 1.0 is vanilla
- `new-03-19` Crater anim destroying tiberium toggle: Modder INI feature, default is vanilla
- `new-03-20` Weapon target filtering by health percentage: Modder INI feature
- `new-03-21` Turretless shape vehicle FireUp: Modder feature
- `new-03-22` Infantry IsGattling support: Modder feature
- `new-03-23` New digital display InfoTypes: Modder UI feature
- `new-03-24` Targeting limitation for berzerk technos: Opt-in INI customisation; default BerzerkTargeting=all is vanilla
- `new-03-25` Fake digital display health at disguise: Depends on Phobos digital display, modder feature
- `new-03-26` Warhead activation health thresholds: Modder INI feature
- `new-03-27` Engineer repair limit and sound: Modder INI feature
- `new-03-28` Debris trailer anim spawn delay: Modder visual customisation
- `new-03-29` Display banner: Map scripting feature
- `new-03-30` Refineries with multiple ActiveAnims: Modder art feature, default off
- `new-03-31` Electric/RadBeam trail for laser tails: Modder visual feature
- `new-03-32` DebrisMinimums: Modder INI feature
- `new-03-33` Attack move follow / without weapon: Opt-in modder logic
- `new-03-34` Ground line for select box: Modder UI feature
- `new-03-35` Multi-weapon support: Modder feature
- `new-03-36` Task subtitles in middle of screen: Campaign UI option
- `new-03-37` Event 606 AttachEffect: Map trigger for Phobos AttachEffect system
- `new-03-38` Linked superweapons: Modder feature
- `new-03-39` Delayed fire weapons: Modder feature
- `new-03-40` Burst without delay: Modder feature
- `new-03-41` Target scanning delay customization: INI tuning knobs; defaults equal the vanilla delays
- `new-03-43` Damaged aircraft image changes: Modder visual feature
- `new-03-44` Attached animation position customizations: Modder visual feature
- `new-03-45` SkipCrushSlowdown for Accelerates + CrusherAll bug: Bug needs Accelerates=true with MovementZone=CrusherAll; the only vanilla CrusherAll unit (BFRT) has Accelerates=false in the CnCNet rulesmd.ini, and the flag defaults off (hooks 0x4B1146 / 0x6A0809, not in shipped 0.4.0.2)
- `new-03-46` Automatic conversion based on ammo: Modder feature
- `new-03-47` Multi VoiceAttack: Modder audio feature
- `new-03-48` Customize squid grapple animation: Modder visual feature
- `new-03-50` Turret response after losing target: Modder INI feature
- `new-03-51` Reverse engineer warhead: Modder feature
- `new-03-52` AI base construction modification: Opt-in AI rules flags under [AI]; defaults are vanilla behaviour, AI-only
- `new-03-53` Jumpjet climbing logic enhancement: Opt-in INI behaviour change (all three flags default false), not a bug fix
- `new-04-01` Restore turret recoil effect: Visual modder feature, needs TurretRecoil=yes per VehicleType (default no).
- `new-04-02` Customize projectile initial facing: Modder INI customization of projectile facing.
- `new-04-03` Health bar permanently displayed: Optional UI feature (HealthBar.Permanent default false), not a fix.
- `new-04-04` IsSimpleDeployer facing/deploy check and deploy anims: Modder customization (all new tags default off); full reimplementation of UnitClass simple deploy at 0x739AC0/0x739CD0 tied to UnitExt/UnitTypeExt timers; no vanilla YR exploit closed.
- `new-04-05` Ammo-based deploy customizations expanded: Modder feature needing Phobos ammo deploy tags.
- `new-04-06` Randomized anims for several behaviors: Modder visual feature.
- `new-04-07` Shield respawn animation and weapon: Phobos shield system only.
- `new-04-08` Customize chained wall damage: Balance customization ([CombatDamage] AdjacentWallDamage default 200 = vanilla); not a bug.
- `new-04-10` Unlimbo Detonate warhead: New warhead feature for modders.
- `new-04-11` Attack and damage technos underground: New modder weapon/warhead feature.
- `new-04-12` Fast access structure: Internal/performance data-structure change in Phobos, not portable as a fix.
- `new-04-13` Toggle off laser trail and shake effects: Phobos feature toggles (laser trails are Phobos-only).
- `new-04-14` Dehardcode warhead anim ZAdjust: Visual modder customization, default -15 = vanilla.
- `new-04-15` Interceptor scan delay and cylindrical rangefinding: Phobos Interceptor logic only.
- `new-04-16` Allow deploy controlled MCV: Design/balance toggle ([General] AllowDeployControlledMCV default false = vanilla); vanilla restriction is intended, not a bug.
- `new-04-17` Customize if cloning needs power: Per-building modder tag overriding an Ares behaviour.
- `new-04-18` AttachEffect target filtering: Phobos AttachEffect system only.
- `new-04-19` Customize type selection for IFV: Optional QoL selection feature (TypeSelectUseIFVMode default false), not a fix; needs TechnoTypeExt WeaponGroupAs data and overlaps Ares hooks at 0x732C30/0x7327AA.
- `new-04-20` CellSpread in cylinder shape: Modder warhead tag.
- `new-04-21` CellSpread air/floor victim check: Modder warhead tag.
- `new-04-22` OpenTopped range/damage customization for passengers: Modder customization.
- `new-04-23` AutoDeath upon ownership change: Phobos AutoDeath feature.
- `new-04-24` Script action 14004: New AI script action for mappers.
- `new-04-25` Merge AOE damage to buildings into one: Modder warhead tag, changes damage model; default off.
- `new-04-26` RadioLink owner sync toggle: Customization; default true = vanilla behaviour.
- `new-04-27` Per-target warhead effects apply timing: Phobos warhead feature toggle.
- `new-04-28` Extra range for chasing and pre-firing: Modder weapon tags.
- `new-04-29` TeamMember.ConsideredAs for team recruiting: AI modder tag.
- `new-04-30` Map actions 511/609/610: New map trigger actions for mappers.
- `new-04-31` Exclude technos from base center calculation: Modder tag.
- `new-04-32` Weapon AttackFriendlies / AttackCursorOnFriendlies: Modder weapon tags.
- `new-04-33` Attack non-threatening structures extensions: Modder tags.
- `new-04-34` Mind controlled unit size: Modder tag.
- `new-04-35` Deploy priority filtering: Modder/QoL tag, default off.
- `new-04-36` Weapon target filter by veterancy: Modder weapon tag.
- `new-04-37` Warhead effect filter by veterancy: Modder warhead tag.
- `new-04-38` Vehicle deployment enhancement: Modder tags (Deploy.SkipPassengerUnload etc., default false).
- `new-04-39` ProductionAnim for infantry/building factories: Art feature; vanilla YR barracks/conyard-less factories define no such anims, visual only.
- `new-04-40` Adjacent.Disallowed extra settings: Phobos build-area feature.
- `new-04-41` FactoryPlant.MaxCount: Modder tag, default -1 = no cap (vanilla).
- `new-04-42` Power plant enhancer max amount: Phobos feature.
- `new-04-43` Return warhead: New modder warhead.
- `new-04-44` AllowBerzerkOnAllies: Customization, default false = vanilla.
- `new-04-45` Weapon can target iron-curtained technos toggle: Modder weapon tag.
- `new-04-46` Customizable disk drain logic: Modder customization.
- `new-04-47` Customizable paradrop missions: Customization; changes paradropped vehicle default mission for AI only (Hunt) - design tweak, not a fix.
- `new-04-48` Customizable paradrop delay: Customization, default 5 = vanilla.
- `new-04-49` PowerSurplus.ScaleToDrainAmount: AI tuning option, needs EnablePowerSurplus (default off).
- `new-04-50` Global default for DefaultToGuardArea: Modder global default, false = vanilla.
- `new-04-51` Weapon range finding in cylinder: Modder tag.
- `new-04-52` Penetrates damage on transporter: Modder warhead feature.
- `new-04-53` LimboKill amount limit: Phobos superweapon LimboDelivery feature.
- `new-05-01` Techno target scan/guard range customizations: Modder tags (MaxGuardRange/AreaGuardRange) per TechnoType; no effect without INI.
- `new-05-02` Particle when terrain spawns tiberium: Modder visual feature, INI tag required.
- `new-05-03` Jumpjet climbing ignore building height: Opt-in behaviour change (JumpjetClimbIgnoreBuilding, default false); not a fix.
- `new-05-04` SuperWeapon timer as percentage: Optional UI feature, INI gated.
- `new-05-05` Customize parasite particle system: Modder visual customization.
- `new-05-06` Taunt warhead: New modder warhead logic.
- `new-05-07` Custom hover vehicle shutdown drowning death: Modder customization; needs INI tags.
- `new-05-08` SHP turret *tur.shp support: Modder art feature.
- `new-05-09` CurleyShuffle per AircraftType: Per-type override of an existing global flag; modder only, defaults to vanilla.
- `new-05-10` Customize which parasite a warhead removes: Modder warhead tag.
- `new-05-11` Shield ArmorMultiplier toggle: Depends on Phobos shield system; modder only.
- `new-05-13` Default mirage disguise per VehicleType: Modder customization.
- `new-05-14` Jumpjet properties on locomotor warhead: Modder warhead tags.
- `new-05-15` Power plant enhancer effect range: Modder feature on Phobos/Ares logic.
- `new-05-16` Harvester counter colour per side: Phobos UI feature customization.
- `new-05-18` Extra threat: Modder AI/targeting tag.
- `new-05-19` Walk locomotor wake anim: Modder visual customization.
- `new-05-20` Updateable firing anim: Modder visual feature.
- `new-05-21` Hotkey to deselect object from selection: New UI command (QoL feature), not a fix; needs Phobos command/keyboard plumbing.
- `new-05-22` Splits target selection customizations: Modder projectile tags.
- `new-05-23` Togglable auto repairing: Opt-in gameplay feature (ExtendedPlayerRepair, default false); not a fix.
- `new-05-24` OpenTopped.AllowFiringIfAttackedByLocomotor: Modder toggle; default true keeps vanilla behaviour. Sits in 0x6FC5C7 TechnoClass_CanFire_OpenTopped, which shipped Phobos 0.4.0.2 already hooks.
- `new-05-25` Framework for dynamic sight: Phobos-internal framework for modder features.
- `new-05-26` Customize HarvesterLoadRate: Per-unit modder tag; defaults to vanilla global.
- `new-05-27` ShrapnelWeapon multi-hit buildings toggle: Modder toggle; no ShrapnelWeapon issue in vanilla rules by default.
- `new-05-28` Laser Z-adjust: Modder visual tag.
- `new-05-29` Customize HarvesterDumpRate: Per-unit modder tag; defaults to vanilla global.
- `new-05-30` DisplayIncome interval: Customization of a Phobos-only feature.
- `new-05-31` Electric bolt Z-adjust: Modder visual tag.
- `new-05-32` EBolt building Z-depth clamp toggle: Modder visual toggle.
- `new-05-33` Bolt.ZAdjust for LaserTrailType ebolt: Phobos laser trail feature customization.
- `new-05-34` Harvester counter display modes: Phobos UI feature customization.
- `new-05-35` Armed building guard retry delay: Modder tuning tags; unset keeps vanilla delay.
- `new-05-36` Temporal warhead ratio and bonus: Modder warhead toggles.
- `new-05-37` AE DiscardOn=move destination check: Phobos AttachEffect customization.
- `new-05-38` DeploySound on sidebar Deploy click: Only makes [AudioVisual] DeploySound get parsed (src/Ext/Rules/Body.cpp); CnCNet rulesmd.ini leaves that key blank, so nothing would play. Local audio only.
- `new-05-39` RemoveMindControl mute MindClearedSound: Phobos warhead feature customization.
- `new-05-40` ExtraWarheads weight selection: Phobos modder feature.
- `new-05-41` Building turret idle/firing/low power animations: Modder art feature.
- `new-05-42` Trigger action 512 Set Follower: New map action for mappers.
- `new-05-43` Dynamic team delays: AI modder customization, INI tags required.
- `new-05-44` Animation theater/tile palette customization: Modder art tag.
- `new-05-45` Parasite.AllowWaterExit: Modder toggle; unset keeps vanilla parasite unlimbo behaviour.
- `new-05-46` Warhead only affects invoker: Modder warhead tag.
- `new-05-47` Shrapnel creation vs parent warhead target check: Modder toggle on Phobos logic.
- `new-05-48` Animation transparency customization: Modder visual tags.
- `new-05-49` Tiled drawing interval and centering: Modder visual tags.
- `new-05-50` FlyNoWobbles: Modder visual toggle; unset keeps vanilla.
- `new-05-51` Fly locomotor landing animation: Modder visual tag.
- `new-05-52` Infantry type conversion on deploy/undeploy: New modder logic.
- `new-05-53` BannerType ClampToScreen: Customization of Phobos-only banner feature.
- `new-06-02` Tank Bunker foundation and state update delay improvements: Hooks (0x447BE3, 0x459069, 0x459101, 0x4593C7, 0x4596EC) only act on odd-width foundations; CnCNet artmd.ini has [NATBNK] Foundation=2x2. Update delay (0x44C976) is a modder tag defaulting to vanilla 15.
- `new-06-03` Custom cruise missiles: Modder feature, new INI tags.
- `new-06-04` Allow chat box in singleplayer: Singleplayer only.
- `new-06-05` Recipient-specific message and EVA on superweapon activation: Modder feature, new INI tags.
- `new-06-06` Toggle for SecondaryFire/SecondaryProne on water: Infantry animation sequence selection with modder toggle; not a multiplayer bug or exploit.
- `new-06-07` Allow beacon placement hotkey in single player: Singleplayer/skirmish only, default off.
- `new-06-09` Customize the step limit of the credits indicator: UI customization.
- `new-06-10` Disable the credits indicator smooth transition: UI customization.
- `new-06-11` selling/undeploying/harvesting conditions for DiscardOn: Phobos AttachEffect feature; phobos-internal.
- `new-06-12` Reinforcement aircraft spawn customizations: Modder tags; the always-on part (spawn facing target instead of north) is cosmetic/behaviour tweak, not a bug fix.
- `new-06-13` ZAdjust for Projectiles: Modder feature, drawing only.
- `new-06-14` Adjust recruitable status on team member discharge: AI scripting option, default off.
- `new-06-15` Passenger fire-out while transport moving customization: Modder feature.
- `new-06-16` RA1-style multi-turret and multi-barrel: Modder feature.
- `new-06-17` Allow laser drawing position update: Modder feature, drawing only.
- `new-06-18` NoQueueUpToEnter boarding distance: Modder feature on a Phobos tag.
- `new-06-19` Extension system internals rework: Phobos-internal refactor.
- `new-06-20` Customize the initial facing of buildings: Modder feature.
- `new-06-22` Common Controls v6 visual styles: Cosmetic dialog styling via Phobos's embedded manifest; not a fix.
- `new-06-23` Global default for LeptonMindControlOffset / MindControlRingOffset: Modder feature.
- `new-06-24` Customize crash spin multiplier: Modder feature.
- `new-06-25` AutoDeath trigger in Limbo toggle: Phobos AutoDeath feature; phobos-internal.
- `new-06-26` Passengers.SyncOwner.RevertOnExit vs AutoDeath.OnOwnerChange: Phobos-internal feature interaction.
- `new-06-27` Show game time: Optional UI overlay (RA2MD.ini ShowGameTime, default off); new feature, not a fix.
- `new-06-28` Toggle for landing direction following PoseDir: Modder toggle.
- `new-06-29` Separate PoseDir for production and field landing: Modder tags compensating for Phobos's own PoseDir change.
- `new-06-30` Change target owner on warhead impact: Modder feature.
- `new-06-31` Hotkey to select captured units: New optional hotkey; feature, not a fix.
- `new-06-32` TerrainType IsPassable/CanBeBuiltOn defaults by SpawnsTiberium: Modder feature on Phobos tags.
- `new-06-33` Customize reveal radius of RevealToAll: Modder feature.
- `new-06-34` Set sidebar tab by selecting factory: Optional UI convenience; feature, not a fix.
- `new-06-35` Customize whether aircraft is a cargo plane: Modder feature.
- `new-06-36` Keep Syringe open until the game exits: Phobos-internal: lives inside #ifdef DEBUG debugger-detach code in src/Phobos.Ext.cpp; no gameplay effect.
- `new-06-37` Drop crates on death: Modder feature.
- `new-06-38` Script action 600 Configure Drop Crate: Modder AI script action.
- `new-06-39` DeployFire supports buildings: Modder feature.
- `new-06-40` Automatic conversion based on health: Modder feature.
- `new-06-41` ammo/health/mission/landtype/sequence conditions for DiscardOn: Phobos AttachEffect feature; phobos-internal.
- `new-06-42` Berzerk / Psychedelic duration stacking customization: Modder option; default keeps vanilla override behaviour.
- `new-06-43` Restored ScriptType action 24 Play speech: AI script action unused by vanilla YR scripts.
- `new-06-44` SkipMapSelect enhancement: Campaign only.
- `new-06-45` Stop immediately when target enters range during ApproachTarget: Opt-in behaviour change (ApproachTarget.StopWhenInRange default false, hook 0x4D5A34, needs TechnoTypeExt); alters unit micro rather than fixing a bug.
- `new-06-46` Keep pursuing target during ApproachTarget: Per-type modder option, default off.
- `new-06-47` Warhead can prevent crew escape: Modder feature.
- `new-06-48` Disable AlphaImage during buildup: Modder option, default off, drawing only.
- `new-06-49` Reload speed adjustment on promotion: Modder feature.
- `new-06-50` (Pre)ProductionAnim support for Powered keys: Modder feature.
- `new-06-51` Cancel planning nodes when entering a transport: Opt-in toggle ([General] Passengers.KeepPlanningNode, default true = vanilla).
- `note-01` Process note: one stray scratch file was created: While listing hooks I accidentally redirected output to C:/Users/RAZER/AppData/Local/Temp/claude/s/654722168585/scratchpad/work/_dev_hooks_x.txt (a hook list, scratchpad only). This broke the no-create rule; I left it in place rather than delete it. No repository or project file was touched.
- `note-02` Limits of the source sweep: Develop has about 940 hooks/patches whose address and name are both absent from 0.4.0.2. I read every one in Hooks.BugFixes.cpp and about 75 elsewhere chosen by name; the rest were triaged by hook name only, so an unnamed always-on fix inside a feature file could have been missed.
- `fil-003` Spawned missile target glitch (MissileSpawnAttackCell): Already in shipped 0.4.0.2 at 0x6B75AC including the building exception; develop only adds an INI switch to turn it off.
- `fil-000` Disguised infantry insignia: Bullet already present in 0.4.0.2 docs (reworded in develop); Phobos insignia feature, not a new fix.
- `fil-007` Amphibious harvesters cannot return to WaterBound refineries: Already in shipped 0.4.0.2 (0x73ED66 UnitClass_Mission_Harvest_PathfindingFix); also modder-only.
- `fil-017` TrailerAnim position wrong in VoxelAnim: Not in 0.4.0.2 (develop 0x74A70E VoxelAnimClass_AI_Trailer), but no voxel anim in the CnCNet artmd.ini uses TrailerAnim (only SHP anims DBRIS*/MET*); visual, modder-only.
- `fil-092` OpenTopped passengers respect weapon FireWhileMoving: Only weapon with FireWhileMoving=no in CnCNet rulesmd.ini is DiskDrain, which no passenger uses; depends on Phobos TechnoTypeExt/RulesExt flags; modder-only.
- `fil-091` DeploySound played when clicking sidebar Deploy: Needs [AudioVisual] DeploySound parsed by Phobos; the key is blank in CnCNet rulesmd.ini; audio only.
- `fil-004` Restore [AI] PowerSurplus: Gated by [AI] EnablePowerSurplus, default off, not set in the CnCNet package; AI-only and needs Phobos HouseExt/RulesExt.
- `fil-126` Passengers.KeepPlanningNode: New option to clear planning nodes on boarding; default keeps current behaviour; not a fix.
- `fil-modder` ReloadInTransport, ApplyModifiersOnNegativeDamage, Infantry IsGattling, ProductionAnim for other factories, AuxBuilding upgrades, (Pre)ProductionAnim Powered keys: New INI features that do nothing with unmodded rules.
- `fil-107` Tiberium veins overlay palette: Veins/Veinhole Monster are not used in YR multiplayer; visual only.
- `fil-interop-modder` Ares interop bullets: Convert.Deploy cursor/crash/infantry, type-conversion barrel and BombSight, Flash.Duration, CloningFacility+WeaponsFactory, AltCameo with UndeploysInto, Explodes+rubble, UnitDelivery facing, AlphaImage after load, EVA.Tag, DisableWeapons.Duration, SW.AuxBuildings upgrades, custom cruise missiles, InitialPayload (infantry and reachability), ProjectileRange modifiers, Warhead.PreventScatter default, SW.ShowCameo/ManualFire, Ares tunnel unload, driver-killed vehicles, TerrainType Foundation=Custom, Gunner+Abductor+Temporal crash, SW.AllowAI per difficulty: All need Ares/Phobos INI tags that unmodded CnCNet rules do not set (or are save/load only).
- `src-stop-bridge` Stop command above elevated bridge (0x4C752A jump): 0.4.0.2 already ships the Stop fix (0x4C75DA hook plus jump at 0x4C756B); develop only moves the jump start to 0x4C752A and tweaks aircraft/jumpjet handling. What the extra skipped bytes do could not be established without disassembly.
- `src-kickout` War factory kick-out of stuck units (0x44E202, 0x44E260, 0x44955D): 0.4.0.2 already has an older implementation (0x450248 BuildingClass_UpdateFactory_KickOutStuckUnits, 0x4444A0); develop is a rework, not a new fix.
- `src-infdeath9` InfDeath=9 height check patch 0x518000: Same fix is in 0.4.0.2 as a jump at 0x517FF5; develop only changed the patch form to coexist with an Ares hook.
- `src-scatter` Elite units scatter uncontrollably (0x481778): Identical hook is already in shipped 0.4.0.2.
- `src-teleport-makeroom` TeleportLocomotion MakeRoom cell/destination fixes (0x7184CE, 0x7185DA): Implementation of the already-covered ChronoSphere cell 0,0 fix (vanilla-07-01).
- `src-aircraft` Aircraft always-on patches 0x4CF033, 0x4179E2, 0x419EF6, 0x41874E/0x418544, 0x418CF3: Part of the Extended Aircraft Missions / no-airport area guard cluster (changelog 'New' entries, new-04-09 covered); their standalone effect on vanilla aircraft could not be established without disassembly.
- `src-particle-load` ParticleSystem owner house not swizzled on load (0x62FFBB): Save/load only; not applicable to multiplayer.
- `src-fire-particles` Fire particles blocked from moving upwards (0x62D672): No fire-particle weapons in unmodded YR multiplayer; visual/modder-only.
- `src-slaves` Slaves handed to neutral when master sold (0x6B0BA4): Fixes a regression in Phobos' own Slaved.OwnerWhenMasterKilled hook (0x6B0B9C, shipped); develop restores the vanilla fallback, so the fix belongs in Phobos, not the spawner.
- `src-temporal-poweredanim` Powered anim stops under temporal (0x454BF1): Gated by Phobos [General] Temporal.KillPoweredAnim; visual.
- `src-gadget` GadgetClass destructor clears hovered-gadget pointer (0x4E13B2, 0x4E1A84): Sits in Phobos' new sidebar buttons region; protects Phobos' own gadgets.
- `src-misc-feature-hooks` Other new hooks read: UnitClass_ReceiveDamage_SkipExplode, ResetFiringFrame, ApproachTarget StopWhenInRange/PursuitTarget, MegaMission_MoveCommand, FootClass_PointerGotInvalid, skip random scatter 0x469AC1, AdjacentWallDamage, TemporalUnderGround, Blowfish replacement, ext-slot clear on load: Each is tied to a Phobos Ext field or INI option (or save/load), or its vanilla effect is undocumented in the source; none is a standalone vanilla fix.
