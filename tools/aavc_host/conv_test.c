/* conv_test: aargb_conv.c (C64x intrinsics emulated) against plain C: UYVY rows byte-exact,
 * strip_hash sensitive to any changed sample of its strip.
 * Build/run: python tools/aavc_host/build_host.py --test */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "aargb_conv.h"

static uint8_t Y[800 * 64], U[400 * 64], V[400 * 64];

int main(void)
{
    uint32_t d0[640], d1[640];
    int it, fails = 0, n = 0;
    srand(3);
    for (it = 0; it < 20000; it++) {
        uint32_t w = 2 + 2 * (rand() % 399), x, i, x0 = 2 * (rand() % 8);
        const uint8_t *yl, *ul, *vl;
        for (i = 0; i < sizeof Y; i++) Y[i] = (uint8_t)rand();
        for (i = 0; i < sizeof U; i++) { U[i] = (uint8_t)rand(); V[i] = (uint8_t)rand(); }
        if (w + x0 > 800) w = 800 - x0;
        yl = Y + x0; ul = U + x0 / 2; vl = V + x0 / 2;
        for (x = 0; x < w; x += 2)
            d0[x / 2] = (uint32_t)ul[x >> 1] | (uint32_t)yl[x] << 8 | (uint32_t)vl[x >> 1] << 16 | (uint32_t)yl[x + 1] << 24;
        conv_row(d1, yl, ul, vl, w);
        if (memcmp(d0, d1, w * 2) && fails++ < 10) printf("FAIL conv w %u x0 %u\n", w, x0);
        n++;
        if (it < 3000) {   /* hash: equal input -> equal hash; one changed sample -> different */
            uint32_t fmt = 1 + rand() % 2, rows = 1 + rand() % 8, y0 = 2 * (rand() % 10), h0, h1, h2;
            uint32_t pl = rand() % 3, row = rand() % rows, col = rand() % (pl ? w / 2 : w);
            uint32_t cy = fmt == 1 ? (y0 + row) / 2 : y0 + row;
            uint8_t *p;
            h0 = strip_hash(Y, U, V, 800, fmt, x0, y0, rows, w);
            h1 = strip_hash(Y, U, V, 800, fmt, x0, y0, rows, w);
            p = pl == 0 ? Y + (y0 + row) * 800 + x0 + col : (pl == 1 ? U : V) + cy * 400 + x0 / 2 + col;
            *p ^= 1 + rand() % 255;
            h2 = strip_hash(Y, U, V, 800, fmt, x0, y0, rows, w);
            if ((h0 != h1 || h0 == h2) && fails++ < 10) printf("FAIL hash fmt %u pl %u\n", fmt, pl);
            n++;
        }
    }
    printf("%d cases, %d failures\n", n, fails);
    return fails != 0;
}
