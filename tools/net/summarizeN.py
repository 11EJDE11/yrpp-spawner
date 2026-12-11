import os, re, sys
from hosts import HOSTS

out = sys.argv[1]
files = os.listdir(out)
syncs = {h['key']: sum(1 for f in files if f.startswith(h['key'] + '.') and 'SYNC' in f.upper()) for h in HOSTS}
print('SYNC dump files: ' + ', '.join(f'{k} {v}' for k, v in syncs.items()) + ('  <<< DESYNC' if any(syncs.values()) else ''))
moved = {}
for h in HOSTS:
    p = os.path.join(out, f"{h['key']}.debug.log")
    if not os.path.exists(p):
        print(f"== {h['key']}: no debug log"); continue
    lines = open(p, encoding='latin-1').read().splitlines()
    def count(pat): return sum(1 for l in lines if re.search(pat, l))
    def last(pat):
        m = [l for l in lines if re.search(pat, l)]
        return m[-1] if m else '-'
    frames = [int(x) for l in lines for x in re.findall(r'frame[= ](\d+)', l, re.I)]
    print(f"== {h['key']} ({h['name']}): last frame seen {max(frames) if frames else '?'}; late packets {count('Packet received too late')}, "
          f"MaxAhead changes {count('MaxAhead is')}, bad-connection lines {count('has gone bad')}")
    print('  ' + last(r'\[NetStress\] \d+ orders|NetStress\] Frame'))
    print('  ' + last(r'Processing EXIT|All players have finished'))
    results = [l.strip() for l in lines if re.match(r'\s*\S+: (Winner|Loser)\s*$', l)]
    if results:
        print('  result: ' + ', '.join(results))
    for l in [l for l in lines if re.search(r'Destroy|Removing|\[FrameGate\] conn|Processing EXIT|Wait_For_Players returned', l)][:6]:
        print('    ' + l[:200])
    moved[h['key']] = sorted(l for l in lines if 'DoList: Moving event' in l)
if len(set(map(tuple, moved.values()))) > 1:
    print('== rescheduled orders DIFFER: ' + ', '.join(f'{k} {len(v)}' for k, v in moved.items()))
elif moved:
    print(f'== rescheduled orders identical on all ({len(next(iter(moved.values())))})')
r = os.path.join(out, 'relay.log')
if os.path.exists(r):
    rl = open(r).read().splitlines()
    print('== relay: ' + (rl[-1][:400] if rl else '-'))
    events = [l for l in rl if 'outage' in l or 'cut off' in l or 'stall begins' in l]
    print(f'  {len(events)} outage events')
