/* Intra prediction and picture padding for libavc on the C64x (DM642), our own code.
 * Same prototypes and output as libavc's generic C; selected in aavc_arch.c (AAVC_C64X).
 * Checked byte-exact on the PC: tools/aavc_host/c64x_test.c.
 *
 * Neighbour layout (libavc's): luma 16x16: src[0..15] left samples bottom to top,
 * src[16] top-left, src[17..32] top; 4x4 the same with 4; chroma 8x8: pairs Cb,Cr, left
 * at src[0..15] (bottom to top), top-left at src[16..17], top at src[18..33].
 * Fills use 64-bit stores; the plane modes compute a row in 16-bit lanes (values stay
 * within +-20000) with ADD2/SHR2 and saturate with SPACKU4. */
#include "ih264_typedefs.h"
#include "aavc_c64x_intrin.h"

#define REP4(x) ((uint32_t)(x) * 0x01010101u)

static inline void fill16(UWORD8 *d, uint32_t v)
{
    aavc_ll w = _itoll(v, v);
    AAVC_ST8(d, w);
    AAVC_ST8(d + 8, w);
}

/* sum of 4 bytes */
static inline uint32_t sum4(const UWORD8 *p) { return _dotpu4(AAVC_LD4(p), 0x01010101u); }

/* ---- luma 16x16 ---- */

void aavc_c64x_intra_pred_luma_16x16_mode_vert(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                               WORD32 dst_strd, WORD32 ngbr_avail)
{
    aavc_ll a = AAVC_LD8(pu1_src + 17), b = AAVC_LD8(pu1_src + 25);
    WORD32 r;
    (void)src_strd;
    (void)ngbr_avail;
    for (r = 0; r < 16; r++, pu1_dst += dst_strd) {
        AAVC_ST8(pu1_dst, a);
        AAVC_ST8(pu1_dst + 8, b);
    }
}

void aavc_c64x_intra_pred_luma_16x16_mode_horz(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                               WORD32 dst_strd, WORD32 ngbr_avail)
{
    WORD32 r;
    (void)src_strd;
    (void)ngbr_avail;
    for (r = 0; r < 16; r++, pu1_dst += dst_strd) fill16(pu1_dst, REP4(pu1_src[15 - r]));
}

void aavc_c64x_intra_pred_luma_16x16_mode_dc(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                             WORD32 dst_strd, WORD32 ngbr_avail)
{
    WORD32 left = (ngbr_avail & 0x1) != 0, top = (ngbr_avail & 0x4) != 0, val = 0, r;
    (void)src_strd;
    if (left) val += sum4(pu1_src) + sum4(pu1_src + 4) + sum4(pu1_src + 8) + sum4(pu1_src + 12) + 8;
    if (top)
        val += sum4(pu1_src + 17) + sum4(pu1_src + 21) + sum4(pu1_src + 25) + sum4(pu1_src + 29) + 8;
    val = val ? val >> (3 + left + top) : 128;
    for (r = 0; r < 16; r++, pu1_dst += dst_strd) fill16(pu1_dst, REP4(val));
}

/* one plane row: n pixels from base + b*(x - x0), (v >> 5) saturated, lanes of 16 bits */
static inline void plane_row(UWORD8 *d, WORD32 base, const uint32_t *bx, WORD32 nw, WORD32 step)
{
    uint32_t rep = (uint32_t)(UWORD16)base * 0x00010001u;
    WORD32 k;
    for (k = 0; k < nw; k += 2) {
        uint32_t lo = _shr2(_add2(rep, bx[k]), 5), hi = _shr2(_add2(rep, bx[k + 1]), 5);
        uint32_t v = _spacku4(hi, lo);
        if (step == 1)
            AAVC_ST4(d + 2 * k, v);
        else {                                            /* every other byte (Cb or Cr) */
            d[4 * k] = (UWORD8)v;
            d[4 * k + 2] = (UWORD8)(v >> 8);
            d[4 * k + 4] = (UWORD8)(v >> 16);
            d[4 * k + 6] = (UWORD8)(v >> 24);
        }
    }
}

void aavc_c64x_intra_pred_luma_16x16_mode_plane(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                                WORD32 dst_strd, WORD32 ngbr_avail)
{
    const UWORD8 *top = pu1_src + 17, *left = pu1_src + 15;   /* left[-y] = row y */
    WORD32 h = 0, v = 0, a, b, c, x, y;
    uint32_t bx[8];
    (void)src_strd;
    (void)ngbr_avail;
    for (x = 1; x <= 8; x++) {
        h += x * (top[7 + x] - top[7 - x]);           /* top[-1] is the top-left sample */
        v += x * (left[-(7 + x)] - left[-(7 - x)]);   /* left[1] is the top-left sample */
    }
    a = 16 * (top[15] + left[-15]);
    b = (5 * h + 32) >> 6;
    c = (5 * v + 32) >> 6;
    for (x = 0; x < 16; x += 2) bx[x >> 1] = _pack2((uint32_t)(b * (x - 6)), (uint32_t)(b * (x - 7)));
    for (y = 0; y < 16; y++, pu1_dst += dst_strd) plane_row(pu1_dst, a + c * (y - 7) + 16, bx, 8, 1);
}

/* ---- luma 4x4 (vertical, horizontal, DC) ---- */

void aavc_c64x_intra_pred_luma_4x4_mode_vert(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                             WORD32 dst_strd, WORD32 ngbr_avail)
{
    uint32_t t = AAVC_LD4(pu1_src + 5);
    (void)src_strd;
    (void)ngbr_avail;
    AAVC_ST4(pu1_dst, t);
    AAVC_ST4(pu1_dst + dst_strd, t);
    AAVC_ST4(pu1_dst + 2 * dst_strd, t);
    AAVC_ST4(pu1_dst + 3 * dst_strd, t);
}

void aavc_c64x_intra_pred_luma_4x4_mode_horz(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                             WORD32 dst_strd, WORD32 ngbr_avail)
{
    (void)src_strd;
    (void)ngbr_avail;
    AAVC_ST4(pu1_dst, REP4(pu1_src[3]));
    AAVC_ST4(pu1_dst + dst_strd, REP4(pu1_src[2]));
    AAVC_ST4(pu1_dst + 2 * dst_strd, REP4(pu1_src[1]));
    AAVC_ST4(pu1_dst + 3 * dst_strd, REP4(pu1_src[0]));
}

void aavc_c64x_intra_pred_luma_4x4_mode_dc(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                           WORD32 dst_strd, WORD32 ngbr_avail)
{
    WORD32 left = (ngbr_avail & 0x1) != 0, top = (ngbr_avail & 0x4) != 0, val = 0;
    uint32_t w;
    (void)src_strd;
    if (left) val += sum4(pu1_src) + 2;
    if (top) val += sum4(pu1_src + 5) + 2;
    val = val ? val >> (1 + left + top) : 128;
    w = REP4(val);
    AAVC_ST4(pu1_dst, w);
    AAVC_ST4(pu1_dst + dst_strd, w);
    AAVC_ST4(pu1_dst + 2 * dst_strd, w);
    AAVC_ST4(pu1_dst + 3 * dst_strd, w);
}

/* ---- chroma 8x8 (Cb/Cr interleaved: 16 bytes per row) ---- */

void aavc_c64x_intra_pred_chroma_8x8_mode_vert(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                               WORD32 dst_strd, WORD32 ngbr_avail)
{
    aavc_ll a = AAVC_LD8(pu1_src + 18), b = AAVC_LD8(pu1_src + 26);
    WORD32 r;
    (void)src_strd;
    (void)ngbr_avail;
    for (r = 0; r < 8; r++, pu1_dst += dst_strd) {
        AAVC_ST8(pu1_dst, a);
        AAVC_ST8(pu1_dst + 8, b);
    }
}

void aavc_c64x_intra_pred_chroma_8x8_mode_horz(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                               WORD32 dst_strd, WORD32 ngbr_avail)
{
    WORD32 r;
    (void)src_strd;
    (void)ngbr_avail;
    for (r = 0; r < 8; r++, pu1_dst += dst_strd) {
        const UWORD8 *l = pu1_src + 14 - 2 * r;
        fill16(pu1_dst, (l[0] | (uint32_t)l[1] << 8) * 0x00010001u);
    }
}

void aavc_c64x_intra_pred_chroma_8x8_mode_plane(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                                WORD32 dst_strd, WORD32 ngbr_avail)
{
    const UWORD8 *top = pu1_src + 18, *left = pu1_src + 14;   /* left[-2y] = row y */
    WORD32 pl, x, y;
    (void)src_strd;
    (void)ngbr_avail;
    for (pl = 0; pl < 2; pl++) {                      /* Cb, then Cr */
        WORD32 h = 0, v = 0, a, b, c;
        uint32_t bx[4];
        UWORD8 *d = pu1_dst + pl;
        for (x = 0; x < 4; x++) {
            h += (x + 1) * (top[8 + 2 * x + pl] - top[4 - 2 * x + pl]);
            v += (x + 1) * (left[-2 * (4 + x) + pl] - left[-2 * (2 - x) + pl]);
        }
        a = 16 * (left[-14 + pl] + top[14 + pl]);
        b = (34 * h + 32) >> 6;
        c = (34 * v + 32) >> 6;
        for (x = 0; x < 8; x += 2) bx[x >> 1] = _pack2((uint32_t)(b * (x - 2)), (uint32_t)(b * (x - 3)));
        for (y = 0; y < 8; y++, d += dst_strd) plane_row(d, a + c * (y - 3) + 16, bx, 4, 2);
    }
}

/* ---- padding ---- */

static inline void copy_row(UWORD8 *d, const UWORD8 *s, WORD32 n)
{
    WORD32 i = 0;
    for (; i + 8 <= n; i += 8) AAVC_ST8(d + i, AAVC_LD8(s + i));
    for (; i < n; i++) d[i] = s[i];
}

static inline void fill_row(UWORD8 *d, uint32_t w, WORD32 n)
{
    aavc_ll ww = _itoll(w, w);
    WORD32 i = 0;
    for (; i + 8 <= n; i += 8) AAVC_ST8(d + i, ww);
    for (; i < n; i++) d[i] = (UWORD8)(w >> (8 * (i & 3)));
}

void aavc_c64x_pad_top(UWORD8 *pu1_src, WORD32 src_strd, WORD32 wd, WORD32 pad_size)
{
    WORD32 r;
    for (r = 1; r <= pad_size; r++) copy_row(pu1_src - r * src_strd, pu1_src, wd);
}

void aavc_c64x_pad_bottom(UWORD8 *pu1_src, WORD32 src_strd, WORD32 wd, WORD32 pad_size)
{
    WORD32 r;
    for (r = 1; r <= pad_size; r++) copy_row(pu1_src + (r - 1) * src_strd, pu1_src - src_strd, wd);
}

void aavc_c64x_pad_left_luma(UWORD8 *pu1_src, WORD32 src_strd, WORD32 ht, WORD32 pad_size)
{
    WORD32 r;
    for (r = 0; r < ht; r++, pu1_src += src_strd) fill_row(pu1_src - pad_size, REP4(*pu1_src), pad_size);
}

void aavc_c64x_pad_right_luma(UWORD8 *pu1_src, WORD32 src_strd, WORD32 ht, WORD32 pad_size)
{
    WORD32 r;
    for (r = 0; r < ht; r++, pu1_src += src_strd) fill_row(pu1_src, REP4(pu1_src[-1]), pad_size);
}

/* chroma: the Cb,Cr pair is repeated (pad_size bytes, even) */
void aavc_c64x_pad_left_chroma(UWORD8 *pu1_src, WORD32 src_strd, WORD32 ht, WORD32 pad_size)
{
    WORD32 r;
    pad_size &= ~1;
    for (r = 0; r < ht; r++, pu1_src += src_strd)
        fill_row(pu1_src - pad_size, (pu1_src[0] | (uint32_t)pu1_src[1] << 8) * 0x00010001u, pad_size);
}

void aavc_c64x_pad_right_chroma(UWORD8 *pu1_src, WORD32 src_strd, WORD32 ht, WORD32 pad_size)
{
    WORD32 r;
    pad_size &= ~1;
    for (r = 0; r < ht; r++, pu1_src += src_strd)
        fill_row(pu1_src, (pu1_src[-2] | (uint32_t)pu1_src[-1] << 8) * 0x00010001u, pad_size);
}
