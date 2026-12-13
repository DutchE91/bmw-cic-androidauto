/* aargb picture helpers, pure functions (tested on the PC: tools/aavc_host/conv_test.c).
 *  - conv_row: one row of planar 4:2:x (Y, Cb, Cr) -> UYVY, four pixels per step
 *    (UNPKLU4/UNPKHU4 interleave, PACKL4 for the chroma pairs).
 *  - strip_hash: hash of the source samples of a strip of rows, so that a strip equal to the
 *    one already in a VRAM buffer is not converted nor sent again. */
#include <stdint.h>
#include "aavc_c64x_intrin.h"
#include "aargb_conv.h"

void conv_row(uint32_t *d, const uint8_t *yl, const uint8_t *ul, const uint8_t *vl, uint32_t w)
{
    uint32_t x = 0;
    for (; x + 4 <= w; x += 4) {
        uint32_t y4 = AAVC_LD4(yl + x);
        uint32_t uv = (uint32_t)ul[x >> 1] | (uint32_t)ul[(x >> 1) + 1] << 8 |
                      (uint32_t)vl[x >> 1] << 16 | (uint32_t)vl[(x >> 1) + 1] << 24;   /* U0 U1 V0 V1 */
        uint32_t c = _packl4(uv >> 8, uv);                                           /* U0 V0 U1 V1 */
        d[0] = _unpklu4(c) | _unpklu4(y4) << 8;                                      /* U0 Y0 V0 Y1 */
        d[1] = _unpkhu4(c) | _unpkhu4(y4) << 8;                                      /* U1 Y2 V1 Y3 */
        d += 2;
    }
    for (; x < w; x += 2)   /* UYVY bytes in memory: U Y0 V Y1 (little-endian word) */
        *d++ = (uint32_t)ul[x >> 1] | (uint32_t)yl[x] << 8 | (uint32_t)vl[x >> 1] << 16 |
               (uint32_t)yl[x + 1] << 24;
}

/* the same from 4:2:0 semi-planar chroma (Cb,Cr interleaved): one load gives U0 V0 U1 V1 */
void conv_row_sp(uint32_t *d, const uint8_t *yl, const uint8_t *uvl, uint32_t w)
{
    uint32_t x = 0;
    for (; x + 4 <= w; x += 4) {
        uint32_t y4 = AAVC_LD4(yl + x), c = AAVC_LD4(uvl + x);
        d[0] = _unpklu4(c) | _unpklu4(y4) << 8;
        d[1] = _unpkhu4(c) | _unpkhu4(y4) << 8;
        d += 2;
    }
    for (; x < w; x += 2)
        *d++ = (uint32_t)uvl[x] | (uint32_t)yl[x] << 8 | (uint32_t)uvl[x + 1] << 16 | (uint32_t)yl[x + 1] << 24;
}

static inline uint32_t clamp8(int32_t v) { return v < 0 ? 0u : v > 255 ? 255u : (uint32_t)v; }

void conv_row_argb(uint32_t *d, const uint8_t *yl, const uint8_t *ul,
                   const uint8_t *vl, uint32_t cstep, uint32_t w)
{
    uint32_t x;
    for (x = 0; x + 2 <= w; x += 2) {
        int32_t cb = (int32_t)ul[(x >> 1) * cstep] - 128, cr = (int32_t)vl[(x >> 1) * cstep] - 128;
        int32_t rv = 459 * cr + 128, gc = -55 * cb - 136 * cr + 128, bu = 541 * cb + 128;
        int32_t c0 = 298 * ((int32_t)yl[x] - 16), c1 = 298 * ((int32_t)yl[x + 1] - 16);
        d[x]     = 0xff000000u | clamp8((c0 + rv) >> 8) << 16 | clamp8((c0 + gc) >> 8) << 8 | clamp8((c0 + bu) >> 8);
        d[x + 1] = 0xff000000u | clamp8((c1 + rv) >> 8) << 16 | clamp8((c1 + gc) >> 8) << 8 | clamp8((c1 + bu) >> 8);
    }
}

/* not linear (the multiply): with rotate-xor alone two equal changes 32 steps apart cancel,
 * which repeated UI patterns can produce */
static inline uint32_t mix(uint32_t h, uint32_t v) { return (((h << 5) | (h >> 27)) ^ v) * 0x01000193u; }

/* n bytes from p (any alignment), into h */
static uint32_t hash_bytes(uint32_t h, const uint8_t *p, uint32_t n)
{
    uint32_t i = 0, a = h, b = 0x9e3779b9u;
    for (; i + 8 <= n; i += 8) {                 /* two independent chains */
        a = mix(a, AAVC_LD4(p + i));
        b = mix(b, AAVC_LD4(p + i + 4));
    }
    for (; i < n; i++) a = mix(a, p[i]);
    return a ^ (b * 0x85ebca6bu);
}

uint32_t strip_hash(const uint8_t *Y, const uint8_t *U, const uint8_t *V, uint32_t pitch,
                    uint32_t cpitch, uint32_t fmt, uint32_t x0, uint32_t yy0, uint32_t rows, uint32_t w)
{
    uint32_t h = 0x811c9dc5u ^ rows, k;
    for (k = 0; k < rows; k++) {
        uint32_t yy = yy0 + k, cy = fmt != 2 ? yy >> 1 : yy;
        h = hash_bytes(h, Y + yy * pitch + x0, w);
        if (fmt == 3) {                          /* semi-planar: one interleaved row */
            if (!(yy & 1) || k == 0) h = hash_bytes(h, U + cy * cpitch + x0, w);
        } else if (fmt != 1 || !(yy & 1) || k == 0) {   /* 4:2:0: each chroma row once */
            h = hash_bytes(h, U + cy * cpitch + (x0 >> 1), w >> 1);
            h = hash_bytes(h, V + cy * cpitch + (x0 >> 1), w >> 1);
        }
    }
    return h;
}
