/* carmine.inc: step B host side in cicaalive (included by cicaalive.c).
 *
 * The picture goes as in the bmw-cic-mmi CarPlay port: the DSP (src/aargb, libavc) writes UYVY into
 * three 1280x480 surfaces on hardware layer L1 that the plugin owns inside HmiMain (src/plugin/l1:
 * the port's l1_layer.c with its lmgrShowDisplayables hook, register flips at vsync, camera
 * hand-back). The plugin publishes their PCI bus addresses and stride in AAP_L1_SHM; this file
 * puts them in the config SEI in front of every IDR, keeps the DSP status surface (VRAM) and
 * publishes its offset and the session in AAP_ST_SHM so the plugin's flip thread can follow the
 * DSP. Nothing of L1, the capture or the layer manager is touched here.
 * Register facts: docs/STEP_B_CARMINE.md. */
#include <sys/neutrino.h>
#include <hw/pci.h>


typedef struct _gf_dev *gf_dev_t;
typedef struct _gf_display *gf_display_t;
typedef struct _gf_surface *gf_surface_t;
#pragma pack(1)
typedef struct { unsigned ndisplays, flags; const char *description; unsigned vendor_id, device_id;
                 int index; long reserved[3]; } gf_dev_info_t;
typedef struct { unsigned nlayers, main_layer_index; unsigned short xres, yres; unsigned format;
                 int refresh; long reserved[6]; } gf_display_info_t;
typedef struct { unsigned sid; int w, h; unsigned format, stride; unsigned char *vaddr;
                 unsigned long long paddr; int ncolors; void *colors; unsigned flags;
                 long reserved[6]; } gf_surface_info_t;
#pragma pack()
extern int gf_dev_attach(gf_dev_t *, const char *, gf_dev_info_t *);
extern void gf_dev_detach(gf_dev_t);
extern int gf_display_attach(gf_display_t *, gf_dev_t, unsigned, gf_display_info_t *);
extern int gf_surface_create(gf_surface_t *, gf_dev_t, unsigned, unsigned, unsigned, const void *, unsigned);
extern void gf_surface_free(gf_surface_t);
extern gf_surface_info_t *gf_surface_get_info(gf_surface_t, gf_surface_info_t *);
#define CM_W        1280u             /* buffer width (px): the picture goes at its left */
#define CM_H        480u

static const uint8_t cm_uuid[16] = {   /* same as src/aargb/aargb.c */
    0x6a, 0x8e, 0x41, 0x0c, 0x93, 0x5b, 0x4d, 0x27, 0xa1, 0x3e, 0x58, 0xc0, 0x2f, 0x77, 0x19, 0xd4 };

static struct {
    int on, ready, taken, quit;
    int pci; void *pdev;
    uint64_t vram_cpu, vram_bus;
    gf_dev_t dev;
    gf_surface_t surf[4];
    gf_surface_info_t si[4];
    uint32_t off[4];                 /* VRAM offsets: 3 status (0..2 unused) */
    uint32_t bus[3], stride;         /* the plugin's L1 surfaces (AAP_L1_SHM) */
    uint32_t session, w, h;
    unsigned char sei[512]; uint32_t sei_n;
    int avc;
    unsigned nbuf;                  /* picture buffers in VRAM (1..3) */
    uint32_t pitch_over, fmt_over;
    pthread_t th;
    unsigned long flips;                 /* DSP pictures seen */
} cm;

static uint64_t cm_sei_us;          /* last config SEI sent */

#include "cpr.inc"

/* DSP A/V clock from the status block (version 3, words 32..39; docs/CLOCK_BLOCK.md).
 * Step 1: measure and log only, the PTS are not changed. Each snapshot pairs the host time
 * of the poll with the DSP reference; per 10 s window the rate of the reference against the
 * host clock (expected 45 ticks/ms) and the spread of (reference - host) are logged. */
static struct {
    uint32_t seq, n, torn, rebases, unstarted, last_state0, last_tick;
    int started;
    uint64_t w_host0, w_last_host, first_host;
    uint32_t w_ref0, w_last_ref, w_tick0, w_last_tick, w_n;
    int64_t w_min, w_max;                  /* (ref*1000/45 - host us) over the window */
    int64_t off[32];                       /* step 2: recent (ref us - host us), newest at n % 32 */
    uint32_t noff;
    uint64_t last_host;                    /* host time of the last valid snapshot */
} ck;

/* Step 2 (switch "dspclk" in vlead_ms.txt): the DSP clock in us at host time h. A snapshot
 * reaches the host late by the poll interval and the PCI path, never early, so the largest
 * (ref - host) of the last 32 snapshots is the least delayed one. 0: no valid clock (not
 * started, rebased, or no snapshot for 500 ms). */
static int ck_dsp_us(uint64_t h, uint64_t *dsp_us)
{
    int64_t best;
    uint32_t i, n;
    if (!ck.started || !ck.noff || h - ck.last_host > 500000u) return 0;
    n = ck.noff < 32u ? ck.noff : 32u;
    best = ck.off[0];
    for (i = 1; i < n; i++) if (ck.off[i] > best) best = ck.off[i];
    if ((int64_t)h + best < 0) return 0;
    *dsp_us = (uint64_t)((int64_t)h + best);
    return 1;
}

static void ck_window_log(const char *why)
{
    uint64_t dh = ck.w_last_host - ck.w_host0;
    if (ck.w_n >= 2 && dh > 0) {
        double rate = (double)(uint32_t)(ck.w_last_ref - ck.w_ref0) * 1000.0 / (double)dh;   /* ticks/ms */
        double trate = (double)(uint32_t)(ck.w_last_tick - ck.w_tick0) / (double)dh;          /* DSP timer ticks/us */
        lg("CLKBLK %s: %u snapshots in %u ms, ref rate %.4f/ms (%+.0f ppm vs 45), DSP timer %.4f MHz, "
           "ref-host spread %d us; total %u, torn %u, rebases %u, not started %u",
           why, ck.w_n, (unsigned)(dh / 1000u), rate, (rate / 45.0 - 1.0) * 1e6, trate,
           (int)(ck.w_max - ck.w_min), ck.n, ck.torn, ck.rebases, ck.unstarted);
    }
    ck.w_n = 0;
}

static void ck_poll(volatile uint32_t *stv)
{
    uint32_t s1 = stv[39], ref, cnt, st0, tick, rb, s0;
    uint64_t h;
    int64_t d;
    if (stv[1] < 3 || !(stv[37] & 1u) || s1 == ck.seq) return;
    ref = stv[33]; cnt = stv[34]; st0 = stv[35]; tick = stv[36]; rb = stv[38];
    s0 = stv[32];
    h = now_us();
    if (s0 != s1) { ck.torn++; return; }
    ck.seq = s1;
    ck.n++;
    if (ck.n == 1) {
        ck.first_host = h;
        lg("CLKBLK first snapshot: seq %u ref %d counter %u state0 %d dsp tick %u rebases %u",
           (unsigned)s1, (int)ref, (unsigned)cnt, (int)st0, (unsigned)tick, (unsigned)rb);
    }
    if (ref == 0xffffffffu) {
        ck.unstarted++;
        if (ck.started) { ck_window_log("clock stopped"); ck.started = 0; lg("CLKBLK DSP clock stopped (ref -1)"); }
        return;
    }
    if (!ck.started) {
        ck.started = 1;
        lg("CLKBLK DSP clock running: ref %u (%u ms), state0 %d; host log-line start %s %d ms ago",
           (unsigned)ref, (unsigned)(ref / 45u), (int)st0, g_clk ? "was" : "not yet seen",
           g_clk ? (int)((h - g_clk_us) / 1000u) : 0);
    }
    if (ck.w_n && (st0 != ck.last_state0 || (int32_t)(ref - ck.w_last_ref) < 0)) {
        ck.rebases++;
        ck.noff = 0;                       /* old offsets belong to the old base */
        lg("CLKBLK rebase: state0 %d -> %d, ref %u -> %u", (int)ck.last_state0, (int)st0,
           (unsigned)ck.w_last_ref, (unsigned)ref);
        ck_window_log("before rebase");
    }
    ck.last_state0 = st0;
    d = (int64_t)ref * 1000 / 45 - (int64_t)h;
    ck.off[ck.noff % 32u] = d; ck.noff++; ck.last_host = h;
    if (!ck.w_n) { ck.w_host0 = h; ck.w_ref0 = ref; ck.w_tick0 = tick; ck.w_min = ck.w_max = d; }
    if (d < ck.w_min) ck.w_min = d;
    if (d > ck.w_max) ck.w_max = d;
    ck.w_last_host = h; ck.w_last_ref = ref; ck.w_last_tick = tick; ck.w_n++;
    if (h - ck.w_host0 >= 10000000u) ck_window_log("10 s");
}

/* Flow control (switch "flowctl" in vlead_ms.txt): pictures sent to libavc and not yet
 * decoded = AUs sent since a base - decoded pictures (status word 23) since that base.
 * Rebased when it goes negative (SEI/non-AU or a missed count) or the session changes.
 * Returns -1 when the status block cannot be read (no libavc route). */
static struct { uint32_t session, base_pics; unsigned long base_sent; int have; } fc;
static uint32_t fc_first;
static int cm_inflight(unsigned long sent)
{
    volatile uint32_t *stv;
    uint32_t calls;
    long d;
    if (!cm.ready || !cm.avc || !cm.si[3].vaddr) return -1;
    stv = (volatile uint32_t *)cm.si[3].vaddr;
    if (cpr.on) { if (cpr_decoded(&calls)) { fc.have = 0; return -1; } }
    else {
        if (stv[0] != 0x53524141u || stv[4] != cm.session || (int32_t)stv[20] < 2) { fc.have = 0; return -1; }
        calls = stv[23];
        if (stv[1] >= 4 && (!fc.have || fc.session != cm.session)) {
            fc.have = 1; fc.session = cm.session;
            fc.base_pics = calls - stv[45]; fc.base_sent = fc_first;
        }
    }
    if (!fc.have || fc.session != cm.session) {
        fc.have = 1; fc.session = cm.session; fc.base_pics = calls; fc.base_sent = sent;
        return 0;
    }
    d = (int32_t)((uint32_t)(sent - fc.base_sent) - (calls - fc.base_pics));
    if (d < 0) { fc.base_pics = calls; fc.base_sent = sent; d = 0; }
    return (int)d;
}

/* DSP status follower: clock snapshots, logs, the HD fallback. The flips are the plugin's. */
static void *cm_thread(void *u)
{
    volatile uint32_t *stv = (volatile uint32_t *)cm.si[3].vaddr;
    uint32_t last_seq = 0, t = 0, seen_session = 0, have_pic = 0, slow = 0, samples = 0, hist[51] = {0};
    uint64_t report = 0;
    (void)u;
    while (!cm.quit) {
        uint32_t seq, stamp;
        usleep(1000); t++;
        if (cpr.on && !report) report = now_us();
        if (cpr.on) {
            static uint32_t cv[40];
            if (!cpr_clock(cv)) ck_poll(cv);   /* the DSP clock (clkpub): same tracker as aargb's block */
        }
        if (cpr.on) {   /* c64avc: its mailbox -> the status block the plugin's flip thread follows (aargb layout) */
            int b = cpr_poll();
            if (b >= 0) {
                uint32_t dn = 0;
                /* latency: the decoded picture's AU (decoded count -> send order) to its flip */
                if (!cpr_decoded(&dn) && dn && dn <= cpr.sent && cpr.sent - dn < 64u) {
                    uint32_t bin = (uint32_t)(now_us() - cpr.sent_us[(dn - 1u) & 63u]) / 5000u;
                    hist[bin < 50 ? bin : 50]++; samples++;
                }
                stv[4] = cm.session; stv[22] = (uint32_t)CM_W << 16 | CM_H; stv[3] = (uint32_t)b;
                stv[2] = ++last_seq; stv[0] = 0x53524141u;
                if (!have_pic) { have_pic = 1; lg("CARMINE first picture from c64avc (buffer %d)", b); }
                cm.flips++;
            }
            if (now_us() - report >= 5000000u) {
                static uint32_t dec0, skip0; static unsigned long flips0;
                uint32_t dec = 0, skip = cpr_skipped(), k = 0, tot = 0, p50 = 0, p95 = 0, mx = 0;
                uint64_t win = now_us() - report;
                cpr_decoded(&dec);
                for (; k <= 50; k++) {
                    if (!hist[k]) continue;
                    tot += hist[k]; mx = k;
                    if (!p50 && tot * 2u >= samples) p50 = k + 1u;
                    if (!p95 && tot * 100u >= samples * 95u) p95 = k + 1u;
                }
                if (dec < dec0 || skip < skip0) dec0 = skip0 = 0;   /* new session */
                lg("L1 perf c64avc fps=%u.%u decoded=+%u skipped=+%u (total %u/%u) sent=%u latency_ms p50=%u p95=%u max=%u%s stale=%lu jumps=%lu",
                   (unsigned)((cm.flips - flips0) * 10000000ull / win / 10u), (unsigned)((cm.flips - flips0) * 10000000ull / win % 10u),
                   (unsigned)(dec - dec0), (unsigned)(skip - skip0), (unsigned)dec, (unsigned)skip, (unsigned)cpr.sent,
                   5u * p50, 5u * p95, 5u * (mx + 1u), mx >= 50u ? "+" : "", cpr.stale, cpr.jumps);
                dec0 = dec; skip0 = skip; flips0 = cm.flips;
                samples = 0; memset(hist, 0, sizeof hist); report = now_us();
            }
            continue;
        }
        if (stv[0] != 0x53524141u || stv[4] != cm.session) continue;
        ck_poll(stv);
        if (stv[4] != seen_session) {
            seen_session = stv[4]; last_seq = samples = slow = 0;
            memset(hist, 0, sizeof hist); report = now_us();
        }
        seq = stv[2]; stamp = stv[44];
        if (seq && seq != last_seq) {
            last_seq = seq;
            if (!have_pic) { have_pic = 1; lg("CARMINE first picture from the DSP (seq %u, buffer %u)", (unsigned)seq, (unsigned)stv[3]); }
            if (stv[1] >= 4 && stamp) {
                uint32_t bin = ((uint32_t)now_us() - stamp) / 5000u;
                hist[bin < 50 ? bin : 50]++; samples++;
            }
            cm.flips++;
        }
        if (now_us() - report >= 5000000u) {
            unsigned k = 0, total = 0;
            for (; k < 50 && samples; ++k) {
                total += hist[k];
                if (total * 100u >= samples * 95u) break;
            }
            lg("L1 perf decoded=%u sentVRAM=%u calls=%u local=%u ext=%u err=%u pci=%u strips sent=%u same=%u samples=%u receive_to_vram_p95_bin_ms=%u",
               (unsigned)stv[23], (unsigned)seq, (unsigned)stv[31], (unsigned)stv[27], (unsigned)stv[42],
               (unsigned)stv[43], (unsigned)stv[10], (unsigned)stv[40], (unsigned)stv[41],
               (unsigned)samples, samples ? 5*(k+1) : 0);
            if (stv[1] >= 5)
                lg("L1 DSP decode_us=%u mean_us=%u max_us=%u l2_us=%u metadata_skipped=%u transfer_us=%u",
                   (unsigned)stv[24], (unsigned)stv[26], (unsigned)stv[25],
                   (unsigned)stv[46], (unsigned)stv[47], (unsigned)stv[30]);
            if (samples >= 30 && k >= 20) ++slow; else slow = 0;
            samples = 0; memset(hist, 0, sizeof hist); report = now_us();
        }
        if (cm.w == 1280 && ((int32_t)stv[20] < 0 || slow >= 2) && access(AAP_SD_ONLY, F_OK) != 0) {
            FILE *f = fopen(AAP_SD_ONLY, "w");
            if (f) { fclose(f); lg("HD decoder or latency failure: SD next connection"); }
        }
    }
    lg("CARMINE end: DSP pictures %lu", cm.flips);
    return 0;
}

/* fault handler / exit: nothing of the screen is ours here (the plugin hands L1 back) */
static void cm_emergency(void)
{
    unlink(AAP_ST_SHM);
}

/* the plugin's L1 surfaces (AAP_L1_SHM "AAL1 n stride bus0 bus1 bus2"): 0 ok */
static int cm_l1_read(void)
{
    unsigned n, st, b0, b1, b2;
    FILE *f = fopen(AAP_L1_SHM, "r");
    int k;
    if (!f) return -1;
    k = fscanf(f, "AAL1 %u %x %x %x %x", &n, &st, &b0, &b1, &b2);
    fclose(f);
    if (k != 5 || n != 3 || !b0 || !b1 || !b2 || st < CM_W * 2u || (st & 63u)) return -1;
    cm.nbuf = 3; cm.stride = st; cm.bus[0] = b0; cm.bus[1] = b1; cm.bus[2] = b2;
    return 0;
}

/* One write(), no rename: /dev/shmem has no rename (car 2026-12-15: aap.st never appeared, the plugin never
 * flipped, black). A reader that catches it half written fails its sscanf and reads again 50 ms later. */
static void cm_st_publish(void)
{
    char b[48];
    int n = sprintf(b, "AAST %x %x\n", (unsigned)cm.off[3], (unsigned)cm.session);
    int f = open(AAP_ST_SHM, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f < 0 || write(f, b, (size_t)n) != n) lg("CARMINE " AAP_ST_SHM " not written (errno %d)", errno);
    if (f >= 0) close(f);
}

static int cm_init(void)
{
    struct pci_dev_info inf;
    gf_dev_info_t di; gf_display_info_t dpi; gf_display_t disp;
    memset(&inf, 0, sizeof inf);
    inf.VendorId = 0x10cf; inf.DeviceId = 0x202b;
    if (ThreadCtl(_NTO_TCTL_IO, 0) == -1) { lg("CARMINE ThreadCtl failed"); return -1; }
    if ((cm.pci = pci_attach(0)) == -1) { lg("CARMINE pci_attach failed"); return -1; }
    if (!(cm.pdev = pci_attach_device(NULL, PCI_SHARE | PCI_SEARCH_VENDEV, 0, &inf))) { lg("CARMINE not on PCI"); return -1; }
    cm.vram_cpu = PCI_MEM_ADDR(inf.CpuBaseAddress[2]);
    cm.vram_bus = PCI_MEM_ADDR(inf.PciBaseAddress[2]);
    if (gf_dev_attach(&cm.dev, (const char *)0, &di) != 0) { lg("CARMINE gf_dev_attach failed"); return -1; }
    if (gf_display_attach(&disp, cm.dev, 0, &dpi) != 0) { lg("CARMINE gf_display_attach failed"); return -1; }
    /* the DSP status block: a small surface in VRAM */
    if (gf_surface_create(&cm.surf[3], cm.dev, 64, 4, dpi.format, NULL, 0) != 0) { cm.surf[3] = 0; lg("CARMINE no status surface"); return -1; }
    gf_surface_get_info(cm.surf[3], &cm.si[3]);
    cm.off[3] = (uint32_t)(cm.si[3].paddr - cm.vram_cpu);
    if (cm.si[3].paddr < cm.vram_cpu || cm.off[3] + 256u > (uint32_t)inf.BaseAddressSize[2]) {
        lg("CARMINE status surface not in VRAM (paddr 0x%llx)", (unsigned long long)cm.si[3].paddr);
        return -1;
    }
    lg("CARMINE status block VRAM 0x%08x bus 0x%08x", (unsigned)cm.off[3], (unsigned)(cm.vram_bus + cm.off[3]));
    return 0;
}

/* called with the stream size from every header */
/* one SEI NAL (AVC 4-byte length): 06 | 05 size | UUID | text | 80; returns bytes or 0 */
static uint32_t cm_sei_nal(unsigned char *o, const char *txt, uint32_t n)
{
    uint32_t p = 4, plen = 16 + n;
    if (plen > 255) return 0;                    /* one size byte */
    o[p++] = 0x06; o[p++] = 0x05; o[p++] = (unsigned char)plen;
    memcpy(o + p, cm_uuid, 16); p += 16;
    memcpy(o + p, txt, n); p += n;
    o[p++] = 0x80;
    o[0] = 0; o[1] = 0; o[2] = (unsigned char)((p - 4) >> 8); o[3] = (unsigned char)(p - 4);
    return p;
}

/* "AAP1 nnnnnnnn" + hex of SPS and PPS with start codes, from the avcC record */
static uint32_t cm_sps_pps_txt(char *txt, uint32_t max, const uint8_t *c, uint32_t n)
{
    uint8_t b[110];
    uint32_t i = 6, o = 0, k, j, cnt;
    if (n < 7 || c[0] != 1) return 0;
    for (k = 0; k < 2; k++) {                    /* SPS list, then PPS list */
        cnt = k ? c[i++] : (c[5] & 31u);
        for (j = 0; j < cnt; j++) {
            uint32_t len;
            if (i + 2 > n) return 0;
            len = (uint32_t)c[i] << 8 | c[i + 1]; i += 2;
            if (i + len > n || o + 4 + len > sizeof b) return 0;
            b[o] = 0; b[o + 1] = 0; b[o + 2] = 0; b[o + 3] = 1;
            memcpy(b + o + 4, c + i, len);
            o += 4 + len; i += len;
        }
        if (!k && i >= n) return 0;
    }
    if (13 + 2 * o + 1 > max) return 0;
    sprintf(txt, "AAP1 %08x", (unsigned)o);
    for (j = 0; j < o; j++) sprintf(txt + 13 + 2 * j, "%02x", b[j]);
    return 13 + 2 * o;
}

static void cm_session(unsigned w, unsigned h, const uint8_t *avcc, uint32_t avcc_n)
{
    static int tried;
    if (!tried) {
        tried = 1;
        cm.on = 1;
        cm.avc = 1;
        cpr.on = 1;   /* c64avc (src/c64avc) is the DSP decoder; aargb's libavc branches stay for reference */
        lg("CARMINE step B on, c64avc on the DSP (CPR mailbox contract)");
        g_libavc_route = 1;
        if (cm_init()) { lg("CARMINE init failed: no picture"); cm.on = 0; return; }
        memset(cm.si[3].vaddr, 0, 256);   /* status block: 40 words */
        cm.ready = 1;
        if (pthread_create(&cm.th, 0, cm_thread, 0)) { lg("CARMINE thread failed"); cm.ready = 0; }
    }
    if (!cm.ready) return;
    {   /* the plugin made its L1 surfaces before starting us; wait a little if not there yet */
        int k;
        for (k = 0; k < 40 && cm_l1_read(); k++) usleep(50000);
        if (k == 40) { lg("CARMINE no L1 surfaces from the plugin (" AAP_L1_SHM "): no picture"); cm.sei_n = 0; return; }
    }
    if (w > CM_W) w = CM_W;
    cm.w = w & ~1u; cm.h = h > CM_H ? CM_H : h;
    if (ck.n) ck_window_log("session end");
    memset(&ck, 0, sizeof ck);             /* clock tracker: new session */
    cm.session = (uint32_t)now_us() | 1u;
    if (cpr.on) {
        cm.sei_n = cpr_session(cm.sei, sizeof cm.sei, avcc, avcc_n);
        if (!cm.sei_n) lg("CPR session failed: no picture");
    } else {   /* config SEI ("AAB1" 12 x " %08x"), with avc also the SPS/PPS SEI */
        char txt2[300], sps[300];
        uint32_t v[12], k, n2 = cm.avc ? cm_sps_pps_txt(sps, sizeof sps, avcc, avcc_n) : 0;
        if (cm.avc && !n2) lg("CARMINE SPS/PPS do not fit the SEI (avcC %u bytes): BMW decoder", (unsigned)avcc_n);
        v[0] = cm.session; v[1] = cm.w; v[2] = cm.h; v[3] = cm.pitch_over; v[4] = cm.fmt_over; v[5] = cm.nbuf;
        v[6] = (uint32_t)(cm.vram_bus + cm.off[3]);
        v[7] = cm.bus[0]; v[8] = cm.bus[1]; v[9] = cm.bus[2];   /* the plugin's L1 surfaces: UYVY */
        v[10] = (n2 ? 1u : 0u)     /* libavc only with SPS/PPS */
                | 2u;   /* kernels in L2: always */
        v[11] = cm.stride;
        memcpy(txt2, "AAB1", 4);
        for (k = 0; k < 12; k++) { sprintf(txt2 + 4 + k * 9, " %08x", (unsigned)v[k]); }
        cm.sei_n = cm_sei_nal(cm.sei, txt2, 4 + 12 * 9);
        if (n2) cm.sei_n += cm_sei_nal(cm.sei + cm.sei_n, sps, n2);
    }
    cm_st_publish();
    lg("CARMINE session %08x: %ux%u, L1 UYVY bus 0x%08x 0x%08x 0x%08x stride %u, status 0x%08x", (unsigned)cm.session,
       (unsigned)cm.w, (unsigned)cm.h, (unsigned)cm.bus[0], (unsigned)cm.bus[1], (unsigned)cm.bus[2], (unsigned)cm.stride,
       (unsigned)(cm.vram_bus + cm.off[3]));
}

static void cm_stop(void)
{
    int i;
    if (!cm.ready) return;
    cm.quit = 1;
    pthread_join(cm.th, 0);

    for (i = 0; i < 4; i++) if (cm.surf[i]) gf_surface_free(cm.surf[i]);
    cm_emergency();
    if (cm.dev) gf_dev_detach(cm.dev);
    cm.dev = 0;
    if (cm.pdev) pci_detach_device(cm.pdev);
    if (cm.pci != -1) pci_detach(cm.pci);
    cm.ready = 0;
}
