"""Build only AAPlugin.so from a source tree using that tree's tools/build.py.
Usage: py -3 build_plugin_only.py <src_root> <out_dir>
"""
import importlib.util, os, sys, hashlib
from pathlib import Path

root = Path(sys.argv[1]).resolve()
out = Path(sys.argv[2]).resolve()
os.environ.setdefault('QNX_HOST', 'C:/QNX632/host/win32/x86')
os.environ.setdefault('QNX_TARGET', 'C:/QNX632/target/qnx6')
spec = importlib.util.spec_from_file_location('bld', root / 'tools' / 'build.py')
bld = importlib.util.module_from_spec(spec)
sys.path.insert(0, str(root / 'tools'))
spec.loader.exec_module(bld)
b = out / 'build'
b.mkdir(parents=True, exist_ok=True)
t = bld.Tool()
so = bld.build_plugin(t, b)
print('warnings own:', t.warn['own'])
print(hashlib.sha256(so.read_bytes()).hexdigest(), so, so.stat().st_size)
