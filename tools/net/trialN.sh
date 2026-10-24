#!/bin/bash
# trialN.sh <name> <endframe> "<NetStress keys>" [relay_mesh args...]
# A fresh N-player game (hosts.py) through relay_mesh.py; waits for every game to end, collects logs.
# HITCH="<every s> <len s>" freezes each game process now and then, on every PC.
set -u
cd "$(dirname "$0")"
name=$1; end=$2; stress=$3; shift 3
mapfile -t KEYS < <(python hosts.py key | tr -d '\r')
mapfile -t DIRS < <(python hosts.py dir | tr -d '\r')
mapfile -t SSHS < <(python hosts.py ssh | tr -d '\r')
mapfile -t IPS < <(python hosts.py ip | tr -d '\r')
n=${#KEYS[@]}
sshto() { ssh -i "$HOME/.ssh/ra2_lan" -o BatchMode=yes "$@"; }
running() { # games running on host i
	if [ "${SSHS[$1]}" = - ]; then tasklist | grep -ci gamemd-spawn
	else sshto "${SSHS[$1]}" '(Get-Process gamemd-spawn -ErrorAction SilentlyContinue | Measure-Object).Count' 2>/dev/null | tr -d '\r'; fi
}
stop() { # host i
	if [ "${SSHS[$1]}" = - ]; then taskkill //F //IM gamemd-spawn.exe >/dev/null 2>&1
	else sshto "${SSHS[$1]}" 'Stop-Process -Name gamemd-spawn -Force -ErrorAction SilentlyContinue' >/dev/null 2>&1; fi
}

for ((i = 0; i < n; i++)); do
	[ "$(running $i)" = 0 ] || { echo "game running on ${KEYS[$i]}; not starting"; exit 1; }
done
python mkrunN.py "$name" "$end" $stress || exit 1
for ((i = 0; i < n; i++)); do
	cp "load/spawn.${KEYS[$i]}.ini" "${DIRS[$i]}/spawn.ini" && cp game1/local/spawnmap.ini "${DIRS[$i]}/spawnmap.ini" || exit 1
	rm -f "${DIRS[$i]}/debug/debug.log"
done

out=runs/$name; rm -rf "$out"; mkdir -p "$out"
players=(); for ((i = 0; i < n; i++)); do players+=("${IPS[$i]}:1234"); done
python relay_mesh.py --players "${players[@]}" --base 1260 --duration 1500 "$@" > "$out/relay.log" 2>&1 &
relay=$!
sleep 1
for ((i = 1; i < n; i++)); do sshto "${SSHS[$i]}" 'Start-ScheduledTask ClaudeRA2' >/dev/null; done
if [ -n "${HITCH:-}" ]; then
	read hevery hlen <<< "$HITCH"
	body=$(sed '/^param(/d' hitch.ps1)
	powershell -NoProfile -ExecutionPolicy Bypass -File hitch.ps1 -Every $hevery -Len $hlen -Seed 11 > "$out/hitch.local.log" 2>&1 &
	for ((i = 1; i < n; i++)); do
		enc=$(printf '%s\n%s' "\$Every=$hevery; \$Len=$hlen; \$Duration=1500; \$Seed=$((20 + i))" "$body" | iconv -f utf-8 -t utf-16le | base64 -w0)
		sshto "${SSHS[$i]}" "powershell -NoProfile -EncodedCommand $enc" > "$out/hitch.${KEYS[$i]}.log" 2>&1 &
	done
fi
(cd "${DIRS[0]}" && ./Syringe.exe -SPAWN -i=Ares.dll -i=CnCNet-Spawner.dll -i=Phobos.dll gamemd-spawn.exe --args="-SPAWN -LOG -CD -Include -Inheritance -RA2ModeSaveID=0x8d113b94" >/dev/null 2>&1 &)
start=$(date +%s)
sleep 20
while :; do
	alive=0
	for ((i = 0; i < n; i++)); do [ "$(running $i)" = 0 ] || alive=$((alive + 1)); done
	[ $alive = 0 ] && break
	synced=""
	for ((i = 0; i < n; i++)); do
		[ -n "$(find "${DIRS[$i]}" -maxdepth 1 -newer "load/spawn.${KEYS[0]}.ini" -iname 'SYNC*' 2>/dev/null | head -1)" ] && synced=1
	done
	if [ -n "$synced" ]; then echo "out of sync; stopping all"; sleep 10; for ((i = 0; i < n; i++)); do stop $i; done; sleep 3; break; fi
	# A game left on its own (others gone to the score screen) never exits; stop it.
	if [ $(( $(date +%s) - start )) -gt 1200 ]; then echo "timeout; stopping all"; for ((i = 0; i < n; i++)); do stop $i; done; break; fi
	sleep 5
done
echo "games ended after $(( $(date +%s) - start )) s"
kill $relay 2>/dev/null; sleep 1
for ((i = 0; i < n; i++)); do
	k=${KEYS[$i]}; d=${DIRS[$i]}
	cp "$d/debug/debug.log" "$out/$k.debug.log"
	cp "$d/Replays/nettest-$name.yrrp" "$out/$k.yrrp" 2>/dev/null
	find "$d" -maxdepth 1 -newer "load/spawn.${KEYS[0]}.ini" \( -iname 'SYNC*' -o -iname 'except*' -o -iname '*.dmp' \) \
		-exec sh -c 'cp "$1" "$2/$3.$(basename "$1")" && rm "$1"' _ {} "$out" "$k" \;
done
python summarizeN.py "$out"
