/* Deblocking edge filters for libavc on the C64x (DM642), our own code (progressive only:
 * the MBAFF variants stay generic). Same prototypes and output as libavc's generic C;
 * selected in aavc_arch.c (AAVC_C64X). Checked byte-exact on the PC: c64x_test.c.
 *
 * One 32-bit word holds the four samples at the same distance from the edge:
 *  - horizontal edges: four neighbouring columns of a row;
 *  - vertical luma edges: four rows, after a 4x4 byte transpose (and back);
 *  - chroma (Cb/Cr interleaved): bytes Cb,Cr,Cb,Cr; vertical edges: two rows per word.
 * Filter decisions are byte masks (SUBABS4, CMPGTU4, XPND4); the arithmetic runs in two
 * 16-bit lanes per half word (UNPKLU4/UNPKHU4) and is packed back (PACKL4 / SPACKU4). */
#include "ih264_typedefs.h"
#include "aavc_c64x_intrin.h"

#define REP4(x) ((uint32_t)(x) * 0x01010101u)
#define SEL(m, a, b) (((a) & (m)) | ((b) & ~(m)))

/* byte mask of samples to filter: |p0-q0| < alpha, |q1-q0| < beta, |p1-p0| < beta */
static inline uint32_t mask3(uint32_t p1, uint32_t p0, uint32_t q0, uint32_t q1, uint32_t a4,
                             uint32_t b4)
{
    return _cmpgtu4(a4, _subabs4(p0, q0)) & _cmpgtu4(b4, _subabs4(q1, q0)) &
           _cmpgtu4(b4, _subabs4(p1, p0));
}

/* ---- bS = 4 ---- */

/* strong filter of one side, lanes of 16 bits: a = p0', b = p1', c = p2', d = weak p0' */
static inline void strong_side(uint32_t P3, uint32_t P2, uint32_t P1, uint32_t P0, uint32_t Q0,
                               uint32_t Q1, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
    uint32_t s = _add2(_add2(P1, P0), Q0);                       /* p1+p0+q0 */
    *a = _shru2(_add2(_add2(P2, _add2(s, s)), _add2(Q1, 0x00040004u)), 3); /* p2+2(p1+p0+q0)+q1 */
    *b = _shru2(_add2(_add2(P2, s), 0x00020002u), 2);
    *c = _shru2(_add2(_add2(_add2(_add2(P3, P3), _add2(_add2(P2, P2), P2)), s), 0x00040004u), 3);
    *d = _shru2(_add2(_add2(_add2(P1, P1), P0), _add2(Q1, 0x00020002u)), 2);
}

/* p side of a bS 4 edge on words of four bytes (q side: call with p and q swapped) */
static inline void strong_bytes(uint32_t p3, uint32_t p2, uint32_t p1, uint32_t p0, uint32_t q0,
                                uint32_t q1, uint32_t *o0, uint32_t *o1, uint32_t *o2, uint32_t *o0w)
{
    uint32_t al, bl, cl, dl, ah, bh, ch, dh;
    strong_side(_unpklu4(p3), _unpklu4(p2), _unpklu4(p1), _unpklu4(p0), _unpklu4(q0), _unpklu4(q1),
                &al, &bl, &cl, &dl);
    strong_side(_unpkhu4(p3), _unpkhu4(p2), _unpkhu4(p1), _unpkhu4(p0), _unpkhu4(q0), _unpkhu4(q1),
                &ah, &bh, &ch, &dh);
    *o0 = _packl4(ah, al);
    *o1 = _packl4(bh, bl);
    *o2 = _packl4(ch, cl);
    *o0w = _packl4(dh, dl);
}

/* luma bS 4 on one word of each row p3..q3 (v[0..7]), in place */
static inline void luma_bs4(uint32_t *v, uint32_t a4, uint32_t b4, uint32_t as4)
{
    uint32_t p3 = v[0], p2 = v[1], p1 = v[2], p0 = v[3], q0 = v[4], q1 = v[5], q2 = v[6], q3 = v[7];
    uint32_t m = mask3(p1, p0, q0, q1, a4, b4), st, mm, sp, sq;
    uint32_t a, b, c, d;
    if (!m) return;
    st = m & _cmpgtu4(as4, _subabs4(p0, q0));
    mm = _xpnd4(m);
    sp = _xpnd4(st & _cmpgtu4(b4, _subabs4(p2, p0)));
    sq = _xpnd4(st & _cmpgtu4(b4, _subabs4(q2, q0)));
    strong_bytes(p3, p2, p1, p0, q0, q1, &a, &b, &c, &d);
    v[3] = SEL(sp, a, SEL(mm, d, p0));
    v[2] = SEL(sp, b, p1);
    v[1] = SEL(sp, c, p2);
    strong_bytes(q3, q2, q1, q0, p0, p1, &a, &b, &c, &d);
    v[4] = SEL(sq, a, SEL(mm, d, q0));
    v[5] = SEL(sq, b, q1);
    v[6] = SEL(sq, c, q2);
}

/* ---- bS < 4 ---- */

/* delta = clip3(-tc, tc, (4(q0-p0) + (p1-q1) + 4) >> 3), lanes of signed 16 bits */
static inline uint32_t delta2(uint32_t P1, uint32_t P0, uint32_t Q0, uint32_t Q1, uint32_t TC)
{
    uint32_t d = _sub2(Q0, P0);
    d = _add2(d, d);
    d = _add2(d, d);
    d = _shr2(_add2(_add2(d, _sub2(P1, Q1)), 0x00040004u), 3);
    return _min2(_max2(d, _sub2(0, TC)), TC);
}

/* p0' and q0' of a bS < 4 edge (bytes), tc per byte */
static inline void normal_p0q0(uint32_t p1, uint32_t p0, uint32_t q0, uint32_t q1, uint32_t tc,
                               uint32_t *np0, uint32_t *nq0)
{
    uint32_t dl = delta2(_unpklu4(p1), _unpklu4(p0), _unpklu4(q0), _unpklu4(q1), _unpklu4(tc));
    uint32_t dh = delta2(_unpkhu4(p1), _unpkhu4(p0), _unpkhu4(q0), _unpkhu4(q1), _unpkhu4(tc));
    *np0 = _spacku4(_add2(_unpkhu4(p0), dh), _add2(_unpklu4(p0), dl));
    *nq0 = _spacku4(_sub2(_unpkhu4(q0), dh), _sub2(_unpklu4(q0), dl));
}

/* luma p1' = p1 + clip3(-tc0, tc0, (p2 + ((p0+q0+1)>>1) - 2 p1) >> 1), bytes */
static inline uint32_t luma_p1(uint32_t p2, uint32_t p1, uint32_t avg, uint32_t tc0)
{
    uint32_t r[2];
    int h;
    for (h = 0; h < 2; h++) {
        uint32_t P2 = h ? _unpkhu4(p2) : _unpklu4(p2), P1 = h ? _unpkhu4(p1) : _unpklu4(p1);
        uint32_t A = h ? _unpkhu4(avg) : _unpklu4(avg), T = h ? _unpkhu4(tc0) : _unpklu4(tc0);
        uint32_t x = _shr2(_sub2(_add2(P2, A), _add2(P1, P1)), 1);
        r[h] = _add2(P1, _min2(_max2(x, _sub2(0, T)), T));
    }
    return _spacku4(r[1], r[0]);
}

/* luma bS < 4 on one word of each row p2..q2 (v[0..5]), in place; tc0 per byte */
static inline void luma_bslt4(uint32_t *v, uint32_t a4, uint32_t b4, uint32_t tc0)
{
    uint32_t p2 = v[0], p1 = v[1], p0 = v[2], q0 = v[3], q1 = v[4], q2 = v[5];
    uint32_t m = mask3(p1, p0, q0, q1, a4, b4), mm, ap, aq, tc, np0, nq0, avg;
    if (!m) return;
    mm = _xpnd4(m);
    ap = _xpnd4(m & _cmpgtu4(b4, _subabs4(p2, p0)));
    aq = _xpnd4(m & _cmpgtu4(b4, _subabs4(q2, q0)));
    tc = tc0 + (ap & 0x01010101u) + (aq & 0x01010101u);
    normal_p0q0(p1, p0, q0, q1, tc, &np0, &nq0);
    avg = _avgu4(p0, q0);
    v[2] = SEL(mm, np0, p0);
    v[3] = SEL(mm, nq0, q0);
    v[1] = SEL(ap, luma_p1(p2, p1, avg, tc0), p1);
    v[4] = SEL(aq, luma_p1(q2, q1, avg, tc0), q1);
}

/* chroma on words p1,p0,q0,q1 (bytes Cb,Cr,Cb,Cr); tc == 0: bS 4, else tc per byte */
static inline void chroma_edge(uint32_t *v, uint32_t a4, uint32_t b4, uint32_t tc)
{
    uint32_t p1 = v[0], p0 = v[1], q0 = v[2], q1 = v[3];
    uint32_t m = mask3(p1, p0, q0, q1, a4, b4), mm, np0, nq0;
    if (!m) return;
    mm = _xpnd4(m);
    if (tc) {
        normal_p0q0(p1, p0, q0, q1, tc, &np0, &nq0);
    } else {
        uint32_t a, b, c, d;
        strong_bytes(0, 0, p1, p0, q0, q1, &a, &b, &c, &np0);
        strong_bytes(0, 0, q1, q0, p0, p1, &a, &b, &c, &nq0);
    }
    v[1] = SEL(mm, np0, p0);
    v[2] = SEL(mm, nq0, q0);
}

/* 4x4 byte transpose: r[i] byte j <-> r[j] byte i */
static inline void transpose4(uint32_t *r)
{
    uint32_t a = _pack2(r[1], r[0]), b = _packh2(r[1], r[0]);
    uint32_t c = _pack2(r[3], r[2]), d = _packh2(r[3], r[2]);
    r[0] = _packl4(c, a);
    r[1] = _packh4(c, a);
    r[2] = _packl4(d, b);
    r[3] = _packh4(d, b);
}

static inline uint32_t bs_byte(UWORD32 u4_bs, WORD32 edge) { return (u4_bs >> ((3 - edge) << 3)) & 0xff; }

/* ---------------- luma ---------------- */

void aavc_c64x_deblk_luma_horz_bs4(UWORD8 *pu1_src, WORD32 src_strd, WORD32 alpha, WORD32 beta)
{
    const uint32_t a4 = REP4(alpha), b4 = REP4(beta), as4 = REP4((alpha >> 2) + 2);
    WORD32 col, k;
    for (col = 0; col < 16; col += 4) {
        uint32_t v[8];
        UWORD8 *p = pu1_src + col - 4 * src_strd;
        for (k = 0; k < 8; k++) v[k] = AAVC_LD4(p + k * src_strd);
        luma_bs4(v, a4, b4, as4);
        for (k = 1; k < 7; k++) AAVC_ST4(p + k * src_strd, v[k]);
    }
}

void aavc_c64x_deblk_luma_vert_bs4(UWORD8 *pu1_src, WORD32 src_strd, WORD32 alpha, WORD32 beta)
{
    const uint32_t a4 = REP4(alpha), b4 = REP4(beta), as4 = REP4((alpha >> 2) + 2);
    WORD32 row, k;
    for (row = 0; row < 16; row += 4) {
        uint32_t v[8];
        UWORD8 *p = pu1_src + row * src_strd;
        for (k = 0; k < 4; k++) {
            v[k] = AAVC_LD4(p + k * src_strd - 4);
            v[4 + k] = AAVC_LD4(p + k * src_strd);
        }
        transpose4(v);
        transpose4(v + 4);
        luma_bs4(v, a4, b4, as4);
        transpose4(v);
        transpose4(v + 4);
        for (k = 0; k < 4; k++) {
            AAVC_ST4(p + k * src_strd - 4, v[k]);
            AAVC_ST4(p + k * src_strd, v[4 + k]);
        }
    }
}

void aavc_c64x_deblk_luma_horz_bslt4(UWORD8 *pu1_src, WORD32 src_strd, WORD32 alpha, WORD32 beta,
                                     UWORD32 u4_bs, const UWORD8 *pu1_cliptab)
{
    const uint32_t a4 = REP4(alpha), b4 = REP4(beta);
    WORD32 edge, k;
    for (edge = 0; edge < 4; edge++) {
        uint32_t v[6], bs = bs_byte(u4_bs, edge);
        UWORD8 *p = pu1_src + 4 * edge - 3 * src_strd;
        if (!bs) continue;
        for (k = 0; k < 6; k++) v[k] = AAVC_LD4(p + k * src_strd);
        luma_bslt4(v, a4, b4, REP4(pu1_cliptab[bs]));
        for (k = 1; k < 5; k++) AAVC_ST4(p + k * src_strd, v[k]);
    }
}

void aavc_c64x_deblk_luma_vert_bslt4(UWORD8 *pu1_src, WORD32 src_strd, WORD32 alpha, WORD32 beta,
                                     UWORD32 u4_bs, const UWORD8 *pu1_cliptab)
{
    const uint32_t a4 = REP4(alpha), b4 = REP4(beta);
    WORD32 edge, k;
    for (edge = 0; edge < 4; edge++) {
        uint32_t v[8], bs = bs_byte(u4_bs, edge);
        UWORD8 *p = pu1_src + 4 * edge * src_strd;
        if (!bs) continue;
        for (k = 0; k < 4; k++) {
            v[k] = AAVC_LD4(p + k * src_strd - 4);       /* p3 p2 p1 p0 */
            v[4 + k] = AAVC_LD4(p + k * src_strd);       /* q0 q1 q2 q3 */
        }
        transpose4(v);
        transpose4(v + 4);
        luma_bslt4(v + 1, a4, b4, REP4(pu1_cliptab[bs]));
        transpose4(v);
        transpose4(v + 4);
        for (k = 0; k < 4; k++) {
            AAVC_ST4(p + k * src_strd - 4, v[k]);
            AAVC_ST4(p + k * src_strd, v[4 + k]);
        }
    }
}

/* ---------------- chroma (Cb/Cr interleaved) ---------------- */

#define CBCR(cb, cr) ((((uint32_t)(cb) & 0xff) | ((uint32_t)(cr) & 0xff) << 8) * 0x00010001u)

static void chroma_horz(UWORD8 *pu1_src, WORD32 s, uint32_t a4, uint32_t b4, UWORD32 u4_bs,
                        const UWORD8 *tcb, const UWORD8 *tcr)
{
    WORD32 edge, k;
    for (edge = 0; edge < 4; edge++) {
        uint32_t v[4], tc = 0;
        UWORD8 *p = pu1_src + 4 * edge - 2 * s;
        if (tcb) {
            uint32_t bs = bs_byte(u4_bs, edge);
            if (!bs) continue;
            tc = CBCR(tcb[bs] + 1, tcr[bs] + 1);
        }
        for (k = 0; k < 4; k++) v[k] = AAVC_LD4(p + k * s);
        chroma_edge(v, a4, b4, tc);
        AAVC_ST4(p + s, v[1]);
        AAVC_ST4(p + 2 * s, v[2]);
    }
}

static void chroma_vert(UWORD8 *pu1_src, WORD32 s, uint32_t a4, uint32_t b4, UWORD32 u4_bs,
                        const UWORD8 *tcb, const UWORD8 *tcr)
{
    WORD32 edge;
    for (edge = 0; edge < 4; edge++) {
        uint32_t v[4], tc = 0, a0, a1, b0, b1;
        UWORD8 *p = pu1_src + 2 * edge * s;
        if (tcb) {
            uint32_t bs = bs_byte(u4_bs, edge);
            if (!bs) continue;
            tc = CBCR(tcb[bs] + 1, tcr[bs] + 1);
        }
        a0 = AAVC_LD4(p - 4);        /* p1 Cb Cr, p0 Cb Cr */
        a1 = AAVC_LD4(p + s - 4);
        b0 = AAVC_LD4(p);            /* q0 Cb Cr, q1 Cb Cr */
        b1 = AAVC_LD4(p + s);
        v[0] = _pack2(a1, a0);
        v[1] = _packh2(a1, a0);
        v[2] = _pack2(b1, b0);
        v[3] = _packh2(b1, b0);
        chroma_edge(v, a4, b4, tc);
        AAVC_ST4(p - 4, _pack2(v[1], v[0]));
        AAVC_ST4(p + s - 4, _packh2(v[1], v[0]));
        AAVC_ST4(p, _pack2(v[3], v[2]));
        AAVC_ST4(p + s, _packh2(v[3], v[2]));
    }
}

void aavc_c64x_deblk_chroma_horz_bs4(UWORD8 *pu1_src, WORD32 src_strd, WORD32 alpha_cb,
                                     WORD32 beta_cb, WORD32 alpha_cr, WORD32 beta_cr)
{
    chroma_horz(pu1_src, src_strd, CBCR(alpha_cb, alpha_cr), CBCR(beta_cb, beta_cr), 0, 0, 0);
}

void aavc_c64x_deblk_chroma_vert_bs4(UWORD8 *pu1_src, WORD32 src_strd, WORD32 alpha_cb,
                                     WORD32 beta_cb, WORD32 alpha_cr, WORD32 beta_cr)
{
    chroma_vert(pu1_src, src_strd, CBCR(alpha_cb, alpha_cr), CBCR(beta_cb, beta_cr), 0, 0, 0);
}

void aavc_c64x_deblk_chroma_horz_bslt4(UWORD8 *pu1_src, WORD32 src_strd, WORD32 alpha_cb,
                                       WORD32 beta_cb, WORD32 alpha_cr, WORD32 beta_cr,
                                       UWORD32 u4_bs, const UWORD8 *pu1_cliptab_cb,
                                       const UWORD8 *pu1_cliptab_cr)
{
    chroma_horz(pu1_src, src_strd, CBCR(alpha_cb, alpha_cr), CBCR(beta_cb, beta_cr), u4_bs,
                pu1_cliptab_cb, pu1_cliptab_cr);
}

void aavc_c64x_deblk_chroma_vert_bslt4(UWORD8 *pu1_src, WORD32 src_strd, WORD32 alpha_cb,
                                       WORD32 beta_cb, WORD32 alpha_cr, WORD32 beta_cr,
                                       UWORD32 u4_bs, const UWORD8 *pu1_cliptab_cb,
                                       const UWORD8 *pu1_cliptab_cr)
{
    chroma_vert(pu1_src, src_strd, CBCR(alpha_cb, alpha_cr), CBCR(beta_cb, beta_cr), u4_bs,
                pu1_cliptab_cb, pu1_cliptab_cr);
}
