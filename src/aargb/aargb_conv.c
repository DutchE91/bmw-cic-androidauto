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

/* Signed Q8 channels stay 32-bit until rounding. SPACKU4 clips all four
   channels in one instruction, including under/over-range luma. */
static inline uint32_t argb(int32_t c, int32_t rv, int32_t gc, int32_t bu)
{
    return _spacku4(_pack2(255, (c + rv) >> 8), _pack2((c + gc) >> 8, (c + bu) >> 8));
}

/* Only the PCI staging destination is disjoint. U and V can alias (NV12). */
void conv_row_argb(uint32_t * AAVC_RESTRICT d, const uint8_t *yl, const uint8_t *ul,
                   const uint8_t *vl, uint32_t cstep, uint32_t w)
{
    uint32_t x;
    for (x = 0; x + 2 <= w; x += 2) {
        int32_t cb = (int32_t)ul[(x >> 1) * cstep] - 128, cr = (int32_t)vl[(x >> 1) * cstep] - 128;
        uint32_t uv = _pack2(cr, cb);
        aavc_ll rb = _mpy2ll(uv, _pack2(459, 541));
        int32_t rv = (int32_t)_hill(rb) + 128, gc = _dotp2(uv, 0xff78ffc9u /* -136, -55 */) + 128;
        int32_t bu = (int32_t)_loll(rb) + 128;
        aavc_ll y = _mpy2ll(_sub2(_pack2(yl[x+1], yl[x]), 0x00100010u), _pack2(298, 298));
        d[x] = argb((int32_t)_loll(y), rv, gc, bu);
        d[x+1] = argb((int32_t)_hill(y), rv, gc, bu);
    }
}

/* not linear (the multiply): with rotate-xor alone two equal changes 32 steps apart cancel,
 * which repeated UI patterns can produce */
static inline uint32_t mix(uint32_t h, uint32_t v) { return (((h << 5) | (h >> 27)) ^ v) * 0x01000193u; }

/* n bytes from p (any alignment), into h */
uint32_t tile_hash_nv12(const uint8_t *y, const uint8_t *uv, uint32_t pitch, uint32_t cpitch)
{
    uint32_t a = 1, b = 3, c = 5, d = 7, i, j;
    for (i = 0; i < 12; i++) {
        const uint8_t *p = i < 8 ? y + i * pitch : uv + (i - 8) * cpitch;
        for (j = 0; j < 32; j += 16) {
            aavc_ll ab = AAVC_LD8(p + j), cd = AAVC_LD8(p + j + 8);
            a = mix(a, _loll(ab)); b = mix(b, _hill(ab));
            c = mix(c, _loll(cd)); d = mix(d, _hill(cd));
        }
    }
    return mix(mix(mix(a, b), c), d);
}

static uint32_t hash_bytes(uint32_t h, const uint8_t *p, uint32_t n)
{
    uint32_t i = 0, a = h, b = 0x9e3779b9u;
    uint32_t c = 0x243f6a88u, d = 0xb7e15163u;
    /* Four independent chains to overlap the C64x multiply latency. */
    for (; i + 16 <= n; i += 16) {
        aavc_ll ab = AAVC_LD8(p + i), cd = AAVC_LD8(p + i + 8);
        a = mix(a, _loll(ab));
        b = mix(b, _hill(ab));
        c = mix(c, _loll(cd));
        d = mix(d, _hill(cd));
    }
    a = mix(a, c);
    b = mix(b, d);
    if (i + 8 <= n) {
        a = mix(a, AAVC_LD4(p + i));
        b = mix(b, AAVC_LD4(p + i + 4)); i += 8;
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
