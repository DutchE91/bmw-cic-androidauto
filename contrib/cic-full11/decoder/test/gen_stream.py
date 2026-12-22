"""Random but valid CAVLC H.264 streams (I/P, every macroblock type, skip runs, several slices and references).
py -3 -I gen_stream.py <out> <seed> <mb_w> <mb_h> <pictures> <style>   style: mix | map (mostly skips) | dense"""
import random, struct, sys, importlib.util
from pathlib import Path
spec = importlib.util.spec_from_file_location('gc', Path(__file__).resolve().parent / 'gen_cavlc.py'); gc = importlib.util.module_from_spec(spec); spec.loader.exec_module(gc)
CT = [r.split() for r in gc.CT]; CTDC = gc.CTDC[0].split(); TZ = [r.split() for r in gc.TZ]; TZDC = [r.split() for r in gc.TZDC]; RB = [r.split() for r in gc.RB]
CBP_INTRA = [47,31,15,0,23,27,29,30,7,11,13,14,39,43,45,46,16,3,5,10,12,19,21,26,28,35,37,42,44,1,2,4,8,17,18,20,24,6,9,22,25,32,33,34,36,40,38,41]
CBP_INTER = [0,16,1,2,4,8,32,3,5,10,12,15,47,7,11,13,14,6,9,31,35,37,42,44,33,34,36,40,39,43,45,46,17,18,20,24,19,21,26,28,23,27,29,30,22,25,38,41]
Z2R = [0,1,4,5,2,3,6,7,8,9,12,13,10,11,14,15]
out, seed, W, H, PICS, style = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5]), sys.argv[6]
R = random.Random(seed)
class B:
    def __init__(s): s.b = []
    def u(s, v, n): 
        if n: s.b.append(format(v, f'0{n}b'))
    def ue(s, v): x = format(v + 1, 'b'); s.b.append('0' * (len(x) - 1) + x)
    def se(s, v): s.ue(2 * v - 1 if v > 0 else -2 * v)
    def s(s, t): s.b.append(t)
    def ln(s): return sum(map(len, s.b))
    def nal(s, hdr):
        t = ''.join(s.b) + '1'; t += '0' * (-len(t) % 8); raw = int(t, 2).to_bytes(len(t) // 8, 'big'); o = bytearray([hdr]); z = 0
        for x in raw:
            if z >= 2 and x <= 3: o.append(3); z = 0
            o.append(x); z = z + 1 if x == 0 else 0
        return b'\0\0\0\1' + bytes(o)
def block(b, nc, mx, dense):
    """writes one residual block, returns TotalCoeff"""
    p = R.random()
    tc = 0 if p < (0.35, 0.03)[dense] else min(mx, 1 + int(R.expovariate((0.5, 0.12)[dense]))) if p < 0.97 else mx
    lv = []
    big = R.random() < 0.02
    for i in range(tc):
        m = 1 if R.random() < 0.6 else 1 + int(R.expovariate(0.3))
        if big: m = R.choice([7, 8, 15, 16, 30, 31, 90, 400, 1500, 2000])
        lv.append(m * R.choice((1, -1)))
    t1 = 0
    while t1 < min(3, tc) and abs(lv[t1]) == 1: t1 += 1     # lv: highest frequency first
    b.s((CTDC if nc < 0 else CT[0 if nc < 2 else 1 if nc < 4 else 2 if nc < 8 else 3])[4 * tc + t1])
    if not tc: return 0
    for i in range(t1): b.u(int(lv[i] < 0), 1)
    sl = 1 if tc > 10 and t1 < 3 else 0
    for i in range(t1, tc):
        l = lv[i]; c = 2 * l - 2 if l > 0 else -2 * l - 1
        if i == t1 and t1 < 3: c -= 2
        if sl == 0:
            if c < 14: b.s('0' * c + '1')
            elif c < 30: b.s('0' * 14 + '1'); b.u(c - 14, 4)
            elif c - 30 < 4096: b.s('0' * 15 + '1'); b.u(c - 30, 12)
            else: b.s('0' * 16 + '1'); b.u(c - 30 - 4096, 13)
        else:
            if c < 15 << sl: b.s('0' * (c >> sl) + '1'); b.u(c & ((1 << sl) - 1), sl)
            elif c - (15 << sl) < 4096: b.s('0' * 15 + '1'); b.u(c - (15 << sl), 12)
            else: b.s('0' * 16 + '1'); b.u(c - (15 << sl) - 4096, 13)
        if sl == 0: sl = 1
        if abs(l) > 3 << (sl - 1) and sl < 6: sl += 1
    z = 0
    if tc < mx:
        z = R.choice((0, 0, R.randint(0, mx - tc), min(R.randint(0, 3), mx - tc)))
        b.s((TZDC if nc < 0 else TZ)[tc - 1][z])
    for i in range(tc - 1):
        if z <= 0: break
        r = min(z, R.choice((0, 0, 1, R.randint(0, z)))); b.s(RB[min(z, 7) - 1][r]); z -= r
    return tc
def ncof(a, b): return (a + b + 1) >> 1 if a is not None and b is not None else a if a is not None else b if b is not None else 0
def picture(idx, idr, fn):
    sid = [None] * (W * H); Y = {}; C = {}; nals = []; mb = 0; sl = 0
    while mb < W * H:
        b = B(); first = mb; I = idr or R.random() < 0.05; nref = 1
        last = W * H if R.random() < 0.6 else min(W * H, mb + 1 + R.randint(0, W * H))
        b.ue(mb); b.ue(7 if I and False else 2 if I else 0); b.ue(0); b.u(fn & 15, 4)
        if idr: b.ue(idx & 1)
        if not I:
            navail = min(REFS, idx - LASTIDR); nref = R.randint(1, max(1, navail))
            b.u(1, 1); b.ue(nref - 1); b.u(0, 1)
        if idr: b.u(0, 2)
        else: b.u(0, 1)
        qp = R.randint(18, 40); b.se(qp - 26); dbk = R.choice((0, 0, 0, 1)); b.ue(dbk)
        if dbk != 1: b.se(R.randint(-2, 2)); b.se(R.randint(-2, 2))
        run = 0
        pskip = {'mix': 0.4, 'map': 0.9, 'dense': 0.05}[style]
        while mb < last:
            if not I and (R.random() < pskip):
                n = 1 + int(R.expovariate({'mix': 0.4, 'map': 0.04, 'dense': 1}[style])); n = min(n, last - mb)
                for k in range(n): sid[mb] = sl; Y[mb] = [0] * 16; C[mb] = [[0] * 4, [0] * 4]; mb += 1
                run += n
                continue
            if not I: b.ue(run); run = 0
            x, y = mb % W, mb // W
            L = mb - 1 if x and sid[mb - 1] == sl else None; T = mb - W if y and sid[mb - W] == sl else None
            ty = [0] * 16; tcc = [[0] * 4, [0] * 4]; dense = style == 'dense' and R.random() < 0.6
            intra = I or R.random() < 0.12; base = 0 if I else 5; full = L is not None and T is not None
            TL = full and sid[mb - W - 1] == sl
            i16 = False
            if intra and R.random() < 0.02:
                b.ue(base + 25); b.s('0' * (-(b.ln()) % 8)); b.s(''.join(format(R.randint(1, 255), '08b') for _ in range(384))); Y[mb] = [16] * 16; C[mb] = [[16] * 4, [16] * 4]; sid[mb] = sl; mb += 1
                continue
            cl = cc = 0
            if intra:
                if R.random() < 0.5:
                    i16 = True; cl = R.choice((0, 15)); cc = R.randint(0, 2); b.ue(base + 1 + (R.randint(0, 3) if TL else 2) + 4 * cc + (12 if cl else 0))
                else:
                    b.ue(base)
                    for k in range(16):
                        if TL and R.random() < 0.5: b.u(0, 1); b.u(R.randint(0, 7), 3)
                        else: b.u(1, 1)
                b.ue(R.randint(0, 3) if TL else 0)
            else:
                t = R.choice((0, 0, 0, 1, 2, 3, 3) + ((4,) if nref > 1 else ())); b.ue(t); small = lambda: R.choice((0, 0, 0, R.randint(-3, 3), R.randint(-40, 40)))
                sub = [R.randint(0, 3) for _ in range(4)] if t >= 3 else []
                for q in sub: b.ue(q)
                parts = {0: 1, 1: 2, 2: 2}.get(t, 4)
                if nref > 1 and t != 4:
                    for q in range(parts):
                        r = R.randint(0, nref - 1)
                        if nref == 2: b.u(1 - r, 1)
                        else: b.ue(r)
                for q in range(sum((1, 2, 2, 4)[q] for q in sub) if sub else parts): b.se(small()); b.se(small())
            if not i16:
                cl = R.choice((0, 15, R.randint(0, 15))); cc = R.randint(0, 2); b.ue((CBP_INTRA if intra else CBP_INTER).index(cl | cc << 4))
            if cl or cc or i16:
                dq = R.choice((0, 0, 0, R.randint(-3, 3))); dq = dq if 14 <= qp + dq <= 44 else 0; qp += dq; b.se(dq)
                def nl(r): return ncof(ty[r - 1] if r & 3 else Y[L][r + 3] if L is not None else None, ty[r - 4] if r > 3 else Y[T][r + 12] if T is not None else None)
                if i16: block(b, nl(0), 16, dense)
                for k in range(16):
                    if cl >> (k >> 2) & 1: ty[Z2R[k]] = block(b, nl(Z2R[k]), 15 if i16 else 16, dense)
                if cc:
                    for p in range(2): block(b, -1, 4, dense)
                if cc == 2:
                    for p in range(2):
                        for k in range(4): tcc[p][k] = block(b, ncof(tcc[p][k - 1] if k & 1 else C[L][p][k + 1] if L is not None else None, tcc[p][k - 2] if k > 1 else C[T][p][k + 2] if T is not None else None), 15, dense)
            Y[mb] = ty; C[mb] = tcc; sid[mb] = sl; mb += 1
        if run: b.ue(run)
        nals.append(b.nal(0x65 if idr else 0x61)); sl += 1
    return nals
REFS = R.randint(1, 4); LASTIDR = 0
s = B(); s.u(66, 8); s.u(0x40, 8); s.u(31, 8); s.ue(0); s.ue(0); s.ue(2); s.ue(REFS); s.u(0, 1); s.ue(W - 1); s.ue(H - 1); s.u(1, 1); s.u(1, 1); s.u(0, 1); s.u(0, 1)
p = B(); p.ue(0); p.ue(0); p.u(0, 1); p.u(0, 1); p.ue(0); p.ue(0); p.ue(0); p.u(0, 1); p.u(0, 2); p.se(0); p.se(0); p.se(R.randint(-3, 3)); p.u(1, 1); p.u(0, 1); p.u(0, 1)
o = [s.nal(0x67), p.nal(0x68)]; fn = 0
for i in range(PICS):
    idr = i == 0 or R.random() < 0.03
    if idr: LASTIDR = i; fn = 0
    o += picture(i, idr, fn); fn += 1
data = b''.join(o); Path(out).write_bytes(data); print(Path(out).name, len(data), 'bytes, refs', REFS, 'nals', len(o))
