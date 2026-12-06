/* aargb: our DM642 code for step B (AA picture straight into Carmine VRAM).
 *
 * Linked at 0x819f7000 (free at run time in the BMW dvd_dm642 image, see
 * docs/STEP_B_CARMINE.md) and added to the image as one more boot-table section by dspload,
 * which also points the H.264 decoder's XDM process() slot (interface table at 0x8197adf4,
 * entry 8 on C1A) at aa_process() and stores the original pointer in the header.
 *
 * aa_process():
 *  1. looks for our config SEI (user_data_unregistered, our UUID, hex text payload) in the
 *     first bytes of the input buffer: cicaalive puts it in front of every IDR;
 *  2. calls the original process();
 *  3. when a picture came out (outArgs[4], output ID != 0) and a config is known: converts
 *     the decoded planes (outBufs->bufs[0..2], 4:2:0 or 4:2:2, told apart by the plane sizes,
 *     or overridden by the host) to UYVY in SDRAM and writes it as PCI master into one of
 *     three Carmine VRAM buffers, then writes a status block (also in VRAM) the host polls.
 * AA streams are baseline without reordering: the picture decoded by a call is the one shown.
 *
 * Built with TI cgt 7.4.24: -mv6400 --abi=coffabi --mem_model:data=far, no RTS library
 * (B14 belongs to the BMW image). No division, no library calls.
 */
#include <stdint.h>

/* ---- DM642 registers ---- */
#define REG(a) (*(volatile uint32_t *)(a))
#define PCIIS   REG(0x01C00008)      /* PCI interrupt source / status (write 1 to clear) */
#define DSPMA   REG(0x01C00010)      /* master: DSP address (bits 31..2) */
#define PCIMA   REG(0x01C00014)      /* master: PCI address */
#define PCIMC   REG(0x01C00018)      /* master: count << 16 | start (1 = write to PCI) */
#define L2WIBAR REG(0x01844010)      /* L2 write-back + invalidate: base */
#define L2WIWC  REG(0x01844014)      /*                              word count */

/* ---- XDM 0.9 buffer descriptor (as the BMW vdd task passes it) ---- */
typedef struct { int32_t numBufs; uint8_t **bufs; int32_t *bufSizes; } BufDesc;
typedef int32_t (*ProcessFn)(void *, BufDesc *, BufDesc *, int32_t *, int32_t *);

int32_t aa_process(void *h, BufDesc *in, BufDesc *out, int32_t *inArgs, int32_t *outArgs);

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
    0, 0, 0
};
#define HDR ((volatile uint32_t *)aa_hdr)

#define STAGING  ((uint8_t *)0x81a00000)   /* 1280x480 UYVY max, ends 0x81b2c000 > TP's */
#define STAGING_MAX (800u * 480u * 2u)     /* first version: 800 px only (ends 0x81abb800) */
#define SEG      0xF000u                   /* bytes per PCI master transfer */

/* config from the host (SEI) */
/* all mutable state in one block (uninitialized RAM: zeroed on the first call) */
static struct {
    uint32_t session, w, h, pitch_over, fmt_over, nbuf, status_bus;
    uint32_t buf_bus[3];
    uint32_t dst_pitch;
} cfg;
static int have_cfg;

/* status block written to VRAM (host side: cicaalive) */
#pragma DATA_ALIGN(st, 128)
static uint32_t st[32];
enum { S_MAGIC, S_VER, S_SEQ, S_BUF, S_SESSION, S_NBUFS, S_YSZ, S_CSZ, S_PITCH, S_FMT,
       S_PCIERR, S_PCIIS, S_RC, S_OUTID, S_CALLS, S_Y, S_CB, S_CR, S_SKIP, S_CFGS };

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
    if (v[1] < 64 || v[1] > 800 || v[2] < 64 || v[2] > 480 || (v[1] & 1) || v[5] != 3) return 0;
    if ((v[6] | v[7] | v[8] | v[9] | v[11]) & 3) return 0;
    cfg.session = v[0]; cfg.w = v[1]; cfg.h = v[2]; cfg.pitch_over = v[3]; cfg.fmt_over = v[4];
    cfg.nbuf = v[5]; cfg.status_bus = v[6];
    cfg.buf_bus[0] = v[7]; cfg.buf_bus[1] = v[8]; cfg.buf_bus[2] = v[9];
    cfg.dst_pitch = v[11];
    if (cfg.dst_pitch < cfg.w * 2) return 0;
    return 1;
}

static void scan_sei(const BufDesc *in)
{
    const uint8_t *p, *end;
    uint32_t n;
    if (!in || in->numBufs < 1 || !in->bufs || !in->bufs[0] || !in->bufSizes) return;
    n = (uint32_t)in->bufSizes[0];
    if (n > 4096u) n = 4096u;
    p = in->bufs[0];
    end = p + n;
    for (; p + 16 + 4 <= end; p++) {
        int k;
        if (p[0] != kUuid[0] || p[1] != kUuid[1]) continue;
        for (k = 2; k < 16 && p[k] == kUuid[k]; k++) ;
        if (k == 16 && parse_cfg(p + 16, end)) {
            if (!have_cfg || st[S_SESSION] != cfg.session) st[S_SEQ] = 0;
            have_cfg = 1;
            st[S_SESSION] = cfg.session;
            st[S_CFGS]++;
            return;
        }
    }
}

/* pitch of the decoder's luma plane: host override, else the smallest pitch >= w (multiple
 * of 16) for which the plane holds a whole number of lines between h and 640 */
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

static uint32_t buf_index;

static void send_picture(const BufDesc *out)
{
    uint32_t ysz, csz, pitch, cpitch, fmt, x, y, w = cfg.w, hgt = cfg.h, bytes;
    const uint8_t *Y, *U, *V;
    uint32_t *dst32;
    int rc;

    if (!out || !out->bufs || !out->bufSizes || out->numBufs < 1) { st[S_SKIP]++; return; }
    st[S_NBUFS] = (uint32_t)out->numBufs;
    ysz = (uint32_t)out->bufSizes[0];
    csz = out->numBufs > 1 ? (uint32_t)out->bufSizes[1] : 0;
    st[S_YSZ] = ysz; st[S_CSZ] = csz;
    Y = out->bufs[0];
    U = out->numBufs > 1 ? out->bufs[1] : 0;
    V = out->numBufs > 2 ? out->bufs[2] : 0;
    st[S_Y] = (uint32_t)Y; st[S_CB] = (uint32_t)U; st[S_CR] = (uint32_t)V;
    if (cfg.fmt_over) fmt = cfg.fmt_over;
    else if (out->numBufs >= 3 && csz * 4u == ysz) fmt = 1;      /* 4:2:0 planar */
    else if (out->numBufs >= 3 && csz * 2u == ysz) fmt = 2;      /* 4:2:2 planar */
    else fmt = 0;
    st[S_FMT] = fmt;
    pitch = luma_pitch(ysz);
    st[S_PITCH] = pitch;
    if (!fmt || fmt > 2 || !pitch || !Y || !U || !V || w * hgt * 2u > STAGING_MAX) { st[S_SKIP]++; return; }
    cpitch = pitch >> 1;

    l2_wbinv(Y, ysz);
    l2_wbinv(U, csz);
    l2_wbinv(V, csz);
    dst32 = (uint32_t *)STAGING;
    for (y = 0; y < hgt; y++) {
        const uint8_t *yl = Y + y * pitch;
        uint32_t cy = fmt == 1 ? y >> 1 : y;
        const uint8_t *ul = U + cy * cpitch, *vl = V + cy * cpitch;
        for (x = 0; x < w; x += 2) {
            /* UYVY bytes in memory: U Y0 V Y1 (little-endian word) */
            *dst32++ = (uint32_t)ul[x >> 1] | (uint32_t)yl[x] << 8 |
                       (uint32_t)vl[x >> 1] << 16 | (uint32_t)yl[x + 1] << 24;
        }
    }
    bytes = w * hgt * 2u;
    l2_wbinv(STAGING, bytes);

    buf_index = buf_index >= 2 ? 0 : buf_index + 1;
    if (cfg.dst_pitch == w * 2u)
        rc = pci_write(STAGING, cfg.buf_bus[buf_index], bytes);
    else {
        rc = 0;
        for (y = 0; y < hgt && !rc; y++)
            rc = pci_write(STAGING + y * w * 2u, cfg.buf_bus[buf_index] + y * cfg.dst_pitch, w * 2u);
    }
    if (rc) { st[S_PCIERR]++; return; }
    st[S_BUF] = buf_index;
    st[S_SEQ]++;
}

static void send_status(void)
{
    st[S_MAGIC] = 0x53524141u;   /* "AARS" */
    st[S_VER] = 1;
    l2_wbinv(st, sizeof st);
    if (pci_write(st, cfg.status_bus, sizeof st)) st[S_PCIERR]++;
}

int32_t aa_process(void *h, BufDesc *in, BufDesc *out, int32_t *inArgs, int32_t *outArgs)
{
    ProcessFn orig = (ProcessFn)HDR[3];
    int32_t rc;
    if (!HDR[4]) {
        volatile uint32_t *z;
        for (z = (volatile uint32_t *)&cfg; z < (volatile uint32_t *)(&cfg + 1); z++) *z = 0;
        for (z = st; z < st + 32; z++) *z = 0;
        have_cfg = 0;
        buf_index = 0;
        HDR[4] = 1;
    }
    scan_sei(in);
    rc = orig(h, in, out, inArgs, outArgs);
    st[S_CALLS]++;
    st[S_RC] = (uint32_t)rc;
    if (have_cfg) {
        if (outArgs && outArgs[4]) {
            st[S_OUTID] = (uint32_t)outArgs[4];
            send_picture(out);
        }
        send_status();
    }
    return rc;
}
