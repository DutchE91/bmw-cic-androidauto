/*
 * c64avc_cavlc.inc: CAVLC macroblock layer (Baseline / Main without CABAC: Android Auto's stream). Our addition to
 * c64avc (cic-aa-plugin); included at the end of c64avc_cabac.c so it shares the MB helpers there (mb_reset,
 * fill_ref / fill_mv, MV prediction, intra mode neighbours, QP). Produces the same c64avc_mb_t as the CABAC parser,
 * so reconstruction, deblocking and the DPB are unchanged.
 *
 * Bit reader: the CABAC engine state in dec->cabac is reused (the two are never active in the same slice):
 * ptr / end as the CABAC engine (dec_bs_refill moves them), low = the next bits, left-justified, bits_left = how
 * many of them are valid. Bytes past end read as 0 and set overflow once consumed.
 * Neighbour total_coeff (nC, 9.2.1): kept in the MB's and the neighbours' mvd_abs bytes, which only CABAC uses:
 * mb->mvd_abs[r][0] = TotalCoeff of luma 4x4 r (raster), and in [k][1] the chroma blocks on the right column / bottom
 * row: k 3 = Cb1, 7 = Cb3, 11 = Cr1, 12 = Cb2, 13 = Cb3, 14 = Cr2, 15 = Cr3. c64avc_cavlc_store_nc() copies the
 * edges to left_mb / next_top after dec_update_mb_state(): luma in mvd_abs[i][0], chroma in mvd_abs[i][1] as
 * left {Cb1, Cb3, Cr1, Cr3}, top {Cb2, Cb3, Cr2, Cr3}.
 * Not supported (C64AVC_ERR_UNSUPPORTED): transform_size_8x8 with CAVLC (High CAVLC), which Baseline never uses.
 */

/* ---------------- bit reader ---------------- */
#define CV_SKIP_STATE(c) (*(int32_t *)(void *)&(c)->ctx[0])   /* mb_skip_run state, see c64avc_cavlc_mb() */

static void cv_fill(c64avc_cabac_t *c)
{
    while (c->bits_left <= 24) {
        uint32_t b = 0u;
        if (c->ptr < c->end) {
            b = *c->ptr;
        }
        c->ptr++;
        c->low |= b << (24 - c->bits_left);
        c->bits_left += 8;
    }
}

static uint32_t cv_peek(c64avc_cabac_t *c, int n)       /* n 1..25 */
{
    if (c->bits_left < n) {
        cv_fill(c);
    }
    return c->low >> (32 - n);
}

static void cv_skip(c64avc_cabac_t *c, int n)
{
    if (c->bits_left < n) {
        cv_fill(c);
    }
    c->low <<= n;
    c->bits_left -= n;
    if (c->ptr > c->end && (int32_t)(c->ptr - c->end) * 8 > c->bits_left) {
        c->overflow = 1;
    }
}

static uint32_t cv_u(c64avc_cabac_t *c, int n)          /* n 0..25 */
{
    uint32_t v;
    if (!n) {
        return 0u;
    }
    v = cv_peek(c, n);
    cv_skip(c, n);
    return v;
}

static uint32_t cv_ue(c64avc_cabac_t *c)
{
    int z = 0;
    while (!cv_u(c, 1)) {
        if (++z > 31) {
            c->overflow = 1;
            return 0u;
        }
    }
    if (z > 16) {
        uint32_t hi = cv_u(c, z - 16);
        return ((1u << z) - 1u) + ((hi << 16) | cv_u(c, 16));
    }
    return ((1u << z) - 1u) + cv_u(c, z);
}

static int32_t cv_se(c64avc_cabac_t *c)
{
    uint32_t k = cv_ue(c);
    return (k & 1u) ? (int32_t)((k + 1u) >> 1) : -(int32_t)(k >> 1);
}

/* Leading zeros (level_prefix, 9.2.2.1), up to 32 */
static int cv_zeros(c64avc_cabac_t *c)
{
    int z = 0;
    while (!cv_u(c, 1)) {
        if (++z > 32) {
            c->overflow = 1;
            return z;
        }
    }
    return z;
}

/* Slice data starts at byte p (RBSP) + bit_off bits */
void c64avc_cavlc_init(c64avc_dec_t *dec, const c64avc_pps_t *pps, const uint8_t *p, const uint8_t *end, int bit_off)
{
    c64avc_cabac_t *c = &dec->cabac;
    c->ptr = p;
    c->end = end;
    c->low = 0u;
    c->bits_left = 0;
    c->overflow = 0;
    cv_skip(c, bit_off);
    CV_SKIP_STATE(c) = -1;
    c64avc_cabac_slice_start(dec, pps);
}

/* Bits consumed from buffer start b (for more_rbsp_data) */
uint32_t c64avc_cavlc_bitpos(const c64avc_dec_t *dec, const uint8_t *b)
{
    const c64avc_cabac_t *c = &dec->cabac;
    return (uint32_t)(c->ptr - b) * 8u - (uint32_t)c->bits_left;
}

#if defined(_TMS320C6X)
/* the CAVLC tables stay in SDRAM (blob_c64avc.cmd): c64avc_cabac.obj's .const is L2CONST, which is full */
#pragma DATA_SECTION(cv_ct_len, ".cavlc_const")
#pragma DATA_SECTION(cv_ct_bits, ".cavlc_const")
#pragma DATA_SECTION(cv_ctdc_len, ".cavlc_const")
#pragma DATA_SECTION(cv_ctdc_bits, ".cavlc_const")
#pragma DATA_SECTION(cv_tz_len, ".cavlc_const")
#pragma DATA_SECTION(cv_tz_bits, ".cavlc_const")
#pragma DATA_SECTION(cv_tzdc_len, ".cavlc_const")
#pragma DATA_SECTION(cv_tzdc_bits, ".cavlc_const")
#pragma DATA_SECTION(cv_rb_len, ".cavlc_const")
#pragma DATA_SECTION(cv_rb_bits, ".cavlc_const")
#pragma DATA_SECTION(cv_cbp_intra, ".cavlc_const")
#pragma DATA_SECTION(cv_cbp_inter, ".cavlc_const")
#pragma DATA_SECTION(cv_ident16, ".cavlc_const")
#pragma DATA_SECTION(cv_z2r, ".cavlc_const")
#pragma DATA_SECTION(cv_ptype, ".cavlc_const")
#pragma DATA_SECTION(cv_ipos, ".cavlc_const")
#endif

/* ---------------- VLC tables (Tables 9-5, 9-7, 9-8, 9-9, 9-10) ---------------- */
/* coeff_token: index 4 * TotalCoeff + TrailingOnes; [nC class: 0..1, 2..3, 4..7, >= 8] */
static const uint8_t cv_ct_len[4][68] = {
    { 1, 0, 0, 0,  6, 2, 0, 0,  8, 6, 3, 0,  9, 8, 7, 5, 10, 9, 8, 6, 11,10, 9, 7, 13,11,10, 8, 13,13,11, 9,
     13,13,13,10, 14,14,13,11, 14,14,14,13, 15,15,14,14, 15,15,15,14, 16,15,15,15, 16,16,16,15, 16,16,16,16,
     16,16,16,16 },
    { 2, 0, 0, 0,  6, 2, 0, 0,  6, 5, 3, 0,  7, 6, 6, 4,  8, 6, 6, 4,  8, 7, 7, 5,  9, 8, 8, 6, 11, 9, 9, 6,
     11,11,11, 7, 12,11,11, 9, 12,12,12,11, 12,12,12,11, 13,13,13,12, 13,13,13,13, 13,14,13,13, 14,14,14,13,
     14,14,14,14 },
    { 4, 0, 0, 0,  6, 4, 0, 0,  6, 5, 4, 0,  6, 5, 5, 4,  7, 5, 5, 4,  7, 5, 5, 4,  7, 6, 6, 4,  7, 6, 6, 4,
      8, 7, 7, 5,  8, 8, 7, 6,  9, 8, 8, 7,  9, 9, 8, 8,  9, 9, 9, 8, 10, 9, 9, 9, 10,10,10,10, 10,10,10,10,
     10,10,10,10 },
    { 6, 0, 0, 0,  6, 6, 0, 0,  6, 6, 6, 0,  6, 6, 6, 6,  6, 6, 6, 6,  6, 6, 6, 6,  6, 6, 6, 6,  6, 6, 6, 6,
      6, 6, 6, 6,  6, 6, 6, 6,  6, 6, 6, 6,  6, 6, 6, 6,  6, 6, 6, 6,  6, 6, 6, 6,  6, 6, 6, 6,  6, 6, 6, 6,
      6, 6, 6, 6 }
};
static const uint8_t cv_ct_bits[4][68] = {
    { 1, 0, 0, 0,  5, 1, 0, 0,  7, 4, 1, 0,  7, 6, 5, 3,  7, 6, 5, 3,  7, 6, 5, 4, 15, 6, 5, 4, 11,14, 5, 4,
      8,10,13, 4, 15,14, 9, 4, 11,10,13,12, 15,14, 9,12, 11,10,13, 8, 15, 1, 9,12, 11,14,13, 8,  7,10, 9,12,
      4, 6, 5, 8 },
    { 3, 0, 0, 0, 11, 2, 0, 0,  7, 7, 3, 0,  7,10, 9, 5,  7, 6, 5, 4,  4, 6, 5, 6,  7, 6, 5, 8, 15, 6, 5, 4,
     11,14,13, 4, 15,10, 9, 4, 11,14,13,12,  8,10, 9, 8, 15,14,13,12, 11,10, 9,12,  7,11, 6, 8,  9, 8,10, 1,
      7, 6, 5, 4 },
    {15, 0, 0, 0, 15,14, 0, 0, 11,15,13, 0,  8,12,14,12, 15,10,11,11, 11, 8, 9,10,  9,14,13, 9,  8,10, 9, 8,
     15,14,13,13, 11,14,10,12, 15,10,13,12, 11,14, 9,12,  8,10,13, 8, 13, 7, 9,12,  9,12,11,10,  5, 8, 7, 6,
      1, 4, 3, 2 },
    { 3, 0, 0, 0,  0, 1, 0, 0,  4, 5, 6, 0,  8, 9,10,11, 12,13,14,15, 16,17,18,19, 20,21,22,23, 24,25,26,27,
     28,29,30,31, 32,33,34,35, 36,37,38,39, 40,41,42,43, 44,45,46,47, 48,49,50,51, 52,53,54,55, 56,57,58,59,
     60,61,62,63 }
};
/* nC == -1 (chroma DC, 4:2:0): TotalCoeff 0..4 */
static const uint8_t cv_ctdc_len[20] = { 2, 0, 0, 0, 6, 1, 0, 0, 6, 6, 3, 0, 6, 7, 7, 6, 6, 8, 8, 7 };
static const uint8_t cv_ctdc_bits[20] = { 1, 0, 0, 0, 7, 1, 0, 0, 4, 6, 1, 0, 3, 3, 2, 5, 2, 3, 2, 0 };

/* total_zeros, tzVlcIndex = TotalCoeff 1..15 (row tc - 1), value = column */
static const uint8_t cv_tz_len[15][16] = {
    {1,3,3,4,4,5,5,6,6,7,7,8,8,9,9,9}, {3,3,3,3,3,4,4,4,4,5,5,6,6,6,6}, {4,3,3,3,4,4,3,3,4,5,5,6,5,6},
    {5,3,4,4,3,3,3,4,3,4,5,5,5}, {4,4,4,3,3,3,3,3,4,5,4,5}, {6,5,3,3,3,3,3,3,4,3,6}, {6,5,3,3,3,2,3,4,3,6},
    {6,4,5,3,2,2,3,3,6}, {6,6,4,2,2,3,2,5}, {5,5,3,2,2,2,4}, {4,4,3,3,1,3}, {4,4,2,1,3}, {3,3,1,2}, {2,2,1}, {1,1}
};
static const uint8_t cv_tz_bits[15][16] = {
    {1,3,2,3,2,3,2,3,2,3,2,3,2,3,2,1}, {7,6,5,4,3,5,4,3,2,3,2,3,2,1,0}, {5,7,6,5,4,3,4,3,2,3,2,1,1,0},
    {3,7,5,4,6,5,4,3,3,2,2,1,0}, {5,4,3,7,6,5,4,3,2,1,1,0}, {1,1,7,6,5,4,3,2,1,1,0}, {1,1,5,4,3,3,2,1,1,0},
    {1,1,1,3,3,2,2,1,0}, {1,0,1,3,2,1,1,1}, {1,0,1,3,2,1,1}, {0,1,1,2,1,3}, {0,1,1,1,1}, {0,1,1,1}, {0,1,1}, {0,1}
};
/* chroma DC (4:2:0) total_zeros, TotalCoeff 1..3 */
static const uint8_t cv_tzdc_len[3][4] = { {1,2,3,3}, {1,2,2,0}, {1,1,0,0} };
static const uint8_t cv_tzdc_bits[3][4] = { {1,1,1,0}, {1,1,0,0}, {1,0,0,0} };
/* run_before, zerosLeft 1..6 and > 6 (row 6) */
static const uint8_t cv_rb_len[7][15] = {
    {1,1}, {1,2,2}, {2,2,2,2}, {2,2,2,3,3}, {2,2,3,3,3,3}, {2,3,3,3,3,3,3}, {3,3,3,3,3,3,3,4,5,6,7,8,9,10,11}
};
static const uint8_t cv_rb_bits[7][15] = {
    {1,0}, {1,1,0}, {3,2,1,0}, {3,2,1,1,0}, {3,2,3,2,1,0}, {3,0,1,3,2,5,4}, {7,6,5,4,3,2,1,1,1,1,1,1,1,1,1}
};

/* Decode one VLC of n entries from (len, bits); -1 if none matches */
static int cv_vlc(c64avc_cabac_t *c, const uint8_t *len, const uint8_t *bits, int n, int maxlen)
{
    const uint32_t w = cv_peek(c, maxlen);
    int i;
    for (i = 0; i < n; i++) {
        const int l = len[i];
        if (l && (w >> (maxlen - l)) == bits[i]) {
            cv_skip(c, l);
            return i;
        }
    }
    return -1;
}

/* coded_block_pattern me(v), ChromaArrayType 1 (Table 9-4): codeNum -> cbp, intra (I_NxN) and inter */
static const uint8_t cv_cbp_intra[48] = {
    47,31,15, 0,23,27,29,30, 7,11,13,14,39,43,45,46,16, 3, 5,10,12,19,21,26,28,35,37,42,44, 1, 2, 4,
     8,17,18,20,24, 6, 9,22,25,32,33,34,36,40,38,41 };
static const uint8_t cv_cbp_inter[48] = {
     0,16, 1, 2, 4, 8,32, 3, 5,10,12,15,47, 7,11,13,14, 6, 9,31,35,37,42,44,33,34,36,40,39,43,45,46,
    17,18,20,24,19,21,26,28,23,27,29,30,22,25,38,41 };

/*
 * residual_block_cavlc (7.3.5.3.2, 9.2): nC (-1 for chroma DC), maxNumCoeff, startIdx (1 for AC blocks), the
 * coefficients at raster positions scan[startIdx + k] of dst (cleared first when coded). Returns TotalCoeff or < 0.
 */
static int cv_block(c64avc_cabac_t *c, int nc, int max, int start, const uint8_t *scan, int16_t *dst, int nzero)
{
    int tc, t1, i, k, zeros_left, suffix, coeff;
    int level[16], run[16];
    if (nc < 0) {
        k = cv_vlc(c, cv_ctdc_len, cv_ctdc_bits, 20, 8);
    } else {
        const int cls = (nc < 2) ? 0 : (nc < 4) ? 1 : (nc < 8) ? 2 : 3;
        k = cv_vlc(c, cv_ct_len[cls], cv_ct_bits[cls], 68, 16);
    }
    if (k < 0) {
        return C64AVC_ERR_BITSTREAM;
    }
    tc = k >> 2;
    t1 = k & 3;
    if (!tc) {
        return 0;
    }
    if (tc > max) {
        return C64AVC_ERR_BITSTREAM;
    }
    /* levels, highest frequency first */
    for (i = 0; i < t1; i++) {
        level[i] = cv_u(c, 1) ? -1 : 1;
    }
    suffix = (tc > 10 && t1 < 3) ? 1 : 0;
    for (; i < tc; i++) {
        const int prefix = cv_zeros(c);
        int code, size;
        if (prefix > 31) {
            return C64AVC_ERR_BITSTREAM;
        }
        code = ((prefix < 15) ? prefix : 15) << suffix;
        size = (prefix == 14 && suffix == 0) ? 4 : (prefix >= 15) ? prefix - 3 : suffix;
        if (size > 0) {
            if (size > 25) {
                return C64AVC_ERR_BITSTREAM;
            }
            code += (int)cv_u(c, size);
        }
        if (prefix >= 15 && suffix == 0) {
            code += 15;
        }
        if (prefix >= 16) {
            code += (1 << (prefix - 3)) - 4096;
        }
        if (i == t1 && t1 < 3) {
            code += 2;
        }
        level[i] = (code & 1) ? (-code - 1) >> 1 : (code + 2) >> 1;
        if (suffix == 0) {
            suffix = 1;
        }
        if ((level[i] < 0 ? -level[i] : level[i]) > (3 << (suffix - 1)) && suffix < 6) {
            suffix++;
        }
    }
    /* total_zeros, run_before */
    if (tc < max) {
        int tz;
        if (nc < 0) {
            tz = cv_vlc(c, cv_tzdc_len[tc - 1], cv_tzdc_bits[tc - 1], 4, 3);
        } else {
            tz = cv_vlc(c, cv_tz_len[tc - 1], cv_tz_bits[tc - 1], 16, 9);
        }
        if (tz < 0 || tz + tc > max) {
            return C64AVC_ERR_BITSTREAM;
        }
        zeros_left = tz;
    } else {
        zeros_left = 0;
    }
    for (i = 0; i < tc - 1; i++) {
        if (zeros_left > 0) {
            const int row = (zeros_left > 6) ? 6 : zeros_left - 1;
            const int r = cv_vlc(c, cv_rb_len[row], cv_rb_bits[row], 15, 11);
            if (r < 0 || r > zeros_left) {
                return C64AVC_ERR_BITSTREAM;
            }
            run[i] = r;
            zeros_left -= r;
        } else {
            run[i] = 0;
        }
    }
    run[tc - 1] = zeros_left;
    for (k = 0; k < nzero; k++) {
        dst[k] = 0;
    }
    coeff = -1;
    for (i = tc - 1; i >= 0; i--) {
        coeff += run[i] + 1;
        dst[scan[start + coeff]] = (int16_t)level[i];
    }
    return c->overflow ? C64AVC_ERR_BITSTREAM : tc;
}

static const uint8_t cv_ident16[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
/* luma 4x4 blocks in z-scan (blkIdx) order -> raster */
static const uint8_t cv_z2r[16] = { 0, 1, 4, 5, 2, 3, 6, 7, 8, 9, 12, 13, 10, 11, 14, 15 };

static const uint8_t cv_ptype[5] = { MB_P_16x16, MB_P_16x8, MB_P_8x16, MB_P_8x8, MB_P_8x8ref0 };
/* I_NxN: grid cell of each 4x4 in decoding order (as c64avc_parse_mb_rest) */
static const uint8_t cv_ipos[16] = { 7, 8, 13, 14, 9, 10, 15, 16, 19, 20, 25, 26, 21, 22, 27, 28 };

/* Partition fills and the P_Skip MV, as fill_ref / fill_mv / mvp_pskip in c64avc_cabac.c (plain loops): those are
 * in the full L2 hot region on the DSP and unused there by the CABAC assembly, so the CAVLC path keeps its own. */
static void cv_fill_ref(c64avc_mb_t *mb, int r0, int w4, int h4, int ref, int slot)
{
    int x, y;
    for (y = 0; y < h4; y++) {
        for (x = 0; x < w4; x++) {
            mb->ref_l0[r0 + 4 * y + x] = (int8_t)ref;
            mb->dpb_slot[r0 + 4 * y + x] = (int8_t)slot;
        }
    }
}

static void cv_fill_mv(c64avc_mb_t *mb, int r0, int w4, int h4, int mvx, int mvy)
{
    int x, y;
    for (y = 0; y < h4; y++) {
        for (x = 0; x < w4; x++) {
            mb->mv_l0[r0 + 4 * y + x][0] = (int16_t)mvx;
            mb->mv_l0[r0 + 4 * y + x][1] = (int16_t)mvy;
        }
    }
}

static uint32_t cv_mvp_pskip(const c64avc_dec_t *dec, uint32_t mb_x, const c64avc_mb_nb_t *na, const c64avc_mb_nb_t *nb)
{
    const uint16_t sid = dec->cur_slice_id;
    const c64avc_mb_nb_t *nc;
    int ra, rb, rc;
    uint32_t ma, mb, mc;
    if (!na || !nb) {
        return 0u;
    }
    ra = na->ref_l0[0];
    rb = nb->ref_l0[0];
    ma = (ra >= 0) ? LD_MV(na->mv_l0[0]) : 0u;
    mb = (rb >= 0) ? LD_MV(nb->mv_l0[0]) : 0u;
    if ((ra == 0 && ma == 0u) || (rb == 0 && mb == 0u)) {
        return 0u;
    }
    rc = MVP_NA;
    mc = 0u;
    if (mb_x + 1u < (uint32_t)dec->cur_mb_w && dec->top_mb[mb_x + 1u].slice_id == sid) {
        nc = &dec->top_mb[mb_x + 1u];
        rc = nc->ref_l0[0];
        mc = (rc >= 0) ? LD_MV(nc->mv_l0[0]) : 0u;
    } else if (mb_x > 0u && dec->top_mb[mb_x - 1u].slice_id == sid) {
        nc = &dec->top_mb[mb_x - 1u];
        rc = nc->ref_l0[3];
        mc = (rc >= 0) ? LD_MV(nc->mv_l0[3]) : 0u;
    }
    return mvp_predict(ra, rb, rc, ma, mb, mc, 0);
}

#define CV_NB_TC(n, i, j) ((n)->mvd_abs[(i)][(j)])

/* nC of luma 4x4 r (raster) */
static int cv_nc_luma(const uint8_t *tc, const c64avc_mb_nb_t *na, const c64avc_mb_nb_t *nb, int r)
{
    const int x = r & 3, y = r >> 2;
    int a = -1, b = -1;
    if (x) {
        a = tc[r - 1];
    } else if (na) {
        a = CV_NB_TC(na, y, 0);
    }
    if (y) {
        b = tc[r - 4];
    } else if (nb) {
        b = CV_NB_TC(nb, x, 0);
    }
    if (a >= 0 && b >= 0) {
        return (a + b + 1) >> 1;
    }
    return (a >= 0) ? a : ((b >= 0) ? b : 0);
}

/* nC of chroma AC block b (2x2 raster) of plane p (0 Cb, 1 Cr) */
static int cv_nc_chroma(const uint8_t *tc, const c64avc_mb_nb_t *na, const c64avc_mb_nb_t *nb, int p, int b)
{
    const int x = b & 1, y = b >> 1;
    int a = -1, bb = -1;
    if (x) {
        a = tc[b - 1];
    } else if (na) {
        a = CV_NB_TC(na, 2 * p + y, 1);
    }
    if (y) {
        bb = tc[b - 2];
    } else if (nb) {
        bb = CV_NB_TC(nb, 2 * p + x, 1);
    }
    if (a >= 0 && bb >= 0) {
        return (a + bb + 1) >> 1;
    }
    return (a >= 0) ? a : ((bb >= 0) ? bb : 0);
}

/* residual() for one MB, then the cbf / nz flags and the TotalCoeff store */
static int cv_residual(c64avc_dec_t *dec, c64avc_mb_t *mb, const c64avc_mb_nb_t *na, const c64avc_mb_nb_t *nb)
{
    c64avc_cabac_t *c = &dec->cabac;
    const int is_i16 = (mb->mb_type == MB_I_16x16);
    uint8_t tc[16], tcc[2][4];
    uint32_t cbf_y = 0u, cbf_dc = 0u, cbf_c[2] = { 0u, 0u };
    int i, n, p;
    for (i = 0; i < 16; i++) {
        tc[i] = 0;
    }
    for (i = 0; i < 4; i++) {
        tcc[0][i] = tcc[1][i] = 0;
    }
    if (is_i16) {
        n = cv_block(c, cv_nc_luma(tc, na, nb, 0), 16, 0, c64avc_zigzag_4x4, mb->dc_y, 16);
        if (n < 0) {
            return n;
        }
        if (n) {
            cbf_dc |= 1u;
        }
    }
    for (i = 0; i < 16; i++) {
        const int r = cv_z2r[i];
        if (!(mb->cbp_luma & (1u << (i >> 2)))) {
            continue;
        }
        n = is_i16 ? cv_block(c, cv_nc_luma(tc, na, nb, r), 15, 1, c64avc_zigzag_4x4, mb->coeff_y[r], 16)
                   : cv_block(c, cv_nc_luma(tc, na, nb, r), 16, 0, c64avc_zigzag_4x4, mb->coeff_y[r], 16);
        if (n < 0) {
            return n;
        }
        tc[r] = (uint8_t)n;
        if (n) {
            cbf_y |= 1u << r;
        }
    }
    if (mb->cbp_chroma) {
        for (p = 0; p < 2; p++) {
            n = cv_block(c, -1, 4, 0, cv_ident16, p ? mb->dc_cr : mb->dc_cb, 4);
            if (n < 0) {
                return n;
            }
            if (n) {
                cbf_dc |= 2u << p;
            }
        }
    }
    if (mb->cbp_chroma == 2) {
        for (p = 0; p < 2; p++) {
            for (i = 0; i < 4; i++) {
                n = cv_block(c, cv_nc_chroma(tcc[p], na, nb, p, i), 15, 1, c64avc_zigzag_4x4,
                             p ? mb->coeff_cr[i] : mb->coeff_cb[i], 16);
                if (n < 0) {
                    return n;
                }
                tcc[p][i] = (uint8_t)n;
                if (n) {
                    cbf_c[p] |= 1u << i;
                }
            }
        }
    }
    mb->cbf_y = (uint16_t)cbf_y;
    mb->nz_y = (uint16_t)((cbf_dc & 1u) ? 0xffffu : cbf_y);
    mb->cbf_cb = (uint8_t)cbf_c[0];
    mb->cbf_cr = (uint8_t)cbf_c[1];
    mb->cbf_dc = (uint8_t)cbf_dc;
    for (i = 0; i < 16; i++) {
        mb->mvd_abs[i][0] = tc[i];
        mb->mvd_abs[i][1] = 0;
    }
    mb->mvd_abs[3][1] = tcc[0][1];
    mb->mvd_abs[7][1] = tcc[0][3];
    mb->mvd_abs[11][1] = tcc[1][1];
    mb->mvd_abs[12][1] = tcc[0][2];
    mb->mvd_abs[13][1] = tcc[0][3];
    mb->mvd_abs[14][1] = tcc[1][2];
    mb->mvd_abs[15][1] = tcc[1][3];
    return c->overflow ? C64AVC_ERR_BITSTREAM : 0;
}

static void cv_zero_tc(c64avc_mb_t *mb, uint8_t v)
{
    int i;
    for (i = 0; i < 16; i++) {
        mb->mvd_abs[i][0] = v;
        mb->mvd_abs[i][1] = v;
    }
}

/* I_PCM in CAVLC: pcm_alignment_zero_bits, 384 samples */
static int cv_pcm(c64avc_dec_t *dec, c64avc_mb_t *mb, const c64avc_pps_t *pps, uint32_t mb_x)
{
    c64avc_cabac_t *c = &dec->cabac;
    c64avc_l2scr_t *scr = dec->scr;
    uint32_t x, y;
    int i;
    cv_skip(c, c->bits_left & 7);
    for (y = 0; y < 16; y++) {
        uint8_t *d = &scr->row_y[y][mb_x * 16u];
        for (x = 0; x < 16; x++) {
            d[x] = (uint8_t)cv_u(c, 8);
        }
    }
    for (i = 0; i < 2; i++) {
        for (y = 0; y < 8; y++) {
            uint8_t *d = &scr->row_uv[y][mb_x * 16u];
            for (x = 0; x < 8; x++) {
                d[2 * x + i] = (uint8_t)cv_u(c, 8);
            }
        }
    }
    mb->mb_type = MB_I_PCM;
    mb->flags = MBF_INTRA | MBF_I_PCM;
    mb->cbp_luma = 15;
    mb->cbp_chroma = 2;
    mb->cbf_y = 0xffffu;
    mb->cbf_cb = 0xf;
    mb->cbf_cr = 0xf;
    mb->cbf_dc = 7;
    mb->nz_y = 0xffffu;
    for (i = 0; i < 16; i++) {
        mb->intra4x4_mode[i] = 2;
    }
    set_mb_qp(mb, pps, 0);
    cv_zero_tc(mb, 16);                     /* nC: an I_PCM neighbour counts 16 (9.2.1) */
    return c->overflow ? C64AVC_ERR_BITSTREAM : C64AVC_OK;
}

/* P_Skip (inferred by mb_skip_run) */
static int cv_pskip(c64avc_dec_t *dec, c64avc_mb_t *mb, const c64avc_mb_nb_t *na, const c64avc_mb_nb_t *nb,
                    uint32_t mb_x)
{
    uint32_t mv;
    mb->mb_type = MB_P_SKIP;
    mb->flags = MBF_SKIP;
    cv_fill_ref(mb, 0, 4, 4, 0, dec->dpb.ref_list_l0[0]);
    mv = cv_mvp_pskip(dec, mb_x, na, nb);
    cv_fill_mv(mb, 0, 4, 4, (int16_t)mv, (int16_t)(mv >> 16));
    MB_QP_FROM_CUR(mb, dec);
    cv_zero_tc(mb, 0);
    return C64AVC_OK;
}

/* macroblock_layer() in CAVLC */
static int cv_mb_layer(c64avc_dec_t *dec, c64avc_mb_t *mb, const c64avc_mb_nb_t *na, const c64avc_mb_nb_t *nb,
                       uint32_t mb_x, uint32_t mb_y)
{
    c64avc_cabac_t *c = &dec->cabac;
    const c64avc_pps_t *pps = &dec->pps[dec->active_pps];
    uint32_t t = cv_ue(c);
    int itype = -1, e, i;

    if (pps->transform_8x8_mode) {
        return C64AVC_ERR_UNSUPPORTED;
    }
    if (dec->cur_slice_i) {
        if (t > 25u) {
            return C64AVC_ERR_BITSTREAM;
        }
        itype = (int)t;
    } else if (t < 5u) {
        mb->mb_type = cv_ptype[t];
    } else {
        if (t > 30u) {
            return C64AVC_ERR_BITSTREAM;
        }
        itype = (int)t - 5;
    }
    if (itype == 25) {
        return cv_pcm(dec, mb, pps, mb_x);
    }
    if (itype == 0) {
        const uint8_t *const ipos = cv_ipos;
        int8_t mg[36];
        const uint32_t wl = intra_mode_nb4(na, dec->cur_cip), wt = intra_mode_nb4(nb, dec->cur_cip);
        int k;
        mb->mb_type = MB_I_4x4;
        mb->flags = MBF_INTRA | MBF_INTRA_NXN;
        PUT4(&mg[1], wt);
        for (i = 0; i < 4; i++) {
            mg[6 * i + 6] = (int8_t)(wl >> (8 * i));
        }
        for (k = 0; k < 16; k++) {
            const int gi = ipos[k];
            const int a = mg[gi - 1], b = mg[gi - 6];
            int m = ((a | b) < 0) ? 2 : ((a < b) ? a : b);
            if (!cv_u(c, 1)) {
                const int rem = (int)cv_u(c, 3);
                m = (rem < m) ? rem : rem + 1;
            }
            mg[gi] = mg[gi + 1] = mg[gi + 6] = mg[gi + 7] = (int8_t)m;
        }
        for (i = 0; i < 4; i++) {
            PUT4(&mb->intra4x4_mode[4 * i], LD4(&mg[7 + 6 * i]));
        }
    } else if (itype > 0) {
        mb->mb_type = MB_I_16x16;
        mb->flags = MBF_INTRA;
        mb->i16_pred_mode = (uint8_t)((itype - 1) & 3);
        mb->cbp_chroma = (uint8_t)(((itype - 1) >> 2) % 3);
        mb->cbp_luma = (uint8_t)((itype >= 13) ? 15 : 0);
    } else {
        const int num_ref = dec->sh.num_ref_idx_l0_active;
        const int ref0 = (mb->mb_type == MB_P_8x8ref0);
        const uint8_t (*pt)[3];
        int ref[4] = { 0, 0, 0, 0 };
        int nref, p, q;
        mvp_grid_t g;
        if (mb->mb_type == MB_P_8x8 || ref0) {
            for (p = 0; p < 4; p++) {
                const uint32_t s = cv_ue(c);
                if (s > 3u) {
                    return C64AVC_ERR_BITSTREAM;
                }
                mb->sub_mb_type[p] = (uint8_t)s;
            }
            mb->mb_type = MB_P_8x8;         /* recon: P_8x8ref0 is P_8x8 with every ref_idx 0 */
            nref = 4;
            pt = mb_part_tab[3];
        } else {
            nref = (mb->mb_type == MB_P_16x16) ? 1 : 2;
            pt = mb_part_tab[mb->mb_type - MB_P_16x16];
        }
        if (num_ref > 1 && !ref0) {
            for (p = 0; p < nref; p++) {
                ref[p] = (num_ref == 2) ? (int)!cv_u(c, 1) : (int)cv_ue(c);   /* te(v) */
                e = check_ref(dec, ref[p]);
                if (e) {
                    return e;
                }
            }
        }
        mvp_grid_init(dec, mb_x, mb_y, na, nb, &g);
        for (p = 0; p < nref; p++) {
            const uint8_t (*st)[3] = (nref == 4) ? sub_part_tab[mb->sub_mb_type[p]] : &pt[p];
            const int n = (nref == 4) ? sub_part_n[mb->sub_mb_type[p]] : 1;
            const int r0 = (nref == 4) ? pt[p][0] : 0;
            for (q = 0; q < n; q++) {
                const int rr = r0 + st[q][0], w4 = st[q][1], h4 = st[q][2];
                const int mvdx = cv_se(c), mvdy = cv_se(c);
                uint32_t pmv;
                int16_t mvx, mvy;
                cv_fill_ref(mb, rr, w4, h4, ref[p], dec->dpb.ref_list_l0[ref[p]]);
                pmv = mvp_partition(&g, mb->mb_type, rr, w4, ref[p]);
                mvx = (int16_t)((int16_t)pmv + mvdx);
                mvy = (int16_t)((int16_t)(pmv >> 16) + mvdy);
                mvp_fill(&g, rr, w4, h4, ref[p], (uint32_t)(uint16_t)mvx | ((uint32_t)(uint16_t)mvy << 16));
                cv_fill_mv(mb, rr, w4, h4, mvx, mvy);
            }
        }
    }
    if (itype >= 0) {
        const uint32_t m = cv_ue(c);
        if (m > 3u) {
            return C64AVC_ERR_BITSTREAM;
        }
        mb->chroma_pred_mode = (uint8_t)m;
        if (m) {
            mb->flags |= MBF_CHROMA_NZ;
        }
    }
    if (mb->mb_type != MB_I_16x16) {
        const uint32_t k = cv_ue(c);
        uint32_t cbp;
        if (k > 47u) {
            return C64AVC_ERR_BITSTREAM;
        }
        cbp = (itype >= 0) ? cv_cbp_intra[k] : cv_cbp_inter[k];
        mb->cbp_luma = (uint8_t)(cbp & 15u);
        mb->cbp_chroma = (uint8_t)(cbp >> 4);
    }
    if (mb->cbp_luma || mb->cbp_chroma || mb->mb_type == MB_I_16x16) {
        const int32_t delta = cv_se(c);
        int qp;
        if (delta < -26 || delta > 25) {
            return C64AVC_ERR_BITSTREAM;
        }
        qp = dec->cur_qp_y + delta;
        if (qp < 0) {
            qp += 52;
        } else if (qp > 51) {
            qp -= 52;
        }
        if (delta) {
            set_cur_qp(dec, pps, qp);
        }
        MB_QP_FROM_CUR(mb, dec);
        return cv_residual(dec, mb, na, nb);
    }
    MB_QP_FROM_CUR(mb, dec);
    cv_zero_tc(mb, 0);
    return c->overflow ? C64AVC_ERR_BITSTREAM : C64AVC_OK;
}

/*
 * One macroblock of a CAVLC slice: mb_skip_run (P slices) and macroblock_layer(). State in CV_SKIP_STATE:
 * -1: an mb_skip_run comes next, > 0: P_Skip MBs left in the run, 0: a coded MB comes next (the run ended).
 * *run_end is set when this MB ended a skip run with no coded MB after it in the same call (the caller then checks
 * more_rbsp_data, as 7.3.4 does after a run).
 */
int c64avc_cavlc_mb(c64avc_dec_t *dec, c64avc_mb_t *mb, uint32_t mb_x, uint32_t mb_y, int *run_end)
{
    c64avc_cabac_t *c = &dec->cabac;
    const uint32_t sid = dec->cur_slice_id;
    const c64avc_mb_nb_t *na = 0, *nb = 0;
    int32_t st = CV_SKIP_STATE(c);
    int e;

    *run_end = 0;
    if (mb_x > 0 && dec->left_mb.slice_id == sid) {
        na = &dec->left_mb;
    }
    if (mb_y > 0 && dec->top_mb[mb_x].slice_id == sid) {
        nb = &dec->top_mb[mb_x];
    }
    mb->mb_x = (uint16_t)mb_x;
    mb->mb_y = (uint16_t)mb_y;
    mb->mb_idx = (uint16_t)(mb_y * dec->cur_mb_w + mb_x);
    mb_reset(mb);

    if (!dec->cur_slice_i) {
        if (dec->dpb.ref_list_l0_len == 0) {
            return C64AVC_ERR_NO_REF;
        }
        if (st < 0) {
            uint32_t run = cv_ue(c);
            if (run > 0xffffu) {
                return C64AVC_ERR_BITSTREAM;
            }
            st = (int32_t)run;
        }
        if (st > 0) {
            st--;
            CV_SKIP_STATE(c) = st;
            if (st == 0) {
                *run_end = 1;
            }
            e = cv_pskip(dec, mb, na, nb, mb_x);
            return c->overflow ? C64AVC_ERR_BITSTREAM : e;
        }
    }
    CV_SKIP_STATE(c) = -1;
    return cv_mb_layer(dec, mb, na, nb, mb_x, mb_y);
}

/* After dec_update_mb_state(): the MB's edge TotalCoeffs into left_mb / next_top (see the top of this file) */
void c64avc_cavlc_store_nc(c64avc_dec_t *dec, const c64avc_mb_t *mb, uint32_t mb_x)
{
    c64avc_mb_nb_t *left = &dec->left_mb;
    c64avc_mb_nb_t *ntop = &dec->scr->next_top[mb_x];
    int i;
    for (i = 0; i < 4; i++) {
        left->mvd_abs[i][0] = mb->mvd_abs[4 * i + 3][0];
        ntop->mvd_abs[i][0] = mb->mvd_abs[12 + i][0];
    }
    left->mvd_abs[0][1] = mb->mvd_abs[3][1];
    left->mvd_abs[1][1] = mb->mvd_abs[7][1];
    left->mvd_abs[2][1] = mb->mvd_abs[11][1];
    left->mvd_abs[3][1] = mb->mvd_abs[15][1];
    ntop->mvd_abs[0][1] = mb->mvd_abs[12][1];
    ntop->mvd_abs[1][1] = mb->mvd_abs[13][1];
    ntop->mvd_abs[2][1] = mb->mvd_abs[14][1];
    ntop->mvd_abs[3][1] = mb->mvd_abs[15][1];
}
