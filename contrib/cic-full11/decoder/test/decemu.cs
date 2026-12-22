// SH4 integer interpreter: runs our own compiled crypto functions (test.elf), never a car program. Misaligned access = error, as on the car.
using System; using System.IO; using System.Collections.Generic; using System.Runtime.InteropServices;
public class Sh4 {
 public byte[] m = new byte[0x2000000]; public uint[] r = new uint[16]; uint pc, pr, gbr, mach, macl, fpul, fpscr; bool T, Q, M; public long steps;
 const uint STOP = 0x1fffff0;
 public Sh4(string elf) { byte[] e = File.ReadAllBytes(elf); int ph = BitConverter.ToInt32(e, 28), pn = BitConverter.ToUInt16(e, 44), ps = BitConverter.ToUInt16(e, 42);
  for (int i = 0; i < pn; i++) { int p = ph + i * ps; if (BitConverter.ToInt32(e, p) != 1) continue; Array.Copy(e, BitConverter.ToInt32(e, p + 4), m, BitConverter.ToInt32(e, p + 8), BitConverter.ToInt32(e, p + 16)); } }
 public uint L(uint a) { if ((a & 3) != 0 || a < 0x100000) throw new Exception("bad long read " + a.ToString("x") + " pc " + pc.ToString("x")); return (uint)(m[a] | m[a+1] << 8 | m[a+2] << 16 | m[a+3] << 24); }
 public void SL(uint a, uint v) { if ((a & 3) != 0 || a < 0x100000) throw new Exception("bad long write " + a.ToString("x") + " pc " + pc.ToString("x")); m[a] = (byte)v; m[a+1] = (byte)(v >> 8); m[a+2] = (byte)(v >> 16); m[a+3] = (byte)(v >> 24); }
 uint W(uint a) { if ((a & 1) != 0) throw new Exception("bad word read " + a.ToString("x")); return (uint)(short)(m[a] | m[a+1] << 8); }
 void SW(uint a, uint v) { if ((a & 1) != 0) throw new Exception("bad word write " + a.ToString("x")); m[a] = (byte)v; m[a+1] = (byte)(v >> 8); }
 static uint S8(uint v) { return (uint)(int)(sbyte)v; }
 public uint Call(uint f, params uint[] a) { for (int i = 0; i < 16; i++) r[i] = 0xdead0000u + (uint)i; r[15] = 0x1ff0000; for (int i = 0; i < a.Length; i++) r[4 + i] = a[i];
  uint[] keep = new uint[6]; for (int i = 0; i < 6; i++) keep[i] = r[8 + i];
  pr = STOP; pc = f; steps = 0; while (pc != STOP) { uint p = pc; pc += 2; X((uint)(m[p] | m[p+1] << 8), p); if (++steps > 2000000000) throw new Exception("runaway"); }
  for (int i = 0; i < 6; i++) if (keep[i] != r[8 + i]) throw new Exception("saved register r" + (8 + i) + " lost"); if (r[15] != 0x1ff0000) throw new Exception("stack"); return r[0]; }
 void J(uint t, uint p) { uint s = p + 2; steps++; X((uint)(m[s] | m[s+1] << 8), s); pc = t; }
 void Bad(uint o, uint p) { throw new Exception("opcode " + o.ToString("x4") + " at " + p.ToString("x")); }
 void X(uint o, uint p) { uint n = o >> 8 & 15, k = o >> 4 & 15, d = o & 15, a, b; ulong w;
  switch (o >> 12) {
  case 0: switch (d) {
   case 2: if (k == 1) r[n] = gbr; else Bad(o, p); break;
   case 3: if (k == 0) { a = p + 4 + r[n]; pr = p + 4; J(a, p); } else if (k == 2) { a = p + 4 + r[n]; J(a, p); } else if (k == 8 || k == 9 || k == 10 || k == 11) { } else Bad(o, p); break;
   case 4: m[r[0] + r[n]] = (byte)r[k]; break; case 5: SW(r[0] + r[n], r[k]); break; case 6: SL(r[0] + r[n], r[k]); break;
   case 7: macl = r[n] * r[k]; break;
   case 8: if (k == 0) T = false; else if (k == 1) T = true; else if (k == 2) mach = macl = 0; else Bad(o, p); break;
   case 9: if (k == 0) { } else if (k == 1) { M = Q = T = false; } else if (k == 2) r[n] = T ? 1u : 0; else Bad(o, p); break;
   case 10: if (k == 0) r[n] = mach; else if (k == 1) r[n] = macl; else if (k == 2) r[n] = pr; else if (k == 5) r[n] = fpul; else if (k == 6) r[n] = fpscr; else Bad(o, p); break;
   case 11: if (o == 0x000b) { a = pr; J(a, p); } else Bad(o, p); break;
   case 12: r[n] = S8(m[r[0] + r[k]]); break; case 13: r[n] = W(r[0] + r[k]); break; case 14: r[n] = L(r[0] + r[k]); break;
   case 15: a = L(r[n]); r[n] += 4; b = L(r[k]); r[k] += 4; w = ((ulong)mach << 32 | macl) + (ulong)((long)(int)a * (int)b); mach = (uint)(w >> 32); macl = (uint)w; break;
   default: Bad(o, p); break; } break;
  case 1: SL(r[n] + d * 4, r[k]); break;
  case 2: switch (d) {
   case 0: m[r[n]] = (byte)r[k]; break; case 1: SW(r[n], r[k]); break; case 2: SL(r[n], r[k]); break;
   case 4: a = r[k]; r[n]--; m[r[n]] = (byte)a; break; case 5: a = r[k]; r[n] -= 2; SW(r[n], a); break; case 6: a = r[k]; r[n] -= 4; SL(r[n], a); break;
   case 7: Q = r[n] >> 31 != 0; M = r[k] >> 31 != 0; T = Q != M; break;
   case 8: T = (r[n] & r[k]) == 0; break; case 9: r[n] &= r[k]; break; case 10: r[n] ^= r[k]; break; case 11: r[n] |= r[k]; break;
   case 12: a = r[n] ^ r[k]; T = (a & 0xff) == 0 || (a & 0xff00) == 0 || (a & 0xff0000) == 0 || a >> 24 == 0; break;
   case 13: r[n] = r[n] >> 16 | r[k] << 16; break; case 14: macl = (r[n] & 0xffff) * (r[k] & 0xffff); break; case 15: macl = (uint)((short)r[n] * (short)r[k]); break;
   default: Bad(o, p); break; } break;
  case 3: a = r[n]; b = r[k]; switch (d) {
   case 0: T = a == b; break; case 2: T = a >= b; break; case 3: T = (int)a >= (int)b; break; case 6: T = a > b; break; case 7: T = (int)a > (int)b; break;
   case 5: w = (ulong)a * b; mach = (uint)(w >> 32); macl = (uint)w; break; case 13: w = (ulong)((long)(int)a * (int)b); mach = (uint)(w >> 32); macl = (uint)w; break;
   case 8: r[n] = a - b; break; case 12: r[n] = a + b; break;
   case 10: { uint x = a - b, y = x - (T ? 1u : 0); T = a < x || x < y; r[n] = y; break; }
   case 14: { uint x = a + b, y = x + (T ? 1u : 0); T = a > x || x > y; r[n] = y; break; }
   case 4: { bool oq = Q; Q = a >> 31 != 0; uint x = a << 1 | (T ? 1u : 0), t0 = x; bool c; if (oq == M) { x -= b; c = x > t0; } else { x += b; c = x < t0; } Q = Q ^ M ^ c; if (oq == M) { } T = Q == M; r[n] = x; Bad(o, p); break; }
   default: Bad(o, p); break; } break;
  case 4: if (d == 12) { int s = (int)r[k]; r[n] = s >= 0 ? r[n] << (s & 31) : (s & 31) == 0 ? (uint)((int)r[n] >> 31) : (uint)((int)r[n] >> 32 - (s & 31)); break; }
   if (d == 13) { int s = (int)r[k]; r[n] = s >= 0 ? r[n] << (s & 31) : (s & 31) == 0 ? 0 : r[n] >> 32 - (s & 31); break; }
   a = r[n]; switch (o & 0xff) {
   case 0x00: case 0x20: T = a >> 31 != 0; r[n] = a << 1; break; case 0x10: r[n] = a - 1; T = r[n] == 0; break;
   case 0x01: T = (a & 1) != 0; r[n] = a >> 1; break; case 0x21: T = (a & 1) != 0; r[n] = (uint)((int)a >> 1); break;
   case 0x11: T = (int)a >= 0; break; case 0x15: T = (int)a > 0; break;
   case 0x02: r[n] -= 4; SL(r[n], mach); break; case 0x12: r[n] -= 4; SL(r[n], macl); break; case 0x22: r[n] -= 4; SL(r[n], pr); break;
   case 0x04: T = a >> 31 != 0; r[n] = a << 1 | a >> 31; break; case 0x05: T = (a & 1) != 0; r[n] = a >> 1 | a << 31; break;
   case 0x24: r[n] = a << 1 | (T ? 1u : 0); T = a >> 31 != 0; break; case 0x25: r[n] = a >> 1 | (T ? 0x80000000u : 0); T = (a & 1) != 0; break;
   case 0x06: mach = L(a); r[n] += 4; break; case 0x16: macl = L(a); r[n] += 4; break; case 0x26: pr = L(a); r[n] += 4; break;
   case 0x08: r[n] = a << 2; break; case 0x18: r[n] = a << 8; break; case 0x28: r[n] = a << 16; break;
   case 0x09: r[n] = a >> 2; break; case 0x19: r[n] = a >> 8; break; case 0x29: r[n] = a >> 16; break;
   case 0x0a: mach = a; break; case 0x1a: macl = a; break; case 0x2a: pr = a; break; case 0x5a: fpul = a; break; case 0x6a: fpscr = a; break; case 0x1e: gbr = a; break;
   case 0x0b: pr = p + 4; J(a, p); break; case 0x2b: J(a, p); break;
   default: Bad(o, p); break; } break;
  case 5: r[n] = L(r[k] + d * 4); break;
  case 6: a = r[k]; switch (d) {
   case 0: r[n] = S8(m[a]); break; case 1: r[n] = W(a); break; case 2: r[n] = L(a); break; case 3: r[n] = a; break;
   case 4: r[k]++; r[n] = S8(m[a]); break; case 5: r[k] += 2; r[n] = W(a); break; case 6: r[k] += 4; r[n] = L(a); break;
   case 7: r[n] = ~a; break; case 8: r[n] = a & 0xffff0000 | (a & 0xff) << 8 | a >> 8 & 0xff; break; case 9: r[n] = a << 16 | a >> 16; break;
   case 10: { uint x = 0 - a, y = x - (T ? 1u : 0); T = 0 < x || x < y; r[n] = y; break; } case 11: r[n] = 0 - a; break;
   case 12: r[n] = a & 0xff; break; case 13: r[n] = a & 0xffff; break; case 14: r[n] = S8(a); break; case 15: r[n] = (uint)(int)(short)a; break; } break;
  case 7: r[n] += S8(o & 0xff); break;
  case 8: a = p + 4 + (S8(o & 0xff) << 1); switch (n) {
   case 0: m[r[k] + d] = (byte)r[0]; break; case 1: SW(r[k] + d * 2, r[0]); break; case 4: r[0] = S8(m[r[k] + d]); break; case 5: r[0] = W(r[k] + d * 2); break;
   case 8: T = r[0] == S8(o & 0xff); break; case 9: if (T) pc = a; break; case 11: if (!T) pc = a; break;
   case 13: if (T) J(a, p); break; case 15: if (!T) J(a, p); break; default: Bad(o, p); break; } break;
  case 9: r[n] = W(p + 4 + (o & 0xff) * 2); break;
  case 10: case 11: a = (o & 0xfff) << 20; a = p + 4 + (uint)((int)a >> 19); if (o >> 12 == 11) pr = p + 4; J(a, p); break;
  case 12: a = o & 0xff; switch (n) { case 7: r[0] = (p + 4 & ~3u) + a * 4; break; case 8: T = (r[0] & a) == 0; break; case 9: r[0] &= a; break; case 10: r[0] ^= a; break; case 11: r[0] |= a; break;
   case 3: if (a == 1) fpul = r[4] / r[5]; else if (a == 2) fpul = (uint)((int)r[4] / (int)r[5]); else Bad(o, p); break; default: Bad(o, p); break; } break;
  case 13: r[n] = L((p + 4 & ~3u) + (o & 0xff) * 4); break;
  case 14: r[n] = S8(o & 0xff); break;
  default: Bad(o, p); break; } }
}
public static class Dec {
 const uint L2 = 0x400000, SCR = 0x410000, RES = 0x3f0000, SD = 0x800000, NAL = 0x1000000;
 static uint hi, hn;
 static Sh4 Load(string elf, int mode) { Sh4 e = new Sh4(elf); hi = hn = 0; foreach (string l in File.ReadAllLines(elf + ".syms")) { string[] a = l.Split(' '); uint v = Convert.ToUInt32(a[1], 16); if (a[0] == "h_init") hi = v; else hn = v; } if (e.Call(hi, L2, SCR, SD, (uint)mode) != 1) throw new Exception("init"); return e; }
 static uint Hash(Sh4 e) { uint h = 2166136261; uint w = e.L(RES + 4), ht = e.L(RES + 8), y = e.L(RES + 12), uv = e.L(RES + 16), st = e.L(RES + 20); for (uint r = 0; r < ht * 3 / 2; r++) { uint p = r < ht ? y + r * st : uv + (r - ht) * st; for (uint x = 0; x < w; x++) h = (h ^ e.m[p + x]) * 16777619; } return h; }
 public static int errors, frames, bad; public static long[] steps = new long[2];
 // mode 0: no yield; 1: yield that keeps the scratch; 2: yield that wipes it. corrupt > 0: flip bits
 public static string Run(string ea, string eb, string file, int mode, int corrupt, bool verbose) {
  byte[] b = File.ReadAllBytes(file); Sh4[] e = { Load(ea, mode), null }; uint na = hn; e[1] = Load(eb, mode); uint nb = hn; Random q = new Random(corrupt + mode); int fr = 0, er = 0; uint misal = 0; long s0 = 0, s1 = 0;
  List<int> st = new List<int>(); for (int i = 0; i + 3 < b.Length; i++) if (b[i] == 0 && b[i+1] == 0 && b[i+2] == 0 && b[i+3] == 1) st.Add(i + 4); st.Add(b.Length + 4);
  for (int k = 0; k + 1 < st.Count; k++) { int n = st[k+1] - 4 - st[k]; byte[] x = new byte[n + 64]; Array.Copy(b, st[k], x, 0, n);
   if (corrupt > 0 && k > 1) for (int j = 0; j < corrupt && q.Next(3) == 0; j++) x[1 + q.Next(n - 1)] ^= (byte)(1 << q.Next(8));
   bool first = (x[1] & 0x80) != 0 || k < 2; byte[] g = new byte[62464]; if (first) q.NextBytes(g); uint[][] res = new uint[2][]; uint[] rc = new uint[2]; uint[] h = new uint[2];
   for (int i = 0; i < 2; i++) { Array.Copy(x, 0, e[i].m, NAL, x.Length); if (first) g.CopyTo(e[i].m, SCR); 
    rc[i] = e[i].Call(i == 0 ? na : nb, NAL, (uint)n, RES); if (i == 0) s0 += e[i].steps; else s1 += e[i].steps; res[i] = new uint[10]; for (uint j = 0; j < 10; j++) res[i][j] = e[i].L(RES + j * 4); if (res[i][0] != 0) h[i] = Hash(e[i]); }
   if ((int)rc[0] < 0) er++; if (res[0][0] != 0) fr++; misal += res[1][9];
   bool same = rc[0] == rc[1] && h[0] == h[1]; for (int j = 0; j < 9; j++) if (res[0][j] != res[1][j]) same = false;
   if (!same) { bad++; return Path.GetFileName(file) + " DIFFERENT at nal " + k + " rc " + (int)rc[0] + "/" + (int)rc[1] + " hash " + h[0].ToString("x") + "/" + h[1].ToString("x") + " rows " + res[0][6].ToString("x") + "/" + res[1][6].ToString("x") + " chg " + res[0][8].ToString("x") + "/" + res[1][8].ToString("x"); } }
  if (misal > 0) { bad++; return "misaligned access in the asm: " + misal; }
  errors += er; frames += fr; steps[0] += s0; steps[1] += s1; return Path.GetFileName(file) + " mode " + mode + " corrupt " + corrupt + ": " + fr + " pictures equal, " + er + " refused NALs (both), instructions " + s0 / 1000 + "k -> " + s1 / 1000 + "k"; } }