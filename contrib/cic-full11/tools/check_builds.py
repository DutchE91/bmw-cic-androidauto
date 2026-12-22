"""Row-by-row check: cic_builds.h and the copied headers equal CarPlay's; every HmiMain profile has its rows. py -3 -I check_builds.py <full10_src> <up/cpl>"""
import re, sys
from pathlib import Path
p, u = Path(sys.argv[1]) / 'src/plugin', Path(sys.argv[2]) / 'src/plugin'
rd = lambda f: f.read_text(encoding='utf-8').replace('\r\n', '\n')
ours, cp, prof = rd(p / 'cic_builds.h'), rd(u / 'cpl_hmi.cpp'), rd(p / 'iba_profiles.h')
fails = 0
def ck(ok, m):
    global fails; fails += not ok; print('PASS' if ok else 'FAIL', m)
def rows(t, n):
    b = t[t.index(n + '[]'):]; b = re.sub(r'/\*.*?\*/', '', b[:b.index('\n};')], flags=re.S)
    return {m[1]: [int(x.strip().rstrip('UL'), 0) for x in m[2].replace('\n', ' ').split(',') if x.strip()] for m in re.finditer(r'\{\s*"([^"]+)",\s*([^}]*)\}', b)}
names = [m for m in re.findall(r'\n\s*\{"([^"]+)",', prof[prof.index('kIbaProfiles[]'):])]
alias = {'B1009-500-1019C (E90 C13)': 'B1009-500-1019C (US E9x, Build 91)', 'B1107-501-1123Q (F10 Rev 71363)': 'B1107-501-1123Q (Build 41)'}
print(len(names), 'profiles')
T = {}
for t in ('kCamBuilds', 'kTuiVideoBuilds', 'kGpsRawBuilds'):
    a, b = rows(ours, t), rows(cp, t); T[t] = a
    ck(a == b and a, f'{t}: {len(a)} rows equal to CarPlay')
    ck(set(a) <= set(names), f'{t}: every row name is one of our profiles {sorted(set(a) - set(names))}')
    print('   profiles without a row:', [n for n in names if alias.get(n, n) not in a])
for f in ('ptt_scan.h', 'mfl_roller.h'): ck((p / f).read_bytes() == (u / f).read_bytes(), f + ' identical')
for f in ('AAPlugin.cpp',):
    s = rd(p / f); ck('xlat == kXlatC13) return "B1009-500-1019C (US E9x, Build 91)"' in s and 'xlat == kXlatF10Q) return "B1107-501-1123Q (Build 41)"' in s, 'name aliases present')
print('RESULT:', 'OK' if not fails else f'{fails} FAIL')
