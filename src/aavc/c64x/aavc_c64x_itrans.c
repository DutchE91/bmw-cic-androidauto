/* 4x4 inverse quantisation, inverse transform and reconstruction for libavc on the C64x
 * (DM642), our own code: luma, chroma (Cb/Cr interleaved, one plane per call) and their
 * DC-only forms. Same prototypes and output as libavc's generic C, including its 16-bit
 * intermediates; selected in aavc_arch.c (AAVC_C64X). Checked byte-exact: c64x_test.c.
 *
 * Rows: inverse quantisation and the first butterfly in 32-bit C, kept as 16 bits.
 * Columns: four columns at once in two words of 16-bit lanes (ADD2/SUB2/SHR2); the rounding
 * (x+32)>>6 is done as (x>>6) + bit 5 of x, so it cannot overflow 16 bits; the prediction is
 * added in the lanes and the result saturated with SPACKU4. */
#include "ih264_typedefs.h"
#include "aavc_c64x_intrin.h"

#define INVQ(v, s, w, q, r) ((((WORD32)(v) * (s) * (w) + (r)) << (q)) >> 4)

/* rows: q[0..3] dequantised (32 bits), one row of tmp (16 bits) */
static inline void row4(WORD32 q0, WORD32 q1, WORD32 q2, WORD32 q3, WORD16 *t)
{
    WORD16 x0 = (WORD16)(q0 + q2), x1 = (WORD16)(q0 - q2);
    WORD16 x2 = (WORD16)((q1 >> 1) - q3), x3 = (WORD16)(q1 + (q3 >> 1));
    t[0] = (WORD16)(x0 + x3);
    t[1] = (WORD16)(x1 + x2);
    t[2] = (WORD16)(x1 - x2);
    t[3] = (WORD16)(x0 - x3);
}

static inline void rows(const WORD16 *src, const UWORD16 *is, const UWORD16 *ws, UWORD32 qp,
                        WORD32 dc_row0, const WORD16 *dc, WORD16 *tmp)
{
    WORD32 rnd = qp < 4 ? 1 << (3 - qp) : 0, i;
    for (i = 0; i < 4; i++, src += 4, is += 4, ws += 4, tmp += 4) {
        WORD32 q0 = (i == 0 && dc_row0) ? dc[0] : INVQ(src[0], is[0], ws[0], qp, rnd);
        row4(q0, INVQ(src[1], is[1], ws[1], qp, rnd), INVQ(src[2], is[2], ws[2], qp, rnd),
             INVQ(src[3], is[3], ws[3], qp, rnd), tmp);
    }
}

/* (x + 32) >> 6 in two 16-bit lanes, exact without overflow */
static inline uint32_t rnd6(uint32_t x)
{
    return _add2(_shr2(x, 6), _shru2(x, 5) & 0x00010001u);
}

/* columns of tmp: out[r] = two words (lo: columns 0,1; hi: columns 2,3) per row r */
static inline void cols(const WORD16 *tmp, uint32_t *lo, uint32_t *hi)
{
    int h;
    for (h = 0; h < 2; h++) {
        uint32_t r0 = AAVC_LD4(tmp + 2 * h), r1 = AAVC_LD4(tmp + 4 + 2 * h);
        uint32_t r2 = AAVC_LD4(tmp + 8 + 2 * h), r3 = AAVC_LD4(tmp + 12 + 2 * h);
        uint32_t x0 = _add2(r0, r2), x1 = _sub2(r0, r2);
        uint32_t x2 = _sub2(_shr2(r1, 1), r3), x3 = _add2(r1, _shr2(r3, 1));
        uint32_t *o = h ? hi : lo;
        o[0] = rnd6(_add2(x0, x3));
        o[1] = rnd6(_add2(x1, x2));
        o[2] = rnd6(_sub2(x1, x2));
        o[3] = rnd6(_sub2(x0, x3));
    }
}

/* prediction plus residual (16-bit lanes), saturated to four bytes */
static inline uint32_t recon4(uint32_t pred, uint32_t lo, uint32_t hi)
{
    return _spacku4(_add2(_unpkhu4(pred), hi), _add2(_unpklu4(pred), lo));
}

/* chroma: the four samples of one plane are bytes 0,2,4,6 of an 8-byte run */
static inline uint32_t ld_plane(const UWORD8 *p) { return _packl4(AAVC_LD4(p + 4), AAVC_LD4(p)); }
static inline void st_plane(UWORD8 *p, uint32_t v)
{
    AAVC_ST4(p, (AAVC_LD4(p) & 0xff00ff00u) | _unpklu4(v));
    AAVC_ST4(p + 4, (AAVC_LD4(p + 4) & 0xff00ff00u) | _unpkhu4(v));
}

void aavc_c64x_iquant_itrans_recon_4x4(WORD16 *pi2_src, UWORD8 *pu1_pred, UWORD8 *pu1_out,
                                       WORD32 pred_strd, WORD32 out_strd,
                                       const UWORD16 *pu2_iscal_mat, const UWORD16 *pu2_weigh_mat,
                                       UWORD32 u4_qp_div_6, WORD16 *pi2_tmp, WORD32 iq_start_idx,
                                       WORD16 *pi2_dc_ld_addr)
{
    uint32_t lo[4], hi[4];
    WORD32 r;
    rows(pi2_src, pu2_iscal_mat, pu2_weigh_mat, u4_qp_div_6, iq_start_idx == 1, pi2_dc_ld_addr, pi2_tmp);
    cols(pi2_tmp, lo, hi);
    for (r = 0; r < 4; r++)
        AAVC_ST4(pu1_out + r * out_strd, recon4(AAVC_LD4(pu1_pred + r * pred_strd), lo[r], hi[r]));
}

void aavc_c64x_iquant_itrans_recon_chroma_4x4(WORD16 *pi2_src, UWORD8 *pu1_pred, UWORD8 *pu1_out,
                                              WORD32 pred_strd, WORD32 out_strd,
                                              const UWORD16 *pu2_iscal_mat,
                                              const UWORD16 *pu2_weigh_mat, UWORD32 u4_qp_div_6,
                                              WORD16 *pi2_tmp, WORD16 *pi2_dc_src)
{
    uint32_t lo[4], hi[4];
    WORD32 r;
    rows(pi2_src, pu2_iscal_mat, pu2_weigh_mat, u4_qp_div_6, 1, pi2_dc_src, pi2_tmp);
    cols(pi2_tmp, lo, hi);
    for (r = 0; r < 4; r++)
        st_plane(pu1_out + r * out_strd, recon4(ld_plane(pu1_pred + r * pred_strd), lo[r], hi[r]));
}

/* DC only: one value added to the whole block (generic keeps it as 16 bits) */
static inline uint32_t dc_lanes(WORD32 q0)
{
    WORD16 m = (WORD16)((q0 + 32) >> 6);
    return (uint32_t)(UWORD16)m * 0x00010001u;
}

void aavc_c64x_iquant_itrans_recon_4x4_dc(WORD16 *pi2_src, UWORD8 *pu1_pred, UWORD8 *pu1_out,
                                          WORD32 pred_strd, WORD32 out_strd,
                                          const UWORD16 *pu2_iscal_mat,
                                          const UWORD16 *pu2_weigh_mat, UWORD32 u4_qp_div_6,
                                          WORD16 *pi2_tmp, WORD32 iq_start_idx,
                                          WORD16 *pi2_dc_ld_addr)
{
    WORD32 rnd = u4_qp_div_6 < 4 ? 1 << (3 - u4_qp_div_6) : 0, r;
    uint32_t m;
    (void)pi2_tmp;
    m = dc_lanes(iq_start_idx == 0
                 ? INVQ(pi2_src[0], pu2_iscal_mat[0], pu2_weigh_mat[0], u4_qp_div_6, rnd)
                 : pi2_dc_ld_addr[0]);
    for (r = 0; r < 4; r++)
        AAVC_ST4(pu1_out + r * out_strd, recon4(AAVC_LD4(pu1_pred + r * pred_strd), m, m));
}

void aavc_c64x_iquant_itrans_recon_chroma_4x4_dc(WORD16 *pi2_src, UWORD8 *pu1_pred,
                                                 UWORD8 *pu1_out, WORD32 pred_strd,
                                                 WORD32 out_strd, const UWORD16 *pu2_iscal_mat,
                                                 const UWORD16 *pu2_weigh_mat,
                                                 UWORD32 u4_qp_div_6, WORD16 *pi2_tmp,
                                                 WORD16 *pi2_dc_src)
{
    uint32_t m = dc_lanes(pi2_dc_src[0]);
    WORD32 r;
    (void)pi2_src;
    (void)pu2_iscal_mat;
    (void)pu2_weigh_mat;
    (void)u4_qp_div_6;
    (void)pi2_tmp;
    for (r = 0; r < 4; r++)
        st_plane(pu1_out + r * out_strd, recon4(ld_plane(pu1_pred + r * pred_strd), m, m));
}
