// SH4 integer interpreter: runs our own compiled crypto functions (test.elf), never a car program. Misaligned access = error, as on the car.
using System; using System.IO; using System.Collections.Generic; using System.Runtime.InteropServices;
public class Sh4 {
 public byte[] m = new byte[0x800000]; public uint[] r = new uint[16]; uint pc, pr, gbr, mach, macl; bool T, Q, M; public long steps;
 const uint STOP = 0x7ffff0;
 public Sh4(string elf) { byte[] e = File.ReadAllBytes(elf); int ph = BitConverter.ToInt32(e, 28), pn = BitConverter.ToUInt16(e, 44), ps = BitConverter.ToUInt16(e, 42);
  for (int i = 0; i < pn; i++) { int p = ph + i * ps; if (BitConverter.ToInt32(e, p) != 1) continue; Array.Copy(e, BitConverter.ToInt32(e, p + 4), m, BitConverter.ToInt32(e, p + 8), BitConverter.ToInt32(e, p + 16)); } }
 public uint L(uint a) { if ((a & 3) != 0 || a < 0x100000) throw new Exception("bad long read " + a.ToString("x") + " pc " + pc.ToString("x")); return (uint)(m[a] | m[a+1] << 8 | m[a+2] << 16 | m[a+3] << 24); }
 public void SL(uint a, uint v) { if ((a & 3) != 0 || a < 0x100000) throw new Exception("bad long write " + a.ToString("x") + " pc " + pc.ToString("x")); m[a] = (byte)v; m[a+1] = (byte)(v >> 8); m[a+2] = (byte)(v >> 16); m[a+3] = (byte)(v >> 24); }
 uint W(uint a) { if ((a & 1) != 0) throw new Exception("bad word read " + a.ToString("x")); return (uint)(short)(m[a] | m[a+1] << 8); }
 void SW(uint a, uint v) { if ((a & 1) != 0) throw new Exception("bad word write " + a.ToString("x")); m[a] = (byte)v; m[a+1] = (byte)(v >> 8); }
 static uint S8(uint v) { return (uint)(int)(sbyte)v; }
 public uint Call(uint f, params uint[] a) { for (int i = 0; i < 16; i++) r[i] = 0xdead0000u + (uint)i; r[15] = 0x7f0000; for (int i = 0; i < a.Length; i++) r[4 + i] = a[i];
  uint[] keep = new uint[6]; for (int i = 0; i < 6; i++) keep[i] = r[8 + i];
  pr = STOP; pc = f; steps = 0; while (pc != STOP) { uint p = pc; pc += 2; X((uint)(m[p] | m[p+1] << 8), p); if (++steps > 2000000000) throw new Exception("runaway"); }
  for (int i = 0; i < 6; i++) if (keep[i] != r[8 + i]) throw new Exception("saved register r" + (8 + i) + " lost"); if (r[15] != 0x7f0000) throw new Exception("stack"); return r[0]; }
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
   case 10: if (k == 0) r[n] = mach; else if (k == 1) r[n] = macl; else if (k == 2) r[n] = pr; else Bad(o, p); break;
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
   case 0x0a: mach = a; break; case 0x1a: macl = a; break; case 0x2a: pr = a; break; case 0x1e: gbr = a; break;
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
   case 3: if (a == 1) r[0] = r[4] / r[5]; else if (a == 2) r[0] = (uint)((int)r[4] / (int)r[5]); else Bad(o, p); break; default: Bad(o, p); break; } break;
  case 13: r[n] = L((p + 4 & ~3u) + (o & 0xff) * 4); break;
  case 14: r[n] = S8(o & 0xff); break;
  default: Bad(o, p); break; } }
}
// AES-GCM of Windows (CNG): a third, independent implementation
public static class Cng {
 [DllImport("bcrypt.dll", CharSet = CharSet.Unicode)] static extern int BCryptOpenAlgorithmProvider(out IntPtr h, string a, string i, int f);
 [DllImport("bcrypt.dll", CharSet = CharSet.Unicode)] static extern int BCryptSetProperty(IntPtr h, string p, string v, int n, int f);
 [DllImport("bcrypt.dll")] static extern int BCryptGenerateSymmetricKey(IntPtr a, out IntPtr k, IntPtr o, int on, byte[] s, int n, int f);
 [DllImport("bcrypt.dll")] static extern int BCryptDestroyKey(IntPtr k);
 [StructLayout(LayoutKind.Sequential)] struct Info { public int cb, ver; public IntPtr nonce; public int nn; public IntPtr ad; public int an; public IntPtr tag; public int tn; public IntPtr mac; public int mn, cbAad; public long cbData; public int flags; }
 [DllImport("bcrypt.dll")] static extern int BCryptEncrypt(IntPtr k, byte[] i, int n, ref Info p, IntPtr iv, int ivn, byte[] o, int on, out int res, int f);
 static IntPtr alg;
 public static byte[] Seal(byte[] key, byte[] iv, byte[] ad, byte[] pt) { if (alg == IntPtr.Zero) { if (BCryptOpenAlgorithmProvider(out alg, "AES", null, 0) != 0 || BCryptSetProperty(alg, "ChainingMode", "ChainingModeGCM", 32, 0) != 0) throw new Exception("cng"); }
  IntPtr k; if (BCryptGenerateSymmetricKey(alg, out k, IntPtr.Zero, 0, key, key.Length, 0) != 0) throw new Exception("cng key"); byte[] tag = new byte[16], ct = new byte[pt.Length];
  GCHandle a = GCHandle.Alloc(iv, GCHandleType.Pinned), b = GCHandle.Alloc(ad, GCHandleType.Pinned), c = GCHandle.Alloc(tag, GCHandleType.Pinned); Info i = new Info(); i.cb = Marshal.SizeOf(typeof(Info)); i.ver = 1;
  i.nonce = a.AddrOfPinnedObject(); i.nn = iv.Length; i.ad = ad.Length > 0 ? b.AddrOfPinnedObject() : IntPtr.Zero; i.an = ad.Length; i.tag = c.AddrOfPinnedObject(); i.tn = 16; int res; int rc = BCryptEncrypt(k, pt, pt.Length, ref i, IntPtr.Zero, 0, ct, ct.Length, out res, 0);
  a.Free(); b.Free(); c.Free(); BCryptDestroyKey(k); if (rc != 0) throw new Exception("cng enc " + rc.ToString("x")); byte[] z = new byte[pt.Length + 16]; ct.CopyTo(z, 0); tag.CopyTo(z, pt.Length); return z; }
}
public static class Test {
 const uint REQ = 0x380000, KEY = 0x380100, IV = 0x380200, AD = 0x380400, IN = 0x400000, OUT = 0x500000;
 static Sh4 e; static uint run, stream, self; static Random q; static int n1 = 0, bad = 0; static long[] cnt = new long[4];
 static byte[] B(int n) { byte[] b = new byte[n]; q.NextBytes(b); return b; }
 static bool Eq(byte[] a, byte[] b) { if (a.Length != b.Length) return false; for (int i = 0; i < a.Length; i++) if (a[i] != b[i]) return false; return true; }
 static void Ok(bool c, string s) { n1++; if (!c) { bad++; if (bad < 20) Console.WriteLine("FAIL " + s); } }
 // returns output bytes, rc in 'rc'
 static uint rc, outn; static int refused = 0;
 static byte[] Go(int fast, int dec, byte[] key, byte[] iv, byte[] ad, byte[] x, int io, int oo, bool place, int step) {
  uint src = IN + (uint)io, dst = place ? src : OUT + (uint)oo; int room = x.Length + 32;
  for (int i = 0; i < room + 8; i++) { e.m[IN - 4 + i] = 0xA5; e.m[OUT - 4 + i] = 0xA5; }
  key.CopyTo(e.m, KEY); iv.CopyTo(e.m, IV); ad.CopyTo(e.m, AD); x.CopyTo(e.m, src);
  uint[] f = { (uint)fast, (uint)key.Length * 8, (uint)iv.Length, (uint)ad.Length, (uint)x.Length, 16, KEY, IV, AD, src, dst, (uint)x.Length + 16, 0 }; for (int i = 0; i < f.Length; i++) e.SL(REQ + (uint)i * 4, f[i]);
  int want = step > 0 || dec == 0 ? x.Length + 16 : x.Length - 16;
  rc = step > 0 ? e.Call(stream, REQ, (uint)dec, (uint)step) : e.Call(run, REQ, (uint)dec); outn = e.L(REQ + 48); if (rc == unchecked((uint)-99999)) refused++;
  if (step == 0) cnt[fast * 2 + dec] = e.steps;
  byte[] o = new byte[want]; Array.Copy(e.m, dst, o, 0, want);
  for (uint i = 1; i <= 4; i++) if (e.m[dst - i] != 0xA5 && !place && dst - i >= OUT - 4) Ok(false, "wrote before the buffer"); if (!place) for (uint i = 0; i < 4; i++) if (e.m[dst + (uint)x.Length + 16 + i] != 0xA5) Ok(false, "wrote past the buffer");
  return o; }
 static void One(int n, int bits, int io, int oo, int an) { string s = n + " bytes, key " + bits + ", offsets " + io + "/" + oo; byte[] key = B(bits / 8), iv = B(12), ad = B(an), pt = B(n), refc = Cng.Seal(key, iv, ad, pt);
  byte[][] c = new byte[2][]; for (int f = 0; f < 2; f++) { c[f] = Go(f, 0, key, iv, ad, pt, io, oo, false, 0); Ok(rc == 0 && outn == n + 16 && Eq(c[f], refc), (f == 1 ? "fast" : "old") + " encrypt = Windows, " + s); } Ok(Eq(c[0], c[1]), "encrypt old = fast, " + s);
  for (int f = 0; f < 2; f++) { string w = f == 1 ? "fast " : "old "; Ok(Eq(Go(f, 0, key, iv, ad, pt, io, oo, true, 0), refc) && rc == 0, w + "encrypt in place, " + s);
   Ok(Eq(Go(f, 1, key, iv, ad, c[1 - f], io, oo, false, 0), pt) && rc == 0 && outn == n, w + "opens what the other sealed, " + s); Ok(Eq(Go(f, 1, key, iv, ad, c[1 - f], io, oo, true, 0), pt) && rc == 0, w + "decrypt in place, " + s);
   byte[] z = (byte[])refc.Clone(); z[q.Next(z.Length)] ^= (byte)(1 << q.Next(8)); byte[] o = Go(f, 1, key, iv, ad, z, io, oo, false, 0); bool zero = true; foreach (byte v in o) if (v != 0) zero = false; Ok(rc != 0 && zero, w + "refuses one wrong bit, " + s); } }
 public static int Main1(string elf, string syms, int part, int parts) { q = new Random(1234 + part); e = new Sh4(elf); foreach (string l in File.ReadAllLines(syms)) { string[] a = l.Split(' '); uint v = Convert.ToUInt32(a[1], 16); if (a[0] == "t_run") run = v; if (a[0] == "t_stream") stream = v; if (a[0] == "t_self") self = v; }
  if (part == 0) for (uint i = 0; i < 4; i++) Ok(e.Call(self, i) == 0, "mbed TLS self test " + i);
  List<int> ns = new List<int>(); for (int i = 0; i <= 65; i++) ns.Add(i); ns.AddRange(new int[] { 255, 512, 1000, 4096, 8191, 16368, 16383, 16384 }); int k = 0;
  foreach (int n in ns) for (int io = 0; io < 4; io++) for (int b = 128; b <= 256; b += 128) if (k++ % parts == part) One(n, b, io, q.Next(4), 13);
  for (int i = 0; i < 150; i++) One(q.Next(3000), q.Next(2) == 0 ? 128 : 256, q.Next(4), q.Next(4), q.Next(60));
  for (int i = 0; i < 150; i++) { byte[] key = B(q.Next(2) == 0 ? 16 : 32), iv = B(1 + q.Next(70)), ad = B(q.Next(60)), x = B(q.Next(900)); int st = 1 + q.Next(40), io = q.Next(4), oo = q.Next(4); for (int d = 0; d < 2; d++) { byte[] a = Go(0, d, key, iv, ad, x, io, oo, false, st); uint ra = rc; byte[] b = Go(1, d, key, iv, ad, x, io, oo, false, st); Ok(ra == 0 && rc == 0 && Eq(a, b), "in pieces of " + st + ", iv " + iv.Length + ", old = fast"); } }
  if (part == 0) { long[] small; byte[] key = B(16), iv = B(12), ad = B(13); Go(0, 0, key, iv, ad, B(16), 0, 0, false, 0); Go(1, 0, key, iv, ad, B(16), 0, 0, false, 0); small = (long[])cnt.Clone();
   byte[] p = B(16384), c = Cng.Seal(key, iv, ad, p); for (int f = 0; f < 2; f++) { Go(f, 0, key, iv, ad, p, 0, 0, false, 0); Go(f, 1, key, iv, ad, c, 1, 1, true, 0); }
   Console.WriteLine("SH4 instructions per byte, 16 KB: encrypt old {0:0.0} fast {1:0.0}; decrypt old {2:0.0} fast {3:0.0}", (cnt[0] - small[0]) / 16368.0, (cnt[2] - small[2]) / 16368.0, (cnt[1] - small[0]) / 16368.0, (cnt[3] - small[2]) / 16368.0); }
  Console.WriteLine("part " + part + ": checks " + n1 + ", failed " + bad + (refused > 0 ? "; fast refused by its own start-up check: " + refused + " times" : "")); return bad; }
}