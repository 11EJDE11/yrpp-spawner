"""stampwatch.py <out> <seconds> -- follows both debug.logs from their creation, stamping every line
with seconds since this script started (this PC's clock). Exits after <seconds>."""
import sys, time

LOGS = {'local': r'E:\Red Alert 2\game - Copy - Copy - Copy\Game\debug\debug.log',
        'remote': r'\\desktop-9k4ghj3\Users\SMALL\Desktop\RA3\debug\debug.log'}
out, seconds = sys.argv[1], float(sys.argv[2])
start = time.time()
pos = dict.fromkeys(LOGS, 0)
with open(out, 'w', encoding='utf-8') as f:
    while time.time() - start < seconds:
        for k, p in LOGS.items():
            try:
                with open(p, 'rb') as log:
                    log.seek(pos[k]); chunk = log.read()
            except OSError:
                continue
            cut = chunk.rfind(b'\n') + 1
            if not cut:
                continue
            pos[k] += cut
            now = time.time() - start
            for line in chunk[:cut].decode('latin-1').splitlines():
                f.write(f'{now:7.2f} {k:6} {line}\n')
        f.flush()
        time.sleep(0.05)
