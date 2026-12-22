"""The scheduled C64x code of the assembly functions, as it stands in blob.dis (parallel packets, delay slots), against the step by
step meaning of the .sa source, on random and valid input with the decoder's own tables. PC test only.
py -3 -I dspcode.py <tree_full11g> <runs> <blob.dis> [...]"""
import random, re, sys
from pathlib import Path
M32 = 0xffffffff
s32 = lambda v: (v & M32) - (1 << 32) if v & 0x80000000 else v & M32
SIZE = {'LDW': 4, 'STW': 4, 'LDNW': 4, 'STNW': 4, 'LDHU': 2, 'LDH': 2, 'STH': 2, 'LDBU': 1, 'LDB': 1, 'STB': 1, 'LDDW': 8, 'STDW': 8, 'LDNDW': 8, 'STNDW': 8}
class Bad(Exception): pass
class Mem:
    def __init__(s): s.b = bytearray(0x20000); s.w = set()
    def chk(s, a, n, al):
        if al and a % n: raise Bad(f'misaligned {a:#x}/{n}')
        if a < 0x100 or a + n > len(s.b): raise Bad(f'outside {a:#x}')
    def rd(s, a, n, al=True): s.chk(a, n, al); return int.from_bytes(s.b[a:a + n], 'little')
    def wr(s, a, n, v, al=True): s.chk(a, n, al); s.b[a:a + n] = (v & ((1 << 8 * n) - 1)).to_bytes(n, 'little')
def lmbd(v):
    return 32 - (v & M32).bit_length()
def alu(op, a):
    x = a[0]; y = a[1] if len(a) > 1 else 0
    if op in ('MV', 'MVK', 'MVC'): return x
    if op in ('ADD', 'ADDU'): return x + y
    if op == 'SUB': return x - y
    if op == 'AND': return x & y
    if op == 'OR': return x | y
    if op == 'XOR': return x ^ y
    if op == 'NEG': return -x
    if op == 'ZERO': return 0
    if op == 'SHL': y &= 63; return 0 if y > 31 else x << y
    if op == 'SHRU': y &= 63; return 0 if y > 31 else (x & M32) >> y
    if op == 'SHR': y &= 63; return s32(x) >> min(y, 31)
    if op == 'CMPGT': return int(s32(x) > s32(y))
    if op == 'CMPLT': return int(s32(x) < s32(y))
    if op == 'CMPEQ': return int(x & M32 == y & M32)
    if op == 'LMBD':
        if x & 1 != 1: raise Bad('lmbd 0')
        return lmbd(y)
    if op == 'SWAP4': return (x & 0xff00ff) << 8 | x >> 8 & 0xff00ff
    if op == 'SWAP2': return x << 16 | (x & M32) >> 16
    if op == 'EXTU': return (x << y & M32) >> a[2]
    if op == 'EXT': return s32(x << y) >> a[2]
    if op in ('CLR', 'SET'):
        k = ((1 << a[2] + 1) - 1) & ~((1 << y) - 1); return x & ~k if op == 'CLR' else x | k
    if op in ('MPY', 'SMPY'): h = lambda v: (v & 0xffff) - (v << 1 & 0x10000); return h(x) * h(y)
    raise Bad('op ' + op)
# ---------------------------------------------------------------- the scheduled code
REG = re.compile(r'(?:[AB]\d+|CSR|IRP)$')
class Fun:
    def __init__(s, dis, name):
        L = dis; i = next(k for k, l in enumerate(L) if l.split()[1:] == [name + ':']); s.p = {}; cur = None; s.start = None
        for l in L[i + 1:]:
            m = re.match(r'([0-9a-f]{8})   ([0-9a-f]{8})\s(.*)', l)
            if not m:
                if ':' in l and s.start is not None and '.text:' + name not in l and not l.strip().endswith('.text:' + name + ':'): break
                continue
            a, t = int(m[1], 16), m[3].strip(); par = t.startswith('||'); t = t[2:].strip() if par else t
            pr = None; q = re.match(r'\[(!?)\s*([AB]\d+)\]\s*(\|\|)?\s*(.*)', t)
            if q: pr = (q[1] == '!', q[2]); par = par or bool(q[3]); t = q[4]
            if t.startswith('||'): par = True; t = t[2:].strip()
            op, _, r = t.partition(' '); op = op.split('.')[0]; ar = [x.strip() for x in r.split(',') if x.strip()]
            if s.start is None: s.start = a; par = False
            if not par: cur = a; s.p[cur] = []
            s.p[cur].append((pr, op, ar)); s.last = a
        ks = sorted(s.p); s.nxt = dict(zip(ks, ks[1:]))
    def run(s, mem, args, rng):
        R = {f'{f}{i}': rng.getrandbits(32) for f in 'AB' for i in range(32)}
        R['B15'] = 0x1f000; R['CSR'] = 0x103; R['IRP'] = 0; RET = 0xfffffff0; R['B3'] = RET
        for r, v in zip(('A4', 'B4', 'A6', 'B6', 'A8', 'B8', 'A10', 'B10', 'A12'), args): R[r] = v & M32
        keep = {r: R[r] for r in [f'{f}{i}' for f in 'AB' for i in range(10, 16)]}
        pend = {}; stores = {}; cyc = 0; pc = s.start; br = []
        def val(x):
            if REG.match(x): return R[x]
            return int(x.split('=')[0], 0) & M32
        def tick():
            nonlocal cyc
            for r, v in pend.pop(cyc, []): R[r] = v & M32
            cyc += 1
        while True:
            if pc not in s.p: raise Bad(f'pc {pc:#x}')
            w = []; ms = []; nop = 1
            for pr, op, a in s.p[pc]:
                if op == 'NOP': nop = max(nop, int(a[0], 0) if a else 1); continue
                if op == 'BNOP': nop = max(nop, 1 + (int(a[1], 0) if len(a) > 1 else 0))
                if pr and (R[pr[1]] == 0) != pr[0]:
                    continue
                if op in ('B', 'BNOP'):
                    t = R[a[0]] if REG.match(a[0]) else int(re.search(r'0x[0-9a-f]+', a[0])[0], 16)
                    br.append((cyc + 5, t))
                elif op in SIZE:
                    ld = op.startswith('LD'); ad = a[0] if ld else a[1]; rg = a[1] if ld else a[0]; n = SIZE[op]; al = 'N' not in op
                    m = re.fullmatch(r'\*(\+\+|--|\+|-)?([AB]\d+)(\+\+|--)?(?:\[(\w+)\]|\((\w+)\))?', ad)
                    if not m: raise Bad('address ' + ad)
                    o = (val(m[4]) * n if m[4] else int(m[5], 0) if m[5] else (n if m[1] in ('++', '--') or m[3] else 0)); neg = '-' in (m[1] or m[3] or '')
                    e = (R[m[2]] + (-o if neg else o)) & M32; at = R[m[2]] if m[3] else e
                    if m[1] in ('++', '--') or m[3]: w.append((0, m[2], e))
                    if ld:
                        v = ('ld', at, n, al, rg); w.append((4, rg, v))
                    else:
                        if ':' in rg: h, l = rg.split(':'); v = R[h] << 32 | R[l]
                        else: v = R[rg]
                        ms.append((at, n, v, al))
                elif op == 'MVKH': w.append((0, a[1], R[a[1]] & 0xffff | val(a[0]) & 0xffff0000))
                elif op == 'BDEC':
                    if s32(R[a[1]]) >= 0: br.append((cyc + 5, int(re.search(r'0x[0-9a-f]+', a[0])[0], 16))); w.append((0, a[1], R[a[1]] - 1))
                elif op == 'ADDK': w.append((0, a[1], R[a[1]] + val(a[0])))
                elif op == 'ZERO': w.append((0, a[-1], 0))
                else: w.append((1 if op.startswith('MPY') else 0, a[-1], alu(op, [val(x) for x in a[:-1]])))
            # loads read memory of the cycle they start in; stores land after them
            for d, r, v in w:
                if isinstance(v, tuple):
                    x = mem.rd(v[1], v[2], v[3])
                    if ':' in r: h, l = r.split(':'); pend.setdefault(cyc + d, []).extend([(l, x & M32), (h, x >> 32)])
                    else: pend.setdefault(cyc + d, []).append((r, x))
                else: pend.setdefault(cyc + d, []).append((r, v))
            for at, n, v, al in ms: mem.wr(at, n, v, al)
            nx = s.nxt.get(pc); done = None
            for _ in range(nop):
                tick()
                h = [t for c, t in br if c == cyc - 1]
                if h: done = h[0]; br = [x for x in br if x[0] > cyc - 1]; break
            if cyc > 200000: raise Bad('runaway')
            if done == RET:
                for r, v in keep.items():
                    if R[r] != v: raise Bad(f'{r} not kept')
                s.cycles = cyc; return R['A4']
            pc = done if done is not None else nx
# ---------------------------------------------------------------- the source, one step at a time
class Src:
    def __init__(s, path, name):
        s.i, s.lab, s.args, on = [], {}, [], False
        for l in path.read_text().splitlines():
            l = l.split(';')[0].strip()
            if not l: continue
            m = re.match(r'_(\w+):\s*\.cproc\s*(.*)', l)
            if m: on = '_' + m[1] == name; s.args = [x.strip() for x in m[2].split(',')] if on else s.args; continue
            if not on: continue
            if l.startswith('.endproc'): break
            if l.startswith('.reg') or l.startswith('.no_mdep'): continue
            m = re.match(r'(\w+):\s*(.*)', l)
            if m: s.lab[m[1]] = len(s.i); l = m[2]
            if not l or l.startswith('.trip'): continue
            pr = None; m = re.match(r'\[(!?)(\w+)\]\s*(.*)', l)
            if m: pr = (m[1] == '!', m[2]); l = m[3]
            op, _, r = l.partition(' '); s.i.append((pr, op.upper(), [x.strip() for x in r.split(',') if x.strip()]))
    def run(s, mem, args):
        R = dict(zip(s.args, args)); pc = n = 0
        val = lambda x: R[x] if x in R else int(x, 0) & M32
        def ea(x, n):
            m = re.fullmatch(r'\*\+?(\w+)(?:\[(\w+)\]|\((\w+)\))?', x); return (R[m[1]] + (val(m[2]) * n if m[2] else int(m[3]) if m[3] else 0)) & M32
        while True:
            n += 1
            if n > 200000: raise Bad('runaway')
            pr, op, a = s.i[pc]; pc += 1
            if op == '.RETURN': return R[a[0]] if a else 0
            if pr and (R[pr[1]] == 0) != pr[0]: continue
            if op == 'B': pc = s.lab[a[0]]
            elif op in SIZE:
                z = SIZE[op]; al = 'N' not in op
                if op[0] == 'L':
                    v = mem.rd(ea(a[0], z), z, al)
                    if ':' in a[1]: h, l = a[1].split(':'); R[l] = v & M32; R[h] = v >> 32
                    else: R[a[1]] = v
                else:
                    if ':' in a[0]: h, l = a[0].split(':'); v = R[h] << 32 | R[l]
                    else: v = val(a[0])
                    mem.wr(ea(a[1], z), z, v, al)
            elif op == 'ZERO': R[a[0]] = 0
            else: R[a[-1]] = alu(op, [val(x) for x in a[:-1]]) & M32
# ---------------------------------------------------------------- input
def arrays(t):
    out = {}
    for m in re.finditer(r'(\w+)((?:\[\w+\])+)\s*=\s*\{(.*?)\};', re.sub(r'/\*.*?\*/', '', t, flags=re.S), re.S): out[m[1]] = [int(x, 0) for x in re.findall(r'0x[0-9a-fA-F]+|\d+', m[3])]
    return out
def main():
    tree, runs = Path(sys.argv[1]), int(sys.argv[2]); T = arrays((tree / 'src/c64avc_vlc.inc').read_text())
    print('tables:', {k: len(v) for k, v in T.items()})
    tok = next(v for v in T.values() if len(v) >= 512 and max(v) > 255); by = [v for v in T.values() if v is not tok]
    tot = next(v for k, v in T.items() if 'total' in k); rn = next(v for k, v in T.items() if 'run' in k)
    S = tree / 'src/c64x'; bad = 0
    P = {'_cav_block_c64x': 'block', '_cav_ue_c64x': 'ue', '_cv_copy_skip_c64x': 'skip', '_cv_skip_edges_c64x': 'skip'}
    src = {n: Src(S / f'c64avc_cavlc_{f}.sa', n) for n, f in P.items()}
    for d in sys.argv[3:]:
        dis = Path(d).read_text(errors='replace').splitlines(); cnt = {}
        for n in P:
            f = Fun(dis, n); rng = random.Random(7); ok = taken = cyc = 0
            for k in range(runs if 'cav_' in n else runs // 20 + 6):
                a, b = Mem(), Mem(); fill = rng.randbytes(0x8000); a.b[0x1000:0x9000] = fill
                if n in ('_cav_block_c64x', '_cav_ue_c64x'):
                    st, ptr = 0x9000, 0x1000 + rng.randrange(64); ln = rng.choice((rng.randrange(12), rng.randrange(90), 200, 400))
                    if rng.random() < .6:                              # long codes and big levels need zeros in the stream
                        for q in range(ptr, ptr + 80):
                            if rng.random() < .4: a.b[q] &= rng.choice((0, 1, 3, 0x11, 0x80))
                    for o, v in ((8, rng.randrange(8)), (12, ptr), (16, ptr + ln)): a.wr(st + o, 4, v)
                    a.b[st + 37] = int(rng.random() < .03)
                    if n == '_cav_ue_c64x': args = [st]
                    else:
                        lim = rng.choice((4, 15, 16, 16, 16)); nc = -1 if lim == 4 else rng.randrange(17)
                        for i, v in enumerate(tok): a.wr(0xa000 + 2 * i, 2, v)
                        for i, v in enumerate(tot): a.wr(0xb000 + i, 1, v)
                        for i, v in enumerate(rn): a.wr(0xc000 + i, 1, v)
                        z = list(range(16)); rng.shuffle(z); a.b[0xd000:0xd010] = bytes(z)
                        args = [st, nc, lim, 0xd000, 0xe000 + 2 * rng.randrange(8), 0xf000, 0xa000, 0xb000, 0xc000]
                elif n == '_cv_copy_skip_c64x': args = [0x9000 + 8 * rng.randrange(4), 0x1000 + 8 * rng.randrange(4), rng.randrange(3)]
                else: args = [0x2000 + 8 * rng.randrange(9), 0x5000 + 8 * rng.randrange(9), rng.choice((3, 11, rng.randrange(1, 12)))]
                if n == '_cv_copy_skip_c64x': a.b[0x1000:0x9000] = rng.randbytes(0x8000)
                b.b[:] = a.b
                try: x = src[n].run(a, [v & M32 for v in args])
                except Bad as e: x = 'src ' + str(e)
                try: y = f.run(b, args, rng); cyc += f.cycles
                except Bad as e: y = 'dsp ' + str(e)
                if 'cav_' not in n: x = y if not isinstance(y, str) else x       # no result
                if x == M32:
                    # C retries: levels and dst may hold anything, the reader must not have moved
                    same = x == y and a.b[0x9000:0x9010] == b.b[0x9000:0x9010]
                else: same = x == y and a.b == b.b; taken += 1
                ok += same
                if not same:
                    bad += 1
                    if bad < 6: print('DIFFERENT', n, k, [hex(v & M32) for v in args], x, y, [hex(i) for i in range(len(a.b)) if a.b[i] != b.b[i]][:6])
            cnt[n] = (ok, taken, cyc // max(1, k + 1), sum(map(len, f.p.values())))
        print(Path(d).parts[-3], '; '.join(f'{n}: {o} equal, {t} finished in asm, {c} cycles avg, {i} instructions' for n, (o, t, c, i) in cnt.items()))
    print('RESULT:', 'OK' if not bad else f'{bad} DIFFERENT')
main()
