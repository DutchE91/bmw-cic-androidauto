#!/usr/bin/env python3
"""Windows port of com/c64avc/scripts/dsp_build.sh (IMAGE 2356132 only), same flags and steps.
Usage: py -3 -I dsp_build.py <c64avc root> <build dir> [extra cflags...] [--ldef NAME ...]
Env: TI_CGT, STOCK_IMAGE (optional)."""
import os, re, subprocess, sys, shutil, tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

args = sys.argv[1:]
ROOT = Path(args.pop(0)).resolve()
BUILD = Path(args.pop(0)).resolve()
extra, ldefs = [], []
while args:
    a = args.pop(0)
    if a == '--ldef':
        ldefs.append(args.pop(0))
    else:
        extra.append(a)
T = Path(os.environ['TI_CGT'])
B = lambda t: str(T / 'bin' / (t + '.exe'))
IMAGE = os.environ.get('IMAGE', '2356132')
ORG, ORGLEN = (0x819f30e0, 0x0010cf20) if IMAGE == '2356132' else (0x819f70e0, 0x00108f20)
if IMAGE != '2356132': extra = ['-DIMG_' + IMAGE] + extra
O = BUILD / 'dsp-c64avc'
(O / 'obj').mkdir(parents=True, exist_ok=True)
HELPERS = BUILD / 'rts_helpers.lib'
if not HELPERS.exists():
    hd = Path(tempfile.mkdtemp(dir=BUILD))
    hobjs = 'divi.obj divu.obj remi.obj remu.obj strasg.obj memcpy64.obj mpyll.obj call_stub.obj push.obj'.split()
    subprocess.run([B('ar6x'), 'x', str(T / 'lib/rts6400.lib')] + hobjs, cwd=hd, check=True, capture_output=True)
    subprocess.run([B('ar6x'), 'a', 'rts_helpers.lib'] + hobjs, cwd=hd, check=True, capture_output=True)
    shutil.move(str(hd / 'rts_helpers.lib'), HELPERS); shutil.rmtree(hd)
env = dict(os.environ, C6X_C_DIR=f'{T}/include;{T}/lib')
CF = ['-mv6400', '-O3', '--gcc', '--abi=coffabi', '--mem_model:data=far', '--mem_model:const=far',
      '-DRGBOUT_EARLY=1', '-DPCIM_SEG_TIMING', '-DNDEBUG',
      '--gen_func_subsections=on', '--interrupt_threshold=2000',
      f'-I{ROOT}/src', f'-I{ROOT}/shim/c64x', f'-I{ROOT}/shim',
      f'--obj_directory={O}/obj', f'--asm_directory={O}/obj', '-k'] + extra
S = ROOT
SRCS = [S / p for p in ('src/c64avc_tables.c src/c64avc_bitstream.c src/c64avc_dpb.c src/c64avc_qdma.c '
        'src/c64avc_cabac.c src/c64avc_intra.c src/c64avc_mc.c src/c64avc_itrans.c src/c64avc_deblk.c '
        'src/c64avc_dec.c shim/avc_pool.c shim/avcd_c64avc.c shim/c64x/hscale.c shim/c64x/yuvpack.c '
        'shim/c64x/libc_min.c shim/shim.c shim/rgbout.c shim/pcim.c shim/clkpub.c shim/blob/blob_init.c '
        'shim/blob/header.c').split()]
for ext in ('*.sa', '*.asm', '*.c'):
    SRCS += sorted((S / 'src/c64x').glob(ext))

def cc(s):
    sf = ['-mh'] if s.suffix == '.sa' else []
    r = subprocess.run([B('cl6x')] + CF + sf + ['-c', str(s)], env=env, capture_output=True, text=True)
    (O / 'obj' / (s.stem + '.log')).write_text(r.stdout + r.stderr)
    return s, r.returncode

fail = 0
with ThreadPoolExecutor(8) as ex:
    for s, rc in ex.map(cc, SRCS):
        fail |= rc != 0
for s in SRCS:
    lg = (O / 'obj' / (s.stem + '.log')).read_text()
    if 'error' in lg:
        print('==', s.name); print(lg[:3000])
if fail:
    sys.exit('compile failed')
objs = [str(O / 'obj' / (s.stem + '.obj')) for s in SRCS]
LF = [f'--define=BLOB_ORG=0x{ORG:08x}', f'--define=BLOB_LEN=0x{ORGLEN:08x}'] + [f'--define={d}' for d in ldefs]
r = subprocess.run([B('cl6x'), '-z'] + LF + objs + ['blob_c64avc.cmd', str(HELPERS), '-o', str(O / 'blob.out'),
                    '-m', str(O / 'blob.map'), '--warn_sections'], cwd=S / 'shim/blob', env=env,
                   capture_output=True, text=True)
(O / 'link.log').write_text(r.stdout + r.stderr)
print(r.stdout + r.stderr)
if r.returncode:
    sys.exit('link failed')
dis = subprocess.run([B('dis6x'), str(O / 'blob.out')], capture_output=True, text=True).stdout
(O / 'blob.dis').write_text(dis)
bad = [l for l in dis.splitlines() if re.search(r'\bB14\b|SPLOOP', l)]
if bad:
    print('ERROR: B14 or SPLOOP found in c64avc blob!'); print('\n'.join(bad[:10])); sys.exit(1)
for l in (O / 'blob.map').read_text().splitlines():
    if re.match(r'^\.(c64avc_hot2|c64avc_l2const|c64avc_hot|c64avc_intra_cold|text|const|bss|far|ipchook)', l):
        print(l)
hx = (S / 'shim/blob/blob.hex.cmd').read_text().replace(
    'origin = 0x819f30e0, length = 0x004ccf20', f'origin = 0x{ORG:08x}, length = 0x{0x81ec0000 - ORG:08x}')
(O / 'blob.hex.cmd').write_text(hx)
r = subprocess.run([B('hex6x'), str(O / 'blob.hex.cmd')], cwd=O, capture_output=True, text=True)
(O / 'hex.log').write_text(r.stdout + r.stderr)
if r.returncode:
    print(r.stdout + r.stderr); sys.exit('hex failed')
nm = subprocess.run([B('nm6x'), str(O / 'blob.out')], capture_output=True, text=True).stdout
END = next(int(l.split()[0], 16) for l in nm.splitlines() if len(l.split()) >= 3 and l.split()[2] == '_blob_end')
LEN = END - ORG
print(f'c64avc blob 0x{ORG:08x}..0x{END:08x} = {LEN} bytes')
py = sys.executable
subprocess.run([py, '-I', str(S / 'scripts/wordswap.py'), str(O / 'blob.bin'), str(O / 'blob_be.bin'), str(LEN)], check=True)
st = os.environ.get('STOCK_IMAGE')
subprocess.run([py, '-I', str(S / 'scripts/blob_patch.py'), '--image', IMAGE, str(O)] + ([st] if st else []), check=True)

