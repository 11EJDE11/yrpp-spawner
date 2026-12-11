"""UDP relay for an N-player RA2 game, with simulated network faults on every directed link.

--players ip:port ip:port ...  each game's own address, in player order.
Every ordered pair (i, j) gets a relay port, base + k in pair order: player i is given that port as
j's address, and the relay forwards what i sends there to j from the port of (j, i), so j sees i
at the address j was given for i. `--ports` prints the table and exits.

Faults are per directed link (see relay.py for the 2-player original):
  --delay/--jitter ms, --loss/--dup pct, --spike-pct/--spike-ms
  --stall-every/--stall-len s, --stall-mode hold|drop   blackouts of every link at once
  --oneway-every/--oneway-len s     blackouts of one random link at a time (drop)
  --isolate-every/--isolate-len s   all links to and from one random player (drop)
  --burst-every/--burst-len s, --burst-loss pct          random loss bursts per link
  --drop-ack/--drop-reliable/--drop-unreliable pct       drop engine datagrams by type
  --first-late-ms ms, --stale-pct/--stale-ms, --bw bytes/s --queue-ms ms
  --links i>j,...   only these links are faulty (default all)
  --fault-after s, --fault-for s   faults only from that many seconds in, for that long (0 = for ever)
"""
import argparse, heapq, random, select, socket, struct, time
from collections import Counter

ap = argparse.ArgumentParser()
ap.add_argument('--players', nargs='+', required=True)
ap.add_argument('--base', type=int, default=1240)
ap.add_argument('--bind', default='0.0.0.0')
ap.add_argument('--ports', action='store_true')
for name, default in [('delay', 0), ('jitter', 0), ('loss', 0), ('dup', 0), ('spike-pct', 0), ('spike-ms', 0),
                      ('stall-every', 0), ('stall-len', 0), ('oneway-every', 0), ('oneway-len', 0),
                      ('isolate-every', 0), ('isolate-len', 0), ('burst-every', 0), ('burst-len', 0),
                      ('burst-loss', 80), ('drop-ack', 0), ('drop-reliable', 0), ('drop-unreliable', 0),
                      ('first-late-ms', 0), ('stale-pct', 0), ('stale-ms', 3000), ('bw', 0), ('queue-ms', 500),
                      ('duration', 0), ('stats', 10), ('fault-after', 0), ('fault-for', 0)]:
    ap.add_argument('--' + name, type=float, default=default)
ap.add_argument('--stall-mode', choices=['hold', 'drop'], default='hold')
ap.add_argument('--links', default='')
ap.add_argument('--seed', type=int, default=1)
args = ap.parse_args()

def addr(s):
    h, p = s.rsplit(':', 1)
    return (h, int(p))

players = [addr(p) for p in args.players]
n = len(players)
pairs = [(i, j) for i in range(n) for j in range(n) if i != j]
port = {pair: args.base + k for k, pair in enumerate(pairs)}
if args.ports:
    for (i, j), p in port.items():
        print(f'{i} {j} {p}')
    raise SystemExit

rng = random.Random(args.seed)
start = time.monotonic()
links = [f'{i}>{j}' for i, j in pairs]
faulty = set(args.links.split(',')) if args.links else set(links)
socks = {}
for pair, p in port.items():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((args.bind, p)); s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20); s.setblocking(False)
    socks[pair] = s
by_sock = {s: pair for pair, s in socks.items()}

CODES = {0: 'reliable', 1: 'unreliable', 2: 'ack'}
keys = ('rx', 'tx', 'lost', 'dup', 'stalled', 'oneway', 'isolated', 'burst', 'typed', 'firstlate', 'stale', 'bwdrop',
        'ack', 'reliable', 'unreliable')
stats = {l: dict.fromkeys(keys, 0) for l in links}
seen_reliable = {l: set() for l in links}
link_free = {l: start for l in links}
def next_after(every, now):
    return now + (rng.expovariate(1 / every) if every else 1e18)
burst = {l: [0, next_after(args.burst_every, start)] for l in links}
oneway = {'link': None, 'until': 0, 'next': next_after(args.oneway_every, start)}
isolate = {'player': None, 'until': 0, 'next': next_after(args.isolate_every, start)}
queue, seq = [], 0
xor = {'key': None, 'words': Counter(), 'seen': 0}

def log(msg):
    print(f'[{time.monotonic() - start:8.2f}] {msg}', flush=True)

def stalled(now):
    return args.stall_every > 0 and (now - start) % args.stall_every >= args.stall_every - args.stall_len

def stall_end(now):
    return now + (args.stall_every - (now - start) % args.stall_every)

# The hardened spawner's datagrams: a 4-byte peer header, a 4-byte CRC, then the engine datagram
# XORed with a 4-byte key, learned as the commonest aligned payload word (zero bytes).
def learn(data):
    if xor['key'] is not None or len(data) < 24:
        return
    for k in range(8, len(data) - 3, 4):
        xor['words'][data[k:k + 4]] += 1
    xor['seen'] += 1
    if xor['seen'] >= 60:
        xor['key'] = xor['words'].most_common(1)[0][0]
        log('learned the datagram key')

def plain(data):
    if xor['key'] is None or len(data) < 20:
        return None
    k = xor['key']
    return bytes(b ^ k[i % 4] for i, b in enumerate(data[8:20]))

def push(t, out, data, dest, l):
    global seq
    seq += 1
    heapq.heappush(queue, (t, seq, out, data, dest, l))

def schedule(now, out, data, dest, l, i, j):
    st = stats[l]
    st['rx'] += 1
    active = now - start >= args.fault_after and (not args.fault_for or now - start < args.fault_after + args.fault_for)
    if l not in faulty or not active:
        push(now, out, data, dest, l); return
    if oneway['link'] == l and now < oneway['until']:
        st['oneway'] += 1; return
    if isolate['player'] in (i, j) and now < isolate['until']:
        st['isolated'] += 1; return
    b = burst[l]
    if now >= b[1]:
        b[0] = now + args.burst_len; b[1] = next_after(args.burst_every, b[0])
    if now < b[0] and rng.random() * 100 < args.burst_loss:
        st['burst'] += 1; return
    if rng.random() * 100 < args.loss:
        st['lost'] += 1; return
    extra = 0
    p = plain(data)
    if p is not None:
        name = CODES.get(p[6])
        if name:
            st[name] += 1
        pct = {'ack': args.drop_ack, 'reliable': args.drop_reliable, 'unreliable': args.drop_unreliable}.get(name, 0)
        if rng.random() * 100 < pct:
            st['typed'] += 1; return
        if name == 'reliable' and args.first_late_ms:
            key = p[4:6] + p[8:12]
            if key not in seen_reliable[l]:
                seen_reliable[l].add(key); extra = args.first_late_ms / 1000; st['firstlate'] += 1
    copies = 2 if rng.random() * 100 < args.dup else 1
    st['dup'] += copies - 1
    for _ in range(copies):
        t = now + extra + (args.delay + rng.uniform(0, args.jitter)) / 1000
        if rng.random() * 100 < args.spike_pct:
            t += args.spike_ms / 1000
        if stalled(now):
            st['stalled'] += 1
            if args.stall_mode == 'drop':
                st['lost'] += 1; continue
            t = max(t, stall_end(now))
        if args.bw:
            begin = max(t, link_free[l])
            if begin - t > args.queue_ms / 1000:
                st['bwdrop'] += 1; continue
            link_free[l] = begin + (len(data) + 28) / args.bw
            t = link_free[l]
        push(t, out, data, dest, l)
    if rng.random() * 100 < args.stale_pct:
        st['stale'] += 1
        push(now + rng.uniform(0.5, 1.0) * args.stale_ms / 1000, out, data, dest, l)

def summary():
    total = Counter()
    for v in stats.values():
        total.update(v)
    per = ' '.join(f"{l}:{v['rx']}/{v['tx']}" for l, v in stats.items())
    return 'all ' + ' '.join(f'{k}={v}' for k, v in total.items() if v) + ' | rx/tx ' + per

log(f'mesh relay, {n} players: ' + ', '.join(f'{i}>{j} via :{port[(i, j)]}' for i, j in pairs))
log(f'{vars(args)}')
was_stalled = False
last_stats = start
heard = set()
while True:
    now = time.monotonic()
    if args.duration and now - start > args.duration:
        break
    if args.oneway_every and now >= oneway['next']:
        oneway['link'] = rng.choice(sorted(faulty)); oneway['until'] = now + args.oneway_len
        oneway['next'] = next_after(args.oneway_every, oneway['until'])
        log(f"one-way outage {oneway['link']} for {args.oneway_len:.1f} s")
    if args.isolate_every and now >= isolate['next']:
        isolate['player'] = rng.randrange(n); isolate['until'] = now + args.isolate_len
        isolate['next'] = next_after(args.isolate_every, isolate['until'])
        log(f"player {isolate['player']} cut off for {args.isolate_len:.1f} s")
    timeout = 0.02
    if queue:
        timeout = max(0.0, min(timeout, queue[0][0] - now))
    r, _, _ = select.select(list(socks.values()), [], [], timeout)
    now = time.monotonic()
    for s in r:
        i, j = by_sock[s]
        while True:
            try:
                data, src = s.recvfrom(65535)
            except (BlockingIOError, ConnectionResetError):
                break
            l = f'{i}>{j}'
            if l not in heard:
                heard.add(l); log(f'{l} first heard from {src}')
            learn(data)
            schedule(now, socks[(j, i)], data, players[j], l, i, j)
    while queue and queue[0][0] <= now:
        _, _, out, data, dest, l = heapq.heappop(queue)
        try:
            out.sendto(data, dest); stats[l]['tx'] += 1
        except OSError as e:
            log(f'send {l} failed: {e}')
    st = stalled(now)
    if st != was_stalled:
        log('stall begins' if st else 'stall ends'); was_stalled = st
    if now - last_stats >= args.stats:
        last_stats = now
        log(summary())
log('done ' + summary())
