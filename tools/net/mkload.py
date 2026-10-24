import sys, re
# mkload.py <spawnSG.ini> <out> <replay name> [Key=Value ...]  -- spawn.ini for loading SVGM_000.NET
src, out, replay, *extra = sys.argv[1:]
fresh = '--fresh' in extra
extra = [e for e in extra if e != '--fresh']
lines = open(src, encoding='utf-8').read().splitlines()
res = []
for l in lines:
    if l.startswith('ReplayFileOut='):
        l = 'ReplayFileOut=Replays' + chr(92) + replay
    res.append(l)
    if l == '[Settings]':
        res += ([] if fresh else ['LoadSaveGame=Yes', 'SaveGameName=SVGM_000.NET']) + extra
open(out, 'w', encoding='utf-8', newline='\r\n').write('\n'.join(res) + '\n')
