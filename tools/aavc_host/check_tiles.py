'''Replay the firmware presentation loop against simulated PCI and a full ARGB reference.'''
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PRE = r'''
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <string.h>
#include "aavc_dsp.h"
#include "aargb_conv.h"
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#endif
#define DLOG(...) ((void)0)
static uint32_t PCIIS, au_stamp, busy, runs, bytes;
#define PCIMC (busy ? busy-- : 0u)
static uint32_t scratch[2][AAVC_PP_BUF/4], hashes[AAVC_TILE_WORDS];
uint32_t *aavc_tile_cache(void) { return hashes; }
uint8_t *aavc_pp_buf(uint32_t k) { assert(k<2); return (uint8_t *)scratch[k]; }
uint32_t aavc_ticks(void) { return 0; }
static void l2_wbinv(void *p, uint32_t n) { assert(n <= AAVC_PP_BUF); }
static uint8_t vram[3][(1280*4+64)*480], image[1280*720*3/2];
static void transfer(unsigned k, unsigned off, unsigned dst, unsigned n);
'''
POST = r'''
static void transfer(unsigned k, unsigned off, unsigned dst, unsigned n)
{
    unsigned addr = dst - cfg.buf_bus[pp.bi];
    assert(!busy && n && n <= SEG && off+n <= AAVC_PP_BUF);
    assert(addr < sizeof vram[0] && addr+n <= cfg.dst_pitch * cfg.h);
    memcpy(vram[pp.bi]+addr, aavc_pp_buf(k)+off, n);
    runs++; bytes+=n; busy=2;
}
static unsigned w, h;
static void frame(int fail)
{
    unsigned seq=st[S_SEQ], i, row[1280];
    uint8_t *uv=image+w*h;
    bytes=runs=0;
    pp_start(image,uv,uv+1,w,w,3,w,h);
    for(i=0; i<(fail ? 1 : 29); i++) pp_yield();
    if(fail) pp.err=1;
    pp_pump(1);
    assert(!pp.active && st[S_SEQ]==seq+!fail);
    if(fail) { busy=0; return; }
    for(i=0;i<480;i++) {
        unsigned j;
        uint8_t *out=vram[pp.bi]+i*cfg.dst_pitch;
        conv_row_argb(row,image+i*w,uv+(i/2)*w,uv+(i/2)*w+1,2,w);
        assert(!memcmp(row,out,w*4));
        for(j=w*4;j<cfg.dst_pitch;j++) assert(out[j]==0);
    }
}
int main(int argc, char **argv)
{
    unsigned i, frames=0, peak=0;
    unsigned long long total=0, kicks=0;
    cfg.w=w=argc>1 ? atoi(argv[1]) : 1280;
    h=argc>2 ? atoi(argv[2]) : 720;
    assert(w>=64 && w<=1280 && !(w%2) && (h==480 || (w==1280 && h==720)));
    cfg.flags=F_ARGB; cfg.h=480; cfg.dst_pitch=w*4;
    cfg.nbuf=2; buf_index=1;
    for(i=0;i<3;i++) cfg.buf_bus[i]=(i+1)*0x400000;
    if(argc==1) {
        cfg.nbuf=1; memset(image,128,sizeof image);
        frame(0); assert(bytes==w*480*4);
        for(i=1;i<64;i++){ frame(0); assert(!bytes); }
        frame(0); assert(bytes==w*480*4);
        image[500*w]=42; frame(0); assert(!bytes);
        image[w*h+300]=38; frame(0); assert(bytes==32*8*4 && runs==8);
        image[0]=51; image[w-1]=42; frame(0); assert(bytes==2*32*8*4 && runs==16);
        image[0]++; frame(1); frame(0); assert(bytes==w*480*4);
        cfg.session++; frame(0); assert(bytes==w*480*4);
        memset(image,60,sizeof image); frame(0); assert(bytes==w*480*4 && runs==60);
        memset(vram,0,sizeof vram); cfg.dst_pitch+=64; cfg.nbuf=3;
        for(i=0;i<3;i++){ frame(0); assert(bytes==w*480*4 && runs==480); }
        for(i=0;i<120;i++){ image[(i*7919)%(480*w)]++; frame(0); }
        puts("PASS refresh, crop, chroma, split, abort, session, full motion, padded triple buffer");
        return 0;
    }
#ifdef _WIN32
    _setmode(_fileno(stdin),_O_BINARY);
#endif
    while(fread(image,w*h*3/2,1,stdin)==1) {
        frame(0); total+=bytes; kicks+=runs; frames++;
        if(runs>peak) peak=runs;
    }
    assert(frames && !ferror(stdin));
    printf("%u frames, %llu bytes (%.2f%%), %llu PCI commands (%.1f avg, %u peak), pixels OK\n",
        frames,total,100.0*total/frames/(w*480*4),kicks,(double)kicks/frames,peak);
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=ROOT/'src/aargb/aargb.c')
    parser.add_argument('--clip', type=Path)
    parser.add_argument('--width', type=int, default=800)
    parser.add_argument('--height', type=int, default=480)
    args = parser.parse_args()
    src = args.source.read_text()
    start = src.index('/* strips already') if '/* strips already' in src else src.index('/* The history is speculative')
    code = (src[src.index('#define MAXW'):src.index('/* BMW A/V clock')] +
            src[start:src.index('/* an IDR slice')] +
            src[src.index('static void pp_start'):src.index('/* the BMW decoder path')])
    kick = 'DSPMA = src; PCIMA = dst; PCIMC = (n << 16) | 1u;'
    assert code.count(kick) == 1
    with tempfile.TemporaryDirectory() as tmp:
        c, exe = Path(tmp)/'test.c', Path(tmp)/'test.exe'
        c.write_text(PRE + code.replace(kick, 'transfer(k,off,dst,n);') + POST)
        subprocess.run(['gcc', '-O3', '-Wno-pointer-to-int-cast', '-Isrc/aargb', '-Isrc/aavc',
                        '-Isrc/aavc/c64x', 'src/aargb/aargb_conv.c', c, '-o', exe], cwd=ROOT, check=True)
        if not args.clip:
            subprocess.run([exe], check=True)
            return
        with subprocess.Popen([os.getenv('FFMPEG', 'ffmpeg'), '-v', 'error', '-skip_loop_filter', 'all',
                               '-i', args.clip, '-pix_fmt', 'nv12', '-vsync', '0', '-f', 'rawvideo', '-'],
                              stdout=subprocess.PIPE) as proc:
            try:
                subprocess.run([exe, str(args.width), str(args.height)], stdin=proc.stdout, check=True)
            finally:
                proc.stdout.close()
            if proc.wait():
                raise RuntimeError('ffmpeg failed')


if __name__ == '__main__':
    main()
