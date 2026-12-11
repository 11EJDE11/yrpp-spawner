"""UDP relay between two RA2 games with simulated network faults.

Game A sends to relay port --pa (standing in for B); the relay forwards from port --pb to B, so B sees
A at relay:pb. B's replies to relay:pb are forwarded from pa, so A sees B at relay:pa.

Faults, per direction unless --dir limits them:
  --delay/--jitter ms     one-way latency, uniform jitter (jitter reorders packets)
  --loss/--dup pct        drop / duplicate whole datagrams
  --spike-pct/--spike-ms  occasional single-packet extra delay
  --stall-every/--stall-len s, --stall-mode hold|drop   periodic blackouts of both directions
  --oneway-every/--oneway-len s   blackouts of one direction at a time, chosen at random (drop)
  --burst-every/--burst-len s, --burst-loss pct   random loss bursts (mean gap between bursts)
  --drop-ack/--drop-reliable/--drop-unreliable pct   drop engine datagrams by type: ACKs, data
                          that needs an ACK, data that doesn't; items inside a bundle are dropped
                          singly and the bundle rebuilt without them
  --first-late-ms ms      hold the first copy of each reliable datagram, so a retransmit or a
                          redundant copy gets there first
  --stale-pct/--stale-ms  re-send a copy of a datagram that much later (an old duplicate)
  --bw bytes/s, --queue-ms ms   bandwidth cap with a queue; arrivals past the queue are dropped
"""
import argparse, heapq, random, select, socket, struct, time

ap = argparse.ArgumentParser()
ap.add_argument('--a', default='192.168.53.76:1234')
ap.add_argument('--b', default='192.168.53.50:1234')
ap.add_argument('--bind', default='0.0.0.0')
ap.add_argument('--pa', type=int, default=1240)
ap.add_argument('--pb', type=int, default=1241)
ap.add_argument('--delay', type=float, default=0)
ap.add_argument('--jitter', type=float, default=0)
ap.add_argument('--loss', type=float, default=0)
ap.add_argument('--dup', type=float, default=0)
ap.add_argument('--spike-pct', type=float, default=0)
ap.add_argument('--spike-ms', type=float, default=0)
ap.add_argument('--stall-every', type=float, default=0)
ap.add_argument('--stall-len', type=float, default=0)
ap.add_argument('--stall-mode', choices=['hold', 'drop'], default='hold')
ap.add_argument('--oneway-every', type=float, default=0)
ap.add_argument('--oneway-len', type=float, default=0)
ap.add_argument('--burst-every', type=float, default=0)
ap.add_argument('--burst-len', type=float, default=0)
ap.add_argument('--burst-loss', type=float, default=80)
ap.add_argument('--drop-ack', type=float, default=0)
ap.add_argument('--drop-reliable', type=float, default=0)
ap.add_argument('--drop-unreliable', type=float, default=0)
ap.add_argument('--first-late-ms', type=float, default=0)
ap.add_argument('--stale-pct', type=float, default=0)
ap.add_argument('--stale-ms', type=float, default=3000)
ap.add_argument('--bw', type=float, default=0)
ap.add_argument('--queue-ms', type=float, default=500)
ap.add_argument('--dir', choices=['both', 'ab', 'ba'], default='both')
ap.add_argument('--seed', type=int, default=1)
ap.add_argument('--duration', type=float, default=0, help='exit after this many seconds (0 = never)')
ap.add_argument('--stats', type=float, default=10)
ap.add_argument('--dump', type=int, default=0, help='hex-dump this many datagrams per direction')
args = ap.parse_args()

def addr(s):
    h, p = s.rsplit(':', 1)
    return (h, int(p))

A, B = addr(args.a), addr(args.b)
rng = random.Random(args.seed)
sa = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); sa.bind((args.bind, args.pa))
sb = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); sb.bind((args.bind, args.pb))
for s in (sa, sb):
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
    s.setblocking(False)

BUNDLE_MAGIC = 0x4E425259
CODES = {0: 'reliable', 1: 'unreliable', 2: 'ack'}
queue, seq = [], 0
start = time.monotonic()
keys = ('rx', 'tx', 'lost', 'dup', 'stalled', 'oneway', 'burst', 'typed', 'firstlate', 'stale', 'bwdrop',
        'ack', 'reliable', 'unreliable', 'bundles')
stats = {d: dict.fromkeys(keys, 0) for d in ('ab', 'ba')}
last_stats = start
last_src = {}
seen_reliable = {'ab': set(), 'ba': set()}
link_free = {'ab': start, 'ba': start}
oneway = {'dir': None, 'until': 0, 'next': start + (rng.expovariate(1 / args.oneway_every) if args.oneway_every else 1e18)}
burst = {'ab': [0, start + (rng.expovariate(1 / args.burst_every) if args.burst_every else 1e18)],
         'ba': [0, start + (rng.expovariate(1 / args.burst_every) if args.burst_every else 1e18)]}

def log(msg):
    print(f'[{time.monotonic() - start:8.2f}] {msg}', flush=True)

def stalled(now):
    if args.stall_every <= 0:
        return False
    return (now - start) % args.stall_every >= args.stall_every - args.stall_len

def stall_end(now):
    return now + (args.stall_every - (now - start) % args.stall_every)

# The hardened spawner's datagrams are a 4-byte peer header, a 4-byte CRC and the engine datagram
# XORed with a 4-byte key. The key is learned as the commonest aligned payload word (zero bytes).
from collections import Counter
xor = {'key': None, 'words': Counter(), 'seen': 0}

def learn(data):
    if xor['key'] is not None or len(data) < 24:
        return
    for j in range(8, len(data) - 3, 4):
        xor['words'][data[j:j + 4]] += 1
    xor['seen'] += 1
    if xor['seen'] >= 40:
        xor['key'] = xor['words'].most_common(1)[0][0]
        log('learned the datagram key')

def plain(data):
    if xor['key'] is None or len(data) < 20:
        return None
    k = xor['key']
    return bytes(b ^ k[i % 4] for i, b in enumerate(data[8:20]))

def split(data):
    """The engine datagrams in a datagram: a bundle's items, or the datagram itself. None for a hello."""
    if len(data) >= 6 and struct.unpack_from('<I', data)[0] == BUNDLE_MAGIC:
        if data[4] != 2:
            return None
        items, pos = [], 6
        for _ in range(data[5]):
            n = struct.unpack_from('<H', data, pos)[0]
            items.append(data[pos + 2:pos + 2 + n]); pos += 2 + n
        return items
    return [data]

def join(items, bundled):
    if not bundled:
        return items[0]
    return struct.pack('<IBB', BUNDLE_MAGIC, 2, len(items)) + b''.join(struct.pack('<H', len(i)) + i for i in items)

def code_of(item):
    p = plain(item)
    if p is not None:
        return p[6]
    return item[6] if len(item) >= 12 else None

def push(t, out, data, dest, d):
    global seq
    seq += 1
    heapq.heappush(queue, (t, seq, out, data, dest, d))

def schedule(now, out_sock, data, dest, d):
    st = stats[d]
    st['rx'] += 1
    faulty = args.dir in ('both', d)
    if not faulty:
        push(now, out_sock, data, dest, d); return

    if oneway['dir'] == d and now < oneway['until']:
        st['oneway'] += 1; return
    b = burst[d]
    if now >= b[1]:
        b[0] = now + args.burst_len; b[1] = b[0] + rng.expovariate(1 / args.burst_every)
    if now < b[0] and rng.random() * 100 < args.burst_loss:
        st['burst'] += 1; return
    if rng.random() * 100 < args.loss:
        st['lost'] += 1; return

    items = split(data)
    extra = 0
    if items is not None:
        bundled = data is not items[0]
        st['bundles'] += bundled
        kept = []
        for item in items:
            name = CODES.get(code_of(item))
            if name:
                st[name] += 1
            pct = {'ack': args.drop_ack, 'reliable': args.drop_reliable, 'unreliable': args.drop_unreliable}.get(name, 0)
            if rng.random() * 100 < pct:
                st['typed'] += 1; continue
            if name == 'reliable' and args.first_late_ms:
                p = plain(item) or item[:12]
                key = p[4:6] + p[8:12]
                if key not in seen_reliable[d]:
                    seen_reliable[d].add(key)
                    extra = max(extra, args.first_late_ms / 1000); st['firstlate'] += 1
            kept.append(item)
        if not kept:
            return
        data = join(kept, bundled)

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
            begin = max(t, link_free[d])
            if begin - t > args.queue_ms / 1000:
                st['bwdrop'] += 1; continue
            link_free[d] = begin + (len(data) + 28) / args.bw
            t = link_free[d]
        push(t, out_sock, data, dest, d)
    if rng.random() * 100 < args.stale_pct:
        st['stale'] += 1
        push(now + rng.uniform(0.5, 1.0) * args.stale_ms / 1000, out_sock, data, dest, d)

log(f'relay A={A} via :{args.pa}  B={B} via :{args.pb}  {vars(args)}')
was_stalled = False
dumped = {'ab': 0, 'ba': 0}
while True:
    now = time.monotonic()
    if args.duration and now - start > args.duration:
        break
    if args.oneway_every and now >= oneway['next']:
        oneway['dir'] = rng.choice(['ab', 'ba']) if args.dir == 'both' else args.dir
        oneway['until'] = now + args.oneway_len
        oneway['next'] = oneway['until'] + rng.expovariate(1 / args.oneway_every)
        log(f"one-way outage {oneway['dir']} for {args.oneway_len:.1f} s")
    timeout = 0.02
    if queue:
        timeout = max(0.0, min(timeout, queue[0][0] - now))
    r, _, _ = select.select([sa, sb], [], [], timeout)
    now = time.monotonic()
    for s in r:
        while True:
            try:
                data, src = s.recvfrom(65535)
            except (BlockingIOError, ConnectionResetError):
                break
            side, out, dest, d = ('a', sb, B, 'ab') if s is sa else ('b', sa, A, 'ba')
            if last_src.get(side) != src:
                last_src[side] = src; log(f'{side.upper()} talks from {src}')
            if dumped[d] < args.dump:
                dumped[d] += 1; log(f'{d} {len(data)}: {data[:40].hex()}')
            learn(data)
            schedule(now, out, data, dest, d)
    while queue and queue[0][0] <= now:
        _, _, out, data, dest, d = heapq.heappop(queue)
        try:
            out.sendto(data, dest)
            stats[d]['tx'] += 1
        except OSError as e:
            log(f'send {d} failed: {e}')
    st = stalled(now)
    if st != was_stalled:
        log('stall begins' if st else 'stall ends')
        was_stalled = st
    if now - last_stats >= args.stats:
        last_stats = now
        log(' | '.join(d + ' ' + ' '.join(f'{k}={v}' for k, v in s.items() if v) for d, s in stats.items()))
log('done ' + ' | '.join(d + ' ' + ' '.join(f'{k}={v}' for k, v in s.items() if v) for d, s in stats.items()))
