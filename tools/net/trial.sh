#!/bin/bash
# trial.sh <name> <endframe> "<NetStress keys>" [relay args...]
# Loads the save on both PCs through the relay, waits for both games to end, collects the logs.
set -u
cd "$(dirname "$0")"
name=$1; end=$2; stress=$3; shift 3
G="/e/Red Alert 2/game - Copy - Copy - Copy/Game"
R='//desktop-9k4ghj3/Users/SMALL/Desktop/RA3'
SSH="ssh -i $HOME/.ssh/ra2_lan -o BatchMode=yes SMALL@desktop-9k4ghj3"

if tasklist | grep -qi "gamemd-spawn\|Syringe"; then echo "game running here; not starting"; exit 1; fi
if [ -n "$($SSH 'Get-Process gamemd-spawn,Syringe -ErrorAction SilentlyContinue | % Name')" ]; then echo "game running on the other PC; not starting"; exit 1; fi

python mkrun.py "$name" "$end" $stress || exit 1
MAP=load/spawnmap.ini; [ "${FRESH:-0}" = 1 ] && MAP=game1/local/spawnmap.ini
cp load/spawn.local.ini "$G/spawn.ini" && cp $MAP "$G/spawnmap.ini" || exit 1
cp load/spawn.remote.ini "$R/spawn.ini" && cp $MAP "$R/spawnmap.ini" || exit 1
rm -f "$G/debug/debug.log"; $SSH 'Remove-Item C:\Users\SMALL\Desktop\RA3\debug\debug.log -ErrorAction SilentlyContinue' >/dev/null

out=runs/$name; rm -rf "$out"; mkdir -p "$out"
python relay.py --duration 1500 "$@" > "$out/relay.log" 2>&1 &
relay=$!
sleep 1
$SSH 'Start-ScheduledTask ClaudeRA2' >/dev/null
# HITCH="<every s> <len s>" freezes each game process now and then (both PCs, different seeds).
if [ -n "${HITCH:-}" ]; then
	set -- "$@"; read hevery hlen <<< "$HITCH"
	powershell -NoProfile -ExecutionPolicy Bypass -File hitch.ps1 -Every $hevery -Len $hlen -Seed 11 > "$out/hitch.local.log" 2>&1 &
	body=$(sed '/^param(/d' hitch.ps1)
	enc=$(printf '%s
%s' "\$Every=$hevery; \$Len=$hlen; \$Duration=1500; \$Seed=22" "$body" | iconv -f utf-8 -t utf-16le | base64 -w0)
	$SSH "powershell -NoProfile -EncodedCommand $enc" > "$out/hitch.remote.log" 2>&1 &
fi
(cd "$G" && ./Syringe.exe -SPAWN -i=Ares.dll -i=CnCNet-Spawner.dll -i=Phobos.dll gamemd-spawn.exe --args="-SPAWN -LOG -CD -Include -Inheritance -RA2ModeSaveID=0x8d113b94" >/dev/null 2>&1 &)
start=$(date +%s)
sleep 20
# Both games end on the bot's exit; give up after 20 minutes.
while :; do
	here=$(tasklist | grep -ci gamemd-spawn)
	there=$($SSH '(Get-Process gamemd-spawn -ErrorAction SilentlyContinue | Measure-Object).Count' 2>/dev/null | tr -d '\r')
	[ "$here" = 0 ] && [ "${there:-0}" = 0 ] && break
	if [ -n "$(find "$G" "$R" -maxdepth 1 -newer load/spawn.local.ini -iname 'SYNC*' 2>/dev/null | head -1)" ]; then
		echo "out of sync; stopping both"; sleep 10
		taskkill //F //IM gamemd-spawn.exe >/dev/null 2>&1; $SSH 'Stop-Process -Name gamemd-spawn -Force -ErrorAction SilentlyContinue' >/dev/null; sleep 3; break
	fi
	if [ $(( $(date +%s) - start )) -gt 1200 ]; then echo "timeout; stopping both"; taskkill //F //IM gamemd-spawn.exe >/dev/null 2>&1; $SSH 'Stop-Process -Name gamemd-spawn -Force -ErrorAction SilentlyContinue' >/dev/null; break; fi
	sleep 5
done
echo "games ended after $(( $(date +%s) - start )) s"
kill $relay 2>/dev/null; sleep 1
cp "$G/debug/debug.log" "$out/local.debug.log"; cp "$R/debug/debug.log" "$out/remote.debug.log"
cp "$G/Replays/nettest-$name.yrrp" "$out/local.yrrp" 2>/dev/null; cp "$R/Replays/nettest-$name.yrrp" "$out/remote.yrrp" 2>/dev/null
find "$G" -maxdepth 1 -newer load/spawn.local.ini \( -iname 'SYNC*' -o -iname 'except*' -o -iname '*.dmp' \) -exec cp {} "$out/" \;
find "$R" -maxdepth 1 -newer "$R/spawnmap.ini" \( -iname 'SYNC*' -o -iname 'except*' -o -iname '*.dmp' \) -exec sh -c 'cp "$1" "$2/remote.$(basename "$1")"' _ {} "$out" \;
python summarize.py "$out"
