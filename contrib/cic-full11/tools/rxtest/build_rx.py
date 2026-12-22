"""Links rx.c (with the real aa_core.c, aa_video.c and the mbed TLS objects of a build) into an ELF for the emulator, and makes rxemu.cs.
py -3 -I build_rx.py <src> <build dir> <out.elf> [mutant]"""
import importlib.util, os, re, shutil, subprocess, sys
from pathlib import Path
src, b, out = (Path(a).resolve() for a in sys.argv[1:4]); here = Path(__file__).resolve().parent
os.environ.setdefault('QNX_HOST', 'C:/QNX632/host/win32/x86'); os.environ.setdefault('QNX_TARGET', 'C:/QNX632/target/qnx6')
sys.path.insert(0, str(src / 'tools'))
spec = importlib.util.spec_from_file_location('bld', src / 'tools/build.py'); bld = importlib.util.module_from_spec(spec); spec.loader.exec_module(bld)
t = bld.Tool(); m = Path(os.environ.get('MBEDTLS_DIR', src.parents[1] / 'third_party/mbedtls')); L = src / 'src/libcicaa'; out.parent.mkdir(parents=True, exist_ok=True)
# deliberate errors the test must find
MUT = {'counter': ('aa_tls_rx.c', 'if (++ssl->in_ctr[i - 1]) break;', 'break;'),
       'align': ('aa_video.h', '#define AV_BUF_HEAD 6', '#define AV_BUF_HEAD 4'),
       'gap': ('aa_video.c', '(last && pos!=last)', '0'),
       # align and gap are guarded twice (the first only costs speed, the second is equivalent): these two take both guards away
       'align2': ('aa_video.h', '#define AV_BUF_HEAD 6', '#define AV_BUF_HEAD 4', 'aa_video.c', ' && ((uintptr_t)(in+first)&7)==0', ''),
       'gap2': ('aa_video.c', '(last && pos!=last)', '0', 'aa_video.c', ' && last-first==total', ''),
       'reuse': ('aa_video.c', 'frame.base=*own;*own=0;', 'frame.base=*own;'),
       'room': ('aa_core.c', '    memmove(a->rx, a->rx + a->rxr, a->rxn - a->rxr);\n    a->rs.moved += a->rxn - a->rxr;\n    a->rxn -= a->rxr; a->rxr = 0;\n}\nstatic unsigned char *video_buf', '    a->rxn -= a->rxr; a->rxr = 0;\n}\nstatic unsigned char *video_buf'),
       'tag': ('aa_tls_rx.c', 'if (rc) { *outn = w; *used = o; return AA_TLS_RX_BAD_MAC; }', '')}
if len(sys.argv) > 4:
    E = MUT[sys.argv[4]]; M = out.parent / ('mut_' + sys.argv[4])
    if M.exists(): shutil.rmtree(M)
    shutil.copytree(L, M / 'libcicaa'); shutil.copytree(src / 'src/common', M / 'common')
    for f, x, y in zip(E[::3], E[1::3], E[2::3]):
        s = (M / 'libcicaa' / f).read_bytes().decode(); assert s.count(x) == 1, (f, s.count(x)); (M / 'libcicaa' / f).write_bytes(s.replace(x, y).encode())
    L = M / 'libcicaa'
fl = ['-m4', '-ml', '-std=c99', '-D_QNX_SOURCE', '-Os', '-fno-builtin', '-DMBEDTLS_CONFIG_FILE=<cicaa_config.h>', '-DMBEDTLS_ALLOW_PRIVATE_ACCESS'] + ['-I' + str(p) for p in (L, src / 'src/common', m / 'include', m / 'library')]
objs = []
for n, f in (('rx', here / 'rx.c'), ('vid', L / 'aa_video.c'), ('tlsrx', L / 'aa_tls_rx.c'), ('gcmsel', L / 'cicaa_gcm.c')):
    o = out.with_name(out.stem + '_' + n + '.o'); t.run('ntosh-gcc-3.3.5', [*fl, '-c', f, '-o', o], quiet=True); objs.append(o)
g = out.with_name(out.stem + '_glue.o'); t.run('ntosh-as', ['-little', '-o', g, here.parent / 'cryptotest/glue.s'])
skip = {'aa_core', 'aa_video', 'aa_video_cpl', 'aa_tls_rx', 'cicaa_gcm', 'cicaa', 'aa_usb_qnx', 'aa_usb_recover'}
objs += [g] + [p for p in sorted((b / 'obj').glob('*.o')) if p.stem not in skip]
lg = t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-print-libgcc-file-name']).strip().splitlines()[-1]
r = subprocess.run([str(t.bin / 'ntosh-ld.exe'), '-EL', '-static', '-noinhibit-exec', '-e', 't_main', '-Ttext', '0x100000', '-o', str(out), *map(str, objs), lg], env=t.env, capture_output=True, text=True)
print('left out (never called here):', ' '.join(sorted(set(re.findall(r'undefined reference to `(\w+)', r.stderr + r.stdout)))))
other = [l for l in (r.stderr + r.stdout).splitlines() if 'undefined reference' not in l and 'In function' not in l]; print('\n'.join(other[:10]))
nm = subprocess.run([str(t.bin / 'ntosh-nm.exe'), str(out)], env=t.env, capture_output=True, text=True).stdout
Path(str(out) + '.syms').write_text('\n'.join(f'{l.split()[2]} {l.split()[0]}' for l in nm.splitlines() if len(l.split()) == 3 and l.split()[2] in ('t_main', '_read_msg', 'read_msg', '_end', 'end')))
print(Path(str(out) + '.syms').read_text())
c = (src / 'decoder/test/decemu.cs').read_text(encoding='utf-8-sig'); c = c[:c.index('public static class Dec {')]
for x, y in (('new byte[0x2000000]', 'new byte[0x4000000]'), ('0x1fffff0', '0x3fffff0'), ('0x1ff0000', '0x3ff0000'), ('steps > 2000000000', 'steps > 60000000000')): assert x in c, x; c = c.replace(x, y)
c = c.replace(' public uint Call(uint f, params uint[] a) {', ''' public uint Call7(uint f, params uint[] a) { for (uint i = 4; i < a.Length; i++) SL(0x3ff0000 + (i - 4) * 4, a[i]); return Call(f, a[0], a[1], a[2], a[3]); }
 public uint Call(uint f, params uint[] a) {''')
c = c.replace('" pc " + pc.ToString("x")', '" pc " + pc.ToString("x") + " pr " + pr.ToString("x") + " r8-r14 " + r[8].ToString("x") + " " + r[9].ToString("x") + " n " + r[6]')
c += '''public static class Rx {
 public static string Run(string elf, uint seed, int fast, int zc, int kernel, int msgs, int maxlen, int corrupt) {
  Sh4 e = new Sh4(elf); uint f = 0; foreach (string l in File.ReadAllLines(elf + ".syms")) { string[] a = l.Split(' '); if (a[0] == "t_main") f = Convert.ToUInt32(a[1], 16); }
  string s = "seed " + seed + " fast " + fast + " zc " + zc + " sh4 " + kernel + (corrupt > 0 ? " CORRUPT" : "") + ": ";
  try { uint r = e.Call7(f, seed, (uint)fast, (uint)zc, (uint)kernel, (uint)msgs, (uint)maxlen, (uint)corrupt); int[] v = new int[13]; for (uint i = 0; i < 13; i++) v[i] = (int)e.L(r + i * 4);
   bool ok = v[0] == 0 && (corrupt > 0 ? v[2] != 1 : v[2] == 1);
   return (ok ? "PASS " : "FAIL ") + s + "errors " + v[0] + " (first " + v[1] + ") rc " + v[2] + ", messages " + v[8] + "/" + v[3] + ", frames " + v[11] + ", pictures " + v[4] + " handed over " + v[5] + ", direct " + v[6] / 1024 + " KB of " + v[7] / 1024 + ", moved " + v[9] / 1024 + " KB, least room " + v[10] + ", steps " + e.steps / 1000 + "k"; }
  catch (Exception x) { return "FAIL " + s + x.Message; } }
}
'''
(here / 'rxemu.cs').write_text(c)
