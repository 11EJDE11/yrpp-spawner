#!/bin/bash
# The fault matrix, one trial after another. Stops at the first trial that fails to start.
cd "$(dirname "$0")"
S="Interval=10 Orders=12 Seed=2"
E=17000
run() { echo "######## $1: ${*:2}"; bash trial.sh "$1" $E "$S" "${@:2}" || exit 1; }
run jitter    --delay 60 --jitter 40 --loss 2
run loss      --delay 20 --jitter 30 --loss 10 --dup 5
run spikes    --delay 20 --jitter 20 --spike-pct 1 --spike-ms 800
run stallhold --delay 30 --jitter 20 --stall-every 20 --stall-len 3 --stall-mode hold
run stalldrop --delay 30 --jitter 20 --stall-every 20 --stall-len 3 --stall-mode drop
run asym      --dir ab --delay 150 --jitter 100 --loss 5
run longstall --delay 30 --jitter 20 --stall-every 45 --stall-len 8 --stall-mode hold
