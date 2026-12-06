import sys, struct
f, start, count = sys.argv[1], int(sys.argv[2], 16), int(sys.argv[3])
code = open(f, 'rb').read()[:0x4000]
D = lambda d: ''.join(c for c, b in zip('xyzw', (8, 4, 2, 1)) if d & b)
UP = {}
for b, n in ((0x00,'ADD'),(0x04,'SUB'),(0x08,'MADD'),(0x0c,'MSUB'),(0x10,'MAX'),(0x14,'MINI'),(0x18,'MUL')):
    for k in range(4): UP[b + k] = (n + 'xyzw'[k], 'bc')
UP.update({0x1c:('MULq','q'),0x1d:('MAXi','i'),0x1e:('MULi','i'),0x1f:('MINIi','i'),0x20:('ADDq','q'),0x21:('MADDq','q'),0x22:('ADDi','i'),0x23:('MADDi','i'),
           0x24:('SUBq','q'),0x25:('MSUBq','q'),0x26:('SUBi','i'),0x27:('MSUBi','i'),0x28:('ADD','v'),0x29:('MADD','v'),0x2a:('MUL','v'),0x2b:('MAX','v'),
           0x2c:('SUB','v'),0x2d:('MSUB','v'),0x2e:('OPMSUB','v'),0x2f:('MINI','v')})
SP = {}
for b, n in ((0x00,'ADDA'),(0x04,'SUBA'),(0x08,'MADDA'),(0x0c,'MSUBA'),(0x18,'MULA')):
    for k in range(4): SP[b + k] = (n + 'xyzw'[k], 'bc')
SP.update({0x10:('ITOF0','c'),0x11:('ITOF4','c'),0x12:('ITOF12','c'),0x13:('ITOF15','c'),0x14:('FTOI0','c'),0x15:('FTOI4','c'),0x16:('FTOI12','c'),0x17:('FTOI15','c'),
           0x1c:('MULAq','q'),0x1d:('ABS','c'),0x1e:('MULAi','i'),0x1f:('CLIP','clip'),0x20:('ADDAq','q'),0x21:('MADDAq','q'),0x22:('ADDAi','i'),0x23:('MADDAi','i'),
           0x24:('SUBAq','q'),0x25:('MSUBAq','q'),0x26:('SUBAi','i'),0x27:('MSUBAi','i'),0x28:('ADDA','v'),0x29:('MADDA','v'),0x2a:('MULA','v'),0x2c:('SUBA','v'),
           0x2d:('MSUBA','v'),0x2e:('OPMULA','v'),0x2f:('NOP','n')})
def upper(u):
    d, ft, fs, fd, op = (u >> 21) & 15, (u >> 16) & 31, (u >> 11) & 31, (u >> 6) & 31, u & 0x3F
    acc = op >= 0x3C
    n, k = SP.get(((u >> 6) & 0x1F) << 2 | (u & 3), ('?%03x' % (u & 0x7FF), 'n')) if acc else UP.get(op, ('?%02x' % op, 'n'))
    dst = 'ACC' if acc else 'vf%d' % fd
    if k == 'n': return n
    if k == 'c': return '%s.%s vf%d, vf%d' % (n, D(d), ft, fs)
    if k == 'clip': return 'CLIP vf%d.xyz, vf%d.w' % (fs, ft)
    src = {'bc': 'vf%d.%s' % (ft, 'xyzw'[u & 3]), 'q': 'Q', 'i': 'I', 'v': 'vf%d' % ft}[k]
    return '%s.%s %s, vf%d, %s' % (n, D(d), dst, fs, src)
LS = {0x33c:'MOVE',0x33d:'MR32',0x37c:'LQI',0x37d:'SQI',0x37e:'LQD',0x37f:'SQD',0x3bc:'DIV',0x3bd:'SQRT',0x3be:'RSQRT',0x3bf:'WAITQ',0x3fc:'MTIR',0x3fd:'MFIR',
      0x3fe:'ILWR',0x3ff:'ISWR',0x6bc:'XTOP',0x6bd:'XITOP',0x6fc:'XGKICK',0x67c:'MFP'}
def lower(l, i):
    op, d, it, is_, imm = l >> 25, (l >> 21) & 15, (l >> 16) & 31, (l >> 11) & 31, l & 0x7FF
    s11 = imm - 0x800 if imm & 0x400 else imm
    tgt = '0x%04x' % (((i + 1 + s11) & 0x7FF) * 8)
    if l == 0: return 'NOP'
    if op == 0x00: return 'LQ.%s vf%d, %d(vi%d)' % (D(d), it, s11, is_)
    if op == 0x01: return 'SQ.%s vf%d, %d(vi%d)' % (D(d), is_, s11, it)
    if op in (4, 5): return '%s vi%d, %d(vi%d)' % ('ILW' if op == 4 else 'ISW', it, s11, is_)
    if op in (8, 9): return '%s vi%d, vi%d, %d' % ('IADDIU' if op == 8 else 'ISUBIU', it, is_, ((l >> 10) & 0x7800) | imm)
    if op in (0x10, 0x12, 0x13): return '%s vi1, 0x%06x' % ({0x10:'FCEQ',0x12:'FCAND',0x13:'FCOR'}[op], l & 0xFFFFFF)
    if op == 0x11: return 'FCSET 0x%06x' % (l & 0xFFFFFF)
    if op == 0x1C: return 'FCGET vi%d' % it
    if op in (0x14, 0x16, 0x17): return '%s vi%d, 0x%03x' % ({0x14:'FSEQ',0x16:'FSAND',0x17:'FSOR'}[op], it, ((l >> 10) & 0x800) | imm)
    if op == 0x15: return 'FSSET 0x%03x' % (((l >> 10) & 0x800) | imm)
    if op in (0x18, 0x1A, 0x1B): return '%s vi%d, vi%d' % ({0x18:'FMEQ',0x1A:'FMAND',0x1B:'FMOR'}[op], it, is_)
    if op in (0x20, 0x21): return '%s %s' % ('B' if op == 0x20 else 'BAL vi%d,' % it, tgt)
    if op in (0x24, 0x25): return '%s vi%d' % ('JR' if op == 0x24 else 'JALR vi%d,' % it, is_)
    if op in (0x28, 0x29): return '%s vi%d, vi%d, %s' % ('IBEQ' if op == 0x28 else 'IBNE', it, is_, tgt)
    if 0x2C <= op <= 0x2F: return '%s vi%d, %s' % (('IBLTZ', 'IBGTZ', 'IBLEZ', 'IBGEZ')[op - 0x2C], is_, tgt)
    if op == 0x40:
        fn = l & 0x3F
        if fn in (0x30, 0x31, 0x34, 0x35): return '%s vi%d, vi%d, vi%d' % ({0x30:'IADD',0x31:'ISUB',0x34:'IAND',0x35:'IOR'}[fn], (l >> 6) & 31, is_, it)
        if fn == 0x32: return 'IADDI vi%d, vi%d, %d' % (it, is_, ((l >> 6) & 31) - (32 if (l >> 6) & 16 else 0))
        n = LS.get(imm, '?l%03x' % imm)
        if n in ('MOVE', 'MR32'): return '%s.%s vf%d, vf%d' % (n, D(d), it, is_)
        if n in ('LQI', 'LQD'): return '%s.%s vf%d, (vi%d)' % (n, D(d), it, is_)
        if n in ('SQI', 'SQD'): return '%s.%s vf%d, (vi%d)' % (n, D(d), is_, it)
        if n in ('DIV', 'RSQRT'): return '%s Q, vf%d.%s, vf%d.%s' % (n, is_, 'xyzw'[(l >> 21) & 3], it, 'xyzw'[(l >> 23) & 3])
        if n == 'SQRT': return 'SQRT Q, vf%d.%s' % (it, 'xyzw'[(l >> 23) & 3])
        if n == 'MTIR': return 'MTIR vi%d, vf%d.%s' % (it, is_, 'xyzw'[(l >> 21) & 3])
        if n == 'MFIR': return 'MFIR.%s vf%d, vi%d' % (D(d), it, is_)
        if n in ('ILWR', 'ISWR'): return '%s.%s vi%d, (vi%d)' % (n, D(d), it, is_)
        if n in ('XTOP', 'XITOP'): return '%s vi%d' % (n, it)
        if n == 'XGKICK': return 'XGKICK vi%d' % is_
        return n
    return '?op%02x' % op
i0 = start // 8
for i in range(i0, i0 + count):
    l, u = struct.unpack('<II', code[i * 8:i * 8 + 8])
    fl = ''.join(c for c, b in zip('IEMDT', (31, 30, 29, 28, 27)) if u >> b & 1)
    lo = ('I=%g' % struct.unpack('<f', struct.pack('<I', l))[0]) if u >> 31 else lower(l, i)
    print('%04x: %-34s | %-30s %s' % (i * 8, upper(u), lo, fl))
