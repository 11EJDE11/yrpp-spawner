#!/bin/bash
# loads.sh <count> -- direct (no relay) 2-PC loads of SVGM_000.NET, stamped by stampwatch.py.
# Odd loads start the other PC first, even loads this PC first. Each is closed ~10 s after both
# games are simulating.
cd "$(dirname "$0")"
G="/e/Red Alert 2/game - Copy - Copy - Copy/Game"
R='//desktop-9k4ghj3/Users/SMALL/Desktop/RA3'
SSH="ssh -i $HOME/.ssh/ra2_lan -o BatchMode=yes SMALL@desktop-9k4ghj3"
mkdir -p loads
python mkload.py game1/local/spawnSG.ini load/direct.local.ini nettest-load.yrrp
python mkload.py game1/remote/spawnSG.ini load/direct.remote.ini nettest-load.yrrp
launch_local() { (cd "$G" && ./Syringe.exe -SPAWN -i=Ares.dll -i=CnCNet-Spawner.dll -i=Phobos.dll gamemd-spawn.exe --args="-SPAWN -LOG -CD -Include -Inheritance -RA2ModeSaveID=0x8d113b94" >/dev/null 2>&1 &); }
launch_remote() { $SSH 'Start-ScheduledTask ClaudeRA2' >/dev/null; }
frame_of() { grep -a -o "^ *[0-9.]* $1 *Frame [0-9]*" loads/$n.log | tail -1 | grep -o "[0-9]*$"; }
for ((n = 1; n <= $1; n++)); do
	if tasklist | grep -qi gamemd-spawn || [ "$($SSH '(Get-Process gamemd-spawn -ErrorAction SilentlyContinue | Measure-Object).Count' | tr -d '\r')" != 0 ]; then
		echo "a game is running; stopping"; exit 1
	fi
	cp load/direct.local.ini "$G/spawn.ini"; cp load/spawnmap.ini "$G/spawnmap.ini"
	cp load/direct.remote.ini "$R/spawn.ini"; cp load/spawnmap.ini "$R/spawnmap.ini"
	rm -f "$G/debug/debug.log" "$R/debug/debug.log"
	python stampwatch.py loads/$n.log 90 &
	watch=$!
	sleep 0.5
	if (( n % 2 )); then first=remote; launch_remote; launch_local; else first=local; launch_local; launch_remote; fi
	echo "load $n: $first started first at $(date +%T)"
	t=0
	while (( t < 80 )); do
		sleep 1; t=$((t + 1))
		a=$(frame_of local); b=$(frame_of remote)
		[ -n "$a" ] && [ -n "$b" ] && (( a > 13450 && b > 13450 )) && break
	done
	echo "load $n: both simulating after ${t} s (frames ${a:-?}/${b:-?}); closing in 10 s"
	sleep 10
	taskkill //F //IM gamemd-spawn.exe >/dev/null 2>&1; $SSH 'Stop-Process -Name gamemd-spawn -Force -ErrorAction SilentlyContinue' >/dev/null
	kill $watch 2>/dev/null
	sleep 6
done
