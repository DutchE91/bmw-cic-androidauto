/* aavc_dsp: libavc as the AA H.264 decoder on the DM642, called from aargb's process()
 * wrapper in place of the BMW decoder (Margi).
 *
 * - No C start-up exists for our block: aavc_boot() (aargb, first call) zeroes .bss/.far and
 *   runs .cinit itself.
 * - Memory: a bump arena between the end of our block and the row buffers (link symbols, see
 *   aargb.cmd). libavc frees only on a size change or delete; then the arena starts again.
 * - Stack: libavc runs on its own 64 KB stack (aavc_on_stack, aavc_stack.asm); the BMW
 *   VideoDecode task stack is 20 KB.
 * - Time: a DM642 timer that nobody runs (HLD = 0) is started free-running at CPU/8.
 * - Input: AVC format (4-byte big-endian NAL lengths), rewritten to Annex B start codes in
 *   place. SPS/PPS come from the host in our config SEI (the BMW path gets them as avcC).
 * - Output: no copy. libavc's own display picture (4:2:0 semi-planar, s_disp_frame_info) is
 *   handed to aargb, which crops and converts it; libavc's format conversion is switched off
 *   (patch no-fmt-conv), its output buffer is a small dummy it never writes.
 */
#include <stdint.h>
#include <string.h>
#include "ih264_typedefs.h"
#include "iv.h"
#include "ivd.h"
#include "ih264d.h"
#include "ih264_defs.h"
#include "ih264_macros.h"
#include "ih264_platform_macros.h"
#include "ih264d_defs.h"
#include "ih264d_structs.h"
#include "aavc_dsp.h"

/* ---- link symbols (aargb.cmd) ---- */
extern uint8_t aa_zero_start[], aa_zero_end[];    /* .bss + .far of the block */
extern uint8_t aa_cinit[];                        /* .cinit records (COFF) */
extern uint8_t aa_arena_start[], aa_arena_end[];
#ifdef AAVC_HOST
extern uint32_t aavc_host_bytes, aavc_host_failed;
#define aa_arena_end (aa_arena_start + aavc_host_bytes)
#endif
extern uint8_t aa_stack_top[];

int32_t aavc_on_stack(int32_t (*fn)(void *), void *arg, void *stack_top);

/* ---- small C library pieces libavc needs (memcpy/memset/divisions come from rts6400) ---- */
int snprintf(char *s, size_t n, const char *fmt, ...) { (void)fmt; if (n) s[0] = 0; return 0; }
size_t strnlen(const char *s, size_t n) { size_t i = 0; while (i < n && s[i]) i++; return i; }
void qsort(void *base, size_t num, size_t size, int (*cmp)(const void *, const void *))
{   /* insertion sort: libavc sorts at most 32 picture pointers */
    uint8_t *b = (uint8_t *)base, tmp[16];
    size_t i, j;
    if (size > sizeof tmp) return;
    for (i = 1; i < num; i++)
        for (j = i; j > 0 && cmp(b + (j - 1) * size, b + j * size) > 0; j--) {
            memcpy(tmp, b + j * size, size);
            memcpy(b + j * size, b + (j - 1) * size, size);
            memcpy(b + (j - 1) * size, tmp, size);
        }
}

/* ---- timer ---- */
#define TREG(t, o) (*(volatile uint32_t *)((t) + (o)))
static uint32_t g_timer;           /* base of the timer we run, 0 = none */
static const uint32_t kTimers[3] = { 0x01940000u, 0x01980000u, 0x01ac0000u };

#ifdef AAVC_HOST            /* PC test build (tools/aavc_host/aavc_dsp_host.c) */
#include <time.h>
static void timer_start(void) { g_timer = 1; }
uint32_t aavc_ticks(void) { return (uint32_t)((uint64_t)clock() * 75000000u / CLOCKS_PER_SEC); }
#else
static void timer_start(void)
{
    int i;
    for (i = 2; i >= 0; i--) {
        uint32_t t = kTimers[i];
        if (TREG(t, 0) & 0xc0u) continue;      /* GO or HLD set: someone runs it */
        TREG(t, 0) = 0x200u;                   /* CLKSRC = CPU/8, held */
        TREG(t, 4) = 0xffffffffu;              /* PRD */
        TREG(t, 0) = 0x2c0u;                   /* CLKSRC | HLD | GO: count from 0 */
        g_timer = t;
        return;
    }
}
uint32_t aavc_ticks(void) { return g_timer ? TREG(g_timer, 8) : 0; }   /* CPU/8 */

#endif

/* ---- arena ---- */
static uint8_t *g_arena;
static uint32_t g_arena_peak;
/* top of the arena, never handed to libavc: one input NAL with a start code in front
 * (the DSP's own framework hands process() bare NAL units, car run 2026-12-11) */
#define RAW_MAX (256u * 1024u)
#define PP_BYTES (2u * AAVC_PP_BUF + AAVC_TILE_WORDS * 4u)
#ifdef AAVC_HOST
uint32_t aavc_host_budget(void) { return aavc_host_bytes - RAW_MAX - PP_BYTES; }
#endif
static uintptr_t g_arena_top;      /* aa_arena_end - RAW_MAX - PP_BYTES, set in aavc_boot() */
#define ARENA_TOP g_arena_top

/* A second, independently owned memTab. Never assume that unallocated SDRAM is free. */
static uint8_t *ext_base;
static uint32_t ext_used, alloc_failed;
void aavc_external(uint8_t *base)
{
    ext_base = base;
}

static void *ar_alloc(void *ctxt, WORD32 align, WORD32 size)
{
    uintptr_t a = ((uintptr_t)g_arena + (uintptr_t)align - 1u) & ~((uintptr_t)align - 1u);
    (void)ctxt;
#ifdef AAVC_HOST
    extern void aavc_host_alloc_log(uint32_t offset, int32_t bytes);
    aavc_host_alloc_log((uint32_t)(a - (uintptr_t)aa_arena_start), size);
#endif
    /* Only the 720p padded picture pool needs the external record. */
    if (ext_base && size >= 3000000 && align > 0 && align <= 128) {
        uint32_t off = (ext_used + 127u) & ~127u;
        if ((uint32_t)size <= AAVC_EXT_BYTES - 128u - off) {
            ext_used = off + (uint32_t)size;
            if (ext_used > aavc_st.external_peak) aavc_st.external_peak = ext_used;
            return ext_base + off;
        }
    }
    if (size < 0 || a < (uintptr_t)g_arena || a > ARENA_TOP - 128u || (uintptr_t)size > ARENA_TOP - 128u - a) {
        alloc_failed = 1;
#ifdef AAVC_HOST
        if (!aavc_host_failed) aavc_host_failed = (uint32_t)(a - (uintptr_t)aa_arena_start + size);
#endif
        return 0;
    }
    g_arena = (uint8_t *)(a + (uintptr_t)size);
    if ((uint32_t)(g_arena - aa_arena_start) > g_arena_peak) g_arena_peak = (uint32_t)(g_arena - aa_arena_start);
    return (void *)a;
}
static void ar_free(void *ctxt, void *p) { (void)ctxt; (void)p; }

/* ---- decoder state ---- */
static iv_obj_t *g_h;
static uint8_t *g_yuv;             /* != 0 once the header is known: the dummy output buffer */
static uint8_t g_dummy[64];
extern UWORD32 aavc_no_fmt_conv;   /* libavc patch no-fmt-conv */
static uint32_t g_wd, g_ht;
static uint8_t g_sps_pps[256];
static uint32_t g_sps_pps_n, g_sps_pps_fed;

aavc_stats_t aavc_st;

void aavc_boot(void)
{
    uint8_t *p;
    const uint32_t *c;
#ifndef AAVC_HOST
    for (p = aa_zero_start; p < aa_zero_end; p++) *p = 0;
    /* COFF .cinit: { size, address, data[size] padded to 8 } ..., size 0 */
    c = (const uint32_t *)aa_cinit;
    while (c[0]) {
        uint32_t n = c[0];
        memcpy((void *)c[1], c + 2, n);
        c = (const uint32_t *)((const uint8_t *)(c + 2) + ((n + 7u) & ~7u));
    }
#endif
    { volatile uintptr_t e = (uintptr_t)aa_arena_end; g_arena_top = e - RAW_MAX - PP_BYTES; }   /* after .bss zeroing */
    timer_start();
}

static IV_API_CALL_STATUS_T api(void *ip, void *op) { return ih264d_api_function(g_h, ip, op); }

static int set_mode(IVD_VIDEO_DECODE_MODE_T mode)
{
    ih264d_ctl_set_config_ip_t ip;
    ih264d_ctl_set_config_op_t op;
    memset(&ip, 0, sizeof ip); memset(&op, 0, sizeof op);
    ip.s_ivd_ctl_set_config_ip_t.u4_size = sizeof ip;
    op.s_ivd_ctl_set_config_op_t.u4_size = sizeof op;
    ip.s_ivd_ctl_set_config_ip_t.e_cmd = IVD_CMD_VIDEO_CTL;
    ip.s_ivd_ctl_set_config_ip_t.e_sub_cmd = IVD_CMD_CTL_SETPARAMS;
    ip.s_ivd_ctl_set_config_ip_t.e_frm_skip_mode = IVD_SKIP_NONE;
    ip.s_ivd_ctl_set_config_ip_t.e_frm_out_mode = IVD_DECODE_FRAME_OUT;  /* AA: no reordering */
    ip.s_ivd_ctl_set_config_ip_t.e_vid_dec_mode = mode;
    return api(&ip, &op) == IV_SUCCESS ? 0 : -1;
}

static int create(void)
{
    ih264d_create_ip_t ip;
    ih264d_create_op_t op;
    ext_used = alloc_failed = 0;
    memset((void *)(ARENA_TOP - 128u), 0xa5, 128);
    if (ext_base) memset(ext_base + AAVC_EXT_BYTES - 128u, 0xa5, 128);
    g_arena = aa_arena_start;
    g_h = 0; g_yuv = 0; g_wd = g_ht = 0; g_sps_pps_fed = 0;
    memset(&ip, 0, sizeof ip); memset(&op, 0, sizeof op);
    ip.s_ivd_create_ip_t.u4_size = sizeof ip;
    op.s_ivd_create_op_t.u4_size = sizeof op;
    ip.s_ivd_create_ip_t.e_cmd = IVD_CMD_CREATE;
    ip.s_ivd_create_ip_t.e_output_format = IV_YUV_420P;
    ip.s_ivd_create_ip_t.pf_aligned_alloc = ar_alloc;
    ip.s_ivd_create_ip_t.pf_aligned_free = ar_free;
    if (ih264d_api_function(0, &ip, &op) != IV_SUCCESS) { aavc_st.err = op.s_ivd_create_op_t.u4_error_code; return -1; }
    g_h = (iv_obj_t *)op.s_ivd_create_op_t.pv_handle;
    g_h->pv_fxns = (void *)ih264d_api_function;
    g_h->u4_size = sizeof(iv_obj_t);
    if (set_mode(IVD_DECODE_HEADER)) return -3;
    {   /* no deblocking on any picture (libavc degrade bit 1): ~20-30 % of the decode time,
           AA's 800x480 at its bitrate shows little blocking without it */
        ih264d_ctl_degrade_ip_t dip; ih264d_ctl_degrade_op_t dop;
        memset(&dip, 0, sizeof dip); memset(&dop, 0, sizeof dop);
        dip.u4_size = sizeof dip; dop.u4_size = sizeof dop;
        dip.e_cmd = IVD_CMD_VIDEO_CTL; dip.e_sub_cmd = (IVD_CONTROL_API_COMMAND_TYPE_T)IH264D_CMD_CTL_DEGRADE;
        dip.i4_degrade_type = 2; dip.i4_degrade_pics = 4; dip.i4_nondegrade_interval = 0;
        if (api(&dip, &dop) != IV_SUCCESS) aavc_st.err = dop.u4_error_code;
    }
    return 0;
}

/* one decode call; returns 1 with a picture in g_yuv, 0 without, < 0 error */
static int32_t decode(const uint8_t *s, uint32_t n)
{
    ih264d_video_decode_ip_t ip;
    ih264d_video_decode_op_t op;
    memset(&ip, 0, sizeof ip); memset(&op, 0, sizeof op);
    ip.s_ivd_video_decode_ip_t.u4_size = sizeof ip;
    op.s_ivd_video_decode_op_t.u4_size = sizeof op;
    ip.s_ivd_video_decode_ip_t.e_cmd = IVD_CMD_VIDEO_DECODE;
    ip.s_ivd_video_decode_ip_t.pv_stream_buffer = (void *)s;
    ip.s_ivd_video_decode_ip_t.u4_num_Bytes = n;
    if (g_yuv) {
        ip.s_ivd_video_decode_ip_t.s_out_buffer.u4_num_bufs = 3;
        ip.s_ivd_video_decode_ip_t.s_out_buffer.pu1_bufs[0] = g_yuv;     /* never written */
        ip.s_ivd_video_decode_ip_t.s_out_buffer.pu1_bufs[1] = g_yuv;
        ip.s_ivd_video_decode_ip_t.s_out_buffer.pu1_bufs[2] = g_yuv;
        ip.s_ivd_video_decode_ip_t.s_out_buffer.u4_min_out_buf_size[0] = g_wd * g_ht;
        ip.s_ivd_video_decode_ip_t.s_out_buffer.u4_min_out_buf_size[1] = g_wd * g_ht / 4u;
        ip.s_ivd_video_decode_ip_t.s_out_buffer.u4_min_out_buf_size[2] = g_wd * g_ht / 4u;
    }
    api(&ip, &op);
    aavc_st.err = op.s_ivd_video_decode_op_t.u4_error_code;
    if (!g_yuv && op.s_ivd_video_decode_op_t.u4_pic_wd) {          /* header known */
        g_wd = op.s_ivd_video_decode_op_t.u4_pic_wd;
        g_ht = op.s_ivd_video_decode_op_t.u4_pic_ht;
        aavc_st.wd = g_wd; aavc_st.ht = g_ht;
        g_yuv = g_dummy;
        aavc_no_fmt_conv = 1;
        if (set_mode(IVD_DECODE_FRAME)) return -4;
        return 0;
    }
    return op.s_ivd_video_decode_op_t.u4_output_present ? 1 : 0;
}

/* AVC (4-byte lengths) -> Annex B in place: each length becomes 00 00 00 01 (same size; the
 * access unit is not used again after process()). Checked whole before anything is changed.
 * Returns n, or 0 if the buffer is not a chain of length-prefixed NAL units. */
static uint32_t to_annexb(uint8_t *s, uint32_t n)
{
    uint32_t i = 0;
    while (i + 4 <= n) {
        uint32_t len = (uint32_t)s[i] << 24 | (uint32_t)s[i + 1] << 16 | (uint32_t)s[i + 2] << 8 | s[i + 3];
        if (!len || len > n - i - 4) return 0;
        i += 4 + len;
    }
    if (i != n) return 0;
    for (i = 0; i < n; ) {
        uint32_t len = (uint32_t)s[i] << 24 | (uint32_t)s[i + 1] << 16 | (uint32_t)s[i + 2] << 8 | s[i + 3];
        s[i] = 0; s[i + 1] = 0; s[i + 2] = 0; s[i + 3] = 1;
        i += 4 + len;
    }
    return n;
}

void aavc_set_sps_pps(const uint8_t *annexb, uint32_t n)
{
    if (n > sizeof g_sps_pps) return;
    if (n == g_sps_pps_n && !memcmp(annexb, g_sps_pps, n)) return;
    memcpy(g_sps_pps, annexb, n);
    g_sps_pps_n = n;
    aavc_st.resets++;
    if (g_h) g_h = 0;               /* new stream parameters: start again on the next AU */
}

static struct { uint8_t *s; uint32_t n; } g_arg;

/* the input as Annex B: 4-byte lengths (AVC) rewritten in place; Annex B as it is; else one
 * bare NAL unit (forbidden bit 0, type 1..23) copied behind a start code. 0: not usable. */
static uint32_t input_annexb(uint8_t **ps, uint32_t n)
{
    uint8_t *s = *ps, *raw;
    uint32_t m;
    if (n >= 5 && (m = to_annexb(s, n)) != 0) return m;
    if (n >= 4 && s[0] == 0 && s[1] == 0 && (s[2] == 1 || (s[2] == 0 && s[3] == 1))) return n;
    if (!n || (s[0] & 0x80) || !(s[0] & 31) || (s[0] & 31) > 23 || n + 4 > RAW_MAX) return 0;
    raw = (uint8_t *)ARENA_TOP;
    raw[0] = 0; raw[1] = 0; raw[2] = 0; raw[3] = 1;
    memcpy(raw + 4, s, n);
    *ps = raw;
    aavc_st.raw_nals++;
    return n + 4;
}

static int32_t run(void *u)
{
    uint32_t n;
    int32_t r;
    (void)u;
    if (!g_h) {
        int32_t c = create();
        if (c) { aavc_st.state = c; return c; }
        aavc_st.state = 1;
    }
    if (!g_sps_pps_fed) {
        if (!g_sps_pps_n) return 0;
        r = decode(g_sps_pps, g_sps_pps_n);
        if (r < 0) { aavc_st.state = r; g_h = 0; return r; }
        if (!g_yuv) { aavc_st.state = -5; g_h = 0; return -5; }   /* SPS not understood */
        g_sps_pps_fed = 1;
        aavc_st.state = 2;
    }
    {
        uint8_t *in = g_arg.s;
        n = input_annexb(&in, g_arg.n);
        if (!n) { aavc_st.bad_input++; return 0; }
        r = decode(in, n);
    }
    aavc_st.calls++;
    if (aavc_st.err) aavc_st.errors++;
    {
        uint32_t i;
        for (i = 0; i < 128; ++i)
            if (((uint8_t *)ARENA_TOP)[(int)i - 128] != 0xa5 ||
                (ext_base && ext_base[AAVC_EXT_BYTES - 128u + i] != 0xa5))
                alloc_failed = 1;
        if (alloc_failed) { aavc_st.state = -6; return -6; }
    }
    aavc_st.arena_peak = g_arena_peak;
    if (r > 0) aavc_st.pictures++;
    return r;
}

/* ---- C64x kernels in internal L2 (aargb.cmd .aavc_l2, run address in Margi's overlay
 * area). Set before the decoder is created (function pointers, aavc_arch.c). ---- */
uint32_t aavc_l2_on;
uint32_t *aavc_tile_cache(void) { return (uint32_t *)(g_arena_top + RAW_MAX + 2u * AAVC_PP_BUF); }
uint8_t *aavc_pp_buf(uint32_t i) { return (uint8_t *)(g_arena_top + RAW_MAX + i * AAVC_PP_BUF);   /* raw NALs at g_arena_top, then these two */ }
#ifdef __TI_COMPILER_VERSION__
extern uint8_t aa_l2_load[], aa_l2_run[], aa_l2_size[];
#define L2_MAX 0xb760u
#pragma DATA_ALIGN(l2_save, 128)
static uint8_t l2_save[L2_MAX];
#define CREG(a) (*(volatile uint32_t *)(a))
/* L1D write-back + invalidate, then L1P invalidate, of [p, p+n): the CPU wrote code there */
static void l1_sync(const void *p, uint32_t n)
{
    uint32_t a = (uint32_t)p & ~127u, words = (((uint32_t)p + n + 127u) & ~127u) - a, t = 0;
    words >>= 2;
    CREG(0x01844030) = a; CREG(0x01844034) = words;          /* L1DWIBAR / L1DWIWC */
    while (CREG(0x01844034) && ++t < 1000000u) ;
    t = 0;
    CREG(0x01844020) = a; CREG(0x01844024) = words;          /* L1PIBAR / L1PIWC */
    while (CREG(0x01844024) && ++t < 1000000u) ;
}
static uint32_t l2_in(void)
{
    uint32_t n = (uint32_t)aa_l2_size;
    if (!aavc_l2_on || n > L2_MAX) return 0;
    memcpy(l2_save, aa_l2_run, n);          /* Margi's overlay bytes */
    memcpy(aa_l2_run, aa_l2_load, n);
    l1_sync(aa_l2_run, n);
    return n;
}
static void l2_out(uint32_t n)
{
    if (!n) return;
    memcpy(aa_l2_run, l2_save, n);
    l1_sync(aa_l2_run, n);
}
#else
static uint32_t l2_in(void) { return 0; }
static void l2_out(uint32_t n) { (void)n; }
#endif

/* The CIC supplies bare NALs. libavc conceals missing rows at the end of
   each decode call, so multiple VCL NALs of one picture must enter together. */
static uint32_t slices_left, au_used, au_ticks, window_us, window_pics;
int aavc_pending_slices(void) { return slices_left != 0; }
void aavc_begin_au(uint32_t slices)
{
    if (slices_left) aavc_st.bad_input++;
    slices_left = slices > 1 && slices <= 3600 ? slices : 0;
    au_used = au_ticks = 0;
}

int32_t aavc_decode(uint8_t *s, uint32_t n, aavc_pic_t *pic)
{
    int32_t r;
    uint32_t l2n, before, after, end, elapsed;
    uint32_t type = n ? s[0] & 31u : 0;
    /* Bare SEI, AUD and filler never produce pixels. The caller has already
       handled the protocol SEIs and flushes pending output on a zero result.
       Annex B / length-prefixed AUs start with zero and may include VCL. */
    if (n && !(s[0] & 0x80) && (type == 6 || type == 9 || type == 12)) {
        aavc_st.metadata++;
        return 0;
    }
    before = aavc_ticks();
    if (slices_left && n && ((s[0] & 31u) == 1 || (s[0] & 31u) == 5)) {
        uint8_t *raw = (uint8_t *)ARENA_TOP;
        if (RAW_MAX - au_used < 4u || n > RAW_MAX - au_used - 4u) {
            slices_left = 0; aavc_st.bad_input++; return -7;
        }
        raw[au_used++] = 0; raw[au_used++] = 0; raw[au_used++] = 0; raw[au_used++] = 1;
        memcpy(raw + au_used, s, n); au_used += n;
        if (--slices_left) { au_ticks += aavc_ticks() - before; return 0; }
        s = raw; n = au_used;
    } else if (slices_left && n && (s[0] & 31u)) {
        return 0; /* non-VCL: do not overwrite the pending AU */
    }
    g_arg.s = s; g_arg.n = n;
    {
        uint32_t start = aavc_ticks();
        l2n = l2_in();
        after = aavc_ticks();
        r = aavc_on_stack(run, 0, aa_stack_top);
        end = aavc_ticks();
        l2_out(l2n);
        elapsed = aavc_ticks();
        aavc_st.l2_us = ((after - start) + (elapsed - end)) / 75u;
        aavc_st.entries++;
    }
    elapsed = elapsed - before + au_ticks;
    au_ticks = 0;
    aavc_st.last_ticks = elapsed;
    if (elapsed > aavc_st.max_ticks) aavc_st.max_ticks = elapsed;
    if (r > 0) {
        /* A lifetime 32-bit cycle sum wraps after only 57 s of DSP work. */
        window_us += elapsed / 75u;
        aavc_st.mean_us = window_us / ++window_pics;
        if (window_pics == 150) window_us = window_pics = 0;
    }
    if (r > 0 && pic) {
        const iv_yuv_buf_t *f = &((dec_struct_t *)g_h->pv_codec_handle)->s_disp_frame_info;
        pic->y = (const uint8_t *)f->pv_y_buf;
        pic->u = (const uint8_t *)f->pv_u_buf;
        pic->v = pic->u + 1;
        pic->wd = f->u4_y_wd; pic->ht = f->u4_y_ht;
        pic->pitch = f->u4_y_strd; pic->cpitch = f->u4_u_strd;
        pic->fmt = 3;
        pic->ref = ((dec_struct_t *)g_h->pv_codec_handle)->ps_cur_slice->u1_nal_ref_idc != 0;
    }
    return r;
}
