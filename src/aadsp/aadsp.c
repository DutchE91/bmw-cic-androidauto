/* aadsp: AAPlugin's helper for the CIC music DSP (dra300).
 *
 *   aadsp aux probe|dec2|aux1 [log]   AUX-in connection 0x80 -> dra300 decoder 3 and back
 *   aadsp ring <decoder 1..3> [log]   session writer: AA media PCM (aring ch0) with the system
 *                                     sounds mixed in -> decoder, silence while idle, until SIGTERM
 *   aadsp tone <decoder> <beeps> <seconds> [log]   test: beeps, then a 660 Hz tone
 *
 * Writer protocol = BMW mmipc_writer.so (car-proven 2026-12-04, issue 41): dspipc_create
 * dra300.0, two 0x8000 shm buffers, command channel + stream channel per decoder, 112-byte
 * commands (F0, decoder, id, type 2, length, payload, word sum), ResetConsumedBytes / Stop /
 * PushPull(1) / Start(1, WAVE), then 40 ms packs: 32-byte header (00 00 01 BA 80 00, length,
 * 01 89 C3 F8, WAVE, first, 2 ch, 16 bit, rate, timestamp) + LE stereo samples.
 *
 * AUX-in: CicHighEceUsaSecond (the audio manager) keeps its source table as BMW
 * reference-counted strings on its heap. The AUX-in source names its input "AUX1" (analog line
 * in). Writing "DEC2" over it (same length: dra300 decoder index 2 = decoder 3) makes 0x80 play
 * what "ring 3" streams: a path to the speakers no CIC player uses (0x9A + decoder 1 is shared
 * with the CIC's own HDD player).
 * String body (4-byte aligned) H: u32 H+0 references 2..256 (1 = temporary copy, left alone),
 * u32 H+4 capacity 4..256, u32 H+8 length == 4, u32 H+12 length again, u8 H+16 flags (kept),
 * H+17 "AUX1\0". Only private writable heap after Second's ELF image is searched, in 256 KB
 * reads with a pause between them: CicHighEceUsaSecond is watchdog supervised.
 *   dec2  AUX1 -> DEC2, addresses to /dev/shmem/aap.aux (RAM: gone after a reset)
 *   aux1  AUX1 back at those addresses (only where DEC2 still is)
 *   probe counts AUX1 / DEC2 bodies, changes nothing
 * Exit codes of aux: 0 ok, 2 usage, 3 no CicHighEceUsaSecond, 4 no AUX1 body, 5 too many
 * bodies, 6 I/O error, 7 state file does not fit the memory. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <dirent.h>
#include <errno.h>
#include <devctl.h>
#include <sys/mman.h>
#include <sys/procfs.h>
#include "../libcicaa/aa_aring.h"

static FILE *g_log;
static struct timespec g_t0;
static unsigned now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned)((t.tv_sec - g_t0.tv_sec) * 1000 + (t.tv_nsec - g_t0.tv_nsec) / 1000000);
}
static void lg(const char *f, ...)
{
    va_list a;
    if (!g_log) return;
    fprintf(g_log, "%6u ", now_ms());
    va_start(a, f); vfprintf(g_log, f, a); va_end(a);
    fputc('\n', g_log); fflush(g_log);
}

/* ======================= dra300 writer ======================= */
typedef int (*cmd_cb)(void *ch, unsigned size, const unsigned char *data, void *user);
typedef int (*buf_cb)(void *ch, unsigned x, void *user);
typedef struct { int fd; unsigned char *ptr; int id; } dsp_mem;
int dspipc_create(const char *path, void **h);
int dspipc_destroy(void **h);
int dspipc_alloc(void *h, unsigned size, dsp_mem *m);
int dspipc_free(void *h, dsp_mem *m);
int dspipc_opencommandchannel_prio(void *h, int chan, cmd_cb cb, void *user, void **ch, int prio);
int dspipc_openstreamchannel_prio(void *h, int chan, cmd_cb msg, buf_cb buf, void *user, void **ch, int prio);
int dspipc_closechannel(void *ch);
int dspipc_sendmessage(void *ch, unsigned size, void *msg);
int dspipc_senddata(void *ch, void *desc);
int dspipc_drain(void *ch);

#define RATE 48000u
#define FRAMES_PER_PACK 1920u      /* 40 ms */
#define SLOT 0x2000u               /* 4 slots per 0x8000 buffer, 8 in flight */

static void lhex(const char *tag, const unsigned char *p, unsigned n)
{
    unsigned i;
    if (!g_log) return;
    fprintf(g_log, "%6u %s n=%u", now_ms(), tag, n);
    for (i = 0; i < n && i < 48; ++i) fprintf(g_log, "%s%02x", (i & 3) ? "" : " ", p[i]);
    fputc('\n', g_log); fflush(g_log);
}

/* DSP callbacks run on libdspipc threads: only counters here, the replies are logged as they come. */
static volatile unsigned g_returned, g_replies;
/* Ring mode: replies to commands we did not send = somebody else (the CIC's own HDD
 * player, car test: ResetConsumedBytes + Stop on dec 1 18 s / 2 s after 0x9A) took
 * the decoder; the main loop then starts it again. */
static volatile unsigned g_expect, g_kicked;
static int on_msg(void *ch, unsigned size, const unsigned char *data, void *user)
{
    (void)ch; (void)user;
    g_replies++;
    if (data && size >= 8 && data[4] == 0xf0) {
        unsigned id = data[6] | (data[7] << 8);
        if (id == g_expect) g_expect = 0;
        else if (id == 0xa4 || id == 0xd0) g_kicked++;
    }
    if (data) lhex((const char *)"DSP<", data, size);
    return 0;
}
static int on_buf(void *ch, unsigned x, void *user) { (void)ch; (void)x; (void)user; g_returned++; return 0; }

static void *g_h, *g_cmd, *g_strm;
static dsp_mem g_mem[2];
static int g_nmem;
static unsigned char g_dec;

static void sleep_ms(unsigned ms) { usleep(ms * 1000u); }

static int command(const char *name, unsigned id, const unsigned char *pl, unsigned len)
{
    unsigned int w[28];
    unsigned char *c = (unsigned char *)w;
    unsigned aligned = (len + 3u) & ~3u, i, sum = 0;
    int rc;
    memset(w, 0, sizeof w);
    c[2] = 0xff; c[3] = 0xff; c[4] = 0xf0; c[5] = g_dec;
    c[6] = (unsigned char)id; c[7] = (unsigned char)(id >> 8);
    c[8] = 2;
    c[10] = (unsigned char)len; c[11] = (unsigned char)(len >> 8);
    if (len) memcpy(c + 12, pl, len);
    for (i = 0; i < (12u + aligned) / 4u; ++i) sum += w[i];
    memcpy(c + 12 + aligned, &sum, 4);
    g_expect = id;
    rc = dspipc_sendmessage(g_cmd, sizeof w, w);
    lg("CMD %s 0x%02x rc=%d", name, id, rc);
    sleep_ms(200);
    return rc;
}

static int dsp_open(int dec)
{
    static const int chans[3][2] = {{0x12, 0x20}, {0x14, 0x21}, {0x15, 0x22}};
    int rc, i, t;
    g_dec = (unsigned char)(dec - 1);
    rc = dspipc_create("/dev/dspipc/dra300.0/", &g_h);
    lg("create rc=%d", rc);
    if (rc) { g_h = 0; return -1; }
    for (i = 0; i < 2; ++i) {
        rc = dspipc_alloc(g_h, 0x8000, &g_mem[i]);
        lg("alloc[%d] rc=%d id=%d", i, rc, g_mem[i].id);
        if (rc) return -1;
        g_nmem = i + 1;
    }
    rc = dspipc_opencommandchannel_prio(g_h, chans[dec - 1][0], on_msg, 0, &g_cmd, 17);
    lg("command channel 0x%02x rc=%d", chans[dec - 1][0], rc);
    if (rc) { g_cmd = 0; return -1; }
    for (t = 0; t < 10; ++t) {
        rc = dspipc_openstreamchannel_prio(g_h, chans[dec - 1][1], on_msg, on_buf, 0, &g_strm, 17);
        lg("stream channel 0x%02x rc=%d try=%d", chans[dec - 1][1], rc, t);
        if (!rc) return 0;
        g_strm = 0; sleep_ms(200);
    }
    return -1;
}
static void dsp_close(void)
{
    if (g_cmd) command("Stop", 0xa4, 0, 0);
    if (g_strm) { lg("drain rc=%d", dspipc_drain(g_strm)); lg("close stream rc=%d", dspipc_closechannel(g_strm)); }
    if (g_cmd) lg("close command rc=%d", dspipc_closechannel(g_cmd));
    while (g_nmem) { --g_nmem; lg("free rc=%d", dspipc_free(g_h, &g_mem[g_nmem])); }
    if (g_h) lg("destroy rc=%d", dspipc_destroy(&g_h));
    g_cmd = g_strm = g_h = 0;
}

/* 0.25 s beeps separated by 0.25 s, 0.5 s pause, then the tone. Quarter-wave table, 64 steps. */
static const short kQuarter[65] = {
    0, 402, 804, 1205, 1606, 2006, 2404, 2801, 3196, 3590, 3981, 4370, 4756, 5139, 5520, 5897,
    6270, 6639, 7005, 7366, 7723, 8076, 8423, 8765, 9102, 9434, 9760, 10080, 10394, 10702, 11003, 11297,
    11585, 11866, 12140, 12406, 12665, 12916, 13160, 13395, 13623, 13842, 14053, 14256, 14449, 14635, 14811, 14978,
    15137, 15286, 15426, 15557, 15679, 15791, 15893, 15986, 16069, 16143, 16207, 16261, 16305, 16340, 16364, 16379, 16384};
static short sine(unsigned phase)          /* phase: 0..2^32 = one period; amplitude ~ -6 dBFS */
{
    unsigned i = (phase >> 24) & 255u, q = i >> 6, k = i & 63u;
    short v = kQuarter[(q & 1u) ? 64u - k : k];
    return (q & 2u) ? (short)-v : v;
}
static unsigned g_pos, g_phase, g_inc, g_beeps;
static short sample(void)
{
    unsigned seg = RATE / 4u, quarter = g_pos / seg;
    short v = 0;
    if (quarter < 2u * g_beeps) { if (!(quarter & 1u)) v = sine(g_phase); }
    else if (quarter >= 2u * g_beeps + 2u) v = sine(g_phase);
    g_phase += g_inc; g_pos++;
    return v;
}
static void be32(unsigned char *p, unsigned v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }
static unsigned pack(unsigned char *p, unsigned ts, int first)
{
    unsigned i, len = FRAMES_PER_PACK * 4u;
    static const unsigned char head[] = {0x00, 0x00, 0x01, 0xba, 0x80, 0x00};
    memset(p, 0, 32);
    memcpy(p, head, sizeof head);
    be32(p + 6, len);
    p[10] = 0x01; p[11] = 0x89; p[12] = 0xc3; p[13] = 0xf8;
    p[14] = 0x50;                       /* WAVE */
    p[15] = first ? 1 : 0;
    p[17] = 0x01; p[18] = 2; p[19] = 16;
    be32(p + 20, RATE);
    be32(p + 24, ts);
    for (i = 0; i < FRAMES_PER_PACK; ++i) {
        short s = sample();
        unsigned char *d = p + 32 + i * 4u;
        d[0] = d[2] = (unsigned char)s; d[1] = d[3] = (unsigned char)((unsigned short)s >> 8);
    }
    return 32u + len;
}

/* ---- ring mode: AA media PCM from /cicaa_audio ch0 (48 kHz stereo S16LE) ---- */
static volatile int g_stop;
static void on_term(int s) { (void)s; g_stop = 1; }
static aring_hdr *g_ring;
static unsigned g_rpos, g_gen, g_primed, g_ring_bytes, g_silent;
static void ring_attach(void)
{
    int fd; void *m;
    if (g_ring) return;
    fd = shm_open(ARING_NAME, O_RDONLY, 0);
    if (fd < 0) return;
    m = mmap(0, ARING_BYTES, PROT_READ, MAP_SHARED, fd, 0); close(fd);
    if (m == MAP_FAILED) return;
    g_ring = (aring_hdr *)m;
    if (g_ring->magic != ARING_MAGIC || g_ring->chsize != ARING_CH) { munmap(m, ARING_BYTES); g_ring = 0; return; }
    g_rpos = g_ring->wpos[0]; g_gen = g_ring->gen[0];
    lg("ring attached wpos=%u gen=%u", g_rpos, g_gen);
}
/* AA system sounds (ch6 -> ring 2, 16 kHz mono S16LE): 640 samples per 40 ms pack,
 * linear x3 upsample, added to both channels with saturation. No connection needed (no
 * 0x58 ducking, no route delay): the stream to dec 1 is always running. */
static unsigned g_srpos, g_sgen, g_sprimed, g_sys_bytes;
static short g_slast;
static void mix_system(short *out /* FRAMES_PER_PACK stereo, LE host order */)
{
    enum { N = FRAMES_PER_PACK / 3u, NB = N * 2u };
    short v[N];
    unsigned avail, got = 0, i;
    if (!g_ring->active[2]) { g_sprimed = 0; g_srpos = g_ring->wpos[2]; return; }
    if (g_ring->gen[2] != g_sgen) { g_sgen = g_ring->gen[2]; g_srpos = g_ring->wpos[2]; g_sprimed = 0; }
    avail = g_ring->wpos[2] - g_srpos;
    if (avail > ARING_CH || avail > 10u * NB) { g_srpos = g_ring->wpos[2] - 2u * NB; avail = 2u * NB; }
    if (!g_sprimed && avail >= 2u * NB) g_sprimed = 1;
    if (!g_sprimed) return;
    got = avail < NB ? avail & ~1u : NB;
    memset(v, 0, sizeof v);
    {
        const uint8_t *d = aring_data(g_ring, 2);
        unsigned o = g_srpos & (ARING_CH - 1), k = ARING_CH - o;
        if (k > got) k = got;
        memcpy(v, d + o, k);
        if (got > k) memcpy((uint8_t *)v + k, d, got - k);
    }
    g_srpos += got; g_sys_bytes += got;
    if (got < NB) g_sprimed = 0;
    for (i = 0; i < FRAMES_PER_PACK; ++i) {
        unsigned j = i / 3u, k = i % 3u;
        int a = j ? v[j - 1] : g_slast, b = v[j], x = a + (b - a) * (int)(k + 1u) / 3;
        int l = out[2 * i] + x, r = out[2 * i + 1] + x;
        out[2 * i] = (short)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
        out[2 * i + 1] = (short)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
    }
    g_slast = v[N - 1];
}
/* Fill one 40 ms pack with ring PCM. Jitter: start consuming only with >= 120 ms queued,
 * stop (silence) when it runs dry; drop to 120 ms when more than 400 ms pile up. */
static unsigned g_prime_ms, g_avail_n;    /* first priming of this writer, packs looked at */
static unsigned pack_ring(unsigned char *p, unsigned ts, int first)
{
    unsigned len = FRAMES_PER_PACK * 4u, got = 0, avail;
    static const unsigned char head[] = {0x00, 0x00, 0x01, 0xba, 0x80, 0x00};
    memset(p, 0, 32u + len);
    memcpy(p, head, sizeof head);
    be32(p + 6, len);
    p[10] = 0x01; p[11] = 0x89; p[12] = 0xc3; p[13] = 0xf8;
    p[14] = 0x50; p[15] = first ? 1 : 0;
    p[17] = 0x01; p[18] = 2; p[19] = 16;
    be32(p + 20, RATE); be32(p + 24, ts);
    if (!g_ring) ring_attach();
    if (g_ring && g_ring->active[0] && g_ring->codec0 != 2) {
        if (g_ring->gen[0] != g_gen) { g_gen = g_ring->gen[0]; g_rpos = g_ring->wpos[0]; g_primed = 0; g_prime_ms = 0; g_avail_n = 0; lg("ring new stream gen=%u", g_gen); }
        avail = g_ring->wpos[0] - g_rpos;
        if (avail > ARING_CH || avail > 10u * len) { g_rpos = g_ring->wpos[0] - 3u * len; avail = 3u * len; lg("ring skip ahead"); }
        /* Start burst (car 2026-12-11: music "faster, same pitch" for a while after AA
           starts): the phone sends more than real time at first. In the first 3 s after
           priming keep at most 240 ms: the oldest is dropped, the newest played. */
        if (g_primed && g_prime_ms && now_ms() - g_prime_ms < 3000u && avail > 6u * len) {
            g_rpos = g_ring->wpos[0] - 3u * len;
            lg("ring start burst: %u ms queued, oldest dropped, 120 ms kept", avail / (len / 40u));
            avail = 3u * len;
        }
        if (++g_avail_n <= 250u && g_avail_n % 25u == 0)    /* first 10 s: queue every 1 s */
            lg("ring queue %u ms primed %d", avail / (len / 40u), g_primed);
        if (!g_primed && avail >= 3u * len) { g_primed = 1; if (!g_prime_ms) g_prime_ms = now_ms(); }
        if (g_primed) {
            const uint8_t *d = aring_data(g_ring, 0);
            got = avail < len ? avail & ~3u : len;
            {
                unsigned o = g_rpos & (ARING_CH - 1), k = ARING_CH - o;
                if (k > got) k = got;
                memcpy(p + 32, d + o, k);
                if (got > k) memcpy(p + 32 + k, d, got - k);
            }
            g_rpos += got;
            if (got < len) g_primed = 0;
        }
    } else g_primed = 0;
    g_ring_bytes += got;
    if (!got) g_silent++;
    if (g_ring) mix_system((short *)(p + 32));
    return 32u + len;
}
/* Car test: after the AA assistant spoke, the DSP took 8 packs per restart and then
 * stopped returning buffers (conn 0x9A no longer pulling). Restarting the decoder alone never
 * recovered, so after 2 dry restarts in a row ask the plugin to rebuild 0x9A via this flag. */
#define DRA_STALL_FLAG "/dev/shmem/aadra_stall"
static void flag_stall(void)
{
    int fd = open(DRA_STALL_FLAG, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) close(fd);
    lg("stall: asked plugin to rebuild the connection");
}
static int ring_main(int dec)
{
    unsigned n = 0, start, restarts = 0, dry = 0;
    int rc;
    signal(SIGTERM, on_term); signal(SIGINT, on_term); signal(SIGPIPE, SIG_IGN);
    lg("ring dec=%d", dec);
    if (dsp_open(dec)) { lg("RESULT open failed"); dsp_close(); return 3; }
restart:
    command("ResetConsumedBytes", 0xd0, 0, 0);
    command("Stop", 0xa4, 0, 0);
    { unsigned char one = 1; command("PushPull", 0xc8, &one, 1); }
    { unsigned char st[3] = {1, 0x50, 0}; command("Start", 0xa0, st, 3); }
    g_kicked = 0; g_returned = 0; n = 0;
    lg("READY (restarts=%u)", restarts);
    start = now_ms();
    while (!g_stop) {
        unsigned slot = n & 7u, off = (slot & 3u) * SLOT, size, desc[26], wait;
        dsp_mem *m = &g_mem[slot >> 2];
        if (g_kicked) {
            lg("decoder taken by another client (kicked=%u) after %u packs -> start again", g_kicked, n);
            if (++restarts > 500u) { lg("RESULT too many restarts"); goto out; }
            goto restart;
        }
        if (n == 1500u) { restarts = 0; dry = 0; }   /* 60 s clean: forget old trouble */
        if (n >= 8u) {
            wait = now_ms();
            while (g_returned < n - 7u && !g_stop && !g_kicked) {
                if (now_ms() - wait > 1500u) {
                    lg("buffer timeout after %u packs (returned=%u) -> start again", n, g_returned);
                    if (g_returned == 0) { if (++dry >= 2u) flag_stall(); } else dry = 0;
                    if (++restarts > 500u) { lg("RESULT too many restarts"); goto out; }
                    goto restart;
                }
                sleep_ms(5);
            }
            if (g_stop) break;
            if (g_kicked) continue;
        }
        size = pack_ring(m->ptr + off, n * 40u, n == 0);
        memset(desc, 0, sizeof desc);
        desc[0] = 1; desc[1] = 1; desc[2] = size; desc[3] = off; desc[4] = (unsigned)m->id;
        rc = dspipc_senddata(g_strm, desc);
        if (rc || (n % 1500u) == 0) lg("data %u rc=%d returned=%u pcm=%u silent=%u sys=%u", n, rc, g_returned, g_ring_bytes, g_silent, g_sys_bytes);
        if (rc) { lg("RESULT senddata failed rc=%d", rc); goto out; }
        n++;
        while (!g_stop && (int)(n * 40u - (now_ms() - start)) > 160) sleep_ms(10);
    }
    lg("RESULT stopped after %u packs, pcm=%u bytes", n, g_ring_bytes);
out:
    dsp_close();
    if (g_log) fclose(g_log);
    return 0;
}

static int tone_main(int dec, unsigned beeps, unsigned secs)
{
    unsigned total, n = 0, start;
    int rc;
    g_beeps = beeps;
    g_inc = 660u * 89478u;              /* 2^32 / 48000 per Hz */
    total = (2u * g_beeps + 2u + 4u * secs) * (RATE / 4u);
    lg("tone dec=%d beeps=%u secs=%u", dec, g_beeps, secs);
    sleep_ms(1500);                     /* the connection request was sent just before us */
    if (dsp_open(dec)) { lg("RESULT open failed"); dsp_close(); return 3; }
    command("ResetConsumedBytes", 0xd0, 0, 0);
    command("Stop", 0xa4, 0, 0);
    { unsigned char one = 1; command("PushPull", 0xc8, &one, 1); }
    { unsigned char st[3] = {1, 0x50, 0}; command("Start", 0xa0, st, 3); }
    start = now_ms();
    while (g_pos < total) {
        unsigned slot = n & 7u, off = (slot & 3u) * SLOT, size, desc[26], wait;
        dsp_mem *m = &g_mem[slot >> 2];
        if (n >= 8u) {
            wait = now_ms();
            while (g_returned < n - 7u) {
                if (now_ms() - wait > 3000u) { lg("RESULT buffer timeout after %u packs", n); goto out; }
                sleep_ms(5);
            }
        }
        size = pack(m->ptr + off, n * 40u, n == 0);
        memset(desc, 0, sizeof desc);
        desc[0] = 1; desc[1] = 1; desc[2] = size; desc[3] = off; desc[4] = (unsigned)m->id;
        rc = dspipc_senddata(g_strm, desc);
        if (rc || n < 4u || (n & 63u) == 0) lg("data %u rc=%d returned=%u", n, rc, g_returned);
        if (rc) { lg("RESULT senddata failed rc=%d", rc); goto out; }
        n++;
        while ((int)(n * 40u - (now_ms() - start)) > 300) sleep_ms(10);
    }
    sleep_ms(600);
    lg("RESULT streamed %u ms, %u packs, %u returned, %u DSP replies", n * 40u, n, g_returned, g_replies);
out:
    dsp_close();
    if (g_log) fclose(g_log);
    return 0;
}

/* ======================= AUX-in source name ======================= */
#define PROC_NAME   "CicHighEceUsaSecond"
#define STATE_FILE  "/dev/shmem/aap.aux"
#define MAX_BODIES  4
#define CHUNK       0x40000u
#define WINDOW      0x10000000u      /* heap search: 256 MB after Second's image */
#define MAX_MAP     0x04000000u      /* skip mappings larger than 64 MB */
#define MAX_MAPS    512

static unsigned le32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24); }

/* pid of CicHighEceUsaSecond, by asking each process for the path of its executable
 * (DCMD_PROC_MAPDEBUG_BASE on /proc/<pid>/as, read-only). Car test: reading
 * /proc/<pid>/exefile found nothing; the MAPDEBUG_BASE way was run over every process of
 * this car before (CicProcDiagnostic, "usr/HBproject/CicHighEceUsaSecond", no leading
 * slash) without disturbing anything. 0 = not found, -1 = more than one. */
static int find_pid(void)
{
    DIR *d = opendir("/proc");
    struct dirent *e;
    int pid = 0, n = 0, seen = 0, opened = 0, asked = 0;
    size_t l = sizeof PROC_NAME - 1;
    if (!d) { lg("opendir /proc failed errno=%d", errno); return 0; }
    while ((e = readdir(d)) != 0) {
        char path[64];
        union { procfs_debuginfo info; char bytes[512]; } dbg;
        int fd, p = atoi(e->d_name);
        size_t k;
        const char *x;
        if (p <= 1) continue;
        seen++;
        snprintf(path, sizeof path, "/proc/%d/as", p);
        fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        opened++;
        memset(&dbg, 0, sizeof dbg);
        if (devctl(fd, DCMD_PROC_MAPDEBUG_BASE, &dbg, sizeof dbg, 0) == EOK) {
            asked++;
            dbg.bytes[sizeof dbg.bytes - 1] = 0;
            x = dbg.info.path; k = strlen(x);
            if (k >= l && !strcmp(x + k - l, PROC_NAME) && (k == l || x[k - l - 1] == '/')) {
                pid = p; n++;
                lg("process %s: pid %d path %s", PROC_NAME, p, x);
            }
        }
        close(fd);
    }
    closedir(d);
    lg("process %s: pid %d (%d found; %d processes, %d opened, %d answered)", PROC_NAME, pid, n, seen, opened, asked);
    return n == 1 ? pid : n ? -1 : 0;
}

static int rd(int fd, unsigned long a, void *b, unsigned n)
{
    if (lseek(fd, (off_t)a, SEEK_SET) == (off_t)-1) return -1;
    return read(fd, b, n) == (int)n ? 0 : -1;
}
static int wr(int fd, unsigned long a, const void *b, unsigned n)
{
    if (lseek(fd, (off_t)a, SEEK_SET) == (off_t)-1) return -1;
    return write(fd, b, n) == (int)n ? 0 : -1;
}

/* Header check of a body at H for text t (4 chars). min_refs 2 when searching. */
static int body_ok(const unsigned char *h, const char *t, unsigned min_refs)
{
    unsigned refs = le32(h), cap = le32(h + 4), len = le32(h + 8);
    return refs >= min_refs && refs <= 256 && cap >= 4 && cap <= 256 && len == 4 && le32(h + 12) == 4 &&
           !memcmp(h + 17, t, 5);
}

/* End of Second's image: its ELF header at the process base, highest PT_LOAD end. */
static unsigned long image_end(int fd)
{
    procfs_info info;
    unsigned char eh[52], ph[32];
    unsigned long base, end = 0, phoff;
    unsigned i, phnum, phentsize;
    memset(&info, 0, sizeof info);
    if (devctl(fd, DCMD_PROC_INFO, &info, sizeof info, 0) != EOK) { lg("DCMD_PROC_INFO failed"); return 0; }
    base = (unsigned long)info.base_address;
    if (rd(fd, base, eh, sizeof eh) || memcmp(eh, "\177ELF", 4)) { lg("no ELF image at base 0x%08lx", base); return 0; }
    phoff = le32(eh + 28); phnum = eh[44] | (eh[45] << 8); phentsize = eh[42] | (eh[43] << 8);
    if (phentsize < 32 || phnum > 32) return 0;
    for (i = 0; i < phnum; ++i) {
        unsigned long e;
        if (rd(fd, base + phoff + i * phentsize, ph, sizeof ph)) return 0;
        if (le32(ph) != 1) continue;                        /* PT_LOAD */
        e = le32(ph + 8) + le32(ph + 20);                   /* p_vaddr + p_memsz */
        if (e > end) end = e;
    }
    lg("image base 0x%08lx end 0x%08lx", base, end);
    return end;
}

/* Search the heap window for bodies with text t. Fills a[] (up to MAX_BODIES), returns the
 * number found (> MAX_BODIES = too many), -1 on error. */
static int search(int fd, const char *t, unsigned long *a)
{
    static procfs_mapinfo maps[MAX_MAPS];
    static unsigned char buf[CHUNK + 24];
    unsigned long from = image_end(fd), to;
    int n = 0, i, nmaps = 0, skipped = 0;
    unsigned looked = 0, t0 = now_ms();
    if (!from) return -1;
    to = from + WINDOW;
    if (devctl(fd, DCMD_PROC_MAPINFO, maps, sizeof maps, &nmaps) != EOK) { lg("MAPINFO failed"); return -1; }
    if (nmaps > MAX_MAPS) { lg("%d mappings, %d looked at", nmaps, MAX_MAPS); nmaps = MAX_MAPS; }
    for (i = 0; i < nmaps; ++i) {
        unsigned long v = (unsigned long)maps[i].vaddr, s = (unsigned long)maps[i].size, off;
        unsigned fl = maps[i].flags;
        if (v < from || v >= to) continue;
        if ((fl & MAP_TYPE) != MAP_PRIVATE || !(fl & PROT_WRITE) || (fl & (MAP_PHYS | MAP_ELF)) || s > MAX_MAP) {
            lg("  mapping left out 0x%08lx size 0x%lx flags 0x%x", v, s, fl); continue;
        }
        for (off = 0; off < s; off += CHUNK) {
            unsigned want = s - off > CHUNK + 24 ? CHUNK + 24 : (unsigned)(s - off), p;
            if (rd(fd, v + off, buf, want)) { lg("  read failed 0x%08lx", v + off); break; }
            looked += want;
            for (p = 0; p + 22 <= want && p < CHUNK; p += 4) {
                if (buf[p + 17] != (unsigned char)t[0] || buf[p + 18] != (unsigned char)t[1]) continue;
                if (!body_ok(buf + p, t, 1)) continue;
                if (le32(buf + p) < 2) { skipped++; continue; }   /* refs 1: a temporary copy */
                if (n < MAX_BODIES) a[n] = v + off + p;
                lg("  %s at 0x%08lx refs %u cap %u flags 0x%02x", t, v + off + p, le32(buf + p), le32(buf + p + 4), buf[p + 16]);
                n++;
            }
            usleep(2000);                                   /* Second is watchdog supervised */
        }
    }
    lg("search %s: %d found, %d copies skipped, %u bytes in %u ms (window 0x%08lx..0x%08lx)", t, n, skipped, looked, now_ms() - t0, from, to);
    return n;
}

static int state_read(int *pid, unsigned long *a)
{
    FILE *f = fopen(STATE_FILE, "r");
    int n = 0;
    if (!f) return -1;
    if (fscanf(f, "%d", pid) != 1) { fclose(f); return -1; }
    while (n < MAX_BODIES && fscanf(f, "%lx", &a[n]) == 1) n++;
    fclose(f);
    return n;
}
static int state_write(int pid, const unsigned long *a, int n)
{
    FILE *f = fopen(STATE_FILE, "w");
    int i;
    if (!f) return -1;
    fprintf(f, "%d", pid);
    for (i = 0; i < n; ++i) fprintf(f, " %08lx", a[i]);
    fputc('\n', f);
    return fclose(f);
}

/* Write text t over every body of a[] that still holds text from (same header). */
static int replace(int fd, const unsigned long *a, int n, const char *from, const char *t)
{
    int i, done = 0;
    for (i = 0; i < n; ++i) {
        unsigned char h[22];
        if (rd(fd, a[i], h, sizeof h) || !body_ok(h, from, 1)) { lg("  0x%08lx: no %s there any more, left alone", a[i], from); continue; }
        if (wr(fd, a[i] + 17, t, 4) || rd(fd, a[i], h, sizeof h) || !body_ok(h, t, 1)) { lg("  0x%08lx: write %s failed", a[i], t); continue; }
        lg("  0x%08lx: %s -> %s", a[i], from, t);
        done++;
    }
    return done;
}

static int aux_main(const char *mode)
{
    unsigned long a[MAX_BODIES], s[MAX_BODIES];
    int pid, fd, n, ns, spid = 0, rc = 0;
    if (strcmp(mode, "probe") && strcmp(mode, "dec2") && strcmp(mode, "aux1")) return 2;
    lg("aux %s", mode);
    pid = find_pid();
    if (pid <= 0) { lg("RESULT 3 no single %s", PROC_NAME); return 3; }
    ns = state_read(&spid, s);
    if (ns >= 0 && spid != pid) { lg("state file of pid %d (Second restarted): stale, removed", spid); unlink(STATE_FILE); ns = -1; }
    {
        char path[64];
        snprintf(path, sizeof path, "/proc/%d/as", pid);
        fd = open(path, strcmp(mode, "probe") ? O_RDWR : O_RDONLY);
        if (fd < 0) { lg("RESULT 6 open %s failed", path); return 6; }
    }
    if (!strcmp(mode, "aux1")) {
        if (ns < 0) { lg("RESULT 0 no state file: nothing to put back"); close(fd); return 0; }
        n = replace(fd, s, ns, "DEC2", "AUX1");
        if (n == ns) unlink(STATE_FILE); else lg("not all put back (%d of %d): state file kept", n, ns);
        rc = n == ns ? 0 : 7;
    } else if (!strcmp(mode, "dec2")) {
        if (ns > 0) {
            unsigned char h[22]; int i, ok = 0;
            for (i = 0; i < ns; ++i) ok += !rd(fd, s[i], h, sizeof h) && body_ok(h, "DEC2", 1);
            if (ok == ns) { lg("RESULT 0 already DEC2 (%d bodies)", ns); close(fd); return 0; }
            lg("state file does not fit the memory (%d of %d): searched again", ok, ns);
            replace(fd, s, ns, "DEC2", "AUX1");
            unlink(STATE_FILE);
        }
        n = search(fd, "AUX1", a);
        if (n <= 0) rc = n < 0 ? 6 : 4;
        else if (n > MAX_BODIES) rc = 5;
        else {
            if (state_write(pid, a, n)) lg("state file not written");
            ns = replace(fd, a, n, "AUX1", "DEC2");
            if (ns != n) { replace(fd, a, n, "DEC2", "AUX1"); unlink(STATE_FILE); rc = 6; }
        }
    } else {
        int d;
        n = search(fd, "AUX1", a);
        d = search(fd, "DEC2", s);
        lg("probe: AUX1 %d, DEC2 %d, state file %s", n, d, ns >= 0 ? "present" : "none");
        rc = n < 0 || d < 0 ? 6 : 0;
    }
    close(fd);
    lg("RESULT %d", rc);
    return rc;
}

int main(int argc, char **argv)
{
    const char *cmd = argc > 1 ? argv[1] : "";
    int rc = 2, logarg = !strcmp(cmd, "tone") ? 5 : 3;
    clock_gettime(CLOCK_MONOTONIC, &g_t0);
    if (argc > logarg && argv[logarg][0]) g_log = fopen(argv[logarg], "a");
    if (!strcmp(cmd, "aux") && argc > 2) rc = aux_main(argv[2]);
    else if (!strcmp(cmd, "ring") && argc > 2) {
        int dec = atoi(argv[2]);
        if (dec >= 1 && dec <= 3) return ring_main(dec);        /* closes the log itself */
    } else if (!strcmp(cmd, "tone") && argc > 4) {
        int dec = atoi(argv[2]); unsigned beeps = (unsigned)atoi(argv[3]), secs = (unsigned)atoi(argv[4]);
        if (dec >= 1 && dec <= 3 && beeps <= 9 && secs <= 30) return tone_main(dec, beeps, secs);
    }
    if (rc == 2 && !g_log) fprintf(stderr, "usage: aadsp aux probe|dec2|aux1 [log] | ring <dec> [log] | tone <dec> <beeps> <s> [log]\n");
    if (g_log) fclose(g_log);
    return rc;
}
