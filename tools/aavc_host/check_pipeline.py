"""Compile the production pure-C paths in isolation. No hardware and no firmware writes."""
from pathlib import Path
import subprocess as sp
import tempfile
import sys

root = Path(__file__).resolve().parents[2]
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
static struct { int ready,avc; unsigned session; struct {void *vaddr;} si[4]; } cm;
static struct {int on;} cpr;
static int cpr_decoded(uint32_t *p) {(void)p;return -1;}
static unsigned slices;
static void aavc_begin_au(uint32_t n) { slices=n; }
"""
code += section("cicaalive/carmine.inc","static struct { uint32_t session, base_pics","static void *cm_thread")
code += section("cicaalive/carmine.inc","static const uint8_t cm_uuid","static struct {")
code += section("cicaalive/carmine.inc","static uint32_t cm_sei_nal","/* \"AAP1")
code += section("cicaalive/live.inc","static uint32_t ring_newest_idr","static uint32_t g_rec_taken")
code += section("aargb/aargb.c","static const uint8_t kUuid","static void l2_wbinv")
code += section("aargb/aargb.c","static int hexval","static int parse_cfg")
code += section("aargb/aargb.c","static uint32_t au_stamp","static void scan_sei")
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
code += section("dspload/dspload.c","struct Word {","static int dsp_reboot")
code += section("dspload/dspload.c","static long read_full","static long write_full")
code += section("dspload/dspload.c","static unsigned be32","static int patch(")
code += """
int main(int argc, char **argv)
{
    setbuf(stdout,NULL);
#ifdef _WIN32
    _set_fmode(_O_BINARY);
#endif
    uint32_t st[48]={0},skip;
    unsigned char b[128]={0};
    ring_rec rec={REC_FRAME,4,0,0,1};
    cm.avc=cm.ready=1; cm.si[3].vaddr=st; cm.session=7;
    assert(cm_inflight(0)==-1);
    st[0]=0x53524141; st[1]=4; st[4]=7; st[20]=2;
    st[31]=300; st[23]=150; st[45]=1;
    assert(cm_inflight(3)==2);
    st[31]+=15; assert(cm_inflight(3)==2);
    st[23]++; assert(cm_inflight(3)==1);
    st[4]=8; assert(cm_inflight(3)==-1);
    cm.session=8; fc_first=0xffffffffu; st[45]=1;
    assert(cm_inflight(1)==1);
    memcpy(b+84,&rec,sizeof rec); rec.idr=1;
    memcpy(b,&rec,sizeof rec); memcpy(b+28,&rec,sizeof rec);
    assert(ring_newest_idr(b,128,84,56,&skip)==28 && skip==2);
    assert(cm_sei_nal(b,"AAU100000004f1234567",20)==44);
    assert(au_marker(b+4,40) && slices==4 && au_stamp==0xf1234567u);
    assert(!au_marker(b+4,39));
    b[8]^=1; assert(!au_marker(b+4,40));
    for (unsigned rem=1;rem<=262144;rem+=401) {
        g_vpos=VBUF_RING-rem;
        assert(video_data(b,262144)==0);
        assert(g_vpos>=VBUF_RING);
    }
    for (unsigned i=0;i<2048;++i)
        assert(video_data(b,1+(i*7927u)%262144)==0);
    if(argc>2) {
        FILE *f=fopen(argv[1],"rb");
        long orig=kImage[0].size,n=orig;
        unsigned char *ref=malloc(n),*img=malloc(n);
        assert(f && fread(ref,1,n,f)==(size_t)n && fgetc(f)==EOF);
        fclose(f); memcpy(img,ref,n);
        img=add_aargb(img,&n,0,argv[2]);
        assert(img && n>orig);
        assert(strip_aargb(img,&n)==0 && n==orig && !memcmp(ref,img,n));
        free(img); free(ref);
    }
    puts("PASS: picture credits, wrap, IDR jump, slice marker, HD ring boundaries, optional C1A round trip");
    return 0;
}
"""
with tempfile.TemporaryDirectory() as work:
    src=Path(work)/"test.c"
    src.write_text(code)
    exe=src.with_suffix(".exe")
    sp.run(["gcc","-O2","-Isrc/libcicaa",src,"-o",exe],cwd=root,check=True)
    sp.run([exe,*sys.argv[1:]],check=True)
