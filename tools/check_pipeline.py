"""Compile the production pure-C paths in isolation. No hardware and no firmware writes."""
from pathlib import Path
import subprocess as sp
import tempfile
import sys

root = Path(__file__).resolve().parents[1]
def section(file, start, end):
    s = (root / "src" / file).read_text()
    i = s.index(start)
    return s[i:s.index(end,i)]

code = """
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <assert.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include "aa_ring.h"
static struct { int ready; unsigned session; } cm;
static int dec_ok; static uint32_t dec_n;
static int cpr_decoded(uint32_t *p) { if (!dec_ok) return -1; *p=dec_n; return 0; }
"""
code += section("cicaalive/carmine.inc","static struct { uint32_t session, base_pics","static void *cm_thread")
code += section("cicaalive/live.inc","static uint32_t ring_newest_idr","static uint32_t g_rec_taken")
code += """
#define lg(...) ((void)0)
static int data(const unsigned char *,uint32_t);
"""
code += section("cicaalive/cicaalive.c","#define VBUF_RING","static int send_header")
code += """
static int data(const unsigned char *p,uint32_t n)
{
    if (p == g_filler) {
        assert(n <= sizeof g_filler && n >= 6 && p[4]==12 && p[n-1]==128);
        assert((((unsigned)p[2]<<8)|p[3])+4==n);
    } else assert((g_vpos & (VBUF_RING-1))+n <= VBUF_RING);
    return 0;
}
"""
code += """
int main(void)
{
    setbuf(stdout,NULL);
#ifdef _WIN32
    _set_fmode(_O_BINARY);
#endif
    uint32_t skip;
    unsigned char b[128]={0};
    ring_rec rec={REC_FRAME,4,0,0,1};
    (void)fc_first;
    cm.ready=1; cm.session=7;
    assert(cm_inflight(0)==-1);            /* no mailbox */
    dec_ok=1; dec_n=150;
    assert(cm_inflight(3)==0);             /* base */
    assert(cm_inflight(5)==2);             /* 2 sent, none decoded */
    dec_n++; assert(cm_inflight(5)==1);
    dec_n+=5; assert(cm_inflight(5)==0);   /* more decoded than sent: rebased */
    cm.session=8; assert(cm_inflight(9)==0);
    memcpy(b+84,&rec,sizeof rec); rec.idr=1;
    memcpy(b,&rec,sizeof rec); memcpy(b+28,&rec,sizeof rec);
    assert(ring_newest_idr(b,128,84,56,&skip)==28 && skip==2);
    for (unsigned rem=1;rem<=262144;rem+=401) {
        g_vpos=VBUF_RING-rem;
        assert(video_data(b,262144)==0);
        assert(g_vpos>=VBUF_RING);
    }
    for (unsigned i=0;i<2048;++i)
        assert(video_data(b,1+(i*7927u)%262144)==0);
    puts("PASS: flow control (c64avc count), wrap, IDR jump, HD ring boundaries");
    return 0;
}
"""
with tempfile.TemporaryDirectory() as work:
    src=Path(work)/"test.c"
    src.write_text(code)
    exe=src.with_suffix(".exe")
    sp.run(["gcc","-O2","-Isrc/libcicaa",src,"-o",exe],cwd=root,check=True)
    sp.run([exe],check=True)
