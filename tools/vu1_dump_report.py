import sys, os, struct, glob, collections
d = sys.argv[1]
files = sorted(glob.glob(os.path.join(d, '*.bin')), key=lambda f: int(os.path.splitext(os.path.basename(f))[0]))  # NNNN.bin, may pass 9999
CS = DS = 0x4000
runs = []
for f in files:
    b = open(f, 'rb').read()
    code = b[:CS]; before = b[CS:CS+DS]; after = b[CS+DS:CS+2*DS]
    ex = struct.unpack('<5I', b[CS+2*DS+512+64:CS+2*DS+512+64+20])
    runs.append(dict(pc=ex[0] & 0x7FFFFFFF, top=ex[1], itop=ex[2], before=before, after=after, code=code))
n = len(runs)
print('runs dumped', n)
pcs = [r['pc'] for r in runs]
# frame period: lag with the best match of the program sequence
best = max(range(800, n - 400), key=lambda L: sum(1 for i in range(n - L) if pcs[i] == pcs[i + L]) / (n - L)) if n > 1300 else 0
if best:
    print('sequence repeats best at a lag of %d runs (%.0f%% equal): runs per frame' % (best, 100.0 * sum(1 for i in range(n - best) if pcs[i] == pcs[i + best]) / (n - best)))
fr = runs[:best] if best else runs
def q(buf, i): return buf[i*16:i*16+16]
NQ = DS // 16
stat = collections.OrderedDict()
prev_after = None
for r in fr:
    s = stat.setdefault(r['pc'], dict(n=0, unp=0, wr=0, unp_lo=NQ, unp_hi=0, wr_lo=NQ, wr_hi=0, tops=collections.Counter()))
    s['n'] += 1; s['tops'][r['top']] += 1
    if prev_after is not None:
        ch = [i for i in range(NQ) if q(prev_after, i) != q(r['before'], i)]
        s['unp'] += len(ch)
        if ch: s['unp_lo'] = min(s['unp_lo'], ch[0]); s['unp_hi'] = max(s['unp_hi'], ch[-1])
    ch = [i for i in range(NQ) if q(r['before'], i) != q(r['after'], i)]
    s['wr'] += len(ch)
    if ch: s['wr_lo'] = min(s['wr_lo'], ch[0]); s['wr_hi'] = max(s['wr_hi'], ch[-1])
    prev_after = r['after']
# static look at each program
code = runs[-1]['code']
def pair(i): lo, up = struct.unpack('<II', code[i*8:i*8+8]); return lo, up
def count_pair(lo, up, c):
    # Upper and lower op counts for one pair (branch targets are followed in static()).
    op = up & 0x3F
    code11 = ((up >> 6) & 0x1F) << 2 | (up & 3)
    if (up & 0x7FF) == 0x2FF: c['up_nop'] += 1
    elif op >= 0x3C:
        if code11 in (0x08,0x09,0x0A,0x0B,0x21,0x23,0x29,0x0C,0x0D,0x0E,0x0F,0x25,0x27,0x2D): c['madd'] += 1
        elif code11 in (0x18,0x19,0x1A,0x1B,0x1C,0x1E,0x2A): c['mul'] += 1
        elif code11 in (0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17): c['itof/ftoi'] += 1
        elif code11 == 0x1F: c['clip'] += 1
        elif code11 == 0x2E: c['opmula'] += 1
        else: c['add/sub'] += 1
    elif op in (0x08,0x09,0x0A,0x0B,0x21,0x23,0x29,0x0C,0x0D,0x0E,0x0F,0x25,0x27,0x2D): c['madd'] += 1
    elif op in (0x18,0x19,0x1A,0x1B,0x1C,0x1E,0x2A): c['mul'] += 1
    elif op in (0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x1D,0x1F,0x2B,0x2F): c['max/mini'] += 1
    elif op == 0x2E: c['opmsub'] += 1
    else: c['add/sub'] += 1
    if up >> 31: return   # I bit: the lower word is a float constant
    lop = lo >> 25
    l11 = lo & 0x7FF
    if lo == 0 or (lo & 0xFE0007FF) == 0x8000033C and ((lo >> 11) & 0x3FF) == 0: c['lo_nop'] += 1
    if lop == 0x40:
        if l11 == 0x6FC: c['xgkick'] += 1
        elif l11 in (0x3BC,): c['div'] += 1
        elif l11 in (0x3BD, 0x3BE): c['sqrt'] += 1
        elif l11 in (0x37C, 0x37E): c['lqi/lqd'] += 1
        elif l11 in (0x37D, 0x37F): c['sqi/sqd'] += 1
    elif lop == 0x00: c['lq'] += 1
    elif lop == 0x01: c['sq'] += 1
    elif lop in (0x04, 0x05): c['ilw/isw'] += 1
    elif 0x10 <= lop <= 0x1C: c['flagtest'] += 1
    elif lop in (0x24, 0x25): c['jr'] += 1
def static(pc):
    seen = set(); todo = [pc // 8]; c = collections.Counter(); back = []
    def delay_slot(i):
        # The pair after an unconditional branch or an E bit runs too: count it, but follow nothing past it.
        j = (i + 1) & 0x7FF
        if j not in seen:
            seen.add(j); count_pair(*pair(j), c)
    while todo:
        i = todo.pop() & 0x7FF
        while i not in seen:
            seen.add(i); lo, up = pair(i)
            count_pair(lo, up, c)
            if not up >> 31:
                lop = lo >> 25
                if lop in (0x20, 0x21, 0x28, 0x29, 0x2C, 0x2D, 0x2E, 0x2F):
                    imm = lo & 0x7FF
                    if imm & 0x400: imm -= 0x800
                    t = (i + 1 + imm) & 0x7FF
                    todo.append(t)
                    if t <= i: back.append((t, i))
                    if lop == 0x20:   # unconditional: the delay slot, then the target only
                        delay_slot(i); break
            if up & 0x40000000:
                delay_slot(i); break
            i = (i + 1) & 0x7FF
    loops = sorted(set(back))
    inner = min((b - a + 1 for a, b in loops), default=0)
    return len(seen), c, loops, inner
print()
tot = sum(s['n'] for s in stat.values())
for pc, s in sorted(stat.items(), key=lambda kv: -kv[1]['n']):
    npairs, c, loops, inner = static(pc)
    feats = ' '.join('%s=%d' % (k, c[k]) for k in ('madd','mul','add/sub','max/mini','itof/ftoi','clip','opmula','opmsub','div','sqrt','lq','sq','lqi/lqd','sqi/sqd','flagtest','xgkick','jr') if c[k])
    print('0x%04x: %4d runs/frame | unpacked before it: %.0f qw (0x%03x-0x%03x) | writes %.0f qw (0x%03x-0x%03x) | TOP %s' % (
        pc, s['n'], s['unp'] / s['n'], s['unp_lo'] if s['unp'] else 0, s['unp_hi'], s['wr'] / s['n'], s['wr_lo'] if s['wr'] else 0, s['wr_hi'],
        ','.join('0x%x' % t for t, _ in s['tops'].most_common(3))))
    print('        code: %d pairs reachable, %d loops, shortest loop %d pairs | %s' % (npairs, len(loops), inner, feats))
# the order of programs in a frame, run-length encoded, first 60 items and a split in two halves
rle = []
for r in fr:
    if rle and rle[-1][0] == r['pc']: rle[-1][1] += 1
    else: rle.append([r['pc'], 1])
print()
print('order in the frame (program x runs), first 70 entries of %d:' % len(rle))
print(' '.join('%x*%d' % (p, k) for p, k in rle[:70]))
# where is the frame split in two similar halves? compare program counts in halves
half = len(fr) // 2
a = collections.Counter(r['pc'] for r in fr[:half]); b2 = collections.Counter(r['pc'] for r in fr[half:])
print('program counts, first half vs second half of the frame:', ' '.join('%x:%d/%d' % (p, a[p], b2[p]) for p in sorted(set(a) | set(b2))))
