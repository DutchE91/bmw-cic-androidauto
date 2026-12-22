"""Links the crypto objects of a libcicaa build into test.elf for sh4emu.cs. py -3 -I build_test.py <src> <build dir>"""
import importlib.util, os, subprocess, sys
from pathlib import Path
src, b = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(); here = Path(__file__).resolve().parent
os.environ.setdefault('QNX_HOST', 'C:/QNX632/host/win32/x86'); os.environ.setdefault('QNX_TARGET', 'C:/QNX632/target/qnx6')
sys.path.insert(0, str(src / 'tools'))
spec = importlib.util.spec_from_file_location('bld', src / 'tools/build.py'); bld = importlib.util.module_from_spec(spec); spec.loader.exec_module(bld)
t = bld.Tool(); m = Path(os.environ.get('MBEDTLS_DIR', src.parents[1] / 'third_party/mbedtls')); o = here
inc = ['-I' + str(p) for p in (src / 'src/libcicaa', src / 'src/common', m / 'include', m / 'library')]
t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-std=c99', '-D_QNX_SOURCE', '-Os', '-fno-builtin', '-DMBEDTLS_CONFIG_FILE=<cicaa_config.h>', *inc, '-c', here / 'harness.c', '-o', o / 'harness.o'], quiet=True)
t.run('ntosh-as', ['-little', '-o', o / 'glue.o', here / 'glue.s'])
objs = [b / 'obj' / (n + '.o') for n in ('aes', 'gcm', 'cipher', 'cipher_wrap', 'cicaa_gcm', 'fast_aes', 'fast_gcm', 'fast_block_cipher', 'constant_time', 'platform_util')]
lg = t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-print-libgcc-file-name']).strip().splitlines()[-1]
print(t.run('ntosh-ld', ['-EL', '-static', '-e', 't_run', '-Ttext', '0x100000', '-o', o / 'test.elf', o / 'harness.o', o / 'glue.o', *objs, lg]))
nm = subprocess.run([str(t.bin / 'ntosh-nm.exe'), str(o / 'test.elf')], env=t.env, capture_output=True, text=True).stdout
(o / 'syms.txt').write_text('\n'.join(f'{l.split()[2]} {l.split()[0]}' for l in nm.splitlines() if len(l.split()) == 3 and l.split()[2] in ('t_run', 't_stream', 't_self')))
print((o / 'syms.txt').read_text(), (o / 'test.elf').stat().st_size)
