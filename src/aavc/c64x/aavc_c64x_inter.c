/* Inter-prediction kernels for libavc on the C64x (DM642), our own code.
 * Same prototypes and same output as libavc's generic C (ih264_inter_pred_filters.c);
 * selected in aavc_arch.c. Checked byte-exact on the PC: tools/aavc_host/c64x_test.c. */
#include "ih264_typedefs.h"
#include "aavc_c64x_intrin.h"

/* Plain copy of a wd x ht block (wd 4, 8 or 16). */
void aavc_c64x_inter_pred_luma_copy(UWORD8 *pu1_src, UWORD8 * AAVC_RESTRICT pu1_dst, WORD32 src_strd,
                                    WORD32 dst_strd, WORD32 ht, WORD32 wd, UWORD8 *pu1_tmp,
                                    WORD32 dydx)
{
    WORD32 row;
    (void)pu1_tmp;
    (void)dydx;
    if (wd == 16) {
        for (row = 0; row < ht; row++, pu1_src += src_strd, pu1_dst += dst_strd) {
            aavc_ll a = AAVC_LD8(pu1_src), b = AAVC_LD8(pu1_src + 8);
            AAVC_ST8(pu1_dst, a);
            AAVC_ST8(pu1_dst + 8, b);
        }
    } else if (wd == 8) {
        for (row = 0; row < ht; row++, pu1_src += src_strd, pu1_dst += dst_strd)
            AAVC_ST8(pu1_dst, AAVC_LD8(pu1_src));
    } else if (wd == 4) {
        for (row = 0; row < ht; row++, pu1_src += src_strd, pu1_dst += dst_strd)
            AAVC_ST4(pu1_dst, AAVC_LD4(pu1_src));
    } else {
        WORD32 col;
        for (row = 0; row < ht; row++, pu1_src += src_strd, pu1_dst += dst_strd)
            for (col = 0; col < wd; col++) pu1_dst[col] = pu1_src[col];
    }
}

/* Chroma eighth-pel bilinear on interleaved Cb/Cr (2*wd bytes per row, neighbour at +2):
 *   out = ((8-dx)(8-dy)A + dx(8-dy)B + (8-dx)dy C + dx dy D + 32) >> 6
 * Four output bytes per step: four byte-wise products (mpyu4) summed in 16-bit lanes. The
 * largest sum is 64*255+32 = 16352, so 16-bit lanes never overflow and the result is <= 255. */
void aavc_c64x_inter_pred_chroma(UWORD8 *pu1_src, UWORD8 * AAVC_RESTRICT pu1_dst, WORD32 src_strd,
                                 WORD32 dst_strd, WORD32 dx, WORD32 dy, WORD32 ht, WORD32 wd)
{
    const uint32_t wa = (uint32_t)((8 - dx) * (8 - dy)) * 0x01010101u;
    const uint32_t wb = (uint32_t)(dx * (8 - dy)) * 0x01010101u;
    const uint32_t wc = (uint32_t)((8 - dx) * dy) * 0x01010101u;
    const uint32_t wd4 = (uint32_t)(dx * dy) * 0x01010101u;
    const WORD32 n = 2 * wd;
    WORD32 row, col;

    /* Progressive P prediction reads a different (reference) picture. Integer
       chroma motion, including zero-motion P_SKIP, is an interleaved byte copy. */
    if (!(dx | dy)) {
        aavc_c64x_inter_pred_luma_copy(pu1_src, pu1_dst, src_strd, dst_strd, ht, n, 0, 0);
        return;
    }
    if (!(n & 3) && (!dx || !dy)) {
        /* One fractional axis: two taps, no read of the unused neighbour. */
        const WORD32 delta = dx ? 2 : src_strd;
        const uint32_t w1 = (uint32_t)(dx + dy) * 0x01010101u;
        const uint32_t w0 = 0x08080808u - w1;
        for (row = 0; row < ht; row++, pu1_src += src_strd, pu1_dst += dst_strd) {
            for (col = 0; col < n; col += 4) {
                aavc_ll a = _mpyu4ll(AAVC_LD4(pu1_src + col), w0);
                aavc_ll b = _mpyu4ll(AAVC_LD4(pu1_src + col + delta), w1);
                uint32_t lo = _add2(_loll(a), _loll(b));
                uint32_t hi = _add2(_hill(a), _hill(b));
                lo = _shr2(_add2(lo, 0x00040004u), 3);
                hi = _shr2(_add2(hi, 0x00040004u), 3);
                AAVC_ST4(pu1_dst + col, _spacku4(hi, lo));
            }
        }
        return;
    }
    if (n & 3) {                       /* not used by the decoder; kept for completeness */
        for (row = 0; row < ht; row++, pu1_src += src_strd, pu1_dst += dst_strd)
            for (col = 0; col < n; col++) {
                WORD32 t = (8 - dx) * (8 - dy) * pu1_src[col] + dx * (8 - dy) * pu1_src[col + 2]
                         + (8 - dx) * dy * pu1_src[col + src_strd]
                         + dx * dy * pu1_src[col + src_strd + 2];
                pu1_dst[col] = (UWORD8)((t + 32) >> 6);
            }
        return;
    }
    for (row = 0; row < ht; row++, pu1_src += src_strd, pu1_dst += dst_strd) {
        const UWORD8 *s0 = pu1_src, *s1 = pu1_src + src_strd;
        for (col = 0; col < n; col += 4) {
            aavc_ll pa = _mpyu4ll(AAVC_LD4(s0 + col), wa);
            aavc_ll pb = _mpyu4ll(AAVC_LD4(s0 + col + 2), wb);
            aavc_ll pc = _mpyu4ll(AAVC_LD4(s1 + col), wc);
            aavc_ll pd = _mpyu4ll(AAVC_LD4(s1 + col + 2), wd4);
            uint32_t lo = _add2(_add2(_loll(pa), _loll(pb)), _add2(_loll(pc), _loll(pd)));
            uint32_t hi = _add2(_add2(_hill(pa), _hill(pb)), _add2(_hill(pc), _hill(pd)));
            lo = _shr2(_add2(lo, 0x00200020u), 6);
            hi = _shr2(_add2(hi, 0x00200020u), 6);
            AAVC_ST4(pu1_dst + col, _spacku4(hi, lo));
        }
    }
}
