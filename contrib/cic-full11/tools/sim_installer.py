"""Play the FULL11g installer on the PC: all CIC paths go to a sandbox, CIC commands are stubs, no car binary runs.
py -3 -I sim_installer.py <stick folder> <sandbox parent>"""
import re, shutil, subprocess, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from encdec_sh import transform
stick, box = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
BASH = 'C:/QNX632/host/win32/x86/usr/bin/bash.exe'
MOCK = r'''
PATH=/usr/bin:/bin:$PATH
sleep() { :; }
sync() { :; }
chmod() { :; }
df() { :; }
sloginfo() { echo slog; }
pidin() { echo; }
ifconfig() { :; }
uname() { echo sim; }
type() { case "$1" in rmdir) return 1;; *) return 0;; esac; }
mount() {
 echo "$*" >> mounts
 case "$1" in -uw) [ "$FAIL" != rw ];; -ur) return 0;; *) return 1;; esac
}
cp() {
 case "$FAIL@$2" in
 plugin@*EFS_RO*.AAPlugin.xml.new|lib@*aap/libcicaa.so.new|cpl@*cpl/auxsrc.new|full@*install-prev/*.part) return 1;;
 powerflash@*EFS_RO*.AAPlugin.xml.new|powercpl@*cpl/auxsrc.new) echo SIM_POWER_LOSS; kill -9 $$;;
 esac
 command cp "$@"
}
mv() {
 case "$FAIL@$3" in powermv@*EFS_RO*AAPlugin.xml) echo SIM_POWER_LOSS; kill -9 $$;; esac
 command mv "$@"
}
same() { [ -f "$1" ] && [ -f "$2" ] && [ "$(cksum <"$1")" = "$(cksum <"$2")" ]; }
vtool() {
 shift
 case "$1" in
 verify) same "$2" "$3";;
 image) [ "$2" = "$IMAGE" ];;
 blob) return 0;;
 patch) [ "$FAIL" = dsp ] && return 4; echo "image $IMAGE new" > "$2";;
 sysreboot) echo reboot >> reboots;;
 esac
}
'''
def fix(t):
    t = re.sub(r'(?<![\w.}"])/(mnt|fs|tmp|dev/shmem)/', r'./\1/', t)
    t = re.sub(r'"\$V" (verify|image|blob|patch|sysreboot)', r'vtool "$V" \1', t)
    t = t.replace('"$2" verify', 'vtool "$2" verify').replace('./tmp/aap_imgtool image', 'vtool x image').replace('"$R" sysreboot', 'vtool "$R" sysreboot').replace('[ -x "$H" ]', '[ -f "$H" ]')
    t = t.replace('for ALT in ./mnt', 'for ALT in ./mnt')
    return t.replace('. "$USB/AAVIDEO/install.sh"', '. ./video.sh').replace('/bin/sync', 'sync')
def new(name, image='2356132-20100420', prev=True):
    b = box / name
    if b.exists(): shutil.rmtree(b)
    usb = b / 'fs/usb0'
    shutil.copytree(stick, usb, ignore=shutil.ignore_patterns('alt_full4l'))
    for f in list(usb.rglob('*.bin')) + list(usb.rglob('*.so')) + [usb / 'AAP/aapsplash']:
        f.write_bytes(('new ' + f.name).encode())          # small stand-ins: this tests the script, not the files
    for f in (usb / 'AAVIDEO/alt_p3b').glob('*.bin'): f.write_bytes(('p3b ' + f.name).encode())
    (usb / 'AAP/aapsplash').unlink()
    for d in ('tmp', 'dev/shmem', 'mnt/hbdebug/aap/logs', 'mnt/hbdebug/cpl/logs', 'mnt/EFS_RO/Hmi/data/ro/Plugins/CPL', 'mnt/hbuser/f30/ro/Plugins/AAP'): (b / d).mkdir(parents=True)
    P = b / 'mnt/EFS_RO/Hmi/data/ro/Plugins'
    (P / 'CPL/CPPlugin.so').write_text('carplay')
    (b / 'mnt/hbdebug/aap/logs/plugin.log').write_text('log')
    (b / 'mnt/hbdebug/aap/hu.crt').write_text('car own'); (b / 'mnt/hbdebug/aap/hu.key').write_text('car own')
    if prev:
        (P / 'AAP').mkdir()
        for f in ('so', 'xml', 'manifest'): (P / ('AAP/AAPlugin.' + f)).write_text('old ' + f)
        for f in ('libcicaa.so', 'cicaalive', 'dspload'): (b / 'mnt/hbdebug/aap' / f).write_text('old ' + f)
        for f in ('cicaalive', 'dspload', 'libcicplay.so', 'auxsrc', 'h264blob.bin', 'dvd_dm642_cpl.bin'): (b / 'mnt/hbdebug/cpl' / f).write_text('old ' + f)
    s = fix(transform((stick / 'copie_scr.sh').read_bytes()).decode()); s = s[s.index('umask 022'):]
    (b / 'main.sh').write_bytes((MOCK + s).encode()); (b / 'video.sh').write_bytes(fix((stick / 'AAVIDEO/install.sh').read_text()).encode())
    IMAGES[b] = image
    return b
IMAGES = {}
def run(b, fail='none'):
    import os
    e = dict(os.environ, FAIL=fail, IMAGE=IMAGES[b])
    r = subprocess.run([BASH, 'main.sh'], cwd=b, env=e, capture_output=True, timeout=600)
    return (b / 'fs/usb0/INSTALL.TXT').read_text(errors='replace'), r
def snap(b):
    out = {}
    for d in ('mnt/hbdebug/aap', 'mnt/hbdebug/cpl', 'mnt/EFS_RO/Hmi/data/ro/Plugins', 'mnt/hbuser/f30/ro/Plugins/AAP'):
        for p in (b / d).rglob('*'):
            if p.is_file() and '/logs/' not in p.as_posix() and p.suffix not in ('.on', '.off', '.txt', '.default', '.list', '.push'): out[p.relative_to(b).as_posix()] = p.read_bytes()
    return out
import threading
from concurrent.futures import ThreadPoolExecutor
L = threading.local()
def ok(c, m, log=''):
    L.out.append(('PASS ' if c else 'FAIL ') + m)
    if not c: L.out.append('   | ' + '\n   | '.join(log.splitlines()[-45:]))
rb = lambda b: len((b / 'reboots').read_text().split()) if (b / 'reboots').exists() else 0
isnew = lambda s: s['mnt/hbdebug/aap/libcicaa.so'] == b'new libcicaa.so' and s['mnt/hbdebug/cpl/libcicplay.so'] == b'new libcicplay.so' and s['mnt/EFS_RO/Hmi/data/ro/Plugins/AAP/AAPlugin.so'] == b'new AAPlugin.so'
noprev = lambda b: not list((b / 'mnt').rglob('.install-prev')) and not list((b / 'mnt').rglob('*.new')) and not list((b / 'mnt').rglob('pending'))
cid = lambda b: re.search(r'<id>(\d+)</id>', (b / 'mnt/EFS_RO/Hmi/data/ro/Plugins/AAP/AAPlugin.manifest').read_text())[1]
S = []
def sc(f): S.append(f); return f
@sc
def s1():
    b = new('good'); t, r = run(b); s = snap(b)
    ok(isnew(s) and noprev(b) and rb(b) == 1 and 'INSTALL_COMMITTED' in t and 'CARPLAY_PLUGIN_REMOVED' in t and 'mnt/hbdebug/aap/aadsp' in s, 'C13 over an older version: installed, backups gone, one restart', t)
    ok(s['mnt/hbdebug/aap/hu.crt'] == b'car own' and (b / 'fs/usb0/AALOGS/plugin.log').exists() and not (b / 'mnt/hbdebug/aap/logs/plugin.log').exists(), "the car's own certificate stays, logs moved to the stick", t)
    ok((b / 'mounts').read_text().splitlines()[-1].startswith('-ur') and cid(b) == '0', 'flash read-only again, connector id 0 on C13', t)
    t, r = run(b); ok('UP_TO_DATE_NO_REBOOT' in t and rb(b) == 1 and snap(b) == s and noprev(b), 'same stick again: nothing changed, no restart', t)
    (b / 'fs/usb0/AAPSET/aadsp.off').write_text(''); t, r = run(b); ok('FEATURE_OFF aadsp' in t and rb(b) == 2, 'aadsp.off is taken over, one restart', t)
    (b / 'fs/usb0/AAPSET/aadsp.off').unlink(); t, r = run(b); ok('FEATURE_ON aadsp' in t and rb(b) == 3, 'and gone again', t)
    (b / 'fs/usb0/AAPSET/fastcrypto.off').write_text(''); t, r = run(b); ok('FEATURE_OFF fastcrypto' in t and rb(b) == 4, 'fastcrypto.off is taken over, one restart', t)
    (b / 'fs/usb0/AAPSET/fastcrypto.off').unlink(); t, r = run(b); ok('FEATURE_ON fastcrypto' in t and rb(b) == 5, 'and gone again', t)
@sc
def s1g():
    b = new('sw11g'); A = b / 'fs/usb0/AAPSET'; D = b / 'mnt/hbdebug/aap'; BL = 'mnt/hbdebug/cpl/h264blob.bin'; t, r = run(b); n = rb(b)
    for w in ('sh4crypto', 'zerocopy'):
        (A / (w + '.off')).write_text(''); t, r = run(b); n += 1; ok('FEATURE_OFF ' + w in t and (D / (w + '.off')).exists() and rb(b) == n, w + '.off is taken over, one restart', t)
        (A / (w + '.off')).unlink(); t, r = run(b); n += 1; ok('FEATURE_ON ' + w in t and not (D / (w + '.off')).exists() and rb(b) == n, 'and gone again', t)
    ok(snap(b)[BL] == b'new h264blob.bin', 'the new decoder by default', t)
    (b / 'fs/usb0/AAVSET/p3bblob.on').write_text(''); t, r = run(b); n += 1; ok('DSP_BLOB_ALT P3B' in t and snap(b)[BL] == b'p3b h264blob.bin' and rb(b) == n, "p3bblob.on: FULL11f's decoder, one restart", t)
    t, r = run(b); ok('UP_TO_DATE' in t and rb(b) == n, 'same again: no restart', t)
    (b / 'fs/usb0/AAVSET/p3bblob.on').unlink(); t, r = run(b); n += 1; ok(snap(b)[BL] == b'new h264blob.bin' and rb(b) == n, 'and the new decoder back', t)
@sc
def s1b():
    b = new('switch'); D = b / 'mnt/hbdebug/aap'; (D / 'autocalm.off').write_text(''); (D / 'hardkeys.off').write_text('')
    t, r = run(b); ok(not (D / 'autocalm.off').exists() and not (D / 'hardkeys.off').exists() and not (D / 'hardkeys.on').exists() and rb(b) == 1, "FULL11's old switches are cleaned up, hardkeys.on not there by default", t)
    (b / 'fs/usb0/AAPSET/HARDKEYS.ON').write_text(''); t, r = run(b); ok('OPTION_ON hardkeys' in t and (D / 'hardkeys.on').exists() and rb(b) == 2, 'hardkeys.on is taken over, one restart', t)
    t, r = run(b); ok('OPTION_ON_SAME' in t and rb(b) == 2, 'same again: no restart', t)
    (b / 'fs/usb0/AAPSET/HARDKEYS.ON').unlink(); t, r = run(b); ok('OPTION_OFF hardkeys' in t and not (D / 'hardkeys.on').exists() and rb(b) == 3, 'hardkeys.on gone again', t)
for _a in (('lib', 'HDD write fails'), ('plugin', 'flash write fails'), ('rw', 'flash not writable'), ('dsp', 'unknown DSP image'), ('cpl', 'video part fails after the plugin is in'), ('full', 'HDD full at the backup')):
    def _f(a=_a):
        f, m = a
        b = new(f); o = snap(b); t, r = run(b, f)
        ok(snap(b) == o and noprev(b) and rb(b) == 0 and 'ROLLBACK_OK' in t and 'NOT INSTALLED' in (b / 'tmp/aap_progress').read_text(), f'{m}: the car is as before (CarPlay plugin too), no restart', t)
    S.append(_f)
@sc
def s3():
    b = new('fresh', prev=False); o = snap(b); t, r = run(b, 'cpl'); ok(snap(b) == o and not (b / 'mnt/EFS_RO/Hmi/data/ro/Plugins/AAP').exists(), 'first installation fails: nothing left behind', t)
    t, r = run(b); ok(isnew(snap(b)) and rb(b) == 1, 'and the next try installs', t)
for _a in (('powerflash', 'before the flash rename'), ('powermv', 'between two flash renames'), ('powercpl', 'in the video part')):
    def _f(a=_a):
        f, m = a
        b = new(f); o = snap(b); t, r = run(b, f)
        mid = (b / 'mnt/hbdebug/aap/.install-prev/pending').exists()
        t2, r = run(b, 'dsp')
        ok('SIM_POWER_LOSS' in t and mid and 'INTERRUPTED_INSTALL' in t2 and snap(b) == o and noprev(b), f'power loss {m}: next run puts the old version back', t + t2)
        ok(rb(b) == 1, '   and restarts once', t2)
        t3, r = run(b); ok(isnew(snap(b)) and noprev(b), '   then a normal run installs', t3)
    S.append(_f)
@sc
def s5():
    b = new('b0947', '2026684', prev=False); t, r = run(b); ok('CONNECTOR_AUTO 124' in t and cid(b) == '124', '0947B (DSP image 2026684, plugin never ran): connector 124 by itself', t)
    (b / 'mnt/hbdebug/aap/hmi_profile.txt').write_text('B1003-500-0947B (Build 51)\n'); t, r = run(b); ok('UP_TO_DATE' in t and cid(b) == '124', '0947B named by the plugin: still 124', t)
    (b / 'fs/usb0/connector.txt').write_bytes(b'0\r\n'); t, r = run(b); ok(cid(b) == '0' and 'CONNECTOR 0' in t, 'connector.txt wins', t)
    (b / 'fs/usb0/connector.txt').unlink(); (b / 'mnt/hbdebug/aap/hmi_profile.txt').write_text('B1009-500-1019C (E90 C13)\n'); t, r = run(b); ok(cid(b) == '0', 'another HmiMain named by the plugin: 0', t)
for _a in ('2363004', '2362340', '2362232'):
    def _f(i=_a):
        b = new('i' + i, i); t, r = run(b); ok(snap(b)['mnt/hbdebug/cpl/h264blob.bin'] == ('new h264blob_%s.bin' % i).encode() and cid(b) == '0', f'DSP image {i}: its own decoder', t)
    S.append(_f)
@sc
def s7():
    b = new('incomplete'); (b / 'fs/usb0/AAP/aadsp').unlink(); o = snap(b); t, r = run(b); ok(snap(b) == o and 'PAYLOAD_MISSING' in t and rb(b) == 0, 'incomplete stick: nothing changed', t)
@sc
def s8():
    b = new('uninst'); (b / 'fs/usb0/UNINSTALL_AA').write_text(''); t, r = run(b); ok(not (b / 'mnt/EFS_RO/Hmi/data/ro/Plugins/AAP').exists() and (b / 'fs/usb0/UNINSTALLED/AA/AAPlugin.so').exists() and rb(b) == 1, 'UNINSTALL_AA: plugin gone, backup on the stick', t)
def go(f):
    L.out = []; f(); return L.out
if len(sys.argv) > 3:      # k/n: every n-th from k, or one scenario by name
    a = sys.argv[3]
    S = S[int(a.split('/')[0])::int(a.split('/')[1])] if '/' in a else [f for f in S if f.__name__ == a]
    assert S
with ThreadPoolExecutor(2) as ex: res = [x for r in ex.map(go, S) for x in r]
print('\n'.join(res)); fails = sum(x.startswith('FAIL') for x in res)
print('RESULT:', 'OK' if not fails else f'{fails} FAIL')
