"""Copy of the libavc source tree with patches/libavc-*.patch applied (the source tree itself
is never modified). Used by tools/build.py (DSP) and tools/aavc_host/build_host.py (PC)."""
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def apply_patch(text, patch, name):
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
            raise SystemExit(f'{name} does not apply: wrong libavc version? (need e67b0aa)')
        text = text.replace(o, n)
    return text


def patched_libavc(src, dst):
    src, dst = Path(src), Path(dst)
    if dst.exists():
        shutil.rmtree(dst)
    for d in ('common', 'decoder'):
        shutil.copytree(src / d, dst / d)
    for pf in sorted((ROOT / 'patches').glob('libavc-*.patch')):
        patch = pf.read_text()
        files = [l.split()[1][2:] for l in patch.splitlines() if l.startswith('--- a/')]
        for rel in files:   # one file per patch
            f = dst / rel
            f.write_text(apply_patch(f.read_text(encoding='latin-1').replace('\r\n', '\n'), patch, pf.name),
                         encoding='latin-1', newline='\n')
    return dst


def find_libavc():
    """LIBAVC_DIR, else 04_analysis/dm642_research/libavc in a parent folder of the repo."""
    import os
    if os.environ.get('LIBAVC_DIR'):
        return Path(os.environ['LIBAVC_DIR'])
    for d in ROOT.parents:
        if (d / '04_analysis/dm642_research/libavc/decoder').is_dir():
            return d / '04_analysis/dm642_research/libavc'
    return None
