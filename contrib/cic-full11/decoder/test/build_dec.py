"""py -3 -I build_dec.py <decoder tree> <out.elf> [--asm]   the decoder's C code for SH4, with the .sa files as C with --asm"""
import os, subprocess, sys, tempfile
from pathlib import Path
tree, elf = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(); here = Path(__file__).resolve().parent; asm = '--asm' in sys.argv
Q = Path('C:/QNX632/host/win32/x86'); env = dict(os.environ, QNX_HOST=str(Q), QNX_TARGET='C:/QNX632/target/qnx6'); env['PATH'] = str(Q / 'usr/bin') + ';' + env['PATH']
def run(t, *a):
    for _ in range(8):
        r = subprocess.run([str(Q / 'usr/bin' / (t + '.exe')), *map(str, a)], env=env, capture_output=True, text=True)
        if r.returncode == 0: return r.stdout
        if not any(k in r.stderr for k in ('fork', 'heap', 'died')): break
    sys.exit(f'{t} {a}\n{r.stdout}{r.stderr}')
o = elf.parent / (elf.stem + '_obj'); o.mkdir(exist_ok=True)
src = [tree / 'src' / f'c64avc_{n}.c' for n in 'tables bitstream dpb qdma cabac intra mc itrans deblk dec'.split()] + [here / 'harness.c']
fl = ['-m4', '-ml', '-O2', '-std=gnu99', '-D_QNX_SOURCE', '-fno-builtin', '-I' + str(tree / 'src')]
if asm:
    subprocess.run([sys.executable, '-I', here / 'sa2c.py', o / 'sa.c', *(tree / 'src/c64x' / f'c64avc_cavlc_{n}.sa' for n in ('block', 'ue', 'skip'))], check=True); src.append(o / 'sa.c'); fl.append('-DC64AVC_TEST_ASM')
objs = []
for s in src: objs.append(o / (s.stem + '.o')); run('ntosh-gcc-3.3.5', *fl, *(['-fno-strict-aliasing']), '-c', s, '-o', objs[-1])
run('ntosh-as', '-little', '-o', o / 'glue.o', here / 'glue.s')
lg = run('ntosh-gcc-3.3.5', '-m4', '-ml', '-print-libgcc-file-name').strip().splitlines()[-1]
run('ntosh-ld', '-EL', '-static', '-e', 'h_init', '-Ttext', '0x100000', '-o', elf, *objs, o / 'glue.o', lg)
nm = run('ntosh-nm', elf); Path(str(elf) + '.syms').write_text('\n'.join(f'{l.split()[2]} {l.split()[0]}' for l in nm.splitlines() if len(l.split()) == 3 and l.split()[2] in ('h_init', 'h_nal')))
print(elf.name, elf.stat().st_size)
