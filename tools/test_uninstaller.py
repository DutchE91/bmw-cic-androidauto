"""Uninstaller in an isolated tree: no rmdir on the CIC, HDD mounted late (issue 130)."""
from pathlib import Path
import subprocess
import tempfile

src = (Path(__file__).resolve().parents[1] / "installer/uninstall_scr.plain.sh").read_text()
shell = Path("C:/Program Files/Git/bin/bash.exe")
bash = str(shell) if shell.exists() else "bash"
start = src.index("# Some CICs have no rmdir")
src = src[start:]
for path in ("mnt", "fs", "tmp", "dev"):
    src = src.replace("/"+path+"/", "./"+path+"/")
src = src.replace("/bin/sync", "sync").replace("./dev/null", "/dev/null")
# "type rmdir" fails as on a CIC without it; the HDD appears during the wait
mock = r"""
type() { return 1; }
sync() { :; }
mount() { :; }
sleep() { [ -d late ] && mv late mnt/hbdebug; return 0; }
"""
with tempfile.TemporaryDirectory() as tmp:
    base = Path(tmp)
    flash = base/"mnt/EFS_RO/Hmi/data/ro/Plugins/AAP"; hdd = base/"late/aap/logs"
    for folder in (base/"fs/usb0/AAPUNINST", base/"tmp", flash, hdd):
        folder.mkdir(parents=True)
    for name in ("AAPlugin.so", "AAPlugin.xml", "AAPlugin.manifest"):
        (flash/name).write_text("x")
    (hdd/"plugin.log").write_text("log")
    r = subprocess.run([bash], input=(mock+src).encode(), cwd=base, capture_output=True, timeout=60)
    log = (base/"fs/usb0/AAUNINSTALL.TXT").read_text()
    assert r.returncode == 0, (r.stderr, log)
    assert "HDD_WAIT" in log and "PLUGIN_REMOVED" in log and "HDD_REMOVED" in log, log
    assert "UNINSTALLED_REBOOTING" in log and "FAILED" not in log, log
    assert not flash.exists() and flash.parent.exists() and not (base/"mnt/hbdebug/aap").exists()
    assert (base/"fs/usb0/AALOGS/plugin.log").read_text() == "log"
print("PASS uninstaller: no rmdir, late HDD, logs, reboot")
