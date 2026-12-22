/* CarPlay-style video backend (AAP_CPL_STYLE, test build 1.1.2-cpl1).
 *
 * Replaces aa_video_native.c. The phone's H.264 (avcC + length4 access units from the
 * V13 adapter queue) goes to CarPlay's libcicplay.so (installed by cic_cpl in
 * /mnt/hbdebug/cpl). libcicplay writes the /cicaa_live ring for CarPlay's cicaalive,
 * puts the RGB-route session id (SEI) into the stream and offers the DSP clock block,
 * so CarPlay's DSP image decodes into the Carmine L1 surfaces instead of the PAL output
 * that the IBA/DVD route captures through VP1 (the capture HmiMain switches off on C13).
 * The plugin starts the RGB route and takes L1 (cicplay_rgb_start / cicplay_l1_take).
 *
 * libcicplay API (reverse engineered from cic_cpl 2026.12.11, no headers published):
 *   int   cpr_prepare(void)              0 = mailbox + BAR2 of the CPL DSP image found
 *   void  cpr_set_stream_on(int)
 *   void* video_open(void)               ring + key-frame poller + session/SEI
 *   int   video_configure(void*, int 0, const void* avcC, unsigned len)
 *   int   video_frame_length4(void*, const void* au, unsigned len)
 *   void  video_close(void*)
 *   void  video_dsp_set_key_frame_request(void (*)(void*), void*)
 *   void (*cp_log_sink)(const char*)     data symbol: log lines (stderr when 0)
 * Producer never blocks HmiMain: libcicplay drops when the reader is slow. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <pthread.h>
#include <dlfcn.h>
#include <time.h>
#include "aa_video.h"
#include "aap_paths.h"
#include "aa_ring.h"
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

typedef int   (*fn_v_i)(void);
typedef void  (*fn_i_v)(int);
typedef void* (*fn_open)(void);
typedef int   (*fn_cfg)(void*, int, const void*, unsigned);
typedef int   (*fn_frame)(void*, const void*, unsigned);
typedef void  (*fn_close)(void*);
typedef void  (*fn_kfcb)(void*);
typedef void  (*fn_setkf)(fn_kfcb, void*);
typedef void  (*fn_sink)(const char*);

static struct {
    void *lib;
    fn_v_i prepare; fn_i_v stream_on; fn_open open; fn_cfg configure; fn_frame frame;
    fn_close close; fn_setkf set_kf; fn_sink *log_sink;
    pthread_t thread; int live; aa_log_fn log; void *h;
    volatile int want_idr, configured, need_idr;
    unsigned long frames, dropped_wait_idr, refused;
    unsigned long long last_idr_ms; unsigned long idr_granted, restarts;
    /* full2 */
    volatile unsigned long long want_ms, backlog_ms; unsigned long kf_backlog_ignored;
    const ring_hdr *ring; unsigned long long ring_try_ms; unsigned long ring_bad;
    /* full11b */
    volatile uint32_t pid, idr_pid; volatile unsigned long long pid_ms, nopic_ms;
} c;
/* full2: AA has no cheap key-frame request: a focus toggle stops and restarts the phone's
   stream, and the phone's first picture after it is blank (black flash). It is only done
   when there is no picture (first key frame, late reader, decoder waiting for an IDR) and at
   most once per 30 s. libcicplay's "rgb.dsp.backlog" request is ignored: a new IDR does not
   empty the ring; the ACK backpressure (aa_video.c) keeps the backlog down instead. */
#define IDR_GAP_MS 30000ULL
/* full11b: 3 s instead while there is no picture at all: the reader has had no key frame since it attached, or libcicplay
   reports no DSP picture. In the FULL11 car log a request left over from the first start was granted at 35.9 s with nobody
   reading; the display started at 49.9 s was then refused a key frame until 65.9 s and gave up at 58.5 s. */
#define IDR_GAP_NOPIC_MS 3000ULL
#define READER_SETTLE_MS 300ULL     /* cicaalive skips what is in the ring when its session starts */
#define KF_BACKLOG_WINDOW_MS 500ULL
static unsigned long long now_ms(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long)t.tv_sec * 1000ULL + (unsigned long long)(t.tv_nsec / 1000000);
}

static void sink(const char *line)
{
    if (strstr(line, "rgb.dsp.backlog")) {      /* this key-frame request is a backlog cure */
        unsigned long long n = now_ms();
        c.backlog_ms = n;
        if (c.want_idr && n - c.want_ms < KF_BACKLOG_WINDOW_MS) { c.want_idr = 0; c.kf_backlog_ignored++; }
    }
    if (strstr(line, "rgb.dsp.first_key_frame: no DSP picture")) c.nopic_ms = now_ms();
    if (c.log) c.log("cpl: %s", line);
}
static void key_frame_wanted(void *u)
{
    unsigned long long n = now_ms();
    (void)u;
    if (c.backlog_ms && n - c.backlog_ms < KF_BACKLOG_WINDOW_MS) { c.kf_backlog_ignored++; return; }
    c.want_ms = n; c.want_idr = 1;
}

/* ---- full2: read-only view of libcicplay's /cicaa_live ring (same layout as aa_ring.h:
   header 0x250 bytes, magic LIV1, checked in libcicplay 2026.12.11). Only wpos/rpos/reader
   are read: a video ACK waits until cicaalive has read the frame, i.e. the DSP took it. */
static void ring_map(void)
{
    int fd; void *p; unsigned long long n = now_ms();
    if (c.ring || (c.ring_try_ms && n - c.ring_try_ms < 1000ULL)) return;
    c.ring_try_ms = n;
    fd = shm_open(RING_NAME, O_RDONLY, 0);
    if (fd < 0) return;
    p = mmap(0, sizeof(ring_hdr), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) return;
    if (((const ring_hdr *)p)->magic != RING_MAGIC || ((const ring_hdr *)p)->size != RING_DATA) {
        munmap(p, sizeof(ring_hdr));
        if (++c.ring_bad == 1) c.log("CPL video: /cicaa_live has another layout: video ACK without backpressure");
        return;
    }
    c.ring = (const ring_hdr *)p;
    c.log("CPL video: /cicaa_live mapped read-only: video ACK once the reader took the frame");
}
static void ring_unmap(void)
{
    if (c.ring) munmap((void *)c.ring, sizeof(ring_hdr));
    c.ring = 0; c.ring_try_ms = 0;
}
static uint32_t ring_dist(uint32_t from, uint32_t to) { return to >= from ? to - from : RING_DATA - from + to; }
/* 1 = the reader is past end_pos: the unread data (rpos..wpos) is no more than what was
   written after the frame (end_pos..wpos). No ring or no reader: consumed. */
int av_ring_consumed(uint32_t end_pos)
{
    uint32_t w, r;
    if (!c.ring || !c.ring->reader_pid) return 1;
    w = c.ring->wpos; r = c.ring->rpos;
    if (w >= RING_DATA || r >= RING_DATA || end_pos >= RING_DATA) return 1;
    return ring_dist(r, w) <= ring_dist(end_pos, w);
}
int av_ring_unread(unsigned long *bytes)
{
    uint32_t w, r;
    if (!c.ring) return 0;
    w = c.ring->wpos; r = c.ring->rpos;
    if (w >= RING_DATA || r >= RING_DATA) return 0;
    *bytes = ring_dist(r, w);
    return 1;
}

/* The attached reader (cicaalive), 0 = none or no ring yet; notes since when. */
static uint32_t reader_now(void)
{
    uint32_t pid = c.ring ? c.ring->reader_pid : 0;
    if (pid != c.pid) { c.pid_ms = now_ms(); c.pid = pid; }
    return pid;
}
static int frame_is_idr(const unsigned char *d, size_t len)
{
    size_t o = 0;
    while (o + 4 < len) {
        uint32_t l = ((uint32_t)d[o] << 24) | ((uint32_t)d[o+1] << 16) | ((uint32_t)d[o+2] << 8) | d[o+3];
        if (o + 4 + l > len || !l) break;
        if ((d[o+4] & 31) == 5) return 1;
        o += 4 + l;
    }
    return 0;
}

static int lib_load(aa_log_fn log)
{
    if (c.lib) return 0;
    c.lib = dlopen(AAP_CPL_LIB, RTLD_NOW | RTLD_GLOBAL);
    if (!c.lib) { log("CPL video: %s not loadable (cic_cpl installed?)", AAP_CPL_LIB); return -1; }
    c.prepare   = (fn_v_i)dlsym(c.lib, "cpr_prepare");
    c.stream_on = (fn_i_v)dlsym(c.lib, "cpr_set_stream_on");
    c.open      = (fn_open)dlsym(c.lib, "video_open");
    c.configure = (fn_cfg)dlsym(c.lib, "video_configure");
    c.frame     = (fn_frame)dlsym(c.lib, "video_frame_length4");
    c.close     = (fn_close)dlsym(c.lib, "video_close");
    c.set_kf    = (fn_setkf)dlsym(c.lib, "video_dsp_set_key_frame_request");
    c.log_sink  = (fn_sink*)dlsym(c.lib, "cp_log_sink");
    if (!(c.prepare && c.stream_on && c.open && c.configure && c.frame && c.close && c.set_kf)) {
        log("CPL video: libcicplay.so lacks the video exports (other version?)");
        c.lib = 0; return -1;
    }
    return 0;
}

static void *worker(void *u)
{
    av_packet p; (void)u;
    while (av_take(&p, 1)) {
        if (p.kind == AV_CONFIG) {
            int rc = c.configure(c.h, 0, p.data, (unsigned)p.size);
            c.log("CPL video: avcC %u bytes -> video_configure rc=%d", (unsigned)p.size, rc);
            if (rc == 0) c.configured = 1;
            c.need_idr = 1;
        } else if (p.kind == AV_FRAME) {
            c.frames++;
            int idr = frame_is_idr(p.data, p.size);
            if (c.need_idr && !idr) {
                c.dropped_wait_idr++; c.want_ms = now_ms(); c.want_idr = 1;   /* no picture without it */
                av_ack_done(p.ack, 0, 0);
            } else {
                int rc;
                c.need_idr = 0;
                ring_map();
                rc = c.frame(c.h, p.data, (unsigned)p.size);
                if (rc < 0 && (++c.refused % 100) == 1)
                    c.log("CPL video: frame refused (%lu so far)", c.refused);
                if (rc >= 0 && idr) {       /* a key frame for a settled reader: what was asked before it is answered */
                    uint32_t pid = reader_now();
                    if (pid && now_ms() - c.pid_ms >= READER_SETTLE_MS) { c.idr_pid = pid; c.want_idr = 0; }
                }
                /* in the ring when accepted with a reader attached; it ends at wpos now */
                if (rc >= 0 && c.ring && c.ring->reader_pid && c.ring->wpos < RING_DATA)
                    av_ack_done(p.ack, 1, c.ring->wpos);
                else av_ack_done(p.ack, 0, 0);
            }
        } else if (p.ack) {
            av_ack_done(p.ack, 0, 0);
        }
        av_packet_free(&p);
    }
    return 0;
}

int av_native_start(aa_log_fn log, unsigned w, unsigned h)
{
    int rc;
    if (c.live) return -1;
    c.log = log;
    if (c.h) {   /* phone restarted its stream: same libcicplay handle = same RGB/DSP session */
        c.need_idr = 1; c.want_idr = 0; c.restarts++;   /* the restart brings an IDR */
        if (pthread_create(&c.thread, 0, worker, 0)) return -1;
        c.live = 1;
        log("CPL video: phone stream restart %lu, libcicplay session kept, stream %ux%u", c.restarts, w, h);
        return 0;
    }
    if (lib_load(log)) return -1;
    if (c.log_sink && !*c.log_sink) *c.log_sink = sink;
    rc = c.prepare();
    if (rc != 0) { log("CPL video: cpr_prepare %d: CarPlay DSP image not linked (dspload)?", rc); return -1; }
    c.stream_on(1);
    c.want_idr = 0; c.configured = 0; c.need_idr = 1;
    c.frames = c.dropped_wait_idr = c.refused = 0;
    c.last_idr_ms = 0; c.idr_granted = c.restarts = 0;
    c.pid = c.idr_pid = 0; c.pid_ms = c.nopic_ms = 0;
    c.want_ms = c.backlog_ms = 0; c.kf_backlog_ignored = 0; c.ring_bad = 0; ring_unmap();
    c.set_kf(key_frame_wanted, 0);
    c.h = c.open();
    if (!c.h) { log("CPL video: video_open failed"); c.set_kf(0, 0); c.stream_on(0); return -1; }
    if (pthread_create(&c.thread, 0, worker, 0)) {
        c.close(c.h); c.h = 0; c.set_kf(0, 0); c.stream_on(0); return -1;
    }
    c.live = 1;
    log("CPL video: libcicplay route ready, stream %ux%u", w, h);
    return 0;
}

int av_native_stop(void)
{
    if (!c.live) return 0;
    if (pthread_join(c.thread, 0)) return -1;   /* av_close() already woke av_take */
    c.live = 0;   /* handle kept: the phone may restart its stream (av_native_release ends it) */
    c.log("CPL video: phone stream stopped (%lu frames so far), libcicplay session kept", c.frames);
    return 0;
}

/* end of the AA session: close the libcicplay handle (RGB/DSP stream session) */
void av_native_release(void)
{
    if (c.live || !c.h) return;
    c.configured = 0;
    c.set_kf(0, 0);
    ring_unmap();
    c.close(c.h); c.h = 0;
    c.stream_on(0);
    c.log("CPL video: stopped (%lu frames, %lu skipped before IDR, %lu refused, %lu phone restarts, %lu key-frame toggles, %lu backlog key-frame requests ignored)",
          c.frames, c.dropped_wait_idr, c.refused, c.restarts, c.idr_granted, c.kf_backlog_ignored);
    if (c.log_sink && *c.log_sink == sink) *c.log_sink = 0;
}

/* aa_core asks: should we poke the phone for a new IDR (cicaalive or the DSP asked)? */
int av_native_want_idr(void)
{
    unsigned long long n, gap = IDR_GAP_MS;
    uint32_t pid = reader_now();
    if (!c.want_idr) return 0;
    if (c.ring && !pid) return 0;          /* nobody reads: a key frame now would be lost; asked again when somebody does */
    n = now_ms();
    if ((pid && pid != c.idr_pid) || (c.nopic_ms && n - c.nopic_ms < 2000ULL)) gap = IDR_GAP_NOPIC_MS;
    if (n - c.want_ms < 50ULL) return 0;   /* full2: give libcicplay's log line time to say it is a backlog request */
    if (c.last_idr_ms && n - c.last_idr_ms < gap) return 0;   /* stays pending */
    c.want_idr = 0; c.last_idr_ms = n; c.idr_granted++;
    return 1;
}

/* Plugin (dlsym): 1 once the phone's codec configuration reached libcicplay. */
int cicaa_video_ready(void) { return c.h && c.configured; }   /* stable across phone stream restarts */
