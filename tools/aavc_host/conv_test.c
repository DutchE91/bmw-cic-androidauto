/* conv_test: aargb_conv.c (C64x intrinsics emulated) against plain C: UYVY rows byte-exact,
 * strip_hash sensitive to any changed sample of its strip.
 * Build/run: python tools/aavc_host/build_host.py --test */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "aargb_conv.h"

static uint8_t Y[800 * 64], U[400 * 64], V[400 * 64];

static unsigned clip(int x) { return x < 0 ? 0u : x > 255 ? 255u : (unsigned)x; }
int main(void)
{
    uint32_t d0[1280], d1[1280];
    int it, fails = 0, n = 0;
    srand(3);
    for (it = 0; it < 20000; it++) {
        uint32_t w = 2 + 2 * (rand() % 399), x, i, x0 = 2 * (rand() % 8);
        const uint8_t *yl, *ul, *vl;
        for (i = 0; i < sizeof Y; i++) Y[i] = (uint8_t)rand();
        for (i = 0; i < sizeof U; i++) { U[i] = (uint8_t)rand(); V[i] = (uint8_t)rand(); }
        if (w + x0 > 800) w = 800 - x0;
        {
            unsigned step = 1u + (it & 1), len = it % 4 ? w : 1280;
            const uint8_t *u = U + x0, *v = step == 1 ? V + x0 : u + 1;
            for (x = 0; x < len; ++x) {
                int cb = u[(x/2)*step] - 128, cr = v[(x/2)*step] - 128;
                int c = 298 * (Y[x0+x] - 16) + 128;
                d0[x] = 0xff000000u | clip((c + 459*cr)>>8)<<16 |
                    clip((c - 55*cb - 136*cr)>>8)<<8 | clip((c + 541*cb)>>8);
            }
            conv_row_argb(d1, Y+x0, u, v, step, len);
            if (memcmp(d0,d1,len*4) && fails++ < 10) printf("FAIL ARGB %u step %u\n",len,step);
            n++;
        }
        yl = Y + x0; ul = U + x0 / 2; vl = V + x0 / 2;
        for (x = 0; x < w; x += 2)
            d0[x / 2] = (uint32_t)ul[x >> 1] | (uint32_t)yl[x] << 8 | (uint32_t)vl[x >> 1] << 16 | (uint32_t)yl[x + 1] << 24;
        conv_row(d1, yl, ul, vl, w);
        if (memcmp(d0, d1, w * 2) && fails++ < 10) printf("FAIL conv w %u x0 %u\n", w, x0);
        n++;
        for (x = 0; x < w; x += 2)          /* semi-planar: Cb,Cr interleaved row (U buffer) */
            d0[x / 2] = (uint32_t)U[x0 + x] | (uint32_t)yl[x] << 8 | (uint32_t)U[x0 + x + 1] << 16 | (uint32_t)yl[x + 1] << 24;
        conv_row_sp(d1, yl, U + x0, w);
        if (memcmp(d0, d1, w * 2) && fails++ < 10) printf("FAIL conv_sp w %u x0 %u\n", w, x0);
        n++;
        if (it < 3000) {   /* hash: equal input -> equal hash; one changed sample -> different */
            uint32_t fmt = 1 + rand() % 3, rows = 1 + rand() % 8, y0 = 2 * (rand() % 10), h0, h1, h2;
            uint32_t pl = rand() % 3, row = rand() % rows, col = rand() % (pl ? w / 2 : w);
            uint32_t cy = fmt != 2 ? (y0 + row) / 2 : y0 + row;
            uint8_t *p;
            h0 = strip_hash(Y, U, V, 800, 400, fmt, x0, y0, rows, w);
            h1 = strip_hash(Y, U, V, 800, 400, fmt, x0, y0, rows, w);
            if (fmt == 3) { pl = pl ? 1 : 0; col = rand() % w; }
            p = pl == 0 ? Y + (y0 + row) * 800 + x0 + col
              : fmt == 3 ? U + cy * 400 + x0 + col : (pl == 1 ? U : V) + cy * 400 + x0 / 2 + col;
            *p ^= 1 + rand() % 255;
            h2 = strip_hash(Y, U, V, 800, 400, fmt, x0, y0, rows, w);
            if ((h0 != h1 || h0 == h2) && fails++ < 10) printf("FAIL hash fmt %u pl %u\n", fmt, pl);
            n++;
            /* two equal changes 256 bytes apart in one luma row must not cancel */
            if (w >= 300) {
                uint8_t *q = Y + y0 * 800 + x0 + (rand() % (w - 256));
                h0 = strip_hash(Y, U, V, 800, 400, fmt, x0, y0, rows, w);
                q[0] ^= 0x5a; q[256] ^= 0x5a;
                h1 = strip_hash(Y, U, V, 800, 400, fmt, x0, y0, rows, w);
                if (h0 == h1 && fails++ < 10) printf("FAIL hash pair\n");
                n++;
            }
        }
    }
    /* A 720p source with an active 1280x480 ROI. Check that the actual
       cache key (including its valid bit) sees edits in every hash lane. */
    {
        static uint8_t hd[1280*12];
        unsigned x;
        uint32_t key = strip_hash(hd, hd+1280*8, 0, 1280,1280,3,0,0,8,1280) | 1u;
        for (x=0; x<sizeof hd; ++x) {
            hd[x] ^= 0x80;
            if ((strip_hash(hd, hd+1280*8, 0, 1280,1280,3,0,0,8,1280) | 1u)==key) fails++;
            hd[x] ^= 0x80; ++n;
        }
    }
    printf("%d cases, %d failures\n", n, fails);
    return fails != 0;
}
