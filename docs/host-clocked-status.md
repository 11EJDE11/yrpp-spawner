# Host-clocked V5: where it got to (parked 2026-10-25)

Local branch `host-clocked`, on top of `desync-test`. Nothing pushed. Kept off yr-build on purpose.

## What it is

In the lockstep every PC waits for every other PC's orders for each frame, so the worst link sets everyone's pace and everyone's input delay (MaxAhead). Host-clocked puts a V5-style sequencer in one player's spawner. Each player sends its orders to the sequencer; the sequencer puts each order into the frame that is open when it arrives, closes frames on its own clock and sends the closed frames to everyone. Nobody waits for anybody: a player on a bad link sees its own orders land later and its game falls behind and catches up, but the others carry on.

The messages ride the game's own connections (whatever tunnel the game uses), told apart from engine packets by a magic prefix, like bundles.

## Files

| File | What |
|---|---|
| `src/Spawner/V5/V5.cpp/.h` | The client: replaces `Queue_AI_Multiplayer` (0x6475F0), sends this player's orders to the sequencer, runs frame F once it is closed. Mostly the V5 server-clocked client. |
| `src/Spawner/V5/V5Host.cpp/.h` | The sequencer, ported from `cncnet-server-rowtag/Tunnels/V5`: frame clock, order assignment, DOWNs, slowing the clock for a player who can't keep up, per-frame CRC compare, removals, handover to a successor, host terms. |
| `src/Spawner/V5/V5HostClocked.cpp/.h` | The glue: sends on the engine socket via `Tunnel::SendTo`, diverts "CN51" datagrams from `PacketBundling::Receive`, the lockstep -> V5 switch (fixed frame or automatic), round trip reports, the term trailer on every sequencer message. |
| `src/Spawner/V5/V5Net.cpp/.h` | V5's transport, made pluggable (own socket for a V5 server, or the engine socket here). |

Config, `[V5]` in spawn.ini: `Enabled=yes`, `HostClocked=yes`, then either `Host=<player name>` (that player sequences; `StartFrame=<f>` starts in the lockstep and switches at f; `HostDelayMs=<ms>` fixes the host's own delay) or `Auto=yes` (start in the lockstep; the game master switches when host-clocked would be clearly better). The rig: `V5HOST=MAIN`, `V5START=`, `V5AUTO=1` in `tools/net`'s `trialN.sh` (`mkrunN.py` writes the section).

## How it behaves

- **Start:** in the lockstep. With `Auto`, every player reports its FastRetransmit round trips to the others every 300 frames; from frame 900 the game master works out, for each candidate host, everyone's delay (round trip + 2 frames; the host's own orders wait as long as its nearest player's). It switches when the mean delay improves by max(50 ms, 25%) and nobody's worst gets more than 20 ms worse, or when the lockstep has run more than 10% slow for two 5 s windows and nobody's worst gets more than 50 ms worse. The switch is an event scheduled well past MaxAhead, so everyone knows before holding anything back.
- **Fairness hold:** the host's own orders wait the best-placed other player's round trip, so the host has no input advantage over its nearest player.
- **Slow PC:** if a player's backlog keeps growing the sequencer lowers the game speed (down to 30 fps) for everyone and restores it after 20 s of everyone keeping up.
- **Silent player:** "is not responding" after 5 s; removed at 30 s (EXIT injected for everyone). If it comes back it gets "Removed from the game: <reason>" and its game ends. A client with no frames for 30 s gives up ("lost connection").
- **Deaf host:** if the host's own client hasn't run for 3 s (stuck game thread, socket not read), nobody is removed for silence until 5 s after it runs again.
- **Host leaves:** the sequencer is handed to the best-placed player (state in parts, 4 per pass, acked). A successor that doesn't ack within 4 s is skipped for the next. Each attempt has a higher **term**; every sequencer message carries it, clients follow the highest, and a sequencer that sees a higher one stands down (`V5Host::Abandon`) without ending anyone's game. This fixed a split brain where a skipped successor started anyway.
- **Desync:** every player's per-frame CRC is compared, on frames every active player reported. 3+ players with a clear majority: the minority is removed (every time, not only the first) and every player writes SYNC dumps; if the host is in the minority its player is removed but its machine keeps sequencing. No majority (1v1, a 2v2 split): the game ends for everyone with a message.
- **Mid-game switch:** houses whose machine never said HELLO get an EXIT ("did not join in time"). Command blobs bigger than a frame holds are dropped.

## Tested (3 PCs, relay faults, NetStress bot, 12 orders per 10 frames)

- One bad player: lockstep 89-100 s per 4500 frames for everyone; host-clocked 75 s (ideal) for the others.
- A 300 ms player: lockstep MaxAhead 24 (400 ms delay for all); host-clocked ~0-7 ms for the near players.
- Auto with one player 150 ms away: decided at frame 901, switched at 1045, no desync.
- Desync on a client / on the host (3 players): minority removed, the rest played on in sync. 1v1 desync: game ends for both.
- 10 s outages of a client or the host: fine. 40 s outage: removed at 30 s, told so on return.
- Host leaves at 1800 (clean, 10% and 12% loss, link to the first choice cut): handed over, no desync; the cut case fell back to the second choice by term.
- Chaos (8% loss with 85% bursts, 40±60 ms, 3% dup), every game frozen 3 s every 20 s: no desync.
- Replays: a game that switched at 1045 matched on all 1045 lockstep frames and played to the end; a V5-from-the-start one played to the end (V5 frames can't be checked, see gaps).

Logs and scripts: `tools/net` on desync-test; the overnight test log is in the 2026-10-25 session notes (`overnight-notes.md`).

## Gaps, roughly in order

1. **Host crash or lost connection without warning:** no takeover; the others wait 30 s and their games end. Needs a vote-based takeover (the players agree the host is gone, then the best-placed one starts with the highest term).
2. **Desync with no majority** ends the game. TODO in `V5Host.cpp`: load the last save everyone has (needs MP saves and a reload that work in V5) or switch back to the lockstep and let the desync dialog handle it (needs a V5 -> lockstep switch).
3. **MP saves (autosave) and the desync dialog's reload don't work in V5** (the reload uses the lockstep handshake). The dialog skips V5 games.
4. **Replays:** V5 FRAMEINFOs carry no CRC, so a replay of V5 frames can't be verified. Record the CRCs the sequencer already gets.
5. **Switch thresholds** are first guesses (TODO in `V5HostClocked.cpp`): tune with more link mixes.
6. **Handover edge cases (review, not fixed):** a player who quits during the ~1 s handover freeze has its EXIT lost and idles 30 s; once every successor has been tried the host keeps offering the last one instead of retrying earlier ones; the frozen host's DOWN numbering overlaps the successor's (loss statistics only); a one-way link failure at the handover can leave a successor that took over running alone.
7. **A machine that fails to switch from the lockstep** (e.g. can't find the host's connection) hangs; the host starts without it after 20 s but injects no EXIT, so its house idles.
8. **Untested:** chat during V5 (goes over the engine's own connections), 4+ players, 8-player bandwidth (host upload ~110 datagrams/s per player; check V3 tunnels have no per-packet rate limit), the ghost-house EXIT at a mid-game switch.
9. **No V5 -> lockstep switch.**
10. **Trust:** the host decides frame assignment, so a modified host could delay others' orders. Fine for casual games, not for ladder/QM without server sequencing.

## When picking it back up

- Rebase on yr-build (it's on desync-test, which carries the kick agreement and desync dialog WIP and the NetStress bot).
- Start with gap 1 (it's the one players would hit), then 2-4, then a hand-played 3-PC game.
- Questions still open: how the client offers it (per-game option, or always `Auto`); whether ladder games should ever use it.
