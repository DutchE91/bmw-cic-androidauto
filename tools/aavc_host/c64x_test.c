/* c64x_test: each C64x kernel (src/aavc/c64x, intrinsics emulated in C on the PC) against
 * libavc's generic C kernel, random inputs, every block size and fraction; must be byte-exact.
 * Build/run: python tools/aavc_host/build_host.py --test */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ih264_typedefs.h"
#include "ih264_inter_pred_filters.h"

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

#define STRD 64
static UWORD8 src[STRD * 40], d0[STRD * 40], d1[STRD * 40];
static int fails;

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
    printf("%ld cases, %d failures\n", n, fails);
    return fails != 0;
}
