"""mkrunN.py <name> <endframe> [NetStress key=value ...]

Writes load/spawn.<host>.ini for a fresh N-player game on the game1 map, every player reaching the
others through relay_mesh.py on this PC. Players map to MultiN in colour order, as the client does.
"""
import re, subprocess, sys

from hosts import HOSTS, RELAY_IP, BASE

name, end, *stress = sys.argv[1:]
n = len(HOSTS)
pairs = [(i, j) for i in range(n) for j in range(n) if i != j]
port = {pair: BASE + k for k, pair in enumerate(pairs)}

template = open('game1/local/spawn.ini', encoding='utf-8').read().splitlines()
settings, rest, section = [], [], None
for line in template:
    m = re.match(r'\[(.+)\]', line)
    if m:
        section = m.group(1)
    if section == 'Settings':
        settings.append(line)
    elif section == 'ReplayFileHashes' or (section and section not in ('Other1', 'SpawnLocations')):
        rest.append(line)

by_colour = sorted(range(n), key=lambda i: HOSTS[i]['color'])
keys = dict(kv.split('=', 1) for kv in stress)
keys.setdefault('EndFrame', end)

for i, me in enumerate(HOSTS):
    out = []
    for line in settings:
        k = line.split('=', 1)[0]
        value = {'Name': me['name'], 'Side': me['side'], 'Color': me['color'], 'Host': 'True' if i == 0 else 'False',
                 'PlayerCount': n, 'CustomLoadScreen': f"Resources/l600s{me['side']}1.pcx",
                 'ReplayFileOut': f'Replays\\nettest-{name}.yrrp'}.get(k)
        out.append(f'{k}={value}' if value is not None and '=' in line else line)
    other = 0
    for j, peer in enumerate(HOSTS):
        if j == i:
            continue
        other += 1
        out += ['', f'[Other{other}]', f"Name={peer['name']}", f"Side={peer['side']}", 'IsSpectator=False',
                f"Color={peer['color']}", f'Ip={RELAY_IP}', f'Port={port[(i, j)]}']
    out += ['', '[SpawnLocations]'] + [f'Multi{m + 1}={HOSTS[p]["spawn"]}' for m, p in enumerate(by_colour)]
    out += [''] + rest
    out += ['', '[NetStress]'] + [f'{k}={v}' for k, v in keys.items()]
    open(f"load/spawn.{me['key']}.ini", 'w', encoding='utf-8', newline='\r\n').write('\n'.join(out) + '\n')
