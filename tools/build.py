#!/usr/bin/env python3
"""Build AAPlugin for the BMW CIC HIGH (QNX 6.3.2, SH4 little-endian) and stage the USB stick.

Requirements (not included, get them yourself):
  * QNX Momentics 6.3 SH4 toolchain (ntosh-gcc-3.3.5, ntosh-g++-3.3.5, ntosh-as, ntosh-ld, ntosh-strip)
    QNX_HOST   default C:/QNX630/host/win32/x86
    QNX_TARGET default C:/QNX630/target/qnx6   (needs shle/lib/libc.so.2, usr/include)
  * mbed TLS 3.6.7 source tree (Apache-2.0), MBEDTLS_DIR default third_party/mbedtls (git submodule, tag v3.6.7)
  * Python 3.8+

Usage:  python tools/build.py [--out out]
Result: out/usb/  -> copy its content to the root of a FAT32 USB stick:
            copie_scr.sh   (encoded installer)
            AAP/           (payload)
        Add your own Android Auto head-unit certificate as AAHU.CRT + AAHU.KEY (PEM) to the stick root.
"""
import argparse
import json
import re
import struct
import os
import shutil
import subprocess
import sys
import time
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / 'src'
sys.path.insert(0, str(ROOT / 'tools'))
from encdec_sh import transform  # noqa: E402


def version():
    for line in (SRC / 'common/aap_paths.h').read_text().splitlines():
        if line.startswith('#define AAP_VERSION'):
            return line.split('"')[1]
    raise SystemExit('AAP_VERSION not found')


class Tool:
    def __init__(self):
        self.host = Path(os.environ.get('QNX_HOST', 'C:/QNX630/host/win32/x86'))
        self.target = Path(os.environ.get('QNX_TARGET', 'C:/QNX630/target/qnx6'))
        self.bin = self.host / 'usr/bin'
        if not (self.bin / exe('ntosh-gcc-3.3.5')).exists():
            raise SystemExit(f'QNX SH toolchain not found in {self.bin} (set QNX_HOST)')
        self.env = os.environ.copy()
        self.env.update(QNX_HOST=str(self.host), QNX_TARGET=str(self.target))
        self.env['PATH'] = str(self.bin) + os.pathsep + self.env['PATH']
        self.warn = {'own': 0, 'mbedtls': 0}

    def _diag(self, stderr, quiet):
        """Report diagnostics of a successful run (they used to be dropped)."""
        lines = [l for l in stderr.splitlines()
                 if '__movstrSI12_i4' not in l]   # note about QNX's own libc.so.2, not our code
        n = sum('warning' in l for l in lines)
        self.warn['mbedtls' if quiet else 'own'] += n
        if lines and not quiet:
            print('\n'.join(lines))

    def run(self, tool, args, quiet=False):
        cmd = [str(self.bin / exe(tool))] + [str(a) for a in args]
        for _ in range(10):  # the old cygwin toolchain fails transiently on fork
            r = subprocess.run(cmd, env=self.env, capture_output=True, text=True)
            if r.returncode == 0:
                self._diag(r.stderr, quiet)
                return r.stdout + r.stderr
            if not any(k in r.stderr for k in ('fork', 'heap allocated', 'died')):
                break
            time.sleep(0.3)
        raise SystemExit(f'FAILED: {" ".join(cmd)}\n{r.stdout}{r.stderr}')


def exe(name):
    return name + '.exe' if os.name == 'nt' else name


def stub_lib(t, out, soname, names):
    """Link-only shared object exporting `names` (real library is on the car)."""
    asm = out / (soname + '.s')
    asm.write_text('.text\n.align 2\n' + ''.join(
        f'.global {n}\n.type {n},@function\n{n}:\n .long 0\n' for n in sorted(names)))
    t.run('ntosh-as', ['-little', '-o', out / (soname + '.o'), asm])
    t.run('ntosh-ld', ['-EL', '-shared', '-soname', soname, '-o', out / soname, out / (soname + '.o')])
    return out / soname


def apply_patch(text, patch):
    """Minimal unified-diff applier (context must match exactly once)."""
    hunks, cur = [], None
    for line in patch.splitlines():
        if line.startswith('@@'):
            cur = ([], []); hunks.append(cur)
        elif cur is not None and line[:1] in (' ', '-', '+', ''):
            tag, body = (line[:1] or ' '), line[1:]
            if tag in ' -': cur[0].append(body)
            if tag in ' +': cur[1].append(body)
    for old, new in hunks:
        o, n = '\n'.join(old) + '\n', '\n'.join(new) + '\n'
        if text.count(o) != 1:
            raise SystemExit('mbed TLS patch does not apply: wrong mbed TLS version? (need v3.6.7)')
        text = text.replace(o, n)
    return text


def patched_sources(b, mbedtls):
    """Our patches are applied to copies in out/build; the submodule is never modified."""
    out = {}
    for pf in sorted((ROOT / 'patches').glob('mbedtls-*.patch')):
        patch = pf.read_text()
        rel = patch.splitlines()[0].split()[1][2:]          # '--- a/library/x509.c'
        src = (mbedtls / rel).read_bytes().decode('latin-1').replace('\r\n', '\n')
        dst = b / 'patched' / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(apply_patch(src, patch).encode('latin-1'))
        out[Path(rel).name] = dst
    return out


def build_libcicaa(t, b, mbedtls):
    obj = b / 'obj'
    obj.mkdir(parents=True, exist_ok=True)
    inc = ['-I' + str(SRC / 'libcicaa'), '-I' + str(SRC / 'common'),
           '-I' + str(mbedtls / 'include'), '-I' + str(mbedtls / 'library')]
    flags = ['-m4', '-ml', '-std=c99', '-D_QNX_SOURCE', '-fPIC', '-Os', '-Wall',
             '-DMBEDTLS_CONFIG_FILE=<cicaa_config.h>'] + inc
    if HD: flags.append('-DAA_HD')
    patched = patched_sources(b, mbedtls)
    srcs = [patched.get(f.name, f) for f in sorted((mbedtls / 'library').glob('*.c'))
            if f.name not in ('net_sockets.c', 'timing.c')]
    srcs += [SRC / 'libcicaa' / (n + '.c') for n in ('aa_core', 'aa_usb_qnx', 'cicaa', 'aa_video', 'aa_video_native')]
    objs = []
    cfg = (SRC / 'libcicaa/cicaa_config.h').stat().st_mtime   # mbed TLS objects depend on it
    for f in srcs:
        o = obj / (f.stem + '.o')
        own = f.parent.name == 'libcicaa'
        if not o.exists() or o.stat().st_mtime < max(f.stat().st_mtime, cfg) or f in patched.values() or own:
            t.run('ntosh-gcc-3.3.5', flags + ['-c', f, '-o', o], quiet=not own)
        objs.append(o)
    lib = b / 'libcicaa.so'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-shared', '-Wl,-z,defs', '-Wl,-soname,libcicaa.so', '-o', lib] + objs + ['-lusbdi', '-lasound', '-lc'])
    t.run('ntosh-strip', ['--strip-unneeded', lib])
    return lib


def build_cicaalive(t, b):
    stubs = b / 'stubs'
    stubs.mkdir(exist_ok=True)
    names = json.loads((ROOT / 'tools/libdspipc_symbols.json').read_text())
    dspipc = stub_lib(t, stubs, 'libdspipc.so', names)
    gfs = stubs / 'gf_cicaalive'
    gfs.mkdir(exist_ok=True)
    gf = stub_lib(t, gfs, 'libgf.so.1', {   # step B (carmine.inc)
        'gf_dev_attach', 'gf_dev_detach', 'gf_display_attach', 'gf_surface_create', 'gf_surface_free',
        'gf_surface_get_info', 'gf_vcap_attach', 'gf_vcap_detach', 'gf_vcap_bind_to_layer', 'gf_vcap_update', 'gf_layer_attach'})
    o = b / 'cicaalive.o'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-std=gnu99', '-D_QNX_SOURCE', '-Os', '-Wall',
                              '-I' + str(SRC / 'libcicaa'), '-I' + str(SRC / 'common'),
                              '-c', SRC / 'cicaalive/cicaalive.c', '-o', o])
    out = b / 'cicaalive'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', o, dspipc, gf, '-o', out])
    t.run('ntosh-strip', [out])
    return out


def build_aadsp(t, b):
    stubs = b / 'stubs'
    stubs.mkdir(exist_ok=True)
    names = json.loads((ROOT / 'tools/libdspipc_symbols.json').read_text())
    dspipc = stub_lib(t, stubs, 'libdspipc.so', names)
    o = b / 'aadsp.o'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-std=gnu99', '-D_QNX_SOURCE', '-Os', '-Wall',
                              '-c', SRC / 'aadsp/aadsp.c', '-o', o])
    out = b / 'aadsp'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', o, dspipc, '-o', out])
    t.run('ntosh-strip', [out])
    return out


def build_dspload(t, b):
    o = b / 'dspload.o'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-std=c99', '-D_QNX_SOURCE', '-Os', '-Wall',
                              '-I' + str(SRC / 'common'), '-c', SRC / 'dspload/dspload.c', '-o', o])
    out = b / 'dspload'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', o, '-o', out])
    t.run('ntosh-strip', [out])
    return out


def build_aapsplash(t, b):
    """Installer progress screen; links against the car's libgf.so.1 (stub here)."""
    stubs = b / 'stubs'
    stubs.mkdir(exist_ok=True)
    gf = stub_lib(t, stubs, 'libgf.so.1', {
        'gf_dev_attach', 'gf_display_attach', 'gf_surface_attach_by_sid', 'gf_surface_get_info',
        'gf_surface_free', 'gf_context_create', 'gf_context_set_surface', 'gf_context_set_fgcolor',
        'gf_draw_begin', 'gf_draw_end', 'gf_draw_rect', 'gf_draw_flush'})
    lmgr = stub_lib(t, stubs, 'libproject_qnxapp_collect_srvlayermanager_client.so', {
        'lmgrComponentConnect', 'lmgrComponentDisconnect', 'lmgrRegisterDisplayable',
        'lmgrUnregisterDisplayable', 'lmgrGetVfb', 'lmgrUpdateVfb', 'lmgrShowDisplayables'})
    o = b / 'aapsplash.o'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-std=gnu99', '-D_QNX_SOURCE', '-Os', '-Wall',
                              '-c', SRC / 'aapsplash/aapsplash.c', '-o', o])
    out = b / 'aapsplash'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', o, lmgr, gf, '-o', out])
    t.run('ntosh-strip', [out])
    return out


def check_utf8(path):
    """UI texts are UTF-8 bytes in string literals: refuse a BOM or another encoding."""
    data = path.read_bytes()
    if data.startswith(b'\xef\xbb\xbf'):
        raise SystemExit(f'{path}: has a UTF-8 BOM; save it as UTF-8 without BOM')
    try:
        data.decode('utf-8')
    except UnicodeDecodeError as e:
        raise SystemExit(f'{path}: not valid UTF-8 ({e}); save it as UTF-8 without BOM')


def build_aacarmine(t, b):
    """Step B test tool: Carmine display-0 L1 test pattern; links against the car's libgf.so.1 (stub here)."""
    stubs = b / 'stubs_carmine'
    stubs.mkdir(exist_ok=True)
    gf = stub_lib(t, stubs, 'libgf.so.1', {
        'gf_dev_attach', 'gf_dev_detach', 'gf_display_attach', 'gf_surface_create', 'gf_surface_free',
        'gf_surface_get_info', 'gf_vcap_attach', 'gf_vcap_detach', 'gf_vcap_bind_to_layer'})
    o = b / 'aacarmine.o'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-std=gnu99', '-D_QNX_SOURCE', '-Os', '-Wall',
                              '-c', SRC / 'aacarmine/aacarmine.c', '-o', o])
    out = b / 'aacarmine'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', o, gf, '-o', out])
    t.run('ntosh-strip', [out])
    return out


AARGB_BASE = 0x819f7000


def build_aargb(t, b):
    """Step B DSP code (C64x, TI cgt): raw bytes of the block linked at AARGB_BASE.
    Needs the TI C6000 tools (env C6X_ROOT, default ~/Downloads/c6000_7.4.24)."""
    root = Path(os.environ.get('C6X_ROOT', Path.home() / 'Downloads/c6000_7.4.24'))
    if not (root / 'bin' / exe('cl6x')).exists():
        raise SystemExit(f'TI C6000 code generation tools not found in {root} (set C6X_ROOT)')
    d = b / 'aargb'
    d.mkdir(exist_ok=True)

    def c6(tool, args):
        r = subprocess.run([str(root / 'bin' / exe(tool))] + [str(a) for a in args], cwd=d,
                           capture_output=True, text=True)
        out = r.stdout + r.stderr
        if r.returncode:
            raise SystemExit(f'FAILED: {tool}\n{out}')
        for line in out.splitlines():
            if 'warning' in line.lower() or 'remark' in line.lower():
                print('  ' + line)
                t.warn['own'] += 1
        return out

    sys.path.insert(0, str(ROOT / 'tools'))
    from libavc_tree import patched_libavc, find_libavc
    src_avc = find_libavc()
    if not src_avc:
        raise SystemExit('libavc source tree not found (set LIBAVC_DIR, official commit e67b0aa)')
    L = patched_libavc(src_avc, d / 'libavc')
    inc = ['-I' + str(root / 'include'), '-I' + str(SRC / 'aavc/c64x'), '-I' + str(L / 'common'),
           '-I' + str(L / 'decoder'), '-I' + str(SRC / 'aavc')]
    opts = ['-mv6400', '--abi=coffabi', '--mem_model:data=far', '-q']
    if HD: opts.append('-DAA_HD')
    # libavc (third party, Apache-2.0): its own warnings are not counted
    avc = [p for s in ('common', 'decoder') for p in sorted((L / s).glob('*.c'))
           if p.name not in ('ithread.c', 'ih264_resi_trans_quant.c')]
    (d / 'obj').mkdir(exist_ok=True)
    c6('cl6x', opts + ['-O3', '--gcc', '-DNDEBUG', '--no_warnings', '-fr' + 'obj'] + inc + ['-c'] + avc)
    own = []
    shutil.copyfile(SRC / 'aargb/aa_bank.h', d / 'aa_bank.h')
    shutil.copyfile(SRC / 'aargb/aargb_conv.h', d / 'aargb_conv.h')
    for f in ('aargb/aargb.c', 'aargb/aargb_conv.c', 'aavc/aavc_dsp.c', 'aavc/aavc_arch.c', 'aavc/aavc_ithread.c', 'aavc/aavc_stack.asm',
              'aavc/c64x/aavc_c64x_inter.c', 'aavc/c64x/aavc_c64x_luma.c',
              'aavc/c64x/aavc_c64x_deblk.c', 'aavc/c64x/aavc_c64x_itrans.c',
              'aavc/c64x/aavc_c64x_intra.c'):
        shutil.copyfile(SRC / f, d / Path(f).name)
        own.append(Path(f).name)
    shutil.copyfile(SRC / 'aargb/aargb.cmd', d / 'aargb.cmd')
    c6('cl6x', opts + ['-O2', '-ms0', '--gcc', '-DAAVC_C64X', '--display_error_number', '-fr' + 'obj'] + inc + ['-c'] + own)
    objs = sorted(str(p.relative_to(d)) for p in (d / 'obj').glob('*.obj'))
    c6('lnk6x', ['--abi=coffabi', '-q', '-o', 'aargb.out', '-m', 'aargb.map'] + objs +
       [str(root / 'lib' / 'rts6400.lib'), 'aargb.cmd'])
    (d / 'aargb.hcmd').write_text('aargb.out\n-b\n-image\n-fill 0xffffffff\n-order L\n'
                                  '-romwidth 32\n-memwidth 32\n-o aargb.bin\n'
                                  'ROMS { R: o = 0x%x, l = 0x89000 }\n' % AARGB_BASE)
    c6('hex6x', ['-q', 'aargb.hcmd'])
    raw = (d / 'aargb.bin').read_bytes()
    end = len(raw.rstrip(b'\xff'))
    raw = raw[:(end + 3) & ~3]
    if raw[:4] != b'AARG':
        raise SystemExit('aargb.bin: header "AARG" not at the start')
    out = b / 'aargb.bin'
    out.write_bytes(raw)
    return out


def build_plugin(t, b):
    check_utf8(SRC / 'plugin/aap_i18n.h')
    stubs = b / 'stubs'
    stubs.mkdir(exist_ok=True)
    o = b / 'AAPlugin.o'
    t.run('ntosh-g++-3.3.5', ['-m4', '-ml', '-fPIC', '-Os', '-Wall', '-fno-exceptions', '-fno-rtti', '-fcheck-new',
                              '-I' + str(SRC / 'plugin'), '-I' + str(SRC / 'common'),
                              '-c', SRC / 'plugin/AAPlugin.cpp', '-o', o])
    objs = [o]
    for name in ('l1_layer', 'aa_l1'):   # L1 route (the CarPlay port's l1_layer.c) inside HmiMain
        lo = b / (name + '.o')
        t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-fPIC', '-Os', '-Wall', '-std=gnu99', '-D_QNX_SOURCE',
                                  '-I' + str(SRC / 'plugin/l1'), '-I' + str(SRC / 'common'),
                                  '-c', SRC / 'plugin/l1' / (name + '.c'), '-o', lo])
        objs.append(lo)
    libs = []
    for p in json.loads((ROOT / 'tools/link_providers.json').read_text()):
        if p['soname'] == 'libc.so.2':
            continue
        libs.append(stub_lib(t, stubs, p['soname'], set(p['symbols'])))
    libs += [t.target / 'shle/lib/libc.so.2',
             t.host / 'usr/lib/gcc-lib/sh-unknown-nto-qnx6.3.0/3.3.5/pic/libgcc.a']
    out = b / 'AAPlugin.so'
    t.run('ntosh-ld', ['-EL', '-shared', '-soname', 'AAPlugin.so', '-z', 'defs', '-o', out] + objs + libs)
    return out


HD = False

def fnv1a(data):
    h = 2166136261
    for c in data:
        h = ((h ^ c) * 16777619) & 0xffffffff
    return h


def git_bash():
    """bash of Git for Windows (plain "bash" may be WSL's); elsewhere bash."""
    if os.name != 'nt':
        return 'bash'
    g = shutil.which('git')
    for c in ([Path(g).resolve().parent.parent / 'bin' / 'bash.exe'] if g else []) + [Path('C:/Program Files/Git/bin/bash.exe')]:
        if c.exists():
            return str(c)
    raise SystemExit('Git for Windows bash not found (needed for src/c64avc/scripts/dsp_build.sh)')


def c64avc_blob(b, image):
    """src/c64avc's DSP blob for one DSP image (scripts/dsp_build.sh, TI cgt in C6X_ROOT), in the file format the
    port's dspload reads: "AAPB" header (5 LE words: magic, format 1, load address, length, FNV-1a of the data)."""
    root = Path(os.environ.get('C6X_ROOT', Path.home() / 'Downloads/c6000_7.4.24'))
    if not (root / 'bin' / exe('cl6x')).exists():
        raise SystemExit(f'TI C6000 code generation tools not found in {root} (set C6X_ROOT)')
    dsp = ROOT / 'src' / 'c64avc'
    out = b / 'c64avc'
    shim = b / 'pyshim'
    shim.mkdir(parents=True, exist_ok=True)
    (shim / 'python3').write_text('#!/bin/sh\nexec "%s" "$@"\n' % Path(sys.executable).as_posix())
    env = dict(os.environ, BUILD=out.as_posix(), IMAGE=image, TI_CGT=root.as_posix())
    env['PATH'] = str(shim) + os.pathsep + env.get('PATH', '')
    r = subprocess.run([git_bash(), '-c', 'PATH="$(cygpath -u "$0" 2>/dev/null || echo "$0"):$PATH"; chmod +x "$0/python3"; exec bash "$1"',
                        shim.as_posix(), (dsp / 'scripts' / 'dsp_build.sh').as_posix()],
                       cwd=dsp, env=env, capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout[-4000:], r.stderr[-4000:])
        raise SystemExit(f'c64avc DSP blob build failed (image {image})')
    d = out / ('dsp-c64avc' if image == '2356132' else f'dsp-{image}-c64avc')
    data = (d / 'blob.bin').read_bytes()
    w = lambda off: struct.unpack_from('<I', data, off)[0]
    if len(data) < 0x24 or len(data) % 4 or w(0) != 0x42435641:
        raise SystemExit(f'{d}/blob.bin: no AVCB blob header')
    addr = w(0x1c) - len(data)
    m = re.search(r'ENTRY POINT SYMBOL: "_blob_header"\s+address: ([0-9a-fA-F]+)', (d / 'blob.map').read_text())
    if not m or int(m[1], 16) != addr:
        raise SystemExit(f'{d}/blob.bin: load address 0x{addr:08x} does not match blob.map')
    info = f'0x{addr:08x} {len(data)} bytes fnv 0x{fnv1a(data):08x}'
    return struct.pack('<5I', 0x42504141, 1, addr, len(data), fnv1a(data)) + data, info


def main():
    global HD
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', default=str(ROOT / 'out'))
    ap.add_argument('--hd', action='store_true', help='C1A only: reserve a second decoder bank and request 720p')
    args = ap.parse_args()
    HD = args.hd
    if HD:
        raise SystemExit('--hd: c64avc decodes up to 576 lines (720p not supported yet)')
    out = Path(args.out)
    b = out / 'build'
    b.mkdir(parents=True, exist_ok=True)
    mbedtls = Path(os.environ.get('MBEDTLS_DIR', ROOT / 'third_party/mbedtls'))
    if not (mbedtls / 'library/ssl_tls.c').exists():
        raise SystemExit(f'mbed TLS 3.6.7 not found at {mbedtls} (set MBEDTLS_DIR)')
    t = Tool()
    ver = version()
    print('AAPlugin', ver)
    files = {
        'libcicaa.so': build_libcicaa(t, b, mbedtls),
        'cicaalive': build_cicaalive(t, b),
        'dspload': build_dspload(t, b),
        'aadsp': build_aadsp(t, b),
        'aapsplash': build_aapsplash(t, b),
        'aacarmine': build_aacarmine(t, b),
        'aargb.bin': build_aargb(t, b),
        'AAPlugin.so': build_plugin(t, b),
    }
    print(f"Warnings: {t.warn['own']} in our code, {t.warn['mbedtls']} in mbed TLS (not shown)")
    usb = out / 'usb'
    if usb.exists():
        shutil.rmtree(usb)
    pay = usb / 'AAP'
    pay.mkdir(parents=True)
    for name, path in files.items():
        shutil.copyfile(path, pay / name)
        print(f'  {name:14s} {path.stat().st_size:8d} bytes')
    for name in ('AAPlugin.xml', 'AAPlugin.manifest'):
        shutil.copyfile(SRC / 'plugin' / name, pay / name)
    # The DSP decoder: src/c64avc (the CarPlay port's c64avc + our CAVLC), linked into the DVD DSP image by the
    # port's dspload (third_party/cpl/dspload) at install time.
    (pay / 'cpldsp').mkdir()
    shutil.copyfile(ROOT / 'third_party' / 'cpl' / 'dspload', pay / 'cpldsp' / 'dspload')
    for img, name in (('2356132', 'h264blob.bin'), ('2363004', 'h264blob_2363004.bin')):
        data, info = c64avc_blob(b, img)
        (pay / 'cpldsp' / name).write_bytes(data)
        print(f'  cpldsp/{name:22s} {info}')
    script = (ROOT / 'installer/copie_scr.plain.sh').read_text().replace('@VERSION@', ver)
    script = script.replace('\r\n', '\n').encode()
    (usb / 'copie_scr.sh').write_bytes(transform(script))
    # Optional: certs/*.crt + certs/*.key (private, git-ignored) go to the stick root as AAHU.CRT/AAHU.KEY.
    crt = sorted((ROOT / 'certs').glob('*.[cC][rR][tT]'))
    key = sorted((ROOT / 'certs').glob('*.[kK][eE][yY]'))
    have_certs = bool(crt and key)
    if have_certs:
        shutil.copyfile(crt[0], usb / 'AAHU.CRT')
        shutil.copyfile(key[0], usb / 'AAHU.KEY')
        print(f'  certs: {crt[0].name} + {key[0].name} -> AAHU.CRT/AAHU.KEY')
    print(f'USB stick content ready in {usb}')
    # Release zip: extract to the root of the stick. Includes the license texts
    # (libcicaa.so contains mbed TLS, Apache-2.0).
    variant = '-720p-C1A' if HD else ''
    rel = out / f'AAPlugin-{ver}{variant}-usb.zip'
    with zipfile.ZipFile(rel, 'w', zipfile.ZIP_DEFLATED) as z:
        for f in sorted(usb.rglob('*')):
            if f.is_file():
                z.write(f, f.relative_to(usb).as_posix())
        z.write(ROOT / 'LICENSE.md', 'AAPLUGIN-LICENSE.md')
        z.write(ROOT / 'NOTICE.md', 'AAPLUGIN-NOTICE.md')
        z.write(mbedtls / 'LICENSE', 'MBEDTLS-LICENSE.txt')
        z.writestr('AAPLUGIN-INSTALL.txt',
                   f'AAPlugin {ver} - Android Auto for BMW CIC HIGH (CIC C1A, HmiMain 9283417A)\r\n'
                   'Extract everything to the root of a FAT32 USB stick, add your AA head-unit\r\n'
                   'certificate as AAHU.CRT + AAHU.KEY (PEM), plug it in and restart the CIC.\r\n'
                   'Details: https://github.com/josemalm32/bmw-cic-androidauto\r\n')
    print(f'Release zip: {rel}')
    if have_certs:
        print('Certificate included in the zip (private: do not publish this zip).')
    else:
        print('Add AAHU.CRT and AAHU.KEY (your AA head-unit certificate, PEM) to the stick root.')


if __name__ == '__main__':
    main()
