"""Static check: upstream's TerminalUI hard-key scan (tui_key_scan.h, ported) and the audio table symbol on the C13 image.
py -3 -I check_hardkeys_c13.py <HmiMain>"""
import struct, sys
from pathlib import Path
img = Path(sys.argv[1]).read_bytes()
u16 = lambda o: struct.unpack_from('<H', img, o)[0]
u32 = lambda o: struct.unpack_from('<I', img, o)[0]
seg, dyn = [], None
for i in range(u16(44)):
    t, o, va, _, fs, ms, fl, _ = struct.unpack_from('<8I', img, u32(28) + 32 * i)
    if t == 1: seg.append((va, o, fs))
    if t == 2: dyn = (o, fs)
def off(a):
    for va, o, fs in seg:
        if va <= a < va + fs: return o + a - va
def rd(a): return u32(off(a)) if off(a) is not None else None
def rh(a): return u16(off(a))
d = {}
for i in range(0, dyn[1], 8):
    k, v = struct.unpack_from('<2I', img, dyn[0] + i)
    if not k: break
    d.setdefault(k, v)
st, sr, hs = off(d[6]), off(d[5]), off(d[4])
sym = {}
for i in range(u32(hs + 4)):
    n, v, sz, info, oth, shn = struct.unpack_from('<IIIBBH', img, st + 16 * i)
    if shn and v: sym[img[sr + n:img.index(b'\0', sr + n)].decode('latin-1')] = (v, sz)
hx = lambda v: 'None' if v is None else '0x%08x' % v
fails = 0
def check(ok, m):
    global fails; print(('PASS ' if ok else 'FAIL ') + m); fails += not ok
vt = sym['_ZTV23CTerminalUIInputHandler']
h = rd(vt[0] + 20)
check(not vt[0] <= 0x08f857d0 < vt[0] + vt[1], 'our C13 key hook slot 0x08f857d0 is outside this vtable %s size %d' % (hx(vt[0]), vt[1]))
check(h != 0x08ced5bc, 'handler %s is not our hooked function 0x08ced5bc' % hx(h))
def handler(a):
    comp = v20 = s9 = m5 = None; i = 0
    while i < 64:
        op = rh(a + 2 * i); n, m = op >> 8 & 15, op >> 4 & 15
        if comp is None and op & 0xf00f == 0x500a: comp = n
        elif comp is not None and v20 is None and op & 0xf00f == 0x5008:
            for j in range(i + 1, min(i + 4, 64)):
                if rh(a + 2 * j) == (0x400b | n << 8): v20 = n; break
        elif v20 is not None:
            if op & 0xf0ff == 0x70f7: s9 = n
            elif op & 0xf0ff == 0xe005: m5 = n
            elif s9 is not None and m5 is not None and op & 0xf00f == 0x3006 and (n, m) == (s9, m5): return True
        i += 1
    return False
check(handler(h), 'handleKeyCode %s has the expected shape' % hx(h))
ce = sym['_ZN14CHmiMainMenuL615controllerEventEPK9CHmiEvent'][0]
def vcall18(a):
    obj, vtb, fn, jsr = {0}, set(), set(), False
    for k in range(8):
        op = rh(a + 2 * k); n, m = op >> 8 & 15, op >> 4 & 15
        if jsr: return (op & 0xf00f == 0x6003 and n == 4 and m in obj) or 4 in obj
        if op & 0xf00f == 0x6003:
            for s in (obj, vtb, fn): (s.add if m in s else s.discard)(n)
        elif op & 0xf00f == 0x6002:
            is_v = m in obj; obj.discard(n); fn.discard(n); (vtb.add if is_v else vtb.discard)(n)
        elif op & 0xf00f == 0x5006:
            is_f = m in vtb; obj.discard(n); vtb.discard(n); (fn.add if is_f else fn.discard)(n)
        elif op & 0xf0ff == 0x400b:
            if n not in fn: return False
            jsr = True
        elif op != 9: return False
    return False
lit, found, i = {}, set(), 0
while i < 128:
    pc = ce + 2 * i; op = rh(pc); n = op >> 8 & 15; t = None; call = False
    if op & 0xf0ff == 3: call = True; t = (pc + 4 + lit[n]) & 0xffffffff if n in lit else None
    elif op & 0xf0ff == 0x400b: call = True; t = lit.get(n)
    elif op & 0xf000 == 0xb000: dd = op & 0xfff; call = True; t = pc + 4 + 2 * (dd - 4096 if dd & 0x800 else dd)
    if call:
        if t and vcall18(pc + 4): found.add(t)
        for k in range(8): lit.pop(k, None)
        i += 2; continue
    if op == 11: break
    if op & 0xf000 == 0xd000: lit[n] = rd((pc & ~3) + 4 + (op & 255) * 4)
    elif op & 0xf00f == 0x6003:
        m = op >> 4 & 15
        if m in lit: lit[n] = lit[m]
        else: lit.pop(n, None)
    elif op == 9 or op & 0xf000 == 0xa000 or op & 0xff00 in (0x8900, 0x8b00, 0x8d00, 0x8f00) or op & 0xf00f in (0x2008, 0x3000) or op & 0xf00c == 0x2000: pass
    else: lit.pop(n, None); lit.pop(0, None)
    i += 1
check(len(found) == 1, 'application manager getInstance found once: ' + ' '.join(map(hx, found)))
av = sym['_ZTV22CHmiApplicationManager'][0]
check(rd(av + 28) is not None and 0x08000000 <= rd(av + 28) < 0x0a000000, 'setActiveApp entry ' + hx(rd(av + 28)))
ct = sym.get('_ZTVN20CPxyConnectionMaster27CHighSyncConnectionTableExtE')
check(ct is not None, 'connection table class ' + hx(ct and ct[0]))
print('RESULT:', 'OK' if not fails else '%d FAIL' % fails)
