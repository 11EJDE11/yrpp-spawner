# Network desync test rig

Dev-only. Runs real games on several LAN PCs through a UDP relay that damages the traffic, with an
order bot standing in for players, and checks every run for desyncs.

## Pieces

- `src/Misc/NetStress.cpp` - the order bot, driven by a `[NetStress]` section in spawn.ini
  (Interval, Orders, Radius, Seed, EndFrame, DesyncFrame/DesyncHouse for a deliberate desync).
  Orders go through `TechnoClass::ClickedMission`, so they travel like real clicks.
- `relay.py` (2 players) and `relay_mesh.py` (any number): every game is pointed at the relay,
  which forwards each directed link with delay, jitter, loss, duplicates, stale copies, loss bursts,
  a bandwidth cap, stalls, one-way outages, player isolation, drops by packet type (ACK, reliable,
  unreliable; it learns the hardened build's datagram key), and timed fault windows.
- `hitch.ps1` - freezes a game process now and then, like a PC hitching.
- `trial.sh` - one 2-PC trial loading `SVGM_000.NET` (or a fresh game with `FRESH=1`) through
  `relay.py`. `trialN.sh` - a fresh game on the PCs in `hosts.py` through `relay_mesh.py`.
  Both stop all games on the first SYNC dump, collect the logs, and run `summarize*.py`.
- `matrix.sh`, `messy.sh`, `messy3.sh` - the fault matrices run on 2026-10-24.
- `loads.sh` + `stampwatch.py` - repeated save loads with every log line timestamped on this PC's
  clock (found the save-load stall).

## Setup

The other PCs run the `claude-ssh-setup.ps1` script from the session (OpenSSH server, a key, LAN-only
firewall rules, and a `ClaudeRA2` scheduled task that launches the game on that PC's desktop). Data
the scripts expect beside them: `game1/<side>/spawn.ini`, `spawnSG.ini` and `spawnmap.ini` from a
real game, and a `load/` folder.

## What it found

- Two players who lose only each other in a 3+ player game: each PC kicks its own oldest connection
  (vanilla `network_64B410`), so the PCs remove different players and the game desyncs.
- One direction losing every ACK: both players remove each other.
- The multiplayer save-load stall (fixed in Spawner.Hook.cpp at 0x69B01A).
- Everything else - jitter, loss, duplication, bandwidth starvation, stalls, freezes - stayed in sync.
