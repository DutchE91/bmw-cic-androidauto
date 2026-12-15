"""Summarise the AA logs locally. Only actual Layer Manager flips count as presentations."""
from pathlib import Path
from statistics import median
import argparse
import re

parser = argparse.ArgumentParser()
parser.add_argument("logs", type=Path)
args = parser.parse_args()
keys, windows, alarms = [], [], {}
prev = None
for name in ("cicaa.log", "cicaalive.log", "plugin.log"):
    path = args.logs/name
    if not path.is_file():
        continue
    for line in path.read_text(errors="replace").splitlines():
        if "queue_to_send_us=" in line:
            m = re.search(r"queue_to_send_us=(\d+)", line)
            if m:
                keys.append(int(m[1]))
        for event in ("CRASH", "TIMEOUT", "LAG picture", "FLOWCTL ", "SD next connection",
                      "SD on reconnect", "Memory Allocation failed"):
            if event in line:
                alarms[event] = alarms.get(event,0)+1
        if "CARMINE session " in line:
            prev = None
        match = re.search(r"(\d+\.\d+) LR perf (.*)",line)
        if not match:
            continue
        t = float(match[1])
        d = {k:int(v) for k,v in re.findall(r"(\w+)=(\d+)",match[2])}
        if prev and t > prev[0] and d["presented"] >= prev[1]:
            windows.append((t,(d["presented"]-prev[1])/(t-prev[0]),d))
        prev = t,d["presented"]

if keys:
    keys.sort()
    print(f"iDrive n={len(keys)} p95={keys[(95*len(keys)-1)//100]/1000:.2f} ms max={keys[-1]/1000:.2f} ms")
else:
    print("Sin medidas de entrada")
if windows:
    print("s    fps    p95_ms   muestras  fallos_presentacion  errores_avc  errores_pci")
    for t,f,d in windows:
        p = d["receive_to_flip_p95_bin_ms"]
        value = ">=250" if p >= 255 else f"<{p}" if p else "-"
        print(f'{t:6.1f} {f:5.1f} {value:>6} {d["samples"]:8} {d["misses"]:12} {d["err"]:14} {d["pci"]:12}')
    print(f"Mediana de FPS presentados por ventana (incluye imagen fija) {median(f for _,f,_ in windows):.1f}")
else:
    print("Sin ventanas comparables de presentación")
print("Eventos", alarms)
