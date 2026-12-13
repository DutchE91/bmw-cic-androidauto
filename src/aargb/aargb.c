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

/* ---- header at the load address, read and filled by dspload ---- */
/* const: COFF places it in .aahdr as loaded data (non-const would need .cinit, and there is
 * no C start-up here). Written at run time only through HDR (word 4 = state zeroed). */
#pragma DATA_SECTION(aa_hdr, ".aahdr")
const uint32_t aa_hdr[8] = {
    0x47524141u,                    /* "AARG" */
    1,                              /* version */
    (uint32_t)aa_process,           /* entry for the process() slot */
    0,                              /* original process(), written by dspload */
    0,                              /* 0 at load: state not zeroed yet */
    0,                              /* the image's log(level, fmt, ...), written by dspload */
    0, 0
};
#define HDR ((volatile uint32_t *)aa_hdr)

/* lines in the DSP debug log (cicaalive.log "DSP(e7..."), level 10 like CreateDecoder's */
typedef int (*LogFn)(int, const char *, ...);
#define DLOG(...) do { LogFn lf_ = (LogFn)HDR[5]; if (lf_) lf_(10, __VA_ARGS__); } while (0)

#define MAXW     1280u                     /* widest picture sent */
#define ROWS     8u                        /* rows converted per PCI batch */
#define SEG      0xF000u                   /* bytes per PCI master transfer */
#pragma DATA_ALIGN(rowbuf, 128)
static uint32_t rowbuf[MAXW / 2u * ROWS];  /* UYVY of ROWS rows */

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
       S_STRIPS_SENT, S_STRIPS_SAME, S_WORDS };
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
                st[S_SEQ] = 0;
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

/* strips already in each VRAM buffer: hash of their source samples; a strip with the same
 * hash is neither converted nor sent. The key (geometry) resets a buffer's table; every
 * FULL_EVERY pictures a buffer is sent whole (heals a hash collision or a lost write). */
#define MAXSTRIPS 96u                      /* 768 rows / ROWS */
#define FULL_EVERY 64u
static uint32_t strip_h[3][MAXSTRIPS], strip_key[3], strip_age[3];

/* planes -> UYVY, ROWS rows at a time, PCI-written to the next VRAM buffer. The picture is
 * cropped to cfg.w x cfg.h, centred when the decoded picture is larger. */
static void send_planes(const uint8_t *Y, const uint8_t *U, const uint8_t *V, uint32_t pitch,
                        uint32_t cpitch, uint32_t fmt, uint32_t pw, uint32_t ph)
{
    uint32_t w = cfg.w, hgt = cfg.h, k, y, r, x0, y0, t0 = aavc_ticks();
    uint32_t dst;
    int rc = 0;
    if (w > pw) w = pw & ~1u;
    if (hgt > ph) hgt = ph;
    x0 = ((pw - w) >> 1) & ~1u;
    y0 = ((ph - hgt) >> 1) & ~1u;
    buf_index = buf_index + 1 >= cfg.nbuf ? 0 : buf_index + 1;
    dst = cfg.buf_bus[buf_index];
    {
        uint32_t key = (w << 20) ^ (hgt << 8) ^ x0 ^ (y0 << 4) ^ (fmt << 30) ^ cfg.session ^ dst;
        uint32_t *t = strip_h[buf_index];
        if (strip_key[buf_index] != key || ++strip_age[buf_index] >= FULL_EVERY || hgt > MAXSTRIPS * ROWS) {
            for (k = 0; k < MAXSTRIPS; k++) t[k] = 0;
            strip_key[buf_index] = key;
            strip_age[buf_index] = 0;
        }
    }
    for (y = 0; y < hgt && !rc; y += r) {
        uint32_t *d32 = rowbuf, hsh, si = y / ROWS;
        r = hgt - y < ROWS ? hgt - y : ROWS;
        hsh = strip_hash(Y, U, V, pitch, cpitch, fmt, x0, y0 + y, r, w) | 1u;    /* 0 = unknown */
        if (si < MAXSTRIPS && strip_h[buf_index][si] == hsh) { st[S_STRIPS_SAME]++; continue; }
        {   /* UYVY: the ROWS rows in one go; ARGB (twice the bytes): ROWS / 2 rows at a time */
            uint32_t argb = (cfg.flags & F_ARGB) != 0, bpl = w * (argb ? 4u : 2u), sub = argb ? ROWS / 2u : ROWS, k0, n;
            for (k0 = 0; k0 < r && !rc; k0 += n) {
                n = r - k0 < sub ? r - k0 : sub;
                d32 = rowbuf;
                for (k = 0; k < n; k++) {
                    uint32_t yy = y0 + y + k0 + k, cy = fmt != 2 ? yy >> 1 : yy;
                    if (argb) {
                        if (fmt == 3)
                            conv_row_argb(d32, Y + yy * pitch + x0, U + cy * cpitch + x0, U + cy * cpitch + x0 + 1, 2u, w);
                        else
                            conv_row_argb(d32, Y + yy * pitch + x0, U + cy * cpitch + (x0 >> 1), V + cy * cpitch + (x0 >> 1), 1u, w);
                    } else if (fmt == 3)
                        conv_row_sp(d32, Y + yy * pitch + x0, U + cy * cpitch + x0, w);
                    else
                        conv_row(d32, Y + yy * pitch + x0, U + cy * cpitch + (x0 >> 1), V + cy * cpitch + (x0 >> 1), w);
                    d32 += bpl >> 2;
                }
                l2_wbinv(rowbuf, n * bpl);
                if (cfg.dst_pitch == bpl)
                    rc = pci_write(rowbuf, dst + (y + k0) * bpl, n * bpl);
                else
                    for (k = 0; k < n && !rc; k++)
                        rc = pci_write((uint8_t *)rowbuf + k * bpl, dst + (y + k0 + k) * cfg.dst_pitch, bpl);
            }
        }
        if (si < MAXSTRIPS) strip_h[buf_index][si] = rc ? 0 : hsh;
        st[S_STRIPS_SENT]++;
    }
    st[S_SEND_US] = (aavc_ticks() - t0) * 8u / 600u;
    if (rc) {
        strip_key[buf_index] = 0;              /* buffer content unknown: send it whole next time */
        if (!st[S_PCIERR]) DLOG("AARG PCI write failed rc %d PCIIS %x dst %x", rc, st[S_PCIIS], dst);
        st[S_PCIERR]++;
        return;
    }
    if (!st[S_SEQ]) DLOG("AARG first picture to VRAM %x (%dx%d, %d us)", dst, w, hgt, st[S_SEND_US]);
    st[S_BUF] = buf_index;
    st[S_SEQ]++;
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
    st[S_VER] = 3;
    clk_sample();
    st[S_AVC_STATE] = (uint32_t)aavc_st.state;
    st[S_AVC_ERR] = aavc_st.err;
    st[S_AVC_SIZE] = aavc_st.wd << 16 | aavc_st.ht;
    st[S_AVC_PICS] = aavc_st.pictures;
    st[S_AVC_CALLS] = aavc_st.calls;
    st[S_AVC_LAST_US] = aavc_st.last_ticks * 8u / 600u;   /* timer = CPU/8, CPU 600 MHz */
    st[S_AVC_MAX_US] = aavc_st.max_ticks * 8u / 600u;
    st[S_AVC_AVG_US] = aavc_st.calls ? aavc_st.sum_ticks / aavc_st.calls * 8u / 600u : 0;
    st[S_AVC_ARENA] = aavc_st.arena_peak;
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
    r = aavc_decode(in->bufs[0], n, &pic);
    if (r > 0 && have_cfg) send_planes(pic.y, pic.u, pic.v, pic.pitch, pic.cpitch, pic.fmt, pic.wd, pic.ht);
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
    if (ok_in) scan_sei(in->bufs[0], (uint32_t)in->bufSizes[0]);
    if (aavc_st.state == 0 && !aavc_l2_on) {   /* always (no switch): before create only */
        aavc_l2_on = 1;
        DLOG("AARG hot code in L2 on (0x1ce00, %u B), deblocking off", (unsigned)aa_l2_size);
    }
    if (ok_in && have_cfg && (cfg.flags & F_AVC) && aavc_st.state >= 0)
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
             aavc_st.calls ? aavc_st.sum_ticks / aavc_st.calls * 8u / 600u : 0, aavc_st.max_ticks * 8u / 600u,
             st[S_SEND_US], st[S_SEQ], st[S_PCIERR], st[S_STRIPS_SENT], st[S_STRIPS_SAME]);
    if (have_cfg) send_status();
    return rc;
}
