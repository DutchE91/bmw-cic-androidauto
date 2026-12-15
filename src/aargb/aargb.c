/* aargb: our DM642 code for step B (AA picture straight into Carmine VRAM).
 *
 * Linked at 0x819f7000 (free at run time in the BMW dvd_dm642 image, see
 * docs/STEP_B_CARMINE.md) and added to the image as one more boot-table section by dspload,
 * which also points the H.264 decoder's XDM process() slot (interface table at 0x8197adf4,
 * entry 8 on C1A) at aa_process() and stores the original pointer in the header.
 *
 * aa_process():
 *  1. looks for our SEIs (user_data_unregistered, our UUID, hex text payload) in the first
 *     bytes of the input buffer: cicaalive sends them with every IDR and every 2 s. "AAB1":
 *     session, picture size, VRAM buffers, flags; "AAP1": SPS/PPS of the stream (avc mode);
 *  2. avc mode (flag 1): libavc (src/aavc, linked into this block) decodes the access unit
 *     and the BMW decoder is not called; otherwise the original process() runs;
 *  3. a decoded picture (libavc's, or the BMW one: outArgs[4] != 0) is cropped to the host's
 *     size, converted to UYVY 8 rows at a time and written as PCI master into the next of
 *     three Carmine VRAM buffers; then the status block (also in VRAM) the host polls.
 * AA streams are baseline without reordering: the picture decoded by a call is the one shown.
 *
 * Built with TI cgt 7.4.24: -mv6400 --abi=coffabi --mem_model:data=far; from the RTS library
 * only code (divisions, memcpy/memset), no data (B14 belongs to the BMW image).
 */
#include <stdint.h>
#include <string.h>
#include "aavc_dsp.h"
#include "aargb_conv.h"
extern uint8_t aa_l2_size[];   /* aargb.cmd: bytes of .aavc_l2 */

/* ---- DM642 registers ---- */
#define REG(a) (*(volatile uint32_t *)(a))
#define PCIIS   REG(0x01C00008)      /* PCI interrupt source / status (write 1 to clear) */
#define DSPMA   REG(0x01C00010)      /* master: DSP address (bits 31..2) */
#define PCIMA   REG(0x01C00014)      /* master: PCI address */
#define PCIMC   REG(0x01C00018)      /* master: count << 16 | start (1 = write to PCI) */
#define L2WIBAR REG(0x01844010)      /* L2 write-back + invalidate: base */
#define L2WIWC  REG(0x01844014)      /*                              word count */

/* ---- XDM 0.9 buffer descriptor (as the BMW vdd task passes it) ---- */
/* buffer descriptor as used here; the caller's one is read through desc_of(): the field
 * order was assumed {numBufs, bufs, bufSizes}, the car (2026-12-11) showed it is not (no input
 * accepted in 3000 calls), TI XDM's is {bufs, numBufs, bufSizes}: both are recognised. */
typedef struct { int32_t numBufs; uint8_t **bufs; int32_t *bufSizes; } BufDesc;
typedef int32_t (*ProcessFn)(void *, void *, void *, int32_t *, int32_t *);

int32_t aa_process(void *h, void *in, void *out, int32_t *inArgs, int32_t *outArgs);

#ifdef AA_HD
#include "aa_bank.h"
static int aa_query(void *, void *, aa_mem_t *);
static int aa_init(void *, aa_mem_t *, void *, void *);
#endif

/* ---- header at the load address, read and filled by dspload ---- */
/* const: COFF places it in .aahdr as loaded data (non-const would need .cinit, and there is
 * no C start-up here). Written at run time only through HDR (word 4 = state zeroed). */
#pragma DATA_SECTION(aa_hdr, ".aahdr")
const uint32_t aa_hdr[8] = {
    0x47524141u,                    /* "AARG" */
#ifdef AA_HD
    2,
#else
    1,
#endif
    (uint32_t)aa_process,           /* entry for the process() slot */
    0,                              /* original process(), written by dspload */
    0,                              /* 0 at load: state not zeroed yet */
    0,                              /* the image's log(level, fmt, ...), written by dspload */
#ifdef AA_HD
    (uint32_t)aa_query, (uint32_t)aa_init
#else
    0, 0
#endif
};
#define HDR ((volatile uint32_t *)aa_hdr)

/* lines in the DSP debug log (cicaalive.log "DSP(e7..."), level 10 like CreateDecoder's */
typedef int (*LogFn)(int, const char *, ...);
#define DLOG(...) do { LogFn lf_ = (LogFn)HDR[5]; if (lf_) lf_(10, __VA_ARGS__); } while (0)

#ifdef AA_HD
/* C1A IALG callbacks. The original constructor sees the unchanged prefix.
   Header words 6/7 are consumed by the loader before these callbacks run. */
static int aa_query(void *params, void *fx, aa_mem_t *r)
{
    typedef int (*query_t)(void *, void *, aa_mem_t *);
    int n = ((query_t)0x81951834u)(params, fx, r);
    if (n == 5 && r && aa_bank_record(&r[4]) && r[4].size <= 65536u)
        r[4].size = ((r[4].size + 127u) & ~127u) + AAVC_EXT_BYTES;
    return n;
}
static int aa_init(void *h, aa_mem_t *r, void *fx, void *params)
{
    typedef int (*init_t)(void *, aa_mem_t *, void *, void *);
    uint32_t bank = r ? aa_bank_address(&r[4]) : 0;
    int rc = ((init_t)0x81950c90u)(h, r, fx, params);
    HDR[6] = rc ? 0 : bank;
    HDR[4] = 0;
    return rc;
}
#endif

#define MAXW     1280u                     /* widest picture sent */
#define ROWS     8u                        /* rows converted per PCI batch */
#define SEG      0xF000u                   /* bytes per PCI master transfer */

/* config from the host (SEI) */
/* all mutable state in one block (uninitialized RAM: zeroed on the first call) */
static struct {
    uint32_t session, w, h, pitch_over, fmt_over, nbuf, status_bus;
    uint32_t buf_bus[3];
    uint32_t flags;                        /* bit 0: decode with libavc instead of Margi */
    uint32_t dst_pitch;
} cfg;
#define F_AVC 1u
#define F_L2  2u                           /* bit 1: C64x kernels in internal L2 (always now) */
#define F_ARGB 4u                          /* bit 2: ARGB8888 into the host's displayable (the CarPlay port's RGB route) */
static int have_cfg;
static uint32_t buf_index;                  /* buffer of the last picture written */

/* status block written to VRAM (host side: cicaalive) */
#pragma DATA_ALIGN(st, 128)
static uint32_t st[48];                    /* >= S_WORDS (checked below) */
enum { S_MAGIC, S_VER, S_SEQ, S_BUF, S_SESSION, S_NBUFS, S_YSZ, S_CSZ, S_PITCH, S_FMT,
       S_PCIERR, S_PCIIS, S_RC, S_OUTID, S_CALLS, S_Y, S_CB, S_CR, S_SKIP, S_CFGS,
       S_AVC_STATE, S_AVC_ERR, S_AVC_SIZE, S_AVC_PICS, S_AVC_LAST_US, S_AVC_MAX_US, S_AVC_AVG_US,
       S_AVC_ARENA, S_AVC_BAD, S_AVC_SPS, S_SEND_US, S_AVC_CALLS,
       /* version 3: the BMW A/V reference clock (docs/CLOCK_BLOCK.md); the host takes a
          snapshot only when S_CLK_SEQ0 == S_CLK_SEQ1 (the PCI write goes in address order) */
       S_CLK_SEQ0, S_CLK_REF, S_CLK_COUNTER, S_CLK_STATE0, S_CLK_DSP_TICK, S_CLK_FLAGS,
       S_CLK_REBASES, S_CLK_SEQ1,
       S_STRIPS_SENT, S_STRIPS_SAME, S_EXT_PEAK, S_AVC_ERRORS, S_STAMP, S_SESSION_PICS, S_L2_US, S_METADATA, S_WORDS };
typedef char st_fits[sizeof st / sizeof st[0] >= S_WORDS ? 1 : -1];

/* BMW A/V clock in the C1A image (dvd_dm642.bin, 2363004 B): reference getter (-1 while the
   clock is not started, else base + 45 * (counter - snapshot)), its state and counter.
   Used only when the getter's first three instruction words are the expected ones. */
#define CLK_GET    0x81f18654u
#define CLK_STATE  ((volatile uint32_t *)0x81908d50u)
#define CLK_COUNT  ((volatile uint32_t *)0x819ccdd8u)
static const uint32_t kClkSig[3] = { 0x01c6a829u, 0x02c6722bu, 0x027ca358u };
static int clk_ok = -1;                     /* -1 not checked yet, 0 no, 1 yes */

static const uint8_t kUuid[16] = {   /* our own UUID for the config SEI */
    0x6a, 0x8e, 0x41, 0x0c, 0x93, 0x5b, 0x4d, 0x27, 0xa1, 0x3e, 0x58, 0xc0, 0x2f, 0x77, 0x19, 0xd4 };

static void l2_wbinv(const void *p, uint32_t bytes)
{
    uint32_t a = (uint32_t)p & ~127u, end = ((uint32_t)p + bytes + 127u) & ~127u;
    while (a < end) {
        uint32_t words = (end - a) >> 2;
        uint32_t n = words > 0xff00u ? 0xff00u : words;
        uint32_t t = 0;
        L2WIBAR = a;
        L2WIWC = n;
        while (L2WIWC && ++t < 2000000u) ;
        a += n << 2;
    }
}

/* PCI master write, src word aligned, dst word aligned, bytes multiple of 4 */
static int pci_write(const void *src, uint32_t dst, uint32_t bytes)
{
    const uint8_t *s = (const uint8_t *)src;
    while (bytes) {
        uint32_t n = bytes > SEG ? SEG : bytes, t = 0, is;
        while ((PCIMC & 7u) && ++t < 1000000u) ;
        if (t >= 1000000u) return -1;
        DSPMA = (uint32_t)s;
        PCIMA = dst;
        PCIMC = (n << 16) | 1u;
        t = 0;
        while ((PCIMC & 7u) && ++t < 4000000u) ;
        is = PCIIS;
        st[S_PCIIS] = is;
        if (t >= 4000000u) return -2;
        s += n; dst += n; bytes -= n;
    }
    return 0;
}

/* ---- config SEI: UUID then "AAB1 session w h pitch fmt nbuf status buf0 buf1 buf2 dpitch"
 * as 8-digit hex words separated by spaces (no 00 00 sequences, no emulation bytes) ---- */
static int hexval(uint8_t c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static int parse_cfg(const uint8_t *p, const uint8_t *end)
{
    uint32_t v[12];
    int i, k;
    if (end - p < 4 + 12 * 9) return 0;
    if (p[0] != 'A' || p[1] != 'A' || p[2] != 'B' || p[3] != '1') return 0;
    p += 4;
    for (i = 0; i < 12; i++) {
        uint32_t x = 0;
        if (*p++ != ' ') return 0;
        for (k = 0; k < 8; k++) {
            int d = hexval(*p++);
            if (d < 0) return 0;
            x = x << 4 | (uint32_t)d;
        }
        v[i] = x;
    }
    if (v[1] < 64 || v[1] > MAXW || v[2] < 64 || v[2] > 720 || (v[1] & 1) || v[5] < 1 || v[5] > 3) return 0;
    if ((v[6] | v[7] | v[8] | v[9] | v[11]) & 3) return 0;
    for (i = 0; i < (int)v[5]; i++) if (!v[7 + i]) return 0;   /* never a PCI write to bus 0 */
    if (!v[6]) return 0;
    cfg.session = v[0]; cfg.w = v[1]; cfg.h = v[2]; cfg.pitch_over = v[3]; cfg.fmt_over = v[4];
    cfg.nbuf = v[5]; cfg.status_bus = v[6];
    cfg.buf_bus[0] = v[7]; cfg.buf_bus[1] = v[8]; cfg.buf_bus[2] = v[9];
    cfg.flags = v[10];
    cfg.dst_pitch = v[11];
    if (cfg.dst_pitch < cfg.w * ((cfg.flags & F_ARGB) ? 4u : 2u)) return 0;
    return 1;
}

/* second SEI: "AAP1 nnnnnnnn" then 2*n hex digits = SPS and PPS in Annex B (start codes) */
static int parse_sps_pps(const uint8_t *p, const uint8_t *end)
{
    static uint8_t b[120];
    uint32_t n = 0, i;
    int k;
    if (end - p < 13 || p[0] != 'A' || p[1] != 'A' || p[2] != 'P' || p[3] != '1' || p[4] != ' ') return 0;
    p += 5;
    for (k = 0; k < 8; k++) { int d = hexval(*p++); if (d < 0) return 0; n = n << 4 | (uint32_t)d; }
    if (!n || n > sizeof b || end - p < (int)(2 * n)) return 0;
    for (i = 0; i < n; i++) {
        int hi = hexval(p[0]), lo = hexval(p[1]);
        if (hi < 0 || lo < 0) return 0;
        b[i] = (uint8_t)(hi << 4 | lo);
        p += 2;
    }
    if (!st[S_AVC_SPS]) DLOG("AARG SPS/PPS %d bytes", n);
    aavc_set_sps_pps(b, n);
    st[S_AVC_SPS]++;
    return 1;
}

static uint32_t au_stamp;
static int au_marker(const uint8_t *p, uint32_t n)
{
    uint32_t i, slices = 0, stamp = 0;
    if (n != 40 || p[0] != 6 || p[1] != 5 || p[2] != 36 ||
        memcmp(p + 3, kUuid, 16) || memcmp(p + 19, "AAU1", 4)) return 0;
    for (i = 23; i < 39; ++i) {
        int d = hexval(p[i]);
        if (d < 0) return 0;
        if (i < 31) slices = (slices << 4) | (uint32_t)d;
        else stamp = (stamp << 4) | (uint32_t)d;
    }
    aavc_begin_au(slices);
    au_stamp = stamp;
    return 1;
}
static void scan_sei(const uint8_t *p, uint32_t n)
{
    const uint8_t *end;
    if (!p) return;
    if (n > 4096u) n = 4096u;
    end = p + n;
    for (; p + 16 + 4 <= end; p++) {
        int k;
        if (p[0] != kUuid[0] || p[1] != kUuid[1]) continue;
        for (k = 2; k < 16 && p[k] == kUuid[k]; k++) ;
        if (k < 16) continue;
        if (parse_cfg(p + 16, end)) {
            if (!have_cfg || st[S_SESSION] != cfg.session) {
                st[S_SEQ] = 0; st[S_SESSION_PICS] = 0; au_stamp = 0;
                aavc_begin_au(0);
                buf_index = cfg.nbuf ? cfg.nbuf - 1 : 0;   /* the first picture goes to buffer 0 */
                DLOG("AARG cfg session %x %dx%d flags %d status %x buf %x %x %x pitch %d",
                     cfg.session, cfg.w, cfg.h, cfg.flags, cfg.status_bus, cfg.buf_bus[0], cfg.buf_bus[1],
                     cfg.buf_bus[2], cfg.dst_pitch);
            }
            have_cfg = 1;
            st[S_SESSION] = cfg.session;
            st[S_CFGS]++;
        } else
            parse_sps_pps(p + 16, end);
    }
}

/* pitch of the BMW decoder's luma plane: host override, else the smallest pitch >= w
 * (multiple of 16) for which the plane holds a whole number of lines between h and 640 */
static uint32_t luma_pitch(uint32_t ysz)
{
    uint32_t p;
    if (cfg.pitch_over) return cfg.pitch_over;
    for (p = (cfg.w + 15u) & ~15u; p <= 2048u; p += 16u) {
        uint32_t lines = 0, acc = 0;
        while (acc < ysz && lines < 700u) { acc += p; lines++; }
        if (acc == ysz && lines >= cfg.h && lines <= 640u) return p;
    }
    return 0;
}

static int32_t last_state;

/* The history is speculative until pp_finish. A failed transfer forces a
 * complete refresh on the next use of that VRAM buffer. */
#define MAXSTRIPS 96u
#define FULL_EVERY 64u
#define TILE_W 32u
#define TILE_COLS (MAXW / TILE_W)
#define TILE_ROWS 60u
#define MAX_PARTIAL 32u    /* <= 256 row commands for partial spans per picture */
#define RUN_COST 160u      /* heuristic in pixels per row for one extra span */
typedef char tiles_fit[3u * TILE_ROWS * TILE_COLS <= AAVC_TILE_WORDS ? 1 : -1];
static uint32_t strip_h[3][MAXSTRIPS];
static struct {
    uint32_t valid, age, session, dst, stride, w, h, x, y, fmt, flags;
} history[3];

/* ---- picture -> VRAM, overlapped with the next decode (the CarPlay port's "pool yield") ----
 * The decoded picture N is not sent at once: it becomes "pending". While libavc decodes N+1 it
 * calls pp_yield() once per MB row (libavc patch yield-hook); each call converts the next rows
 * of N (UYVY or ARGB) into one of two 64 KB ping-pong buffers and starts the PCI master on the
 * other one without waiting for it. What is left of N is finished after that decode (pp_pump
 * with wait), then N's sequence number goes into the status block and N+1 becomes pending.
 * N's planes stay intact meanwhile: N is the reference of N+1 (AA: 1 ref frame, no B). A
 * non-reference N, or an IDR in the next input (libavc may then reuse N's buffer), is sent
 * whole before that decode. Strips equal to what a buffer already holds are skipped (hash).
 * Any width up to MAXW, any pitch: rows are contiguous in VRAM when the pitch is the row size
 * (the layer route registers its displayable at the picture width), else one PCI run per row. */
static struct {
    int active;                                /* a picture is pending */
    const uint8_t *Y, *U, *V;
    uint32_t pitch, cpitch, fmt, w, hgt, x0, y0, dst, bi, bpl;
    uint32_t next_y;                           /* first row not converted yet */
    uint32_t stride, flags, tiled, force, partial;
    uint32_t x[2], width[2], span, count;
    struct { int ready; uint32_t dst, rowbytes, total, sent; } b[2];
    int cur;                                   /* batch on the PCI (-1: none) */
    int err;
    uint32_t stamp, t_start, t_conv, t_wait, t_yield;  /* ticks of this picture */
} pp;
static struct { uint32_t pics, conv, wait, total, yields, sync, bytes, runs; } pps;   /* sums for the log */

static int pci_busy(void) { return (PCIMC & 7u) != 0; }

/* start the next PCI run of batch k (PCI idle) */
static void pp_kick(int k)
{
    uint32_t off = pp.b[k].sent, n, src, dst;
    const uint8_t *buf = aavc_pp_buf((uint32_t)k);
    src = (uint32_t)(buf + off);
    dst = pp.b[k].dst;
    if (pp.stride == pp.b[k].rowbytes) {
        n = pp.b[k].total - off; if (n > SEG) n = SEG;
        pp.b[k].dst += n;
    } else {
        n = pp.b[k].rowbytes;
        pp.b[k].dst += pp.stride;
    }
    pps.bytes += n; pps.runs++;
    DSPMA = src; PCIMA = dst; PCIMC = (n << 16) | 1u;
    pp.b[k].sent += n;
}

/* Bound fragmentation by splitting only on the largest clean gap. Keep
 * contiguous DMA when partial runs would save too little work. */
static void pp_plan(uint32_t y, uint32_t r)
{
    uint32_t si = y / ROWS;
    pp.span = 0; pp.count = 0;
    pp.x[0] = 0; pp.width[0] = pp.w;
    if (pp.tiled) {
        uint32_t *cache = aavc_tile_cache() + (pp.bi * TILE_ROWS + si) * TILE_COLS;
        uint32_t x, left = pp.w, end = 0, gap = 0, split = 0;
        const uint8_t *luma = pp.Y + (pp.y0 + y) * pp.pitch + pp.x0;
        const uint8_t *uv = pp.U + ((pp.y0 + y) >> 1) * pp.cpitch + pp.x0;
        for (x = 0; x < pp.w; x += TILE_W) {
            uint32_t h = tile_hash_nv12(luma + x, uv + x, pp.pitch, pp.cpitch);
            if (pp.force || cache[x / TILE_W] != h) {
                cache[x / TILE_W] = h;
                if (!end) left = x;
                else if (x - end > gap) { gap = x - end; split = end; }
                end = x + TILE_W;
            }
        }
        if (!end) return;
        if (gap > RUN_COST && pp.partial + 2 <= MAX_PARTIAL &&
            end - left - gap + 2 * RUN_COST < pp.w) {
            pp.x[0] = left; pp.width[0] = split - left;
            pp.x[1] = split + gap; pp.width[1] = end - pp.x[1];
            pp.count = 2; pp.partial += 2;
            return;
        }
        if (pp.partial < MAX_PARTIAL && end - left + RUN_COST < pp.w) {
            pp.x[0] = left; pp.width[0] = end - left; pp.partial++;
        }
    } else {
        uint32_t h = strip_hash(pp.Y, pp.U, pp.V, pp.pitch, pp.cpitch, pp.fmt, pp.x0, pp.y0 + y, r, pp.w);
        if (si < MAXSTRIPS) {
            if (!pp.force && strip_h[pp.bi][si] == h) return;
            strip_h[pp.bi][si] = h;
        }
    }
    pp.count = 1;
}

static void pp_prepare(int k)
{
    uint32_t t0 = aavc_ticks(), used = 0, *d32;
    uint8_t *buf = aavc_pp_buf((uint32_t)k);
    pp.b[k].sent = 0;
    while (pp.next_y < pp.hgt && used + pp.bpl * ROWS <= AAVC_PP_BUF) {
        uint32_t y = pp.next_y, r = pp.hgt - y < ROWS ? pp.hgt - y : ROWS, kk, x, w;
        if (pp.span == pp.count) pp_plan(y, r);
        if (!pp.count) {
            st[S_STRIPS_SAME]++; pp.next_y += r;
            if (used) break;
            continue;
        }
        w = pp.width[pp.span];
        if (used && w != pp.w) break;  /* leave the planned span for the next batch */
        x = pp.x0 + pp.x[pp.span];
        if (!used) {
            pp.b[k].dst = pp.dst + y * pp.stride + pp.x[pp.span] * 4u;
            pp.b[k].rowbytes = w == pp.w ? pp.bpl : w * 4u;
        }
        d32 = (uint32_t *)(buf + used);
        for (kk = 0; kk < r; kk++) {
            uint32_t yy = pp.y0 + y + kk, cy = pp.fmt != 2 ? yy >> 1 : yy;
            if (pp.flags & F_ARGB) {
                if (pp.fmt == 3)
                    conv_row_argb(d32, pp.Y + yy * pp.pitch + x, pp.U + cy * pp.cpitch + x, pp.U + cy * pp.cpitch + x + 1, 2u, w);
                else
                    conv_row_argb(d32, pp.Y + yy * pp.pitch + x, pp.U + cy * pp.cpitch + (x >> 1), pp.V + cy * pp.cpitch + (x >> 1), 1u, w);
            } else if (pp.fmt == 3)
                conv_row_sp(d32, pp.Y + yy * pp.pitch + x, pp.U + cy * pp.cpitch + x, w);
            else
                conv_row(d32, pp.Y + yy * pp.pitch + x, pp.U + cy * pp.cpitch + (x >> 1), pp.V + cy * pp.cpitch + (x >> 1), w);
            d32 += pp.b[k].rowbytes >> 2;
        }
        used += r * pp.b[k].rowbytes;
        if (++pp.span == pp.count) { pp.next_y += r; st[S_STRIPS_SENT]++; }
        if (w != pp.w) break;
    }
    pp.b[k].total = used;
    if (pp.b[k].total) { l2_wbinv(buf, pp.b[k].total); pp.b[k].ready = 1; }
    pp.t_conv += aavc_ticks() - t0;
}

static void pp_finish(void)
{
    uint32_t total = aavc_ticks() - pp.t_start;
    pp.active = 0;
    if (pp.err) {
        history[pp.bi].valid = 0;
        if (!st[S_PCIERR]) DLOG("AARG PCI write failed PCIIS %x dst %x", st[S_PCIIS], pp.dst);
        st[S_PCIERR]++;
        return;
    }
    history[pp.bi].valid = 1;
    st[S_SEND_US] = (pp.t_conv + pp.t_wait) * 8u / 600u;
    if (!st[S_SEQ]) DLOG("AARG first picture to VRAM %x (%dx%d %s, %d us)", pp.dst, pp.w, pp.hgt,
                         (cfg.flags & F_ARGB) ? "ARGB" : "UYVY", st[S_SEND_US]);
    st[S_STAMP] = pp.stamp;
    st[S_BUF] = pp.bi;
    st[S_SEQ]++;
    pps.pics++; pps.conv += pp.t_conv; pps.wait += pp.t_wait; pps.total += total; pps.yields += pp.t_yield;
    if (pps.pics >= 150u) {
        DLOG("AARG pipe %d pics: convert %d us, PCI wait %d us, yields %d, sync %d (per picture)",
             pps.pics, pps.conv / pps.pics * 8u / 600u, pps.wait / pps.pics * 8u / 600u,
             pps.yields / pps.pics, pps.sync);
        DLOG("AARG PCI avg %d bytes %d runs", pps.bytes / pps.pics, pps.runs / pps.pics);
        pps.bytes = pps.runs = 0;
        pps.pics = pps.conv = pps.wait = pps.total = pps.yields = pps.sync = 0;
    }
}

/* advance the pending picture; wait = 1: until it is all in VRAM */
static void pp_pump(int wait)
{
    while (pp.active && !pp.err) {
        int other;
        if (pci_busy()) {
            if (!wait) {                          /* prepare the other buffer meanwhile */
                other = pp.cur < 0 ? 0 : 1 - pp.cur;
                if (!pp.b[other].ready && pp.next_y < pp.hgt) { pp_prepare(other); continue; }
                return;
            }
            { uint32_t t0 = aavc_ticks(), t = 0; while (pci_busy() && ++t < 4000000u) ; pp.t_wait += aavc_ticks() - t0;
              if (t >= 4000000u) { pp.err = 1; break; } }
            continue;
        }
        st[S_PCIIS] = PCIIS;
        if (pp.cur >= 0 && pp.b[pp.cur].sent < pp.b[pp.cur].total) { pp_kick(pp.cur); continue; }
        if (pp.cur >= 0) { pp.b[pp.cur].ready = 0; other = 1 - pp.cur; pp.cur = pp.b[other].ready ? other : -1; }
        if (pp.cur < 0) {
            if (pp.b[0].ready) pp.cur = 0;
            else if (pp.b[1].ready) pp.cur = 1;
        }
        if (pp.cur >= 0) { pp_kick(pp.cur); continue; }
        if (pp.next_y < pp.hgt) { pp_prepare(0); continue; }
        pp_finish();                              /* all rows sent, PCI idle */
        return;
    }
    if (pp.err) pp_finish();
}

static void pp_yield(void) { if (pp.active) { pp.t_yield++; pp_pump(0); } }
static uint32_t pp_ref;                         /* the pending picture is a reference picture */

/* an IDR slice in the input (AVC 4-byte lengths, Annex B or one bare NAL) */
static int has_idr(const uint8_t *b, uint32_t n)
{
    uint32_t i = 0, len;
    while (i + 4 < n) {                         /* AVC: lengths that add up to n */
        len = (uint32_t)b[i] << 24 | (uint32_t)b[i + 1] << 16 | (uint32_t)b[i + 2] << 8 | b[i + 3];
        if (!len || len > n - i - 4) break;
        if ((b[i + 4] & 31u) == 5u) return 1;
        i += 4 + len;
        if (i == n) return 0;
    }
    for (i = 0; i + 3 < n; i++)                 /* Annex B */
        if (!b[i] && !b[i + 1] && b[i + 2] == 1) { if ((b[i + 3] & 31u) == 5u) return 1; i += 2; }
    return n && (b[0] & 31u) == 5u;             /* one bare NAL */
}

/* picture -> pending (crop to cfg.w x cfg.h, centred when the decoded picture is larger) */
static void pp_start(const uint8_t *Y, const uint8_t *U, const uint8_t *V, uint32_t pitch,
                     uint32_t cpitch, uint32_t fmt, uint32_t pw, uint32_t ph)
{
    uint32_t w = cfg.w, hgt = cfg.h, k;
    if (pp.active) pp_pump(1);
    if (w > pw) w = pw & ~1u;
    if (hgt > ph) hgt = ph;
    memset(&pp, 0, sizeof pp);
    pp.Y = Y; pp.U = U; pp.V = V; pp.pitch = pitch; pp.cpitch = cpitch; pp.fmt = fmt;
    pp.w = w; pp.hgt = hgt;
    pp.x0 = ((pw - w) >> 1) & ~1u;
    pp.y0 = (pw == 1280u && ph == 720u && hgt == 480u) ? 0u : ((ph - hgt) >> 1) & ~1u;
    pp.bpl = w * ((cfg.flags & F_ARGB) ? 4u : 2u);
    buf_index = buf_index + 1 >= cfg.nbuf ? 0 : buf_index + 1;
    pp.bi = buf_index;
    pp.dst = cfg.buf_bus[buf_index];
    pp.cur = -1;
    pp.stamp = au_stamp; au_stamp = 0;
    pp.t_start = aavc_ticks();
    if (!w || !hgt || pp.bpl * ROWS > AAVC_PP_BUF || w > MAXW) { st[S_SKIP]++; return; }
    pp.stride = cfg.dst_pitch; pp.flags = cfg.flags;
    pp.tiled = fmt == 3 && (pp.flags & F_ARGB) && !(w % TILE_W) &&
               !(hgt % ROWS) && hgt <= TILE_ROWS * ROWS;
    k = pp.bi;
    pp.force = !history[k].valid || ++history[k].age >= FULL_EVERY ||
        history[k].session != cfg.session || history[k].dst != pp.dst ||
        history[k].stride != pp.stride || history[k].flags != pp.flags ||
        history[k].w != w || history[k].h != hgt || history[k].fmt != fmt ||
        history[k].x != pp.x0 || history[k].y != pp.y0;
    if (pp.force) {
        history[k].age = 0; history[k].session = cfg.session;
        history[k].dst = pp.dst; history[k].stride = pp.stride; history[k].flags = pp.flags;
        history[k].w = w; history[k].h = hgt; history[k].fmt = fmt;
        history[k].x = pp.x0; history[k].y = pp.y0;
    }
    history[k].valid = 0;
    pp.active = 1;
}

/* the BMW decoder path: send at once */
static void send_planes(const uint8_t *Y, const uint8_t *U, const uint8_t *V, uint32_t pitch,
                        uint32_t cpitch, uint32_t fmt, uint32_t pw, uint32_t ph)
{
    pp_start(Y, U, V, pitch, cpitch, fmt, pw, ph);
    pp_pump(1);
}

/* picture of the BMW decoder (outBufs: 4:2:0 or 4:2:2 planes, told apart by their sizes) */
static void send_margi(const BufDesc *out)
{
    uint32_t ysz, csz, pitch, fmt;
    const uint8_t *Y, *U, *V;
    if (!out || !out->bufs || !out->bufSizes || out->numBufs < 3) { st[S_SKIP]++; return; }
    st[S_NBUFS] = (uint32_t)out->numBufs;
    ysz = (uint32_t)out->bufSizes[0];
    csz = (uint32_t)out->bufSizes[1];
    st[S_YSZ] = ysz; st[S_CSZ] = csz;
    Y = out->bufs[0]; U = out->bufs[1]; V = out->bufs[2];
    st[S_Y] = (uint32_t)Y; st[S_CB] = (uint32_t)U; st[S_CR] = (uint32_t)V;
    if (cfg.fmt_over) fmt = cfg.fmt_over;
    else if (csz * 4u == ysz) fmt = 1;      /* 4:2:0 planar */
    else if (csz * 2u == ysz) fmt = 2;      /* 4:2:2 planar */
    else fmt = 0;
    st[S_FMT] = fmt;
    pitch = luma_pitch(ysz);
    st[S_PITCH] = pitch;
    if (!fmt || fmt > 2 || !pitch || !Y || !U || !V || cfg.w > MAXW) { st[S_SKIP]++; return; }
    l2_wbinv(Y, ysz);
    l2_wbinv(U, csz);
    l2_wbinv(V, csz);
    send_planes(Y, U, V, pitch, pitch >> 1, fmt, pitch, ysz / pitch);
}

/* clock words of the status block (flags bit 0: clock known in this image) */
static void clk_sample(void)
{
    static uint32_t seq;
    uint32_t state0;
    if (clk_ok < 0) {
        const volatile uint32_t *c = (const volatile uint32_t *)CLK_GET;
        clk_ok = c[0] == kClkSig[0] && c[1] == kClkSig[1] && c[2] == kClkSig[2];
        DLOG("AARG clock getter %s", clk_ok ? "found (C1A)" : "not found: clock words stay 0");
    }
    if (!clk_ok) return;
    seq++;
    st[S_CLK_SEQ0] = seq;
    st[S_CLK_DSP_TICK] = aavc_ticks();
    st[S_CLK_REF] = (uint32_t)((int32_t (*)(void))CLK_GET)();
    st[S_CLK_COUNTER] = *CLK_COUNT;
    state0 = CLK_STATE[0];
    if (state0 != st[S_CLK_STATE0]) st[S_CLK_REBASES]++;
    st[S_CLK_STATE0] = state0;
    st[S_CLK_FLAGS] = 1u;
    st[S_CLK_SEQ1] = seq;
}

static void send_status(void)
{
    st[S_MAGIC] = 0x53524141u;   /* "AARS" */
    st[S_VER] = 5;
    st[S_L2_US] = aavc_st.l2_us; st[S_METADATA] = aavc_st.metadata;
    clk_sample();
    st[S_AVC_STATE] = (uint32_t)aavc_st.state;
    st[S_AVC_ERR] = aavc_st.err;
    st[S_AVC_SIZE] = aavc_st.wd << 16 | aavc_st.ht;
    st[S_AVC_PICS] = aavc_st.pictures;
    st[S_AVC_CALLS] = aavc_st.calls;
    st[S_AVC_LAST_US] = aavc_st.last_ticks / 75u;   /* timer = CPU/8, CPU 600 MHz */
    st[S_AVC_MAX_US] = aavc_st.max_ticks / 75u;
    st[S_AVC_AVG_US] = aavc_st.mean_us;
    st[S_AVC_ARENA] = aavc_st.arena_peak;
    st[S_EXT_PEAK] = aavc_st.external_peak;
    st[S_AVC_ERRORS] = aavc_st.errors;
    st[S_AVC_BAD] = aavc_st.bad_input;
    l2_wbinv(st, sizeof st);
    if (pci_write(st, cfg.status_bus, sizeof st)) st[S_PCIERR]++;
}

/* libavc decodes the access unit; the BMW decoder is not called. outArgs as the BMW decoder
 * leaves them for "input used, no picture" (assumed: [1] error, [2] bytes used, [4] ID). */
static int32_t avc_process(BufDesc *in, int32_t *inArgs, int32_t *outArgs)
{
    aavc_pic_t pic;
    uint32_t n = (uint32_t)inArgs[1];
    int32_t r;
    if ((uint32_t)in->bufSizes[0] < n) n = (uint32_t)in->bufSizes[0];
    if (au_marker(in->bufs[0], n)) {
        if (outArgs) { outArgs[1] = 0; outArgs[2] = (int32_t)n; outArgs[4] = 0; }
        return 0;
    }
    aavc_yield_fn = pp_yield;
    /* the pending picture must be sent before this decode if libavc may reuse its buffer */
    if (pp.active && (!pp_ref || has_idr(in->bufs[0], n))) { pps.sync++; pp_pump(1); }
    r = aavc_decode(in->bufs[0], n, &pic);
    if (r > 0 && have_cfg) { st[S_SESSION_PICS]++; pp_start(pic.y, pic.u, pic.v, pic.pitch, pic.cpitch, pic.fmt, pic.wd, pic.ht); pp_ref = pic.ref; }
    else if (pp.active && !aavc_pending_slices()) pp_pump(1);             /* no new picture (SEI, header): send the pending one now */
    if (outArgs) { outArgs[1] = 0; outArgs[2] = (int32_t)n; outArgs[4] = 0; }
    return 0;
}

/* SDRAM, or internal RAM (L2 0x100..0x3ffff: task stacks may live there) */
static int is_ptr(uint32_t a) { return (a >= 0x80000000u && a < 0x84000000u) || (a >= 0x100u && a < 0x40000u); }

/* the caller's descriptor in either field order; 0: not recognised. Order 1: {numBufs, bufs,
 * bufSizes}, order 2: {bufs, numBufs, bufSizes} (XDM). */
static int desc_of(const void *d, BufDesc *o)
{
    const uint32_t *w = (const uint32_t *)d;
    if (!d || !is_ptr((uint32_t)d)) return 0;
    if (w[0] >= 1u && w[0] <= 16u && is_ptr(w[1]) && is_ptr(w[2])) {
        o->numBufs = (int32_t)w[0]; o->bufs = (uint8_t **)w[1]; o->bufSizes = (int32_t *)w[2];
        return 1;
    }
    if (is_ptr(w[0]) && w[1] >= 1u && w[1] <= 16u && is_ptr(w[2])) {
        o->bufs = (uint8_t **)w[0]; o->numBufs = (int32_t)w[1]; o->bufSizes = (int32_t *)w[2];
        return 2;
    }
    return 0;
}

int32_t aa_process(void *h, void *in_raw, void *out_raw, int32_t *inArgs, int32_t *outArgs)
{
    ProcessFn orig = (ProcessFn)HDR[3];
    int32_t rc;
    BufDesc bi, bo, *in = &bi, *out = &bo;
    int lin = desc_of(in_raw, &bi), lout = desc_of(out_raw, &bo);
    int ok_in = lin && bi.bufs[0] && is_ptr((uint32_t)bi.bufs[0]) && inArgs;
    if (!lout) out = 0;
    if (!HDR[4]) {
        volatile uint32_t *z;
        aavc_boot();                 /* zeroes .bss/.far of the whole block, runs .cinit */
        for (z = (volatile uint32_t *)&cfg; z < (volatile uint32_t *)(&cfg + 1); z++) *z = 0;
        for (z = st; z < st + S_WORDS; z++) *z = 0;
        have_cfg = 0;
        buf_index = 0;
        last_state = 0;
#ifdef AA_HD
        aavc_external((uint8_t *)HDR[6]);
        DLOG("AARG HD bank %x bytes %u", HDR[6], AAVC_EXT_BYTES);
#endif
        HDR[4] = 1;
        DLOG("AARG v3 first call: libavc block, log %x", HDR[5]);
        /* L2 plan (docs/STEP_B_CARMINE.md): how much of L2 is cache (CCFG.L2MODE) and L1/L2 setup */
        DLOG("AARG CCFG %x L2WBAR %x MAR128 %x", *(volatile uint32_t *)0x01840000u,
             *(volatile uint32_t *)0x01844000u, *(volatile uint32_t *)0x01848200u);
    }
    if (st[S_CALLS] < 3) {          /* raw descriptors, whatever their layout */
        const uint32_t *a = (const uint32_t *)in_raw, *b = (const uint32_t *)out_raw;
        DLOG("AARG raw %d: in %x [%x %x %x] out %x [%x %x %x] inArgs %x [%x %x %x] layout in %d out %d",
             st[S_CALLS], (uint32_t)a, a && is_ptr((uint32_t)a) ? a[0] : 0, a && is_ptr((uint32_t)a) ? a[1] : 0,
             a && is_ptr((uint32_t)a) ? a[2] : 0, (uint32_t)b, b && is_ptr((uint32_t)b) ? b[0] : 0,
             b && is_ptr((uint32_t)b) ? b[1] : 0, b && is_ptr((uint32_t)b) ? b[2] : 0, (uint32_t)inArgs,
             inArgs && is_ptr((uint32_t)inArgs) ? inArgs[0] : 0, inArgs && is_ptr((uint32_t)inArgs) ? inArgs[1] : 0,
             inArgs && is_ptr((uint32_t)inArgs) ? inArgs[2] : 0, lin, lout);
    }
    if (ok_in && st[S_CALLS] < 3) {
        const uint8_t *b = in->bufs[0];
        DLOG("AARG in %d: bytes %d size %d: %x %x %x %x %x %x %x %x", st[S_CALLS], inArgs[1], in->bufSizes[0],
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
    }
    if (ok_in) {
        uint32_t n = (uint32_t)inArgs[1];
        if (n > (uint32_t)in->bufSizes[0]) n = (uint32_t)in->bufSizes[0];
        if (n && (!in->bufs[0][0] || (in->bufs[0][0] & 31u) == 6u))
            scan_sei(in->bufs[0], n);
    }
    if (aavc_st.state == 0 && !aavc_l2_on) {   /* always (no switch): before create only */
        aavc_l2_on = 1;
        DLOG("AARG hot code in L2 on (0x1ce00, %u B), deblocking off", (unsigned)aa_l2_size);
    }
    if (ok_in && have_cfg && (cfg.flags & F_AVC) && aavc_st.state < 0) {
        /* Do not feed the native PAL decoder a frame after an arena failure. */
        if (outArgs) { outArgs[1] = 0; outArgs[2] = inArgs[1]; outArgs[4] = 0; }
        rc = 0;
    } else if (ok_in && have_cfg && (cfg.flags & F_AVC) && aavc_st.state >= 0)
        rc = avc_process(in, inArgs, outArgs);
    else {
        rc = orig(h, in_raw, out_raw, inArgs, outArgs);
        if (have_cfg && outArgs && outArgs[4]) {
            st[S_OUTID] = (uint32_t)outArgs[4];
            send_margi(out);
        }
    }
    st[S_CALLS]++;
    st[S_RC] = (uint32_t)rc;
    if (aavc_st.state != last_state) {
        last_state = aavc_st.state;
        DLOG("AARG avc state %d err %x size %dx%d arena %d", aavc_st.state, aavc_st.err, aavc_st.wd, aavc_st.ht,
             aavc_st.arena_peak);
    }
    if (st[S_CALLS] % 300u == 1u)
        DLOG("AARG calls %d cfg %d avc %d pics %d bad %d us avg %d max %d send %d seq %d pcierr %d strips %d same %d",
             st[S_CALLS], have_cfg, aavc_st.calls, aavc_st.pictures, aavc_st.bad_input,
             aavc_st.mean_us, aavc_st.max_ticks / 75u,
             st[S_SEND_US], st[S_SEQ], st[S_PCIERR], st[S_STRIPS_SENT], st[S_STRIPS_SAME]);
    if (have_cfg) send_status();
    return rc;
}
