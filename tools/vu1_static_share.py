import sys, os, struct, glob, hashlib, collections
d = sys.argv[1]
CS = DS = 0x4000; NQ = DS // 16
cyc = {0x2c18:2745,0x1ee0:15157,0x0bd8:873,0x2460:14701,0x2190:19613,0x1318:1295,0x19d0:1434,0x0848:1371,0x3090:2641,0x26f0:14140,0x0540:1263,0x0000:66}
keys = []; prev = None
for f in sorted(glob.glob(os.path.join(d, '*.bin')), key=lambda f: int(os.path.splitext(os.path.basename(f))[0])):  # NNNN.bin, may pass 9999
    with open(f, 'rb') as fh:
        fh.seek(CS); before = fh.read(DS); after = fh.read(DS); fh.seek(CS + 2*DS + 512 + 64); pc = struct.unpack('<I', fh.read(4))[0] & 0x7FFFFFFF
    if prev is not None:
        h = hashlib.blake2b(digest_size=8); n = 0
        for i in range(NQ):
            a = before[i*16:i*16+16]
            if a != prev[i*16:i*16+16]:
                h.update(struct.pack('<H', i)); h.update(a); n += 1
        keys.append((pc, h.digest(), n))
    prev = after
where = collections.defaultdict(list)
for i, (pc, h, n) in enumerate(keys): where[(pc, h)].append(i)
per = collections.defaultdict(lambda: [0, 0, 0])
for i, (pc, h, n) in enumerate(keys):
    rep = any(abs(j - i) > 800 for j in where[(pc, h)])
    p = per[pc]; p[0] += 1; p[1] += 1 if rep else 0; p[2] += n
tot = st = 0.0
print('runs', len(keys))
if not keys: sys.exit('need at least 2 dumps to compare')
for pc, (n, r, q) in sorted(per.items(), key=lambda kv: -kv[1][0] * cyc.get(kv[0], 1300)):
    c = cyc.get(pc, 1300); tot += n * c; st += r * c
    print('0x%04x: %5d runs, input repeats in another frame: %5.1f%%, %4.0f qwords unpacked per run' % (pc, n, 100.0 * r / n, q / n))
print('share of VU1 cycles in runs whose unpacked input repeats in another frame: %.1f%% (cycles per run taken from the earlier measurement)' % (100.0 * st / tot))
print('upper bound: input is taken as the bytes that differ from the previous run\'s output, so unpacked data equal to what was already there is not seen')
