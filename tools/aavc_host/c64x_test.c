/* c64x_test: each C64x kernel (src/aavc/c64x, intrinsics emulated in C on the PC) against
 * libavc's generic C kernel, random inputs, every block size and fraction; must be byte-exact.
 * Build/run: python tools/aavc_host/build_host.py --test */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ih264_typedefs.h"
#include "ih264_inter_pred_filters.h"
#include "ih264_deblk_edge_filters.h"
#include "ih264_trans_quant_itrans_iquant.h"
#include "ih264_intra_pred_filters.h"
#include "ih264_padding.h"

void aavc_c64x_inter_pred_luma_copy(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32, WORD32, UWORD8 *, WORD32);
void aavc_c64x_inter_pred_chroma(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32, WORD32, WORD32, WORD32);
typedef void lfn(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32, WORD32, UWORD8 *, WORD32);
lfn aavc_c64x_inter_pred_luma_horz, aavc_c64x_inter_pred_luma_vert, aavc_c64x_inter_pred_luma_horz_qpel,
    aavc_c64x_inter_pred_luma_vert_qpel, aavc_c64x_inter_pred_luma_horz_qpel_vert_qpel,
    aavc_c64x_inter_pred_luma_horz_hpel_vert_hpel, aavc_c64x_inter_pred_luma_horz_qpel_vert_hpel,
    aavc_c64x_inter_pred_luma_horz_hpel_vert_qpel;
/* the decoder's table: index = dydx (y quarter * 4 + x quarter); slot 0 is the copy */
static lfn *const gen[16] = {ih264_inter_pred_luma_copy, ih264_inter_pred_luma_horz_qpel,
    ih264_inter_pred_luma_horz, ih264_inter_pred_luma_horz_qpel, ih264_inter_pred_luma_vert_qpel,
    ih264_inter_pred_luma_horz_qpel_vert_qpel, ih264_inter_pred_luma_horz_hpel_vert_qpel,
    ih264_inter_pred_luma_horz_qpel_vert_qpel, ih264_inter_pred_luma_vert,
    ih264_inter_pred_luma_horz_qpel_vert_hpel, ih264_inter_pred_luma_horz_hpel_vert_hpel,
    ih264_inter_pred_luma_horz_qpel_vert_hpel, ih264_inter_pred_luma_vert_qpel,
    ih264_inter_pred_luma_horz_qpel_vert_qpel, ih264_inter_pred_luma_horz_hpel_vert_qpel,
    ih264_inter_pred_luma_horz_qpel_vert_qpel};
static lfn *const our[16] = {aavc_c64x_inter_pred_luma_copy, aavc_c64x_inter_pred_luma_horz_qpel,
    aavc_c64x_inter_pred_luma_horz, aavc_c64x_inter_pred_luma_horz_qpel, aavc_c64x_inter_pred_luma_vert_qpel,
    aavc_c64x_inter_pred_luma_horz_qpel_vert_qpel, aavc_c64x_inter_pred_luma_horz_hpel_vert_qpel,
    aavc_c64x_inter_pred_luma_horz_qpel_vert_qpel, aavc_c64x_inter_pred_luma_vert,
    aavc_c64x_inter_pred_luma_horz_qpel_vert_hpel, aavc_c64x_inter_pred_luma_horz_hpel_vert_hpel,
    aavc_c64x_inter_pred_luma_horz_qpel_vert_hpel, aavc_c64x_inter_pred_luma_vert_qpel,
    aavc_c64x_inter_pred_luma_horz_qpel_vert_qpel, aavc_c64x_inter_pred_luma_horz_hpel_vert_qpel,
    aavc_c64x_inter_pred_luma_horz_qpel_vert_qpel};
static UWORD8 tmp0[4096], tmp1[4096];

static int fails, deblk_changed;
typedef void dfn4(UWORD8 *, WORD32, WORD32, WORD32);
typedef void dfnl(UWORD8 *, WORD32, WORD32, WORD32, UWORD32, const UWORD8 *);
typedef void dfc4(UWORD8 *, WORD32, WORD32, WORD32, WORD32, WORD32);
typedef void dfcl(UWORD8 *, WORD32, WORD32, WORD32, WORD32, WORD32, UWORD32, const UWORD8 *, const UWORD8 *);
dfn4 aavc_c64x_deblk_luma_horz_bs4, aavc_c64x_deblk_luma_vert_bs4;
dfnl aavc_c64x_deblk_luma_horz_bslt4, aavc_c64x_deblk_luma_vert_bslt4;
dfc4 aavc_c64x_deblk_chroma_horz_bs4, aavc_c64x_deblk_chroma_vert_bs4;
dfcl aavc_c64x_deblk_chroma_horz_bslt4, aavc_c64x_deblk_chroma_vert_bslt4;

/* deblocking: smooth picture plus small noise and a step at the edge, so that every branch
 * of the filters is taken; whole buffer compared */
#define DS 48
static UWORD8 b0[DS * DS], b1[DS * DS];
static int deblk_cases(void)
{
    int it, f, n = 0;
    for (it = 0; it < 20000; it++) {
        int i, x, y, base = rand() % 256, step = rand() % 40 - 20, noise = 1 + rand() % 12;
        int alpha = rand() % 256, beta = rand() % 19, a2 = rand() % 256, b2 = rand() % 19;
        UWORD32 bs = 0;
        UWORD8 tab[5] = {0, (UWORD8)(rand() % 26), (UWORD8)(rand() % 26), (UWORD8)(rand() % 26), 0};
        UWORD8 tab2[5] = {0, (UWORD8)(rand() % 26), (UWORD8)(rand() % 26), (UWORD8)(rand() % 26), 0};
        int vert = rand() & 1;
        for (i = 0; i < 4; i++) bs = bs << 8 | (UWORD32)(rand() % 4);
        for (y = 0; y < DS; y++)
            for (x = 0; x < DS; x++) {
                int v = base + rand() % (2 * noise + 1) - noise + ((vert ? x : y) >= 16 ? step : 0);
                b0[y * DS + x] = (UWORD8)(v < 0 ? 0 : v > 255 ? 255 : v);
            }
        if (rand() % 8 == 0) for (i = 0; i < DS * DS; i++) b0[i] = (UWORD8)rand();
        for (f = 0; f < 4; f++) {
            UWORD8 *e0 = b0 + 16 * DS + 16, *e1 = b1 + 16 * DS + 16;
            memcpy(b1, b0, sizeof b0);
            {
                static UWORD8 keep[DS * DS];
                memcpy(keep, b0, sizeof b0);
                if (f == 0) {
                    (vert ? ih264_deblk_luma_vert_bs4 : ih264_deblk_luma_horz_bs4)(e0, DS, alpha, beta);
                    (vert ? aavc_c64x_deblk_luma_vert_bs4 : aavc_c64x_deblk_luma_horz_bs4)(e1, DS, alpha, beta);
                } else if (f == 1) {
                    (vert ? ih264_deblk_luma_vert_bslt4 : ih264_deblk_luma_horz_bslt4)(e0, DS, alpha, beta, bs, tab);
                    (vert ? aavc_c64x_deblk_luma_vert_bslt4 : aavc_c64x_deblk_luma_horz_bslt4)(e1, DS, alpha, beta, bs, tab);
                } else if (f == 2) {
                    (vert ? ih264_deblk_chroma_vert_bs4 : ih264_deblk_chroma_horz_bs4)(e0, DS, alpha, beta, a2, b2);
                    (vert ? aavc_c64x_deblk_chroma_vert_bs4 : aavc_c64x_deblk_chroma_horz_bs4)(e1, DS, alpha, beta, a2, b2);
                } else {
                    (vert ? ih264_deblk_chroma_vert_bslt4 : ih264_deblk_chroma_horz_bslt4)(e0, DS, alpha, beta, a2, b2, bs, tab, tab2);
                    (vert ? aavc_c64x_deblk_chroma_vert_bslt4 : aavc_c64x_deblk_chroma_horz_bslt4)(e1, DS, alpha, beta, a2, b2, bs, tab, tab2);
                }
                if (memcmp(b0, b1, sizeof b0) && fails++ < 10)
                    printf("FAIL deblk f%d vert %d alpha %d beta %d bs %08x\n", f, vert, alpha, beta, (unsigned)bs);
                deblk_changed += memcmp(b0, keep, sizeof b0) != 0;
                memcpy(b0, keep, sizeof b0);
            }
            n++;
        }
    }
    return n;
}

typedef void iqfn(WORD16 *, UWORD8 *, UWORD8 *, WORD32, WORD32, const UWORD16 *, const UWORD16 *,
                  UWORD32, WORD16 *, WORD32, WORD16 *);
typedef void iqcfn(WORD16 *, UWORD8 *, UWORD8 *, WORD32, WORD32, const UWORD16 *, const UWORD16 *,
                   UWORD32, WORD16 *, WORD16 *);
iqfn aavc_c64x_iquant_itrans_recon_4x4, aavc_c64x_iquant_itrans_recon_4x4_dc;
iqcfn aavc_c64x_iquant_itrans_recon_chroma_4x4, aavc_c64x_iquant_itrans_recon_chroma_4x4_dc;

/* inverse transform: random levels (mostly small, sometimes large), scales and qp */
static int itrans_cases(void)
{
    static UWORD8 pred[16 * 8], o0[16 * 8], o1[16 * 8];
    WORD16 src[16], t0[16], t1[16], dc[1];
    UWORD16 is[16], ws[16];
    int it, i, f, n = 0;
    for (it = 0; it < 100000; it++) {
        int big = rand() % 8 == 0;
        UWORD32 qp = rand() % 9;
        int iq1 = rand() & 1;
        for (i = 0; i < 16; i++) {
            src[i] = (WORD16)(big ? rand() % 4096 - 2048 : (rand() % 4 ? 0 : rand() % 41 - 20));
            is[i] = (UWORD16)(10 + rand() % 16);
            ws[i] = (UWORD16)(rand() % 4 ? 16 : 1 + rand() % 255);
        }
        dc[0] = (WORD16)(big ? rand() % 65536 - 32768 : rand() % 2001 - 1000);
        for (i = 0; i < (int)sizeof pred; i++) pred[i] = (UWORD8)rand();
        for (f = 0; f < 4; f++) {
            for (i = 0; i < (int)sizeof o0; i++) o0[i] = o1[i] = (UWORD8)(i * 7);
            memset(t0, 0, sizeof t0);
            memset(t1, 0, sizeof t1);
            if (f == 0) {
                ih264_iquant_itrans_recon_4x4(src, pred, o0, 16, 16, is, ws, qp, t0, iq1, dc);
                aavc_c64x_iquant_itrans_recon_4x4(src, pred, o1, 16, 16, is, ws, qp, t1, iq1, dc);
            } else if (f == 1) {
                ih264_iquant_itrans_recon_4x4_dc(src, pred, o0, 16, 16, is, ws, qp, t0, iq1, dc);
                aavc_c64x_iquant_itrans_recon_4x4_dc(src, pred, o1, 16, 16, is, ws, qp, t1, iq1, dc);
            } else if (f == 2) {
                ih264_iquant_itrans_recon_chroma_4x4(src, pred + 1, o0 + 1, 16, 16, is, ws, qp, t0, dc);
                aavc_c64x_iquant_itrans_recon_chroma_4x4(src, pred + 1, o1 + 1, 16, 16, is, ws, qp, t1, dc);
            } else {
                ih264_iquant_itrans_recon_chroma_4x4_dc(src, pred, o0, 16, 16, is, ws, qp, t0, dc);
                aavc_c64x_iquant_itrans_recon_chroma_4x4_dc(src, pred, o1, 16, 16, is, ws, qp, t1, dc);
            }
            if (memcmp(o0, o1, sizeof o0) && fails++ < 10)
                printf("FAIL itrans f%d qp %u big %d\n", f, (unsigned)qp, big);
            n++;
        }
    }
    return n;
}

typedef void ipfn(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32);
ipfn aavc_c64x_intra_pred_luma_16x16_mode_vert, aavc_c64x_intra_pred_luma_16x16_mode_horz,
    aavc_c64x_intra_pred_luma_16x16_mode_dc, aavc_c64x_intra_pred_luma_16x16_mode_plane,
    aavc_c64x_intra_pred_luma_4x4_mode_vert, aavc_c64x_intra_pred_luma_4x4_mode_horz,
    aavc_c64x_intra_pred_luma_4x4_mode_dc, aavc_c64x_intra_pred_chroma_8x8_mode_vert,
    aavc_c64x_intra_pred_chroma_8x8_mode_horz, aavc_c64x_intra_pred_chroma_8x8_mode_plane;
typedef void padfn(UWORD8 *, WORD32, WORD32, WORD32);
padfn aavc_c64x_pad_top, aavc_c64x_pad_bottom, aavc_c64x_pad_left_luma, aavc_c64x_pad_right_luma,
    aavc_c64x_pad_left_chroma, aavc_c64x_pad_right_chroma;

/* intra prediction (random neighbours, every availability) and padding */
static int intra_pad_cases(void)
{
    static ipfn *const g[10] = {ih264_intra_pred_luma_16x16_mode_vert, ih264_intra_pred_luma_16x16_mode_horz,
        ih264_intra_pred_luma_16x16_mode_dc, ih264_intra_pred_luma_16x16_mode_plane,
        ih264_intra_pred_luma_4x4_mode_vert, ih264_intra_pred_luma_4x4_mode_horz,
        ih264_intra_pred_luma_4x4_mode_dc, ih264_intra_pred_chroma_8x8_mode_vert,
        ih264_intra_pred_chroma_8x8_mode_horz, ih264_intra_pred_chroma_8x8_mode_plane};
    static ipfn *const o[10] = {aavc_c64x_intra_pred_luma_16x16_mode_vert, aavc_c64x_intra_pred_luma_16x16_mode_horz,
        aavc_c64x_intra_pred_luma_16x16_mode_dc, aavc_c64x_intra_pred_luma_16x16_mode_plane,
        aavc_c64x_intra_pred_luma_4x4_mode_vert, aavc_c64x_intra_pred_luma_4x4_mode_horz,
        aavc_c64x_intra_pred_luma_4x4_mode_dc, aavc_c64x_intra_pred_chroma_8x8_mode_vert,
        aavc_c64x_intra_pred_chroma_8x8_mode_horz, aavc_c64x_intra_pred_chroma_8x8_mode_plane};
    static padfn *const gp[6] = {ih264_pad_top, ih264_pad_bottom, ih264_pad_left_luma, ih264_pad_right_luma,
        ih264_pad_left_chroma, ih264_pad_right_chroma};
    static padfn *const op[6] = {aavc_c64x_pad_top, aavc_c64x_pad_bottom, aavc_c64x_pad_left_luma,
        aavc_c64x_pad_right_luma, aavc_c64x_pad_left_chroma, aavc_c64x_pad_right_chroma};
    static UWORD8 nb[64], p0[96 * 96], p1[96 * 96];
    int it, f, i, n = 0;
    for (it = 0; it < 30000; it++) {
        int flat = rand() % 4 == 0, base = rand() % 256, avail = rand() & 0x1f;
        for (i = 0; i < 64; i++) nb[i] = (UWORD8)(flat ? base + rand() % 5 : rand());
        for (f = 0; f < 10; f++) {
            memset(p0, 0x33, 40 * 24);
            memset(p1, 0x33, 40 * 24);
            g[f](nb, p0 + 1, 0, 24, avail);
            o[f](nb, p1 + 1, 0, 24, avail);
            if (memcmp(p0, p1, 40 * 24) && fails++ < 10) printf("FAIL intra %d avail %x\n", f, avail);
            n++;
        }
    }
    for (it = 0; it < 2000; it++) {
        int wd = 8 + 2 * (rand() % 28), pad = 2 * (rand() % 17), ht = 1 + rand() % 20;
        for (i = 0; i < (int)sizeof p0; i++) p0[i] = (UWORD8)rand();
        for (f = 0; f < 6; f++) {
            UWORD8 *s0 = p0 + 40 * 96 + 36, *s1 = p1 + 40 * 96 + 36;
            static UWORD8 keep[96 * 96];
            memcpy(keep, p0, sizeof p0);
            memcpy(p1, p0, sizeof p0);
            if (f == 1) { s0 += 8 * 96; s1 += 8 * 96; }
            gp[f](s0, 96, f < 2 ? wd : ht, pad);
            op[f](s1, 96, f < 2 ? wd : ht, pad);
            if (memcmp(p0, p1, sizeof p0) && fails++ < 10) printf("FAIL pad %d wd %d pad %d\n", f, wd, pad);
            memcpy(p0, keep, sizeof p0);
            n++;
        }
    }
    return n;
}

#define STRD 64
static UWORD8 src[STRD * 40], d0[STRD * 40], d1[STRD * 40];

static void fill(void)
{
    int i;
    for (i = 0; i < (int)sizeof src; i++) src[i] = (UWORD8)rand();
    if (rand() & 1) for (i = 0; i < (int)sizeof src; i++) src[i] |= 0xf0;   /* near-white */
    memset(d0, 0x5a, sizeof d0);
    memset(d1, 0x5a, sizeof d1);
}

static void check(const char *what, int a, int b, int c, int d)
{
    if (memcmp(d0, d1, sizeof d0)) {
        if (fails++ < 10) printf("FAIL %s %d %d %d %d\n", what, a, b, c, d);
    }
}

int main(void)
{
    static const int sz[] = {2, 4, 8, 16};
    int it, i, j, dx, dy;
    long n = 0;
    srand(1);
    for (it = 0; it < 200; it++)
        for (i = 0; i < 4; i++)
            for (j = 0; j < 4; j++) {
                int off = rand() % 8;            /* unaligned sources and destinations */
                int doff = rand() % 8;
                if (sz[i] >= 4 && sz[j] >= 4) {
                    int k;
                    UWORD8 *s0 = src + 3 * STRD + 8 + off;     /* room for the 6-tap's reach */
                    for (k = 0; k < 16; k++) {
                        fill();
                        gen[k](s0, d0 + doff, STRD, STRD, sz[j], sz[i], tmp0, k);
                        our[k](s0, d1 + doff, STRD, STRD, sz[j], sz[i], tmp1, k);
                        check("luma", k, sz[i], sz[j], off);
                        n++;
                    }
                }
                for (dx = 0; dx < 8; dx++)
                    for (dy = 0; dy < 8; dy++) {
                        fill();
                        ih264_inter_pred_chroma(src + off, d0 + doff, STRD, STRD, dx, dy, sz[j], sz[i]);
                        aavc_c64x_inter_pred_chroma(src + off, d1 + doff, STRD, STRD, dx, dy, sz[j], sz[i]);
                        check("chroma", dx, dy, sz[i], sz[j]);
                        n++;
                    }
            }
    n += deblk_cases();
    n += itrans_cases();
    n += intra_pad_cases();
    printf("deblocking: %d cases changed the picture\n", deblk_changed);
    printf("%ld cases, %d failures\n", n, fails);
    return fails != 0;
}
