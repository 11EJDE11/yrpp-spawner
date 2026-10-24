import os, re, sys

out = sys.argv[1]
syncs = [f for f in os.listdir(out) if f.upper().startswith(('SYNC', 'REMOTE.SYNC'))]
print(f'SYNC dump files: {len(syncs)} (local {sum(1 for f in syncs if f.upper().startswith("SYNC"))}, remote {sum(1 for f in syncs if f.upper().startswith("REMOTE."))})' + ('  <<< DESYNC' if syncs else ''))
for side in ('local', 'remote'):
    p = os.path.join(out, f'{side}.debug.log')
    if not os.path.exists(p):
        print(f'{side}: no debug log'); continue
    lines = open(p, encoding='latin-1').read().splitlines()
    def count(pat): return sum(1 for l in lines if re.search(pat, l))
    def last(pat):
        m = [l for l in lines if re.search(pat, l)]
        return m[-1] if m else '-'
    frames = [int(x) for l in lines for x in re.findall(r'frame[= ](\d+)', l, re.I)]
    print(f'== {side}: last frame seen {max(frames) if frames else "?"}')
    print(f'  late packets {count("Packet received too late")}, '
          f'FrameGate lines {count(r"\[FrameGate\]")}, MaxAhead changes {count("MaxAhead is")}')
    print('  ' + last(r'\[NetStress\]'))
    print('  ' + last(r'Processing EXIT|Game loop finished'))
    s = last(r'\[Audit\] SUMMARY')
    print('  ' + (s[:330] if s else '-'))
    for l in [l for l in lines if re.search(r'Writing sync data|too late|\[FrameGate\]|timing (shrink|grow)|removed|disconnect', l, re.I)][:8]:
        print('    ' + l[:200])
r = os.path.join(out, 'relay.log')
if os.path.exists(r):
    rl = open(r).read().splitlines()
    stall = [l for l in rl if 'stall begins' in l]
    print('== relay: ' + (rl[-1][:300] if rl else '-'))
    print(f'  {len(stall)} stalls')
mv = {}
for side in ('local', 'remote'):
    p = os.path.join(out, f'{side}.debug.log')
    if os.path.exists(p):
        mv[side] = sorted(l for l in open(p, encoding='latin-1').read().splitlines() if 'DoList: Moving event' in l)
if len(mv) == 2:
    print(f"== rescheduled orders: local {len(mv['local'])}, remote {len(mv['remote'])}, identical={mv['local'] == mv['remote']}")
