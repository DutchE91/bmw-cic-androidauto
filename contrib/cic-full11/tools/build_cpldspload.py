"""Build the AAVIDEO dspload (CarPlay-port DSP image patcher) with the CPL build's flags.
Usage: py -3 -I build_cpldspload.py <dspload.c> <include dir> <out file>"""
import os, subprocess, sys, hashlib
from pathlib import Path

src, inc, out = (Path(a).resolve() for a in sys.argv[1:4])
host = Path(os.environ.get('QNX_HOST', 'C:/QNX632/host/win32/x86'))
target = Path(os.environ.get('QNX_TARGET', 'C:/QNX632/target/qnx6'))
env = dict(os.environ, QNX_HOST=str(host), QNX_TARGET=str(target))
env['PATH'] = str(host / 'usr/bin') + os.pathsep + env['PATH']
b = host / 'usr/bin'
o = out.with_suffix('.o')


def run(tool, args):
    for _ in range(10):
        r = subprocess.run([str(b / (tool + '.exe'))] + [str(a) for a in args], env=env, capture_output=True, text=True)
        if r.returncode == 0:
            if r.stderr.strip():
                print(r.stderr)
            return
        if not any(k in r.stderr for k in ('fork', 'heap allocated', 'died')):
            break
    sys.exit(f'FAILED {tool}: {r.stdout}{r.stderr}')


run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-std=c99', '-D_QNX_SOURCE', '-Os', '-Wall', '-I' + str(inc), '-c', src, '-o', o])
run('ntosh-gcc-3.3.5', ['-m4', '-ml', o, '-o', out])
run('ntosh-strip', [out])
print(hashlib.sha256(out.read_bytes()).hexdigest(), out, out.stat().st_size)
