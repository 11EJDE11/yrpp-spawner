#!/bin/bash
cd "$(dirname "$0")"
CHAOS="--delay 40 --jitter 250 --loss 5 --dup 10 --stale-pct 3 --stale-ms 4000 --burst-every 15 --burst-len 1.5 --burst-loss 90 --spike-pct 2 --spike-ms 1000 --oneway-every 30 --oneway-len 4 --bw 12000 --queue-ms 400"
run() { echo "######## $1: HITCH=${HITCH:-} ${*:4}"; bash trialN.sh "$1" "$2" "$3" "${@:4}" || exit 1; }
run isolate 6000 "Interval=10 Orders=12 Seed=11" --links "2>0,2>1,0>2,1>2" --loss 100 --fault-after 40
HITCH="30 3" run chaos3 8000 "Interval=10 Orders=12 Seed=12" $CHAOS
