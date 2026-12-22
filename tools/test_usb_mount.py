"""Installer and uninstaller find the stick wherever the CIC mounts it (PR 165: /mnt/umass<id>t<part>)."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
shell = Path("C:/Program Files/Git/bin/bash.exe")
bash = str(shell) if shell.exists() else "bash"
cases = (  # folders on the unit, folder with the payload, expected
    (("fs/usb0",), "fs/usb0"),
    (("fs/usb0", "fs/usb1"), "fs/usb1"),
    (("mnt/umass0",), "mnt/umass0"),
    (("mnt/umass0t11",), "mnt/umass0t11"),
    (("mnt/umass00100t12",), "mnt/umass00100t12"),
    (("mnt/umass0t11", "mnt/umass1t12"), "mnt/umass1t12"),
    (("fs",), None),                       # no stick: the default stays
)
for name, mark in (("copie_scr", "AAP"), ("uninstall_scr", "AAPUNINST")):
    src = (root/f"installer/{name}.plain.sh").read_text(encoding="utf-8")
    start = src.index("USB=/fs/usb0\n")
    part = src[start:src.index("\ndone\n", start) + 6]
    for path in ("mnt", "fs"):
        part = part.replace(f" /{path}/", f" ./{path}/").replace(f"=/{path}/", f"=./{path}/")
    for folders, stick in cases:
        with tempfile.TemporaryDirectory() as tmp:
            for folder in folders:
                (Path(tmp)/folder).mkdir(parents=True)
            if stick:
                (Path(tmp)/stick/mark).mkdir()
            r = subprocess.run([bash], input=(part + 'echo "$USB"\n').encode(), cwd=tmp, capture_output=True, timeout=30)
            got = r.stdout.decode().strip()
            assert got == "./" + (stick or "fs/usb0"), (name, folders, stick, got, r.stderr)
print("PASS stick search: installer and uninstaller")
