/* Luma quarter-pel interpolation for libavc on the C64x (DM642), our own code.
 * Same prototypes and output as libavc's generic C; selected in aavc_arch.c (AAVC_C64X).
 * Checked byte-exact on the PC: tools/aavc_host/c64x_test.c.
 *
 * 6-tap filter (1,-5,20,20,-5,1), four pixels per step:
 *  - horizontal on bytes: two DOTPSU4 per pixel (taps 1,-5,20,20 and -5,1,0,0);
 *  - vertical on bytes: 16-bit lanes (two pixels per word), sums with ADD2/SUB2;
 *  - second stage on 16-bit intermediates: DOTP2 (horizontal) / MPY2 (vertical), 32-bit sums.
 * Half-pel results are rounded (x+16)>>5, centre (x+512)>>10, then saturated with SPACKU4;
 * quarter-pel positions average two of them with AVGU4 ((a+b+1)>>1). wd is 4, 8 or 16.
 * The 2-D kernels keep their 16-bit intermediates in a local buffer, not in pu1_tmp. */
#include "ih264_typedefs.h"
#include "aavc_c64x_intrin.h"

#define TAP_A 0x1414fb01u          /* bytes  1, -5, 20, 20 (lowest address first) */
#define TAP_B 0x000001fbu          /* bytes -5,  1,  0,  0 */
#define K_1M5 0xfffb0001u          /* halves  1, -5 */
#define K_2020 0x00140014u         /* halves 20, 20 */
#define K_M51 0x0001fffbu          /* halves -5,  1 */

/* unrounded horizontal 6-tap of pixel p[0] (uses p[-2..3]) */
static inline int32_t h6(const UWORD8 *p)
{
    return _dotpsu4(TAP_A, AAVC_LD4(p - 2)) + _dotpsu4(TAP_B, AAVC_LD4(p + 2));
}

/* two 32-bit values (fit 16 bits) -> one word of two 16-bit lanes */
#define P2(hi, lo) _pack2((uint32_t)(hi), (uint32_t)(lo))

/* four rounded horizontal half-pels p[0..3] as bytes */
static inline uint32_t h6x4(const UWORD8 *p)
{
    uint32_t lo = P2(h6(p + 1), h6(p)), hi = P2(h6(p + 3), h6(p + 2));
    lo = _shr2(_add2(lo, 0x00100010u), 5);
    hi = _shr2(_add2(hi, 0x00100010u), 5);
    return _spacku4(hi, lo);
}

/* unrounded vertical 6-tap of four pixels p[0..3]: 16-bit lanes, *lo = pixels 0,1 */
static inline void v6x4_raw(const UWORD8 *p, WORD32 s, uint32_t *lo, uint32_t *hi)
{
    uint32_t r0 = AAVC_LD4(p - 2 * s), r1 = AAVC_LD4(p - s), r2 = AAVC_LD4(p);
    uint32_t r3 = AAVC_LD4(p + s), r4 = AAVC_LD4(p + 2 * s), r5 = AAVC_LD4(p + 3 * s);
    /* lanes are >= 0 and < 1024 before the shifts, so word shifts stay inside each lane */
    uint32_t af = _add2(_unpklu4(r0), _unpklu4(r5)), be = _add2(_unpklu4(r1), _unpklu4(r4));
    uint32_t cd = _add2(_unpklu4(r2), _unpklu4(r3));
    *lo = _add2(af, _sub2((cd << 4) + (cd << 2), (be << 2) + be));
    af = _add2(_unpkhu4(r0), _unpkhu4(r5));
    be = _add2(_unpkhu4(r1), _unpkhu4(r4));
    cd = _add2(_unpkhu4(r2), _unpkhu4(r3));
    *hi = _add2(af, _sub2((cd << 4) + (cd << 2), (be << 2) + be));
}

static inline uint32_t v6x4(const UWORD8 *p, WORD32 s)
{
    uint32_t lo, hi;
    v6x4_raw(p, s, &lo, &hi);
    lo = _shr2(_add2(lo, 0x00100010u), 5);
    hi = _shr2(_add2(hi, 0x00100010u), 5);
    return _spacku4(hi, lo);
}

/* 16-bit intermediates (as two lanes per word) -> rounded half-pel bytes */
static inline uint32_t round16x4(uint32_t lo, uint32_t hi)
{
    lo = _shr2(_add2(lo, 0x00100010u), 5);
    hi = _shr2(_add2(hi, 0x00100010u), 5);
    return _spacku4(hi, lo);
}

/* centre value from six consecutive 16-bit intermediates q[-2..3] */
static inline int32_t h6_16(const WORD16 *q)
{
    return _dotp2(K_1M5, AAVC_LD4(q - 2)) + _dotp2(K_2020, AAVC_LD4(q)) + _dotp2(K_M51, AAVC_LD4(q + 2));
}

static inline uint32_t centre4(int32_t t0, int32_t t1, int32_t t2, int32_t t3)
{
    uint32_t lo = P2((t1 + 512) >> 10, (t0 + 512) >> 10);
    uint32_t hi = P2((t3 + 512) >> 10, (t2 + 512) >> 10);
    return _spacku4(hi, lo);
}

#define ROWS(body) \
    for (row = 0; row < ht; row++, pu1_src += src_strd, pu1_dst += dst_strd) \
        for (col = 0; col < wd; col += 4) { body; }

void aavc_c64x_inter_pred_luma_horz(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                    WORD32 dst_strd, WORD32 ht, WORD32 wd, UWORD8 *pu1_tmp,
                                    WORD32 dydx)
{
    WORD32 row, col;
    (void)pu1_tmp;
    (void)dydx;
    ROWS(AAVC_ST4(pu1_dst + col, h6x4(pu1_src + col)))
}

void aavc_c64x_inter_pred_luma_vert(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                    WORD32 dst_strd, WORD32 ht, WORD32 wd, UWORD8 *pu1_tmp,
                                    WORD32 dydx)
{
    WORD32 row, col;
    (void)pu1_tmp;
    (void)dydx;
    ROWS(AAVC_ST4(pu1_dst + col, v6x4(pu1_src + col, src_strd)))
}

void aavc_c64x_inter_pred_luma_horz_qpel(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                         WORD32 dst_strd, WORD32 ht, WORD32 wd,
                                         UWORD8 *pu1_tmp, WORD32 dydx)
{
    WORD32 row, col, x = (dydx & 3) >> 1;
    (void)pu1_tmp;
    ROWS(AAVC_ST4(pu1_dst + col, _avgu4(h6x4(pu1_src + col), AAVC_LD4(pu1_src + col + x))))
}

void aavc_c64x_inter_pred_luma_vert_qpel(UWORD8 *pu1_src, UWORD8 *pu1_dst, WORD32 src_strd,
                                         WORD32 dst_strd, WORD32 ht, WORD32 wd,
                                         UWORD8 *pu1_tmp, WORD32 dydx)
{
    WORD32 row, col, y = ((dydx >> 2) & 3) >> 1;
    (void)pu1_tmp;
    ROWS(AAVC_ST4(pu1_dst + col, _avgu4(v6x4(pu1_src + col, src_strd),
                                        AAVC_LD4(pu1_src + col + y * src_strd))))
}

void aavc_c64x_inter_pred_luma_horz_qpel_vert_qpel(UWORD8 *pu1_src, UWORD8 *pu1_dst,
                                                   WORD32 src_strd, WORD32 dst_strd, WORD32 ht,
                                                   WORD32 wd, UWORD8 *pu1_tmp, WORD32 dydx)
{
    WORD32 row, col, x = (dydx & 3) >> 1, y = ((dydx >> 2) & 3) >> 1;
    (void)pu1_tmp;
    ROWS(AAVC_ST4(pu1_dst + col, _avgu4(v6x4(pu1_src + col + x, src_strd),
                                        h6x4(pu1_src + col + y * src_strd))))
}

/* vertical half-pels, unrounded, for columns -2 .. wd+5 of ht rows (row pitch 24) */
#define VP 24
static void vert_raw_rows(const UWORD8 *src, WORD32 s, WORD32 ht, WORD32 wd, WORD16 *buf)
{
    WORD32 row, col;
    for (row = 0; row < ht; row++, src += s, buf += VP)
        for (col = -2; col < wd + 6; col += 4) {     /* reads at most 2 pixels past wd+3 */
            uint32_t lo, hi;
            v6x4_raw(src + col, s, &lo, &hi);
            AAVC_ST4(buf + col + 2, lo);
            AAVC_ST4(buf + col + 4, hi);
        }
}

/* centre (horizontal over vert_raw_rows) of one row: four outputs at col */
static inline uint32_t centre_row4(const WORD16 *q)
{
    return centre4(h6_16(q), h6_16(q + 1), h6_16(q + 2), h6_16(q + 3));
}

void aavc_c64x_inter_pred_luma_horz_hpel_vert_hpel(UWORD8 *pu1_src, UWORD8 *pu1_dst,
                                                   WORD32 src_strd, WORD32 dst_strd, WORD32 ht,
                                                   WORD32 wd, UWORD8 *pu1_tmp, WORD32 dydx)
{
    WORD16 buf[16 * VP];
    WORD32 row, col;
    (void)pu1_tmp;
    (void)dydx;
    vert_raw_rows(pu1_src, src_strd, ht, wd, buf);
    for (row = 0; row < ht; row++, pu1_dst += dst_strd)
        for (col = 0; col < wd; col += 4)
            AAVC_ST4(pu1_dst + col, centre_row4(buf + row * VP + col + 2));
}

void aavc_c64x_inter_pred_luma_horz_qpel_vert_hpel(UWORD8 *pu1_src, UWORD8 *pu1_dst,
                                                   WORD32 src_strd, WORD32 dst_strd, WORD32 ht,
                                                   WORD32 wd, UWORD8 *pu1_tmp, WORD32 dydx)
{
    WORD16 buf[16 * VP];
    WORD32 row, col, x = (dydx & 3) >> 1;
    (void)pu1_tmp;
    vert_raw_rows(pu1_src, src_strd, ht, wd, buf);
    for (row = 0; row < ht; row++, pu1_dst += dst_strd)
        for (col = 0; col < wd; col += 4) {
            const WORD16 *q = buf + row * VP + col + 2;
            uint32_t v = round16x4(AAVC_LD4(q + x), AAVC_LD4(q + x + 2));
            AAVC_ST4(pu1_dst + col, _avgu4(centre_row4(q), v));
        }
}

/* horizontal half-pels, unrounded, for rows -2 .. ht+2 (row pitch 16) */
void aavc_c64x_inter_pred_luma_horz_hpel_vert_qpel(UWORD8 *pu1_src, UWORD8 *pu1_dst,
                                                   WORD32 src_strd, WORD32 dst_strd, WORD32 ht,
                                                   WORD32 wd, UWORD8 *pu1_tmp, WORD32 dydx)
{
    WORD16 buf[21 * 16];
    WORD32 row, col, y = ((dydx >> 2) & 3) >> 1;
    const UWORD8 *s = pu1_src - 2 * src_strd;
    (void)pu1_tmp;
    for (row = 0; row < ht + 5; row++, s += src_strd)
        for (col = 0; col < wd; col += 2)
            AAVC_ST4(buf + row * 16 + col, P2(h6(s + col + 1), h6(s + col)));
    for (row = 0; row < ht; row++, pu1_dst += dst_strd) {
        const WORD16 *q = buf + (row + 2) * 16;
        for (col = 0; col < wd; col += 4) {
            int32_t t[4];
            WORD32 k;
            for (k = 0; k < 4; k += 2) {        /* two columns per MPY2 */
                const WORD16 *c = q + col + k;
                aavc_ll a = _mpy2ll(_add2(AAVC_LD4(c - 32), AAVC_LD4(c + 48)), 0x00010001u);
                aavc_ll b = _mpy2ll(_add2(AAVC_LD4(c - 16), AAVC_LD4(c + 32)), 0xfffbfffbu);
                aavc_ll d = _mpy2ll(AAVC_LD4(c), 0x00140014u);
                aavc_ll e = _mpy2ll(AAVC_LD4(c + 16), 0x00140014u);
                t[k] = (int32_t)_loll(a) + (int32_t)_loll(b) + (int32_t)_loll(d) + (int32_t)_loll(e);
                t[k + 1] = (int32_t)_hill(a) + (int32_t)_hill(b) + (int32_t)_hill(d) + (int32_t)_hill(e);
            }
            {
                const WORD16 *h = q + y * 16 + col;
                uint32_t v = round16x4(AAVC_LD4(h), AAVC_LD4(h + 2));
                AAVC_ST4(pu1_dst + col, _avgu4(centre4(t[0], t[1], t[2], t[3]), v));
            }
        }
    }
}
