"""Build tools/aavc_host (PC) with gcc: libavc decoder + common C sources, our aavc_arch.c,
aavc_ithread.c and the C64x-neutral generic kernels, as on the DSP.

    python tools/aavc_host/build_host.py [--libavc DIR] [--out EXE]

DIR: libavc source tree (env LIBAVC_DIR, default ../04_analysis/dm642_research/libavc
in the first parent folder that has it)."""
import re, argparse, os, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SKIP = {'ithread.c', 'ih264_resi_trans_quant.c'}

ap = argparse.ArgumentParser()
def default_libavc():
    for d in ROOT.parents:                 # the handoff folder holds 04_analysis/
        if (d / '04_analysis/dm642_research/libavc/decoder').is_dir():
            return str(d / '04_analysis/dm642_research/libavc')
    return ''


ap.add_argument('--libavc', default=os.environ.get('LIBAVC_DIR') or default_libavc())
ap.add_argument('--cflags', default='', help='extra gcc flags, e.g. "-pg" for gprof')
ap.add_argument('--c64x', action='store_true', help='use our C64x kernels (intrinsics emulated)')
ap.add_argument('--test', action='store_true', help='build and run c64x_test (kernels vs generic)')
ap.add_argument('--out', default=str(ROOT / 'out/aavc_host.exe'))
a = ap.parse_args()
L = Path(a.libavc)
sys.path.insert(0, str(ROOT / 'tools'))
from libavc_tree import patched_libavc       # our patches applied to a copy
L = patched_libavc(L, Path(a.out).parent / 'libavc_patched')
src = [p for d in ('common', 'decoder') for p in sorted((L / d).glob('*.c')) if p.name not in SKIP]
src += [ROOT / 'src/aavc/aavc_arch.c', ROOT / 'src/aavc/aavc_ithread.c']
Path(a.out).parent.mkdir(parents=True, exist_ok=True)
c64 = sorted(str(p) for p in (ROOT / 'src/aavc/c64x').glob('aavc_c64x_*.c'))
inc = ['-I', str(L / 'common/x86'), '-I', str(L / 'common'), '-I', str(L / 'decoder'), '-I', str(ROOT / 'src/aavc')]
if a.test:
    exe = str(Path(a.out).with_name('c64x_test.exe'))
    subprocess.run(['gcc', '-O2', '-g', '-w'] + inc + ['-I', str(ROOT / 'src/aavc/c64x'), '-o', exe,
                    str(L / 'common/ih264_inter_pred_filters.c'), str(L / 'common/ih264_deblk_edge_filters.c'), str(L / 'common/ih264_iquant_itrans_recon.c'),
                    str(L / 'common/ih264_luma_intra_pred_filters.c'), str(L / 'common/ih264_chroma_intra_pred_filters.c'),
                    str(L / 'common/ih264_padding.c'), str(ROOT / 'tools/aavc_host/c64x_test.c')] + c64,
                   check=True)
    r = subprocess.run([exe]).returncode
    exe2 = str(Path(a.out).with_name('conv_test.exe'))
    subprocess.run(['gcc', '-O2', '-g', '-w', '-I', str(ROOT / 'src/aavc/c64x'), '-I', str(ROOT / 'src/aargb'), '-o', exe2,
                    str(ROOT / 'src/aargb/aargb_conv.c'), str(ROOT / 'tools/aavc_host/conv_test.c')], check=True)
    sys.exit(r or subprocess.run([exe2]).returncode)
if a.c64x:
    src += [Path(p) for p in c64]
    inc += ['-DAAVC_C64X', '-idirafter', str(ROOT / 'src/aavc/c64x')]
# Keep the host budget in sync with the TI linker script.
linker = (ROOT / 'src/aargb/aargb.cmd').read_text()
def address(symbol):
    return int(re.search(rf'(?m)^_{symbol}\s*=\s*(0x[0-9a-fA-F]+)\s*;', linker)[1], 16)
arena = address('aa_arena_end') - address('aa_arena_start')
for main, out, extra in (('tools/aavc_host/aavc_host.c', a.out, []),
                         ('tools/aavc_host/aavc_dsp_host.c', str(Path(a.out).with_name('aavc_dsp_host.exe')),
                          ['-DAAVC_HOST', f'-DAAVC_LINK_BYTES={arena}', str(ROOT / 'src/aavc/aavc_dsp.c')])):
    subprocess.run(['gcc', '-O2', '-g', '-w'] + a.cflags.split() + inc + ['-o', out] + extra + [str(s) for s in src] + [str(ROOT / main)],
                   check=True)
    print('built', out)
