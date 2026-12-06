"""Build tools/aavc_host (PC) with gcc: libavc decoder + common C sources, our aavc_arch.c,
aavc_ithread.c and the C64x-neutral generic kernels, as on the DSP.

    python tools/aavc_host/build_host.py [--libavc DIR] [--out EXE]

DIR: libavc source tree (env LIBAVC_DIR, default ../04_analysis/dm642_research/libavc
in the first parent folder that has it)."""
import argparse, os, subprocess, sys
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
ap.add_argument('--out', default=str(ROOT / 'out/aavc_host.exe'))
a = ap.parse_args()
L = Path(a.libavc)
sys.path.insert(0, str(ROOT / 'tools'))
from libavc_tree import patched_libavc       # our patches applied to a copy
L = patched_libavc(L, Path(a.out).parent / 'libavc_patched')
src = [p for d in ('common', 'decoder') for p in sorted((L / d).glob('*.c')) if p.name not in SKIP]
src += [ROOT / 'src/aavc/aavc_arch.c', ROOT / 'src/aavc/aavc_ithread.c']
Path(a.out).parent.mkdir(parents=True, exist_ok=True)
inc = ['-I', str(L / 'common/x86'), '-I', str(L / 'common'), '-I', str(L / 'decoder'), '-I', str(ROOT / 'src/aavc')]
for main, out, extra in (('tools/aavc_host/aavc_host.c', a.out, []),
                         ('tools/aavc_host/aavc_dsp_host.c', str(Path(a.out).with_name('aavc_dsp_host.exe')),
                          ['-DAAVC_HOST', str(ROOT / 'src/aavc/aavc_dsp.c')])):
    subprocess.run(['gcc', '-O2', '-g', '-w'] + inc + ['-o', out] + extra + [str(s) for s in src] + [str(ROOT / main)],
                   check=True)
    print('built', out)
