"""Exercise Main/CABAC memory limits with the C64x host build and FFmpeg."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

exe = Path(sys.argv[1] if len(sys.argv) > 1 else 'out/aavc_dsp_host.exe').resolve()
ffmpeg = os.environ.get('FFMPEG', 'ffmpeg')
env = dict(os.environ, RAWNAL='1', AAVC_LARGE_ARENA='0')

with tempfile.TemporaryDirectory() as work:
    for refs in (1, 2):
        stream = Path(work) / f'{refs}.h264'
        out = stream.with_suffix('.yuv')
        subprocess.run([ffmpeg, '-loglevel', 'error', '-f', 'lavfi', '-i',
                        'testsrc2=size=800x480:rate=25', '-frames:v', '25',
                        '-c:v', 'libx264', '-profile:v', 'main', '-x264-params',
                        f'cabac=1:bframes=0:ref={refs}', str(stream)], check=True)
        if b'\x00\x00\x01\x67\x4d' not in stream.read_bytes():
            raise SystemExit('Expected Main SPS')
        cmd = [exe, stream, out]
        result = subprocess.run(cmd, env=env)
        if refs == 2 and result.returncode == 3:
            print('Two references exceed host budget. Checking pixels with enlarged arena.')
            subprocess.run(cmd, env=dict(env, AAVC_LARGE_ARENA='1'), check=True)
        else:
            result.check_returncode()
        reference = subprocess.check_output([ffmpeg, '-loglevel', 'error',
            '-skip_loop_filter', 'all', '-i', str(stream), '-pix_fmt', 'yuv420p',
            '-f', 'rawvideo', '-'])
        if len(reference) != 25 * 800 * 480 * 3 // 2 or out.read_bytes() != reference:
            raise SystemExit(f'Pixel mismatch with {refs} reference(s)')
        print(f'{refs} reference(s): 25 pictures match FFmpeg')
