"""Copy CarPlay's per-build tables (camera guard, TUI video, GPS raw) verbatim into cic_builds.h."""
import re, sys
from pathlib import Path
s = Path(sys.argv[1]).read_text(encoding='utf-8').replace('\r\n', '\n')
def cut(a, b): i = s.index(a); return s[i:s.index(b, i) + len(b)]
out = ['''#ifndef CIC_BUILDS_H
#define CIC_BUILDS_H
/* Per-build addresses of HmiMain for the camera guard, the TUI video guard and the GPS hooks. Copied unchanged by
 * tools/gen_cic_builds.py from cpl/src/plugin/cpl_hmi.cpp of github.com/wdijahah/bmw-cic-mmi (commit 0c9c3b1).
 * Rows are keyed on CarPlay's profile names; build_row_name() (cic_extras.h) maps ours. Every row is checked
 * against the running HmiMain (vtable symbol, slot, code words) before use. */''',
 cut('struct CamBuild {', '};'), cut('static CamBuild kCamBuilds[] = {', '\n};').replace('static CamBuild', 'static const CamBuild'),
 cut('struct TuiVideoBuild {', '};'), cut('static const TuiVideoBuild kTuiVideoBuilds[] = {', '\n};'),
 cut('struct GpsRawBuild {', '\n};'), cut('static GpsRawBuild kGpsRawBuilds[] = {', '\n};').replace('static GpsRawBuild', 'static const GpsRawBuild'), '#endif', '']
Path(sys.argv[2]).write_text('\n'.join(out), encoding='utf-8', newline='\n')
