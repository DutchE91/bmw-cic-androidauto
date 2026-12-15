"""Verify AA geometry, reference limits, bounded allocation and decoded YUV against FFmpeg."""
import os
import re
import subprocess as sp
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
exe = Path(sys.argv[1]).resolve()
ffmpeg = os.environ.get("FFMPEG", "ffmpeg")
env = dict(os.environ, RAWNAL="1", AAVC_LARGE_ARENA="0")
env.pop("AAVC_SPLIT", None)
env.pop("AAVC_SLICES", None)

def headers(path, w, h, accept):
    nals = re.split(rb"\x00\x00(?:\x00)?\x01", path.read_bytes())
    s, p = [next(b for b in nals if b and b[0] & 31 == t) for t in (7, 8)]
    payload = f"{len(s)} {len(p)} " + (s+p).hex(" ")
    sp.run([limits,str(w),str(h),str(int(accept))],input=payload,text=True,check=True)

with tempfile.TemporaryDirectory() as work:
    limits = Path(work)/"limits.exe"
    sp.run(["gcc","-O2","-Wall","-Werror","-Isrc/libcicaa","-Isrc/aavc","-Isrc/aargb",
            "tools/aavc_host/aa_limits_test.c","-o",limits],cwd=root,check=True)
    for path in sys.argv[2:]:
        headers(Path(path), 800,480,True)
    for w,h,rows,slices,refs in [(800,480,480,1,1),(1280,720,480,1,1),
                                 (1280,720,480,2,1),(1280,720,480,4,1),(1280,720,480,1,2)]:
        src = Path(work)/"in.h264"
        yuv = src.with_suffix(".yuv")
        sp.run([ffmpeg,"-loglevel","error","-f","lavfi","-i",f"testsrc2=size={w}x{rows}:rate=30",
                "-vf",f"pad={w}:{h}:0:0","-frames:v","45","-c:v","libx264","-profile:v","baseline",
                "-level","3.1","-x264-params",f"ref={refs}:bframes=0:keyint=30:slices={slices}",
                "-y",src],check=True)
        headers(src,w,h,refs==1)
        if refs==2:
            continue
        if w==1280 and slices==1:
            fail=sp.run([exe,src],env=env,capture_output=True)
            assert fail.returncode==3 and b"arena exhausted" in fail.stderr
        runenv=dict(env,AAVC_SLICES=str(slices))
        if w==1280:
            runenv["AAVC_SPLIT"]="1"
        result=sp.check_output([exe,src,yuv],env=runenv,text=True)
        print(result.strip())
        assert "45 pictures" in result and "errors 0" in result and "bad 0" in result
        assert "decode entries 45 " in result, "unexpected extra trips through L2"
        peak=int(re.search(r"arena peak (\d+)",result)[1])
        cap=int(re.search(r"arena budget (\d+)",result)[1])
        ext,limit=map(int,re.search(r"external (\d+)/(\d+)",result).groups())
        assert peak+128 <= cap*.9 and ext+128 <= limit*.9
        expected=sp.check_output([ffmpeg,"-loglevel","error","-skip_loop_filter","all","-i",src,
                                  "-pix_fmt","yuv420p","-f","rawvideo","-"])
        assert len(expected)==45*w*h*3//2 and expected==yuv.read_bytes()
print("PASS: limits, Baseline, 1/2/4 slices, exact YUV")
