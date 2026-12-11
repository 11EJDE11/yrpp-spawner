import os, sys, re, subprocess
fresh = os.environ.get('FRESH') == '1'
# mkrun.py <name> <endframe> [NetStress key=value ...] -- load inis for both PCs, routed through the relay
name, end, *stress = sys.argv[1:]
for side, port in (('local', 1240), ('remote', 1241)):
    out = f'load/spawn.{side}.ini'
    subprocess.check_call([sys.executable, 'mkload.py', f'game1/{side}/' + ('spawn.ini' if fresh else 'spawnSG.ini'), out, f'nettest-{name}.yrrp'] + (['--fresh'] if fresh else []))
    t = open(out, encoding='utf-8').read()
    t = re.sub(r'(\[Other1\][^\[]*?)Ip=[^\n]*\n', r'\1Ip=192.168.53.76\n', t)
    t = re.sub(r'(\[Other1\][^\[]*?)Port=[^\n]*\n', lambda m: m.group(1) + f'Port={port}\n', t)
    keys = dict(kv.split('=', 1) for kv in stress)
    keys.setdefault('EndFrame', end)
    t += '\n[NetStress]\n' + ''.join(f'{k}={v}\n' for k, v in keys.items())
    open(out, 'w', encoding='utf-8', newline='\r\n').write(t)
