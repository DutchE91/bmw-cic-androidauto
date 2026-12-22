"""Static check of the CarPlay per-build rows against the C13 HmiMain image (B1009-500-1019C). Reads files only.

py -3 -I check_c13_image.py <HmiMain> <cpl_hmi.cpp>"""
import re, struct, sys
from pathlib import Path

img = Path(sys.argv[1]).read_bytes()
src = Path(sys.argv[2]).read_text(encoding='utf-8', errors='replace')
ROW = 'B1009-500-1019C (US E9x, Build 91)'
u16 = lambda o: struct.unpack_from('<H', img, o)[0]
u32 = lambda o: struct.unpack_from('<I', img, o)[0]
phoff, phn = u32(28), u16(44)
seg = []
dyn = None
for i in range(phn):
    t, off, va, _, fs, ms, fl, _ = struct.unpack_from('<8I', img, phoff + 32 * i)
    if t == 1: seg.append((va, off, fs, ms, fl))
    if t == 2: dyn = (off, fs)


def off(a):
    for va, o, fs, ms, fl in seg:
        if va <= a < va + fs: return o + a - va
    return None


def rd(a):
    o = off(a)
    return None if o is None else u32(o)


def rh(a):
    o = off(a)
    return None if o is None else u16(o)


d = {}
for i in range(0, dyn[1], 8):
    k, v = struct.unpack_from('<2I', img, dyn[0] + i)
    if k == 0: break
    d.setdefault(k, v)
symtab, strtab, hsh = off(d[6]), off(d[5]), off(d[4])
nsym = u32(hsh + 4)
sym = {}
for i in range(nsym):
    n, v, sz, info, oth, shn = struct.unpack_from('<IIIBBH', img, symtab + 16 * i)
    if shn and v:
        e = img.index(b'\0', strtab + n)
        sym[img[strtab + n:e].decode('latin-1')] = v
print('segments', [(hex(a), hex(b), hex(c)) for a, b, c, _, _ in seg], 'exported symbols', len(sym))
fails = 0


def check(ok, msg):
    global fails
    print(('PASS ' if ok else 'FAIL ') + msg)
    fails += not ok


def row(table):
    body = src[src.index(table + '[]'):]
    m = re.search(r'\{"' + re.escape(ROW) + r'",\s*([^}]*)\}', body)
    return [int(x.strip().rstrip('UL'), 0) for x in m[1].replace('\n', ' ').split(',')]


hx = lambda v: 'None' if v is None else '0x%08x' % v
appmgr, vptr, commit, s0, s1, dbeg, dend, need = row('kCamBuilds')
vt = sym.get('_ZTV22CHmiApplicationManager')
check(vt is not None and vt + 8 == vptr, f'camera: _ZTV22CHmiApplicationManager+8 = {hx(vt and vt + 8)} = row {hx(vptr)}')
check(any(va <= appmgr < va + ms for va, o, fs, ms, fl in seg), f'camera: appmgr {hx(appmgr)} lies in a data segment')
check(rd(commit) == s0 and rd(commit + 4) == s1, f'camera: commit {hx(commit)} signature {hx(rd(commit))} {hx(rd(commit + 4))}')
# every vtable in the image that holds the commit / the draw pair at the right slots
words = [(va, struct.unpack_from('<%dI' % (fs // 4), img, o)) for va, o, fs, ms, fl in seg]
hit = [hex(va + 4 * (i - 18)) for va, w in words for i, x in enumerate(w) if x == commit and i >= 18]
check(bool(hit), f'camera: commit is slot 18 of a table at {hit}')
hit = [hex(va + 4 * (i - 11)) for va, w in words for i, x in enumerate(w) if x == dbeg and i >= 11 and w[i - 2] == dend]
check(bool(hit), f'camera: draw begin/end are slots 11/9 of a table at {hit}')
tv, word, thunk, lit, fn, fsig = row('kTuiVideoBuilds')
check(sym.get('_ZTV18CTerminalUIService') == tv, f'tuiv: _ZTV18CTerminalUIService {hx(sym.get("_ZTV18CTerminalUIService"))}')
check(rd(tv + 4 * word) == thunk and rd(thunk + 12) == lit and rd(fn) == fsig, 'tuiv: slot -> thunk, literal, function signature')
gv, gh, g0, g1, pv, ph, p0, p1 = row('kGpsRawBuilds')
for tag, s, v, h, a, b in (('raw', '_ZTVN14CPxyNavigation12CGPS_RawDataE', gv, gh, g0, g1), ('pos', '_ZTVN14CPxyNavigation13CPos_PositionE', pv, ph, p0, p1)):
    check(sym.get(s) == v and rd(v + 32) == h and rd(h) == a and rd(h + 4) == b, f'gps {tag}: vtable {hx(sym.get(s))}, handler {hx(rd(v + 32))}')


def fnv(a, n):
    h = 0x811c9dc5
    for b in img[off(a):off(a) + n]: h = ((h ^ b) * 0x01000193) & 0xffffffff
    return h


ptt_vt = sym.get('_ZTVN22CPxyControlElementsMFL11CPTTButton1E')
ph = rd(ptt_vt + 32)
print('PTT vtable', hx(ptt_vt), 'handler', hx(ph), 'FULL9 fnv(0x9c)', hx(fnv(ph, 0x9c)), 'wanted 0xe48a3b07')
for s in ('_ZTVN22CPxyControlElementsMFL16CTelephoneButtonE', '_ZTVN22CPxyControlElementsMFL12CRotaryStepsE', '_ZTVN22CPxyControlElementsMFL12CRotaryPressE',
          '_ZTV23CTerminalUIInputHandler', '_ZN14CHmiMainMenuL615controllerEventEPK9CHmiEvent', '_ZNK3bmw6Parcel9readUInt8ERh', '_ZNK3bmw6Parcel9dataAvailEv',
          '_ZN3bmw9PluginApp17addHandlerWithMapEjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE'):
    print('symbol', s, hx(sym.get(s)))


def scan(vaddr, dec_n=3):
    """Port of CarPlay's ptt_scan_dec (ptt_scan.h) without the branch snapshots."""
    UNK = ('?', 0)
    r = [UNK] * 16
    r[4], r[5] = ('this', 0), ('msg', 0)
    calls, status = [], [0]
    s8 = lambda x: x - 256 if x & 128 else x

    def step(op, pc):
        n, m = op >> 8 & 15, op >> 4 & 15
        if op & 0xf00f == 0x6003: r[n] = r[m]; return
        if op & 0xf000 == 0xe000: r[n] = ('imm', s8(op & 255)); return
        if op & 0xf000 == 0x7000:
            r[n] = (r[n][0], r[n][1] + s8(op & 255)) if r[n][0] in ('this', 'msg', 'imm') else UNK; return
        if op & 0xf000 == 0xd000: r[n] = ('lit', rd((pc & ~3) + 4 + (op & 255) * 4)); return
        if op & 0xf00f == 0x6000: r[n] = ('byte', r[m][1]) if r[m][0] == 'msg' else UNK; return
        if op & 0xf00f == 0x600c: r[n] = r[m] if r[m][0] == 'byte' else UNK; return
        if op & 0xff00 == 0x8800:
            if r[0] == ('byte', 8) and op & 255 == 12: status[0] = 1
            return
        if (op in (9, 11) or op & 0xf000 == 0xa000 or op & 0xf0ff in (0x23, 0x402b, 0x4011, 0x4015) or op & 0xff00 in (0x8900, 0x8b00, 0x8d00, 0x8f00)
                or op & 0xf00f in (0x2008, 0x3000, 0x3002, 0x3003, 0x3006, 0x3007) or op & 0xf00c == 0x2000): return
        r[n] = UNK; r[0] = UNK

    i = 0
    while i < 192:
        pc = vaddr + 2 * i
        op = rh(pc)
        n = op >> 8 & 15
        tgt = None
        call = False
        if op & 0xf0ff == 3:
            call = True
            if r[n][0] == 'lit': tgt = (pc + 4 + r[n][1]) & 0xffffffff
        elif op & 0xf0ff == 0x400b:
            call = True
            if r[n][0] == 'lit': tgt = r[n][1]
        elif op & 0xf000 == 0xb000:
            dd = op & 0xfff
            call, tgt = True, pc + 4 + (dd - 0x1000 if dd & 0x800 else dd) * 2
        if call or op == 11: step(rh(pc + 2), pc + 2)
        if call:
            calls.append((tgt, r[4], r[5], r[6], status[0], rh(pc + 4)))
            for k in range(8): r[k] = UNK
            i += 2
            continue
        if op == 11: break
        step(op, pc)
        i += 1
    out = []
    for i in range(len(calls) - 4):
        c = calls[i:i + 5]
        if (c[0][0] and c[0][1:3] == (('this', 0), ('imm', 0)) and c[1][1:3] == (('msg', 0), ('this', 124)) and c[1][3] == ('imm', dec_n) and c[1][5] == 0x2008
                and c[2][0] == c[0][0] and c[2][1:3] == (('this', 0), ('imm', 1)) and c[3][1:3] == (('this', 80), ('this', 0))
                and c[4][0] == c[3][0] and c[4][1:3] == (('this', 112), ('this', 0)) and len({c[0][0], c[1][0], c[3][0]}) == 3 and c[0][4]):
            out.append((c[0][0], c[1][0], c[3][0]))
    return out


f = scan(ph)
check(len(f) == 1, 'PTT: ptt_scan finds valid/decode/notify = ' + ' '.join(hx(x) for t in f for x in t))
print('RESULT:', 'OK' if not fails else f'{fails} FAIL')
