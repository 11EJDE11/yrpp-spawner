#!/bin/bash
# The messy matrix: heavy faults, typed drops and process freezes on both PCs.
cd "$(dirname "$0")"
E=19400
S="Interval=10 Orders=12 Seed=6"
CHAOS="--delay 40 --jitter 250 --loss 5 --dup 10 --stale-pct 3 --stale-ms 4000 --burst-every 15 --burst-len 1.5 --burst-loss 90 --spike-pct 2 --spike-ms 1000 --oneway-every 30 --oneway-len 4 --bw 12000 --queue-ms 400"
run() { echo "######## $1: HITCH=${HITCH:-} ${*:3}"; bash trial.sh "$1" $E "$2" "${@:3}" || exit 1; bash cleansync.sh "$1"; }
HITCH="30 3" run chaos "$S" $CHAOS
run acks "$S" --drop-ack 50 --drop-reliable 20 --first-late-ms 600 --jitter 60
run unreliable "$S" --delay 30 --jitter 60 --drop-unreliable 60
run reliable "$S" --jitter 40 --drop-reliable 60
HITCH="15 5" run hitch "$S"
run ackhole "$S" --dir ab --drop-ack 100
HITCH="30 3" run chaos2 "Interval=5 Orders=20 Seed=7" $CHAOS --seed 2
