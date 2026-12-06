"""Map sampler.c output (samples.txt) to functions with nm and print the top ones.

    python tools/aavc_host/profile.py <exe> [samples.txt] [top]
"""
import bisect, collections, subprocess, sys

exe = sys.argv[1]
path = sys.argv[2] if len(sys.argv) > 2 else 'samples.txt'
top = int(sys.argv[3]) if len(sys.argv) > 3 else 40
lines = open(path).read().split()
base = int(lines[1], 16)
pcs = [int(x, 16) for x in lines[2:]]
syms = []
for ln in subprocess.run(['nm', '-C', exe], capture_output=True, text=True).stdout.splitlines():
    p = ln.split(None, 2)
    if len(p) == 3 and p[1] in 'tT':
        syms.append((int(p[0], 16), p[2]))
syms.sort()
addrs = [a for a, _ in syms]
# nm gives addresses at the image base the linker chose; the exe may be relocated (ASLR)
pref = 0x140000000
cnt = collections.Counter()
for pc in pcs:
    a = pc - base + pref
    i = bisect.bisect_right(addrs, a) - 1
    cnt[syms[i][1] if i >= 0 else '?'] += 1
n = len(pcs) or 1
print(f'{len(pcs)} samples')
for name, c in cnt.most_common(top):
    print(f'{100.0 * c / n:6.2f}%  {c:7d}  {name}')
