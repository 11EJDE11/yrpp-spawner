"""Timestamps both PCs' debug.log lines while a game loads.

Waits for each new debug.log (trial.sh deletes them before a launch), then follows both files and
writes every line with the seconds since the first one appeared, until both logs pass the first
game frame or 120 s go by. One loadwatch-N.log per launch.
"""
import os, sys, time

LOGS = {'local': r'E:\Red Alert 2\game - Copy - Copy - Copy\Game\debug\debug.log',
        'remote': r'\\desktop-9k4ghj3\Users\SMALL\Desktop\RA3\debug\debug.log'}
DONE = 'NetStress] Orders every'
runs = int(sys.argv[1]) if len(sys.argv) > 1 else 10

def ctime(p):
    try:
        return os.stat(p).st_ctime
    except OSError:
        return None

for n in range(runs):
    base = {k: ctime(p) for k, p in LOGS.items()}
    # A new launch: both files gone and back, or newer than they were.
    while True:
        cur = {k: ctime(p) for k, p in LOGS.items()}
        if all(cur[k] is not None and cur[k] != base[k] for k in LOGS):
            break
        for k in LOGS:
            if cur[k] is None:
                base[k] = None
        time.sleep(0.2)
    start = time.time()
    pos = dict.fromkeys(LOGS, 0)
    done = dict.fromkeys(LOGS, False)
    with open(f'loadwatch-{n}.log', 'w', encoding='utf-8') as out:
        while not all(done.values()) and time.time() - start < 120:
            for k, p in LOGS.items():
                try:
                    with open(p, 'rb') as f:
                        f.seek(pos[k]); chunk = f.read()
                except OSError:
                    continue
                if not chunk:
                    continue
                cut = chunk.rfind(b'\n') + 1
                pos[k] += cut
                for line in chunk[:cut].decode('latin-1').splitlines():
                    out.write(f'{time.time() - start:7.2f} {k:6} {line}\n')
                    if DONE in line:
                        done[k] = True
            out.flush()
            time.sleep(0.1)
    print(f'loadwatch-{n}.log written', flush=True)
