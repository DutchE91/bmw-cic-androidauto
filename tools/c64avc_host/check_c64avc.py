'''PC check of src/c64avc against FFmpeg: encode test clips with libx264 (CABAC High and CAVLC Baseline),
decode with c64avc (host build) and FFmpeg, compare the I420 output byte for byte.
usage: python tools/c64avc_host/check_c64avc.py [--hd] [--only cavlc|cabac] (FFMPEG env var: ffmpeg.exe)'''
import os, subprocess as sp, sys, tempfile, pathlib
ROOT = pathlib.Path(__file__).resolve().parents[2]
SRC = ROOT / 'src' / 'c64avc' / 'src'
ffmpeg = os.environ.get('FFMPEG', 'ffmpeg')
CASES = [
    # name, size, x264 params, extra ffmpeg args
    ('cabac-main-800x480', '800x480', ['-profile:v', 'main', '-bf', '0', '-refs', '1'], []),
    ('cavlc-base-800x480', '800x480', ['-profile:v', 'baseline', '-refs', '1'], []),
    ('cavlc-base-800x480-q40', '800x480', ['-profile:v', 'baseline', '-refs', '1', '-qp', '40'], []),
    ('cavlc-base-800x480-q12', '800x480', ['-profile:v', 'baseline', '-refs', '1', '-qp', '12'], []),
    ('cavlc-base-1280x480-4sl', '1280x480', ['-profile:v', 'baseline', '-refs', '1', '-slices', '4'], []),
    ('cavlc-base-800x480-ref2-p4x4', '800x480', ['-profile:v', 'baseline', '-x264-params', 'ref=2:partitions=all'], []),
    ('cavlc-base-800x480-ref4-p4x4', '800x480', ['-profile:v', 'baseline', '-x264-params', 'ref=4:partitions=all'], []),
    ('cavlc-base-800x480-intra', '800x480', ['-profile:v', 'baseline', '-g', '1'], []),
    ('cavlc-base-720x400-crop', '720x400', ['-profile:v', 'baseline', '-refs', '1'], []),
    ('cavlc-base-800x480-nodbk', '800x480', ['-profile:v', 'baseline', '-refs', '1', '-x264-params', 'no-deblock=1'], []),
]

def check_cut(tmp, srcs):
    '''The DSP's cut of a 1280x720 stream (UI in the top 480 lines, black below) while the UI scrolls: the 480
    lines shown must match FFmpeg's, also next to the cut. Returns the number of failed speeds.'''
    exe = tmp / 'c64avc_cut_host.exe'
    sp.run(['gcc', '-O2', '-std=gnu99', '-I', str(SRC), '-DC64AVC_TEST_720P', '-DC64AVC_CUT_BOTTOM', '-o', str(exe)]
           + srcs, check=True)
    src, out, fails = tmp / 'cut.264', tmp / 'cut.yuv', 0
    top, full, shown = 1280 * 480, 1280 * 720 * 3 // 2, 1280 * 480 * 3 // 2
    for speed in (-20, 6, 20):
        sp.run([ffmpeg, '-loglevel', 'error', '-y', '-f', 'lavfi', '-i', 'mandelbrot=size=1280x2800:rate=30:end_scale=0.3',
                '-vf', f"select='eq(n,0)',loop=-1:1,setpts=N/30/TB,crop=1280:720:0:'(ih-oh)/2+{speed}*(n-45)',"
                'drawbox=y=480:w=iw:h=240:color=black:t=fill', '-frames:v', '90', '-pix_fmt', 'yuv420p', '-c:v', 'libx264',
                '-profile:v', 'baseline', '-refs', '1', '-g', '300', '-sc_threshold', '0', '-qp', '26', str(src)], check=True)
        ref = sp.check_output([ffmpeg, '-loglevel', 'error', '-i', str(src), '-f', 'rawvideo', '-pix_fmt', 'yuv420p', '-'])
        r = sp.run([str(exe), str(src), str(out)], capture_output=True, text=True)
        got = out.read_bytes()
        n = len(ref) // full
        want = b''.join(ref[a:a + top] + ref[a + top * 3 // 2:a + top * 3 // 2 + top // 4]
                        + ref[a + top * 15 // 8:a + top * 15 // 8 + top // 4] for a in range(0, n * full, full))
        bad = sum(got[i * shown:(i + 1) * shown] != want[i * shown:(i + 1) * shown] for i in range(n))
        ok = r.returncode == 0 and len(got) == n * shown and not bad
        fails += not ok
        print(f"{'PASS' if ok else 'FAIL'} cut-scroll {speed} lines/frame: {bad}/{n} frames differ")
    return fails

def main():
    only = sys.argv[sys.argv.index('--only') + 1] if '--only' in sys.argv else ''
    tmp = pathlib.Path(tempfile.mkdtemp())
    exe = tmp / 'c64avc_dec_host.exe'
    srcs = [str(p) for p in sorted(SRC.glob('*.c'))] + [str(ROOT / 'tools/c64avc_host/c64avc_dec_host.c')]
    flags = []
    if '--hd' in sys.argv:
        flags.append('-DC64AVC_TEST_720P')
        CASES.append(('cavlc-hd-ref4', '1280x720', ['-profile:v', 'baseline', '-refs', '4'], []))
        CASES.append(('cavlc-hd-bars', '1280x720', ['-profile:v', 'baseline', '-refs', '4'], []))
        CASES.append(('cavlc-hd-panel', '1280x720', ['-profile:v', 'baseline', '-refs', '1'], []))
    sp.run(['gcc', '-O2', '-std=gnu99', '-I', str(SRC), '-o', str(exe)] + flags + srcs, check=True)
    fails = 0
    for name, size, x264, extra in CASES:
        if only and not name.startswith(only):
            continue
        src = tmp / (name + '.264')
        filters = 'blend=all_mode=average'
        if name == 'cavlc-hd-panel':
            filters += ',crop=1280:128:0:0,pad=1280:720:0:160:black'
        if name == 'cavlc-hd-bars':
            filters += ',drawbox=y=480:w=iw:h=240:color=black:t=fill'
        sp.run([ffmpeg, '-loglevel', 'error', '-y', '-f', 'lavfi', '-i', f'testsrc2=size={size}:rate=30',
                '-f', 'lavfi', '-i', f'mandelbrot=size={size}:rate=30', '-filter_complex', filters,
                '-frames:v', '60', '-pix_fmt', 'yuv420p', '-c:v', 'libx264'] + x264 + extra + [str(src)], check=True)
        ref = sp.check_output([ffmpeg, '-loglevel', 'error', '-i', str(src), '-f', 'rawvideo', '-pix_fmt', 'yuv420p', '-'])
        out = tmp / (name + '.yuv')
        r = sp.run([str(exe), str(src), str(out)], capture_output=True, text=True)
        got = out.read_bytes() if out.exists() else b''
        ok = r.returncode == 0 and got == ref
        if name == 'cavlc-hd-panel' and '(0 in viewport)' in r.stdout:
            raise AssertionError('No visible skip rows exercised')
        if not ok:
            fails += 1
            w, h = map(int, size.split('x')); fs = w * h * 3 // 2
            first = next((i for i in range(min(len(got), len(ref))) if got[i] != ref[i]), None)
            where = f'frame {first // fs}, offset {first % fs}' if first is not None else 'length'
            print(f'FAIL {name}: {r.stdout.strip()} {r.stderr.strip()[:300]} | {len(got)//fs}/{len(ref)//fs} frames, first diff {where}')
        else:
            print(f'PASS {name}: {r.stdout.strip()}')
    if '--hd' in sys.argv and not only:
        fails += check_cut(tmp, srcs)
    sys.exit(1 if fails else 0)

main()
