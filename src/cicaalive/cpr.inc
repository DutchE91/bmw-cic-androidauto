/* CPR route: the CarPlay port's DSP decoder blob (third_party/cpl) with our own host side.
 *
 * Contract (docs/CPL_INTEGRATION.md, from the port's libcicplay.so, contract version 2):
 *  - Mailbox: one 4 KiB physically contiguous, uncached page of host RAM; the DSP reaches it
 *    as a PCI bus master at its physical address (1:1).
 *  - Host block at mailbox +0 (written by us):
 *      +0 magic "CPRH" 0x48525043   +4 version 2        +8 cfg_seq      +12 enable (0 while written)
 *      +16 fmt (0x1010: UYVY)        +20 width 1280      +24 height 480  +28 stride (bytes)
 *      +32 buf_bus[0] +36 buf_bus[1] +56 buf_bus[2]     +40 ack_seq     +44 session
 *      +48 0                          +52 DSP flags (0)
 *  - DSP block at mailbox +64 (written by the DSP):
 *      +0 magic "CPRD" 0x44525043     +4 done_seq         +8 buffer index (0..2)
 *      +40 session echo               +44 cfg echo        +56 colour info  +60 contract version (2)
 *      +0x70 decoded picture count
 *    The host flips L1 to buf_bus[index] when done_seq is ack+1 or ack+2, then writes ack_seq.
 *  - In the stream, before every IDR: SEI user data unregistered, UUID "bmw-cic-rgb-mbx1",
 *    payload "CPRB:01:<session %08X>:<mailbox bus %08X>" (41 bytes in all).
 * The DSP writes UYVY 1280x480 into the buffers; L1 is the video capture layer (YUV). */

#define CPR_HOST_MAGIC 0x48525043u     /* "CPRH" */
#define CPR_DSP_MAGIC  0x44525043u     /* "CPRD" */
#define CPR_VERSION    2u
#define CPR_FMT_UYVY   0x1010u

static struct {
    int on;                            /* AAP_DIR/cpr.on (installer: blob linked) */
    volatile uint32_t *mbx;            /* host block; DSP block at word 16 */
    uint32_t bus, session, cfg_seq, ack;
    unsigned long flips, stale, jumps, badbuf;
    uint32_t dec_base; int have_base;
} cpr;

static const uint8_t cpr_uuid[16] = { 'b','m','w','-','c','i','c','-','r','g','b','-','m','b','x','1' };

static int cpr_mailbox(void)
{
    off64_t off = 0; size_t contig = 0; void *p;
    if (cpr.mbx) return 0;
    p = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_NOCACHE, MAP_PHYS | MAP_ANON | MAP_SHARED, NOFD, 0);
    if (p == MAP_FAILED) { lg("CPR mailbox mmap errno %d", errno); return -1; }
    if (mem_offset64(p, NOFD, 4096, &off, &contig) != 0 || contig < 4096 || off < 0x1000 || off + 0x1000 > 0x60000000) {
        lg("CPR mailbox phys 0x%llx contig %u: not usable (errno %d)", (unsigned long long)off, (unsigned)contig, errno);
        munmap(p, 4096); return -1;
    }
    memset(p, 0, 4096);
    cpr.mbx = (volatile uint32_t *)p; cpr.bus = (uint32_t)off;
    lg("CPR mailbox 4 KiB uncached at %p, phys = bus 0x%08x", p, (unsigned)cpr.bus);
    return 0;
}

/* new stream session: host block, SEI. Buffers: our VRAM surfaces (1..3; repeated if fewer). */
/* ---- PPS extension (car run 9: the port's DSP refused AA's 4-byte Baseline PPS, libavc 0x204;
 * the SPS passed). The PPS is rewritten with the High-profile tail present and neutral:
 * transform_8x8_mode_flag 0, pic_scaling_matrix_present_flag 0, second_chroma_qp_index_offset =
 * chroma_qp_index_offset. Same meaning for Baseline (H.264 7.4.2.2), just not the shortest form. */
typedef struct { const uint8_t *b; uint32_t n, pos; int bad; } cpr_br;
static uint32_t cpr_u(cpr_br *r, int k)
{
    uint32_t v = 0;
    while (k--) {
        if (r->pos >= r->n * 8) { r->bad = 1; return 0; }
        v = v << 1 | (uint32_t)(r->b[r->pos >> 3] >> (7 - (r->pos & 7)) & 1); r->pos++;
    }
    return v;
}
static uint32_t cpr_ue(cpr_br *r) { int z = 0; while (!cpr_u(r, 1) && !r->bad) if (++z > 31) { r->bad = 1; return 0; } return ((1u << z) - 1) + cpr_u(r, z); }
static int32_t cpr_se(cpr_br *r) { uint32_t k = cpr_ue(r); return k & 1 ? (int32_t)((k + 1) / 2) : -(int32_t)(k / 2); }
typedef struct { uint8_t *b; uint32_t room, pos; int bad; } cpr_bw;
static void cpr_w(cpr_bw *w, uint32_t v, int k)
{
    while (k--) {
        if (w->pos >= w->room * 8) { w->bad = 1; return; }
        if (v >> k & 1) w->b[w->pos >> 3] |= (uint8_t)(0x80 >> (w->pos & 7)); else w->b[w->pos >> 3] &= (uint8_t)~(0x80 >> (w->pos & 7));
        w->pos++;
    }
}
static void cpr_wue(cpr_bw *w, uint32_t v) { uint32_t x = v + 1; int k = 0; while (x >> (k + 1)) k++; cpr_w(w, 0, k); cpr_w(w, x, k + 1); }
static void cpr_wse(cpr_bw *w, int32_t v) { cpr_wue(w, v > 0 ? (uint32_t)(2 * v - 1) : (uint32_t)(-2 * v)); }

/* pps: NAL incl. its header byte, no emulation bytes expected (checked). Returns new length or 0 = keep. */
static uint32_t cpr_pps_extend(const uint8_t *pps, uint32_t n, uint8_t *o, uint32_t room)
{
    cpr_br r; cpr_bw w; uint32_t i, end, z = 0;
    int32_t cqp;
    for (i = 2; i < n; i++) if (pps[i] == 3 && !pps[i - 1] && !pps[i - 2]) return 0;   /* emulation byte: keep */
    if (n < 2 || (pps[0] & 0x1f) != 8 || room < n + 4) return 0;
    r.b = pps + 1; r.n = n - 1; r.pos = 0; r.bad = 0;
    cpr_ue(&r); cpr_ue(&r); cpr_u(&r, 1); cpr_u(&r, 1);
    if (cpr_ue(&r)) return 0;                                   /* slice groups: keep */
    cpr_ue(&r); cpr_ue(&r); cpr_u(&r, 1); cpr_u(&r, 2);
    cpr_se(&r); cpr_se(&r); cqp = cpr_se(&r);
    cpr_u(&r, 1); cpr_u(&r, 1); cpr_u(&r, 1);
    if (r.bad) return 0;
    end = r.pos;                                                /* next must be the stop bit + zeros */
    if (!cpr_u(&r, 1) || r.bad) return 0;                       /* already has the High tail: keep */
    while (r.pos < r.n * 8) if (cpr_u(&r, 1)) return 0;
    o[0] = pps[0];
    w.b = o + 1; w.room = room - 1; w.pos = 0; w.bad = 0;
    memset(o + 1, 0, room - 1);
    for (i = 0; i < end; i++) cpr_w(&w, (uint32_t)(pps[1 + (i >> 3)] >> (7 - (i & 7)) & 1), 1);
    cpr_w(&w, 0, 1); cpr_w(&w, 0, 1); cpr_wse(&w, cqp);         /* transform_8x8 0, scaling 0, 2nd chroma qp */
    cpr_w(&w, 1, 1);                                            /* rbsp_stop_one_bit */
    while (w.pos & 7) cpr_w(&w, 0, 1);
    if (w.bad) return 0;
    n = 1 + w.pos / 8;
    for (i = 2; i < n; i++) if (o[i] <= 3 && !o[i - 1] && !o[i - 2]) return 0;   /* would need emulation bytes */
    /* Car 2026-12-13: still libavc 0x204 / XDM 0x400 (INSUFFICIENTDATA) on the 5-byte PPS while
       the 17-byte SPS passes: the decoder reads ahead past a tiny NAL. Zero bytes after the
       stop bit (no more rbsp data, H.264 7.4.1) make the NAL CPR_PPS_MIN long. */
#define CPR_PPS_MIN 16u
    while (n < CPR_PPS_MIN && n < room) o[n++] = 0;
    (void)z;
    return n;
}

/* SPS and PPS of an avcC record as 4-byte-length NALs at o (max room); returns bytes or 0.
   Car run 8: SPS/PPS only as the stream header -> the port's DSP rejected the PPS (libavc
   0x204, insufficient data: nothing after it in the buffer) and every slice after it. */
static uint32_t cpr_avcc_nals(unsigned char *o, uint32_t room, const uint8_t *c, uint32_t n)
{
    uint32_t i = 6, p = 0, k, j, cnt;
    if (!c || n < 7 || c[0] != 1) return 0;
    for (k = 0; k < 2; k++) {
        cnt = k ? c[i++] : (c[5] & 31u);
        for (j = 0; j < cnt; j++) {
            uint32_t len;
            if (i + 2 > n) return 0;
            len = (uint32_t)c[i] << 8 | c[i + 1]; i += 2;
            if (i + len > n) return 0;
            if (j == 0) {                          /* only the first of each (as the port does) */
                uint32_t m = 0;
                if (p + 4 + len > room) return 0;
                if (k == 1) m = cpr_pps_extend(c + i, len, o + p + 4, room - p - 4);
                if (m) {
                    static int said;
                    if (!said++) lg("CPR PPS %u -> %u bytes (High tail added, neutral)", (unsigned)len, (unsigned)m);
                } else { memcpy(o + p + 4, c + i, len); m = len; }
                o[p] = 0; o[p + 1] = 0; o[p + 2] = (unsigned char)(m >> 8); o[p + 3] = (unsigned char)m;
                p += 4 + m;
            }
            i += len;
        }
        if (!k && i >= n) return 0;
    }
    return p;
}

/* avcC with every PPS extended (car 2026-12-13: the avcC of the stream header still carried
   AA's 4-byte PPS -> libavc 0x204 on it, then 0x6 on every slice, magic 0, black).
   Returns the new length, or 0 to keep the original. */
static uint32_t cpr_avcc_fix(const uint8_t *c, uint32_t n, uint8_t *o, uint32_t room)
{
    uint32_t i = 6, p = 6, k, j, cnt;
    if (!c || n < 7 || c[0] != 1 || room < n + 16) return 0;
    memcpy(o, c, 6);
    for (k = 0; k < 2; k++) {
        if (i >= n) return 0;
        cnt = k ? c[i] : (c[5] & 31u);
        if (k) o[p++] = c[i++];
        for (j = 0; j < cnt; j++) {
            uint32_t len, m = 0;
            if (i + 2 > n) return 0;
            len = (uint32_t)c[i] << 8 | c[i + 1]; i += 2;
            if (i + len > n || p + 2 + len + 8 > room) return 0;
            if (k) m = cpr_pps_extend(c + i, len, o + p + 2, room - p - 2);
            if (!m) { memcpy(o + p + 2, c + i, len); m = len; }
            o[p] = (uint8_t)(m >> 8); o[p + 1] = (uint8_t)m; p += 2 + m;
            i += len;
        }
    }
    while (i < n && p < room) o[p++] = c[i++];      /* High-profile tail of the avcC, if any */
    return p;
}

static uint32_t cpr_session(unsigned char *sei, uint32_t room, const uint8_t *avcc, uint32_t avcc_n)
{
    volatile uint32_t *h;
    uint32_t b[3], i, p = 4;
    if (cpr_mailbox()) return 0;
    h = cpr.mbx;
    do cpr.session = (uint32_t)now_us() * 0x19660du + 0x3c6ef35fu; while (!cpr.session);
    for (i = 0; i < 3; i++) b[i] = (uint32_t)(cm.vram_bus + cm.off[i < cm.nbuf ? i : 0]);
    h[3] = 0;                                    /* enable 0 while written */
    for (i = 16; i < 32; i++) h[i] = 0;          /* DSP block */
    cpr.cfg_seq++; if (!cpr.cfg_seq) cpr.cfg_seq = 1;
    cpr.ack = 0; cpr.have_base = 0;
    h[0] = CPR_HOST_MAGIC; h[1] = CPR_VERSION; h[2] = cpr.cfg_seq;
    h[4] = CPR_FMT_UYVY; h[5] = CM_W; h[6] = CM_H; h[7] = cm.si[0].stride;
    h[8] = b[0]; h[9] = b[1]; h[14] = b[2];
    h[10] = 0; h[11] = cpr.session; h[12] = 0; h[13] = 0;
    h[3] = 1;
    lg("CPR host block: version %u cfg_seq %u session %08X fmt 0x%x %ux%u stride %u buf_bus %08x %08x %08x, mailbox bus %08X",
       CPR_VERSION, (unsigned)cpr.cfg_seq, (unsigned)cpr.session, CPR_FMT_UYVY, CM_W, CM_H, (unsigned)cm.si[0].stride,
       (unsigned)b[0], (unsigned)b[1], (unsigned)b[2], (unsigned)cpr.bus);
    /* SEI NAL with a 4-byte length (the stream to the DSP is AVC) */
    sei[p++] = 0x06; sei[p++] = 0x05; sei[p++] = 41;
    memcpy(sei + p, cpr_uuid, 16); p += 16;
    sprintf((char *)sei + p, "CPRB:01:%08X:%08X", (unsigned)cpr.session, (unsigned)cpr.bus); p += 25;
    sei[p++] = 0x80;
    sei[0] = 0; sei[1] = 0; sei[2] = 0; sei[3] = (unsigned char)(p - 4);
    {   /* then SPS + PPS in band, so the IDR follows them in the DSP's stream */
        uint32_t q = cpr_avcc_nals(sei + p, room - p, avcc, avcc_n);
        if (!q) lg("CPR avcC (%u bytes) not usable: SPS/PPS not sent in band", (unsigned)avcc_n);
        p += q;
    }
    return p;
}

/* DSP block: buffer index to show now, or -1. Acks what it returns. */
static int cpr_poll(void)
{
    volatile uint32_t *d;
    uint32_t done, done2, buf, step;
    if (!cpr.mbx) return -1;
    d = cpr.mbx + 16;
    if (d[0] != CPR_DSP_MAGIC || d[10] != cpr.session || d[11] != cpr.cfg_seq) return -1;
    done = d[1]; buf = d[2]; done2 = d[1];
    if (done != done2 || done == cpr.ack) return -1;            /* torn or nothing new */
    if (d[15] != CPR_VERSION) {
        if (cpr.stale++ < 5) lg("CPR DSP contract version %u, ours %u: not flipped", (unsigned)d[15], CPR_VERSION);
        return -1;
    }
    if (buf > 2) { if (cpr.badbuf++ < 5) lg("CPR done_seq %u says buffer %u: not flipped", (unsigned)done, (unsigned)buf); return -1; }
    step = done - cpr.ack;
    if (step > 2 && cpr.jumps++ < 10) lg("CPR done_seq %u after ack %u (contract: +1/+2): taken anyway", (unsigned)done, (unsigned)cpr.ack);
    cpr.ack = done;
    cpr.mbx[10] = done;                                         /* ack_seq */
    if (!cpr.flips++) lg("CPR first picture: done_seq %u buffer %u colour 0x%08x", (unsigned)done, (unsigned)buf, (unsigned)d[14]);
    return (int)(buf < cm.nbuf ? buf : 0);
}

/* pictures decoded by the DSP in this session (block +0x70), for the flow control */
static int cpr_decoded(uint32_t *n)
{
    volatile uint32_t *d;
    if (!cpr.mbx) return -1;
    d = cpr.mbx + 16;
    if (d[0] != CPR_DSP_MAGIC || d[10] != cpr.session) return -1;
    *n = d[28];
    return 0;
}
