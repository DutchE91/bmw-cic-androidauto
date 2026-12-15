/* carmine.inc: step B host side in cicaalive (included by cicaalive.c).
 *
 * Always on: 3 UYVY buffers 1280x480 + a status surface in Carmine VRAM
 * (libgf), their PCI bus addresses go to the DSP block (src/aargb) in a config SEI in front
 * of every IDR. The DSP writes each decoded picture into the next buffer and then the
 * status block; a flip thread polls the status and points display-0 layer L1 at the newest
 * buffer (L1M with L1C + stride, L1DA, +0x38, DCM2 RUM|RUF), after unbinding the video
 * capture from L1. Nothing is touched before the first picture has arrived: if the DSP part
 * does not work, the step-A picture (HMI video route) simply stays.
 * L1 is given back (registers restored, capture bound again) while the reverse camera is
 * shown (the plugin keeps AAP_CAM_FLAG while HmiMain shows its camera / PDC view) and at the
 * end of the session; taken again 1.5 s after the camera view has gone.
 * The DSP decodes AA with our libavc build instead of the BMW decoder; a second
 * SEI then carries the stream's SPS/PPS (from the avcC) as hex text.
 * Register facts: docs/STEP_B_CARMINE.md (and src/aacarmine, the test tool). */
#include <sys/neutrino.h>
#include <hw/pci.h>


typedef struct _gf_dev *gf_dev_t;
typedef struct _gf_display *gf_display_t;
typedef struct _gf_surface *gf_surface_t;
typedef struct _gf_vcap *gf_vcap_t;
typedef struct _gf_layer *gf_layer_t;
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
extern int gf_vcap_attach(gf_vcap_t *, gf_dev_t, int, unsigned);
extern void gf_vcap_detach(gf_vcap_t);
/* The second argument is a layer handle, not an index: passing -1 made libgf read 0xffffffff
   (car run 5). The capture is unbound with a layer whose display index is 0 and whose layer
   index is -1, then applied with gf_vcap_update (same as the CarPlay port's libcicplay). */
extern int gf_vcap_bind_to_layer(gf_vcap_t, gf_layer_t);
extern int gf_vcap_update(gf_vcap_t, unsigned);
extern int gf_layer_attach(gf_layer_t *, gf_display_t, unsigned, unsigned);
#define CM_GF_LAYER_PASSIVE 1u
static struct { char pad[48]; int display; } cm_nodisp = { {0}, 0 };
static struct { void *disp; int layer; } cm_nolayer = { &cm_nodisp, -1 }, cm_l1stand = { &cm_nodisp, 1 };

#define CM_W        1280u             /* buffer width (px): the picture goes at its left */
#define CM_H        480u
#define CM_DISP0    0x100000u
#define CM_HDP      0x008
#define CM_L1M      0x030
#define CM_L1DA     0x034
#define CM_L1DA2    0x038
#define CM_DCM2     0x104
#define CM_L1EM     0x120
#define CM_L1M_L1C  0xc0000000u

static const uint8_t cm_uuid[16] = {   /* same as src/aargb/aargb.c */
    0x6a, 0x8e, 0x41, 0x0c, 0x93, 0x5b, 0x4d, 0x27, 0xa1, 0x3e, 0x58, 0xc0, 0x2f, 0x77, 0x19, 0xd4 };

static struct {
    int on, ready, taken, quit;
    volatile uint32_t *regs;
    int pci; void *pdev;
    uint64_t vram_cpu, vram_bus;
    gf_dev_t dev; gf_vcap_t vcap; gf_display_t disp; gf_layer_t l1; int unbound;
    unsigned long reasserts, unbind_fail, bindback_fail;
    uint32_t last_l1da; unsigned l1da_foreign;
    gf_surface_t surf[4];
    gf_surface_info_t si[4];
    uint32_t off[4];                 /* VRAM offsets: 0..2 pictures, 3 status */
    uint32_t session, w, h;
    uint32_t saved_l1m, saved_l1da, saved_l1da2;
    unsigned char sei[512]; uint32_t sei_n;
    int avc;
    unsigned nbuf;                  /* picture buffers in VRAM (1..3) */
    uint32_t pitch_over, fmt_over;
    pthread_t th;
    unsigned long flips, takes, gives;
} cm;

static uint64_t cm_sei_us;          /* last config SEI sent */

static uint32_t cm_rd(unsigned o) { return cm.regs[o / 4]; }
static void cm_wr(unsigned o, uint32_t v) { cm.regs[o / 4] = v; }
static void cm_latch(void)
{
    int i;
    cm_wr(CM_DCM2, cm_rd(CM_DCM2) | 3u);
    for (i = 0; i < 50 && (cm_rd(CM_DCM2) & 1u); i++) usleep(1000);
}

#include "cpr.inc"
#include "lr.inc"

static void cm_take(void)
{
    if (cm.taken) return;
    if (cm.vcap && !cm.unbound) {
        int rb = gf_vcap_bind_to_layer(cm.vcap, (gf_layer_t)(void *)&cm_nolayer);
        int ru = gf_vcap_update(cm.vcap, 0);
        lg("CARMINE take: capture unbind (display 0, layer -1): bind rc %d, update rc %d", rb, ru);
        if (ru == 0) cm.unbound = 1; else cm.unbind_fail++;
    }
    lg("CARMINE take: registers");
    cm.saved_l1m = cm_rd(CM_L1M); cm.saved_l1da = cm_rd(CM_L1DA); cm.saved_l1da2 = cm_rd(CM_L1DA2);
    cm_wr(CM_L1M, CM_L1M_L1C | (cm.si[0].stride / 64u) << 16);
    cm.taken = 1; cm.takes++;
    lg("CARMINE L1 taken (L1M %08x L1DA %08x before, L1EM %08x)", (unsigned)cm.saved_l1m,
       (unsigned)cm.saved_l1da, (unsigned)cm_rd(CM_L1EM));
}

/* Capture back on L1: the layer handle attached at init, else the layer-index-1 stand-in. */
static void cm_bind_back(const char *why)
{
    int t, rb = -1, ru = -1;
    if (!cm.vcap || !cm.unbound) return;
    for (t = 0; t < 3; t++) {
        rb = gf_vcap_bind_to_layer(cm.vcap, cm.l1 ? cm.l1 : (gf_layer_t)(void *)&cm_l1stand);
        ru = gf_vcap_update(cm.vcap, 0);
        if (ru == 0) break;
        usleep(20000);
    }
    if (ru == 0) cm.unbound = 0; else cm.bindback_fail++;
    lg("CARMINE capture bound back (%s): bind rc %d, update rc %d%s", why, rb, ru, ru ? " - NOT BOUND" : "");
}

static void cm_give(const char *why)
{
    if (!cm.taken) return;
    cm_wr(CM_L1M, cm.saved_l1m); cm_wr(CM_L1DA, cm.saved_l1da); cm_wr(CM_L1DA2, cm.saved_l1da2);
    cm_latch();
    cm_bind_back(why);
    cm.taken = 0; cm.gives++;
    lg("CARMINE L1 given back (%s)", why);
}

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

static void *cm_thread(void *u)
{
    volatile uint32_t *stv = (volatile uint32_t *)cm.si[3].vaddr;
    uint32_t last_seq = 0, cam_gone_ms = 0, last_log = 0, t = 0;
    uint32_t seen_session = 0, hist[51] = {0}, samples = 0, slow = 0;
    uint64_t report = 0;
    int have_pic = 0;
    (void)u;
    /* car run 5 (2026-12-11): gf_vcap_bind_to_layer(vcap, -1) SIGSEGVed: the second argument
       is a layer handle. Car run 6: capture left bound -> it rewrote L1DA, black picture.
       Now unbound with the display-0/layer--1 stand-in + gf_vcap_update (cm_take);
       AAP_DIR/vcapoff.on keeps it bound. */
    {   /* Stripe flashes (car 2026-12-13): HmiMain rewrites L1DA/L1M (its own buffer, other
           format) while it animates menus; until the re-assert below the screen shows that
           memory as video. HmiMain runs above default priority, so a default-priority poll
           is late exactly then. Poll from a high priority (it sleeps almost always). */
        struct sched_param sp; int pol, pr = 30;
        FILE *pf = fopen(AAP_DIR "/flipprio.txt", "r");
        if (pf) { if (fscanf(pf, "%d", &pr) != 1 || pr < 10 || pr > 60) pr = 30; fclose(pf); }
        pthread_getschedparam(pthread_self(), &pol, &sp);
        sp.sched_priority = pr;
        lg("CARMINE flip thread priority %d: rc %d", pr, pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp));
    }
    if (access(AAP_DIR "/vcapoff.on", F_OK) == 0) lg("CARMINE capture left bound (vcapoff.on)");
    else if (!cm.vcap && gf_vcap_attach(&cm.vcap, cm.dev, 0, 0) != 0) { cm.vcap = 0; lg("CARMINE gf_vcap_attach failed (capture stays bound)"); }
    else lg("CARMINE capture attached in the flip thread (%p), L1 layer %p", (void *)cm.vcap, (void *)cm.l1);
    while (!cm.quit) {
        int cam = access(AAP_CAM_FLAG, F_OK) == 0 || access(AAP_PARK_FLAG, F_OK) == 0;   /* camera view, or AA hidden (fast switch) */
        uint32_t magic = stv[0], session = stv[4], seq = stv[2], buf = stv[3];
        uint32_t stamp = stv[44];
        usleep(1000); t += 1;
        /* camera / PDC (or AA parked) first: L1 and the capture go back even while the DSP is
           between sessions, the status block not valid yet */
        if (cam) { cam_gone_ms = 0; lr.shown = 0; cm_give("camera"); continue; }
        if (lr.ok) {   /* layer route: present the DSP's picture, keep our list shown */
            if (magic != 0x53524141u || session != cm.session) continue;
            ck_poll(stv);
            if (session != seen_session) {
                last_seq = samples = slow = 0; seen_session = session;
                memset(hist, 0, sizeof hist); report = now_us();
            }
            if (lr.shown) lr_show_ours(now_us(), 0);
            if (now_us() - report >= 5000000u) {
                unsigned k = 0, total = 0;
                for (; k < 50 && samples; ++k) {
                    total += hist[k];
                    if (total * 100u >= samples * 95u) break;
                }
                lg("LR perf decoded=%u sentVRAM=%u presented=%lu misses=%lu calls=%u local=%u ext=%u err=%u pci=%u samples=%u receive_to_flip_p95_bin_ms=%u",
                   (unsigned)stv[23], (unsigned)seq, lr.flips, lr.misses, (unsigned)stv[31],
                   (unsigned)stv[27], (unsigned)stv[42], (unsigned)stv[43], (unsigned)stv[10],
                   (unsigned)samples, samples ? 5*(k+1) : 0);
                if (stv[1] >= 5)
                    lg("LR DSP decode_us=%u mean_us=%u max_us=%u l2_us=%u metadata_skipped=%u transfer_us=%u",
                       (unsigned)stv[24], (unsigned)stv[26], (unsigned)stv[25],
                       (unsigned)stv[46], (unsigned)stv[47], (unsigned)stv[30]);
                if (samples >= 30 && k >= 20) ++slow; else slow = 0;
                samples = 0; memset(hist, 0, sizeof hist); report = now_us();
            }
            if (cm.w == 1280 && ((int32_t)stv[20] < 0 || slow >= 2) &&
                access(AAP_SD_ONLY, F_OK) != 0) {
                FILE *f = fopen(AAP_SD_ONLY, "w");
                if (f) { fclose(f); lg("HD decoder or latency failure: SD next connection"); }
            }
            if (!seq || seq == last_seq || stv[2] != seq || stv[4] != session) continue;
            last_seq = seq;
            if (!have_pic) { have_pic = 1; lg("CARMINE first picture from the DSP (seq %u, layer route)", (unsigned)seq); }
            {
                unsigned long before = lr.flips;
                lr_picture(buf);
                if (before == lr.flips) continue;
                if (stv[1] >= 4 && stamp) {
                    uint32_t bin = ((uint32_t)now_us() - stamp) / 5000u;
                    hist[bin < 50 ? bin : 50]++; samples++;
                }
            }
            if (!lr.shown) lr_show_ours(now_us(), 1);
            cm.flips++;
            continue;
        }
        if (cpr.on) {
            int b;
            if (cm.taken && cm.flips && (cm_rd(CM_L1DA) != cm.last_l1da || !(cm_rd(CM_L1M) & CM_L1M_L1C))) {
                if (cm.reasserts++ < 10 || !(cm.reasserts % 500))
                    lg("CARMINE re-assert %lu: L1DA %08x L1M %08x (ours %08x)", cm.reasserts,
                       (unsigned)cm_rd(CM_L1DA), (unsigned)cm_rd(CM_L1M), (unsigned)cm.last_l1da);
                cm_wr(CM_L1M, CM_L1M_L1C | (cm.si[0].stride / 64u) << 16);
                cm_wr(CM_L1DA, cm.last_l1da); cm_wr(CM_L1DA2, cm.last_l1da);
                cm_latch();
            }
            if (!cam_gone_ms) cam_gone_ms = t ? t : 1;
            if (t - last_log >= 5000u && cpr.mbx) {
                volatile uint32_t *d = cpr.mbx + 16;
                last_log = t;
                lg("CPR st magic %08x session %08x/%08x cfg %u/%u done %u ack %u buf %u ver %u decoded %u | flips %lu jumps %lu taken %d",
                   (unsigned)d[0], (unsigned)d[10], (unsigned)cpr.session, (unsigned)d[11], (unsigned)cpr.cfg_seq,
                   (unsigned)d[1], (unsigned)cpr.ack, (unsigned)d[2], (unsigned)d[15], (unsigned)d[28], cm.flips, cpr.jumps, cm.taken);
            }
            if ((b = cpr_poll()) < 0) continue;
            buf = (uint32_t)b;
            if (!have_pic) { have_pic = 1; lg("CARMINE first picture from the DSP (CPR, buffer %u)", (unsigned)buf); }
            goto flip;
        }
        if (magic != 0x53524141u || session != cm.session) continue;
        ck_poll(stv);
        if (t - last_log >= 5000u) {
            last_log = t;
            lg("CARMINE st seq=%u buf=%u nbufs=%u ysz=%u csz=%u pitch=%u fmt=%u pcierr=%u pciis=%08x rc=%d outid=%u calls=%u Y=%08x skip=%u cfgs=%u | flips=%lu taken=%d",
               (unsigned)seq, (unsigned)buf, (unsigned)stv[5], (unsigned)stv[6], (unsigned)stv[7], (unsigned)stv[8],
               (unsigned)stv[9], (unsigned)stv[10], (unsigned)stv[11], (int)stv[12], (unsigned)stv[13],
               (unsigned)stv[14], (unsigned)stv[15], (unsigned)stv[18], (unsigned)stv[19], cm.flips, cm.taken);
            if (stv[1] >= 2)
                lg("CARMINE avc state=%d err=%08x size=%ux%u calls=%u pics=%u us last=%u max=%u avg=%u send=%u arena=%u bad=%u sps=%u strips sent=%u same=%u",
                   (int)stv[20], (unsigned)stv[21], (unsigned)(stv[22] >> 16), (unsigned)(stv[22] & 0xffff),
                   (unsigned)stv[31], (unsigned)stv[23], (unsigned)stv[24], (unsigned)stv[25], (unsigned)stv[26],
                   (unsigned)stv[30], (unsigned)stv[27], (unsigned)stv[28], (unsigned)stv[29],
                   (unsigned)(stv[1] >= 3 ? stv[40] : 0), (unsigned)(stv[1] >= 3 ? stv[41] : 0));
        }
        if (!cam_gone_ms) cam_gone_ms = t ? t : 1;
        if (cm.taken && cm.flips && (cm_rd(CM_L1DA) != cm.last_l1da || !(cm_rd(CM_L1M) & CM_L1M_L1C))) {
            /* someone else (capture, HmiMain's layer code) wrote L1DA or switched L1 off -> ours again */
            if (cm.reasserts++ < 10 || !(cm.reasserts % 500))
                lg("CARMINE re-assert %lu: L1DA %08x L1M %08x (ours %08x)", cm.reasserts,
                   (unsigned)cm_rd(CM_L1DA), (unsigned)cm_rd(CM_L1M), (unsigned)cm.last_l1da);
            cm_wr(CM_L1M, CM_L1M_L1C | (cm.si[0].stride / 64u) << 16);
            cm_wr(CM_L1DA, cm.last_l1da); cm_wr(CM_L1DA2, cm.last_l1da);
            cm_latch();
        }
        if (seq == last_seq || buf >= cm.nbuf) {
            continue;
        }
        if (!have_pic) { have_pic = 1; lg("CARMINE first picture from the DSP (seq %u)", (unsigned)seq); }
        last_seq = seq;
flip:
        if (!cm.taken) {
            if (t - cam_gone_ms < 1500u && cm.gives) continue;   /* after the camera: wait 1.5 s */
            cm_take();
        }
        if (cm.flips && cm_rd(CM_L1DA) != cm.last_l1da && cm.l1da_foreign++ < 5)
            lg("CARMINE L1DA %08x written by someone else (ours %08x)", (unsigned)cm_rd(CM_L1DA), (unsigned)cm.last_l1da);
        if (!(cm_rd(CM_L1M) & CM_L1M_L1C)) cm_wr(CM_L1M, CM_L1M_L1C | (cm.si[0].stride / 64u) << 16);
        cm_wr(CM_L1DA, cm.off[buf]); cm_wr(CM_L1DA2, cm.off[buf]);
        cm.last_l1da = cm.off[buf];
        cm_latch();
        if (!cm.flips) lg("CARMINE first flip: buffer %u", (unsigned)buf);
        cm.flips++;
    }
    cm_give("session end");
    lr_end();
    lg("CARMINE end: re-asserts %lu, unbind failures %lu, bind-back failures %lu", cm.reasserts, cm.unbind_fail, cm.bindback_fail);
    if (cm.vcap && !cm.unbound) { gf_vcap_detach(cm.vcap); cm.vcap = 0; }
    return 0;
}

/* once per process: PCI, registers, gf surfaces */
/* fault handler / exit: registers and capture back so the CIC does not stay black */
static void cm_emergency(void)
{
    if (lr.ok) { int hmi = 256; lr.show(&hmi, 1, 0); }   /* never leave the screen on our layer */
    if (!cm.regs) return;
    if (cm.taken) { cm_wr(CM_L1M, cm.saved_l1m); cm_wr(CM_L1DA, cm.saved_l1da); cm_wr(CM_L1DA2, cm.saved_l1da2); cm_wr(CM_DCM2, cm_rd(CM_DCM2) | 3u); cm.taken = 0; }
    if (cm.vcap && cm.unbound) { gf_vcap_bind_to_layer(cm.vcap, cm.l1 ? cm.l1 : (gf_layer_t)(void *)&cm_l1stand); gf_vcap_update(cm.vcap, 0); cm.unbound = 0; }
}

static int cm_init(void)
{
    struct pci_dev_info inf;
    gf_dev_info_t di; gf_display_info_t dpi; gf_display_t disp;
    unsigned bpp, i;
    memset(&inf, 0, sizeof inf);
    inf.VendorId = 0x10cf; inf.DeviceId = 0x202b;
    if (ThreadCtl(_NTO_TCTL_IO, 0) == -1) { lg("CARMINE ThreadCtl failed"); return -1; }
    if ((cm.pci = pci_attach(0)) == -1) { lg("CARMINE pci_attach failed"); return -1; }
    if (!(cm.pdev = pci_attach_device(NULL, PCI_SHARE | PCI_SEARCH_VENDEV, 0, &inf))) { lg("CARMINE not on PCI"); return -1; }
    cm.vram_cpu = PCI_MEM_ADDR(inf.CpuBaseAddress[2]);
    cm.vram_bus = PCI_MEM_ADDR(inf.PciBaseAddress[2]);
    if (inf.BaseAddressSize[3] < CM_DISP0 + 0x1000) { lg("CARMINE BAR3 too small"); return -1; }
    cm.regs = mmap_device_memory(NULL, 0x1000, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0,
                                 PCI_MEM_ADDR(inf.CpuBaseAddress[3]) + CM_DISP0);
    if (cm.regs == MAP_FAILED) { cm.regs = 0; lg("CARMINE register map failed"); return -1; }
    if (gf_dev_attach(&cm.dev, (const char *)0, &di) != 0) { lg("CARMINE gf_dev_attach failed"); return -1; }
    if (gf_display_attach(&disp, cm.dev, 0, &dpi) != 0) { lg("CARMINE gf_display_attach failed"); return -1; }
    cm.disp = disp;
    { int rc = gf_layer_attach(&cm.l1, disp, 1, CM_GF_LAYER_PASSIVE);
      if (rc) { cm.l1 = 0; lg("CARMINE gf_layer_attach(L1, passive) rc %d: bind back uses the index stand-in", rc); }
      else lg("CARMINE L1 layer attached (passive) %p", (void *)cm.l1); }
    if ((cm_rd(CM_HDP) & 0xfff) + 1 != dpi.xres) {
        lg("CARMINE HDP %u != display %u: not display 0's registers, off", (unsigned)(cm_rd(CM_HDP) & 0xfff) + 1, dpi.xres);
        return -1;
    }
    bpp = (dpi.format >> 8 & 0xff) == 2 ? 2 : 4;
    if (!cpr.on) lr_init(cm.vram_cpu, (uint32_t)inf.BaseAddressSize[2]);   /* the port's layer route */
    /* status surface first (small), then up to 3 picture buffers while libgf still places
     * them in VRAM (car: only one 1280x480 fitted, the next ones came from system RAM) */
    for (i = 3; ; i = i == 3 ? 0 : i + 1) {
        unsigned w = i < 3 ? CM_W * 2 / bpp : 64, h = i < 3 ? CM_H : 4;
        uint32_t need;
        if (gf_surface_create(&cm.surf[i], cm.dev, w, h, dpi.format, NULL, 0) != 0) { cm.surf[i] = 0; break; }
        gf_surface_get_info(cm.surf[i], &cm.si[i]);
        cm.off[i] = (uint32_t)(cm.si[i].paddr - cm.vram_cpu);
        need = cm.si[i].stride * h;
        if (cm.si[i].paddr < cm.vram_cpu || cm.off[i] + need > (uint32_t)inf.BaseAddressSize[2] || (cm.si[i].stride & 63)) {
            lg("CARMINE surface %u not usable (paddr 0x%llx, stride %u): not in VRAM", i,
               (unsigned long long)cm.si[i].paddr, cm.si[i].stride);
            gf_surface_free(cm.surf[i]); cm.surf[i] = 0;
            break;
        }
        lg("CARMINE surface %u stride %u VRAM 0x%08x bus 0x%08x", i, cm.si[i].stride, (unsigned)cm.off[i],
           (unsigned)(cm.vram_bus + cm.off[i]));
        if (i == 3 && lr.ok) break;              /* layer route: the displayable's buffers */
        if (i < 3) cm.nbuf = i + 1;
        if (i == 2) break;
    }
    if (lr.ok) cm.nbuf = (unsigned)lr.n;
    if (!cm.surf[3] || !cm.nbuf) { lg("CARMINE no VRAM for the status block and a picture buffer"); return -1; }
    lg("CARMINE %u picture buffer(s) in VRAM", cm.nbuf);
    /* gf_vcap is attached by cm_thread itself, the thread that binds/unbinds it (car run 4,
       2026-12-11: SIGSEGV at the first L1 take with the handle attached here, in main) */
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
    unsigned i, y;
    if (!tried) {
        tried = 1;
        cm.on = 1;
        cm.avc = 1;
        cpr.on = access(AAP_DIR "/cpr.on", F_OK) == 0;
        lg(cpr.on ? "CARMINE step B on, CPR route (CarPlay port's DSP decoder)" : "CARMINE step B on, libavc on the DSP  *** NOT the CarPlay decoder (no cpr.on) ***");
        g_libavc_route = 1;
        if (cm_init()) { lg("CARMINE init failed: step A picture only"); cm.on = 0; return; }
        for (i = 0; i < cm.nbuf && !lr.ok; i++)      /* black, UYVY (L1 route) */
            for (y = 0; y < CM_H; y++) {
                uint32_t *l = (uint32_t *)(cm.si[i].vaddr + y * cm.si[i].stride), x;
                for (x = 0; x < CM_W / 2; x++) l[x] = 0x10801080u;
            }
        memset(cm.si[3].vaddr, 0, 256);   /* status block: 40 words */
        cm.ready = 1;
        if (pthread_create(&cm.th, 0, cm_thread, 0)) { lg("CARMINE thread failed"); cm.ready = 0; }
    }
    if (!cm.ready) return;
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
        v[7] = (uint32_t)(cm.vram_bus + cm.off[0]); v[8] = cm.nbuf > 1 ? (uint32_t)(cm.vram_bus + cm.off[1]) : 0;
        v[9] = cm.nbuf > 2 ? (uint32_t)(cm.vram_bus + cm.off[2]) : 0; v[10] = (n2 ? 1u : 0u)     /* libavc only with SPS/PPS */
                | 2u;   /* kernels in L2: always */
        v[11] = cm.si[0].stride;
        if (lr.ok && (lr.w != cm.w || lr.h != cm.h)) {   /* displayable at the picture size: rows contiguous */
            if (lr_register(cm.w, cm.h)) { lg("LR back to %ux%u", CM_W, CM_H); lr_register(CM_W, CM_H); }
        }
        if (lr.ok) {   /* layer route: the displayable's buffers, back buffer first, ARGB */
            lr_session_order();
            v[5] = (uint32_t)lr.n;
            v[7] = lr.bus[lr.ord[0]]; v[8] = lr.bus[lr.ord[1]]; v[9] = lr.n > 2 ? lr.bus[lr.ord[2]] : 0;
            v[10] |= 4u;
            v[11] = lr.stride;
        }
        memcpy(txt2, "AAB1", 4);
        for (k = 0; k < 12; k++) { sprintf(txt2 + 4 + k * 9, " %08x", (unsigned)v[k]); }
        cm.sei_n = cm_sei_nal(cm.sei, txt2, 4 + 12 * 9);
        if (n2) cm.sei_n += cm_sei_nal(cm.sei + cm.sei_n, sps, n2);
    }
    lg("CARMINE session %08x: %ux%u, %u buffer(s) bus 0x%08x.., status 0x%08x", (unsigned)cm.session,
       (unsigned)cm.w, (unsigned)cm.h, cm.nbuf, (unsigned)(cm.vram_bus + cm.off[0]), (unsigned)(cm.vram_bus + cm.off[3]));
}

static void cm_stop(void)
{
    int i;
    if (!cm.ready) return;
    cm.quit = 1;
    pthread_join(cm.th, 0);
    lg("CARMINE end: flips %lu, taken %lu, given back %lu", cm.flips, cm.takes, cm.gives);
    for (i = 0; i < 4; i++) if (cm.surf[i]) gf_surface_free(cm.surf[i]);
    cm_emergency();
    if (cm.vcap) { gf_vcap_detach(cm.vcap); cm.vcap = 0; }
    if (cm.dev) gf_dev_detach(cm.dev);
    cm.dev = 0;
    if (cm.regs) munmap_device_memory((void *)cm.regs, 0x1000);
    cm.regs = 0;
    if (cm.pdev) pci_detach_device(cm.pdev);
    if (cm.pci != -1) pci_detach(cm.pci);
    cm.ready = 0;
}
