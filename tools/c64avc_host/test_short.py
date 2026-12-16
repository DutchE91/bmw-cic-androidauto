"""Compare the CAVLC short codes with the full decoder at all reservoir offsets."""
from pathlib import Path
import subprocess
import tempfile

src = Path(__file__).resolve().parents[2] / "src/c64avc/src"
test = r"""
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "c64avc_cabac.c"
int main(void) {
    unsigned char data[80]={0};
    unsigned hits=0, checks=0;
    int nc, bits, prefix, start;
    for(nc=0;nc<=16;++nc) for(bits=0;bits<=32;++bits)
    for(prefix=0;prefix<256;++prefix) for(start=0;start<=1;++start) {
        c64avc_cabac_t a={0}, b;
        int16_t x[16],y[16];
        int n,ref;
        memset(x,0x55,sizeof x); memcpy(y,x,sizeof x);
        a.ptr=data+4; a.end=data+sizeof data;
        a.bits_left=bits; a.low=((uint32_t)prefix<<24);
        if(bits<8) a.low&=bits ? ~0u<<(32-bits) : 0;
        b=a;
        n=cv_short_block(&a,nc,start,x);
        ++checks;
        if(n<0) {
            assert(a.low==b.low && a.bits_left==b.bits_left && a.ptr==b.ptr && !memcmp(x,y,sizeof x));
            continue;
        }
        ++hits;
        ref=cv_block_c(&b,nc,16-start,start,c64avc_zigzag_4x4,y,16);
        assert(ref==n && !memcmp(x,y,sizeof x));
        assert((a.ptr-b.ptr)*8==a.bits_left-b.bits_left);
        assert(cv_peek(&a,16)==cv_peek(&b,16));
    }
    assert(hits>0);
    printf("PASS %u checks, %u direct decodes\n", checks,hits);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "short.exe"
    sources = [str(f) for f in src.glob("*.c") if f.name != "c64avc_cabac.c"]
    subprocess.run(["gcc", "-std=gnu99", "-O2", "-I", str(src), "-o", exe, *sources, "-x", "c", "-"],
                   input=test.encode(), check=True)
    subprocess.run([exe], check=True)
