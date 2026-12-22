/* Android Auto head-unit protocol core v13 (isolated adapter trial) - see aa_core.h. mbedTLS 3.6.7.
 *
 * Message layer as implemented by the open-source aasdk/openauto head units [I]:
 *  - Each frame payload is encrypted separately (TLS application data) once
 *    AUTH_COMPLETE is sent; multi-frame messages are FIRST (+u32 total) /
 *    MIDDLE / LAST, decrypted per frame and concatenated.
 *  - flags 0x04 (CONTROL) marks channel-control messages (channel open) on
 *    service channels; messages on channel 0 do not use it.
 * Channels declared here (openauto numbering): 1 input, 2 sensor, 3 video.
 * PCM media/speech/system channels use a bounded diagnostic sink (no speakers).
 * Video payloads are written raw to the dump file (Annex-B H.264 expected).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include "aa_core.h"
#include "aa_video.h"
#include "aap_paths.h"
#include "cicaa_gcm.h"
#include "aa_tls_rx.h"
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/pk.h"
#include "mbedtls/error.h"

enum { CH_CONTROL = 0, CH_INPUT = 1, CH_SENSOR = 2, CH_VIDEO = 3 };
enum { F_FIRST = 1, F_LAST = 2, F_COMPLETE = 3, F_CONTROL = 4, F_ENC = 8 };
enum { M_VER_REQ = 1, M_VER_RESP = 2, M_SSL = 3, M_AUTH = 4, M_SD_REQ = 5, M_SD_RESP = 6,
       M_CH_OPEN_REQ = 7, M_CH_OPEN_RESP = 8, M_PING_REQ = 0x0b, M_PING_RESP = 0x0c,
       M_NAV_FOCUS_REQ = 0x0d, M_NAV_FOCUS_RESP = 0x0e, M_SHUTDOWN_REQ = 0x0f, M_SHUTDOWN_RESP = 0x10,
       M_AUDIO_FOCUS_REQ = 0x12, M_AUDIO_FOCUS_RESP = 0x13 };
/* service-channel message ids */
enum { AV_MEDIA_TS = 0x0000, AV_MEDIA = 0x0001, AV_SETUP_REQ = 0x8000, AV_START = 0x8001,
       AV_STOP = 0x8002, AV_SETUP_RESP = 0x8003, AV_ACK = 0x8004, AV_VIDEO_FOCUS_REQ = 0x8007,
       AV_VIDEO_FOCUS_IND = 0x8008,
       SENSOR_START_REQ = 0x8001, SENSOR_START_RESP = 0x8002, SENSOR_EVENT = 0x8003,
       INPUT_BINDING_REQ = 0x8002, INPUT_BINDING_RESP = 0x8003 };

#define RXCAP 262144
typedef struct {
    aa_transport_t *t;
    aa_log_fn lg;
    mbedtls_ssl_context *ssl;       /* set after TLS: frames then encrypted */
    int enc;
    unsigned char rx[RXCAP]; size_t rxn;
    /* FULL11g, after upstream PR 147 (zc: not switched off). rxr: start of what is unread in rx (always 0 without zc).
     * vb: buffer for the video message under way, handed to the video queue instead of being copied. */
    int zc; size_t rxr; unsigned char *vb;
    struct { unsigned long direct, tls, moved, given, copied; unsigned long long us; } rs;   /* since the last RX report */
    unsigned char *msg; size_t msgn;           /* the complete (decrypted) message */
    unsigned char single[65536];               /* one-frame messages */
    unsigned char vmsg[RXCAP + 1];             /* fragments of the video channel */
    struct { unsigned char *data; size_t n; int active; } frag[256];   /* message under way, per channel */
    unsigned orphans, interleaved;
    int msg_ch, msg_flags;
    unsigned char tin[65536]; size_t tin_r, tin_w;
    unsigned char tout[65536]; size_t tout_n;
    /* video */
    int vfd; unsigned long vbytes, vframes; unsigned long vsession;
    unsigned long vacked, vack_last, vforced_logged;   /* full2 ACK backpressure */
    int cfd; unsigned long cbytes;   /* v26 CAP1 framed capture */
} aa_t;

static aa_t g_aa;
/* FULL11 (beterFlowControl): encrypted frames of an older session seen before TLS (the phone is still in it), and: the
 * last session broke (read or transport error), not ended by the user or the phone (the plugin connects again). */
int g_aa_stale_frames;
int g_aa_lost;
int cicaa_lost(void) { return g_aa_lost; }

static const char *ctlname(int id)
{
    switch (id) {
    case 1: return "VERSION_REQUEST"; case 2: return "VERSION_RESPONSE";
    case 3: return "SSL_HANDSHAKE"; case 4: return "AUTH_COMPLETE";
    case 5: return "SERVICE_DISCOVERY_REQUEST"; case 6: return "SERVICE_DISCOVERY_RESPONSE";
    case 7: return "CHANNEL_OPEN_REQUEST"; case 8: return "CHANNEL_OPEN_RESPONSE";
    case 0x0b: return "PING_REQUEST"; case 0x0c: return "PING_RESPONSE";
    case 0x0d: return "NAVIGATION_FOCUS_REQUEST"; case 0x0f: return "SHUTDOWN_REQUEST";
    case 0x11: return "VOICE_SESSION_REQUEST"; case 0x12: return "AUDIO_FOCUS_REQUEST";
    default: return "?";
    }
}

static void hexline(aa_t *a, const char *tag, const unsigned char *p, size_t n)
{
    char h[3 * 48 + 1];
    size_t i, m = n < 48 ? n : 48;
    for (i = 0; i < m; ++i) snprintf(h + 3 * i, 4, "%02x ", p[i]);
    h[3 * m] = 0;
    a->lg("%s len=%u: %s%s", tag, (unsigned)n, h, n > m ? "..." : "");
}

/* ---------------- protobuf writer ---------------- */
typedef struct { unsigned char b[2048]; size_t n; } pb_t;
static void pb_var(pb_t *p, unsigned long v) { do { unsigned char c = v & 0x7f; v >>= 7; p->b[p->n++] = c | (v ? 0x80 : 0); } while (v); }
static void pb_u(pb_t *p, int f, unsigned long v) { pb_var(p, (unsigned long)f << 3); pb_var(p, v); }
static void pb_bytes(pb_t *p, int f, const void *d, size_t n) { pb_var(p, ((unsigned long)f << 3) | 2); pb_var(p, n); memcpy(p->b + p->n, d, n); p->n += n; }
static void pb_str(pb_t *p, int f, const char *s) { pb_bytes(p, f, s, strlen(s)); }
static void pb_msg(pb_t *p, int f, const pb_t *m) { pb_bytes(p, f, m->b, m->n); }

/* ---------------- TLS BIO ---------------- */
static int bio_send(void *ctx, const unsigned char *b, size_t n)
{
    aa_t *a = (aa_t *)ctx;
    if (a->tout_n + n > sizeof a->tout) n = sizeof a->tout - a->tout_n;
    if (!n) return MBEDTLS_ERR_SSL_WANT_WRITE;
    memcpy(a->tout + a->tout_n, b, n);
    a->tout_n += n;
    return (int)n;
}
static int bio_recv(void *ctx, unsigned char *b, size_t n)
{
    aa_t *a = (aa_t *)ctx;
    size_t av = a->tin_w - a->tin_r;
    if (!av) return MBEDTLS_ERR_SSL_WANT_READ;
    if (n > av) n = av;
    memcpy(b, a->tin + a->tin_r, n);
    a->tin_r += n;
    if (a->tin_r == a->tin_w) a->tin_r = a->tin_w = 0;
    return (int)n;
}
static void tin_push(aa_t *a, const unsigned char *p, size_t n)
{
    if (a->tin_r) { memmove(a->tin, a->tin + a->tin_r, a->tin_w - a->tin_r); a->tin_w -= a->tin_r; a->tin_r = 0; }
    if (a->tin_w + n > sizeof a->tin) n = sizeof a->tin - a->tin_w;
    memcpy(a->tin + a->tin_w, p, n);
    a->tin_w += n;
}

/* ---------------- frame I/O ---------------- */
static int put_frame(aa_t *a, int ch, int flags, const unsigned char *p, size_t n)
{
    unsigned char f[4 + 20000];
    if (n > 20000) return -1;
    f[0] = (unsigned char)ch; f[1] = (unsigned char)flags;
    f[2] = (unsigned char)(n >> 8); f[3] = (unsigned char)n;
    memcpy(f + 4, p, n);
    return a->t->send(a->t->ctx, f, (int)(4 + n)) == (int)(4 + n) ? 0 : -1;
}

/* send msgid+body; encrypted after AUTH (single frame, body <= 16 KB) */
static int send_msg(aa_t *a, int ch, int ctrl, int msgid, const unsigned char *body, size_t n)
{
    unsigned char m[16384 + 2];
    int flags = F_COMPLETE | (ctrl ? F_CONTROL : 0);
    if (n > 16384) return -1;
    m[0] = (unsigned char)(msgid >> 8); m[1] = (unsigned char)msgid;
    if (n) memcpy(m + 2, body, n);
    if (!a->enc) return put_frame(a, ch, flags, m, n + 2);
    {
        int w = mbedtls_ssl_write(a->ssl, m, n + 2);
        if (w != (int)(n + 2)) { a->lg("AA ssl_write %d", w); return -1; }
        w = put_frame(a, ch, flags | F_ENC, a->tout, a->tout_n);
        a->tout_n = 0;
        return w;
    }
}

static unsigned long long mono_us(void);
#include "aa_audio.h"

/* FULL11g: a frame is done. Without zc the rest moves to the front at once, as before. */
static void rx_consume(aa_t *a, size_t n)
{
    a->rxr += n;
    if (a->rxr == a->rxn) { a->rxr = a->rxn = 0; return; }
    if (a->zc) return;
    memmove(a->rx, a->rx + a->rxr, a->rxn - a->rxr);
    a->rs.moved += a->rxn - a->rxr;
    a->rxn -= a->rxr; a->rxr = 0;
}
/* Before a read: always at least half the buffer free. A part of one frame (under 64 KB) moves, now and then. */
static void rx_room(aa_t *a)
{
    if (!a->rxr || RXCAP - a->rxn >= RXCAP / 2) return;
    memmove(a->rx, a->rx + a->rxr, a->rxn - a->rxr);
    a->rs.moved += a->rxn - a->rxr;
    a->rxn -= a->rxr; a->rxr = 0;
}
static unsigned char *video_buf(aa_t *a)
{
    if (a->zc && !a->vb) a->vb = av_buf_get();
    return a->vb ? a->vb + AV_BUF_HEAD : a->vmsg;
}

/* Read one complete message, decrypting per frame. 1 ok, 0 timeout, <0 err.
 * FULL11: every channel has its own message under way. Before, one buffer served all: a timeout between two fragments,
 * or audio between two fragments of a picture, spoiled that picture. */
static int read_msg(aa_t *a, int timeout_ms)
{
    int waited = 0;
    for (;;) {
        while (a->rxn - a->rxr >= 4) {
            const unsigned char *f = a->rx + a->rxr;
            int ch = f[0], fl = f[1], skip = 0;
            size_t sz = ((size_t)f[2] << 8) | f[3], left = 0;
            size_t hdr = ((fl & F_COMPLETE) == F_FIRST) ? 8 : 4;
            int one = (fl & F_COMPLETE) == F_COMPLETE;
            size_t cap = one ? sizeof a->single - 1 : RXCAP;
            if (a->rxn - a->rxr < hdr + sz) break;
            if ((fl & F_ENC) && !a->ssl) {
                /* Connect again after Disconnect without re-plugging: the phone may
                   still send encrypted frames of the old session. Drop them instead of
                   failing the new session. */
                rx_consume(a, hdr + sz);
                if (++g_aa_stale_frames <= 20) a->lg("V60 skipped stale encrypted frame before TLS");
                continue;
            }
            if (ch != CH_VIDEO && a->frag[CH_VIDEO].active && ++a->interleaved <= 4)
                a->lg("AA interleave ch=%d flags=%02x inside a picture of %u bytes so far", ch, fl, (unsigned)a->frag[CH_VIDEO].n);
            if (!one && (fl & F_FIRST)) {
                if (ch == CH_VIDEO) a->frag[ch].data = video_buf(a);
                if (!a->frag[ch].data) a->frag[ch].data = malloc(RXCAP + 1);
                if (!a->frag[ch].data) { a->lg("AA no memory for fragments ch=%d", ch); return -2; }
                if (a->frag[ch].active) a->lg("AA restarted fragment ch=%d", ch);
                a->frag[ch].active = 1; a->frag[ch].n = 0;
            } else if (!one && !a->frag[ch].active) {
                skip = 1;                          /* no first part: decrypted (TLS order) and dropped */
                cap = sizeof a->single - 1;
                if (++a->orphans <= 5) a->lg("AA orphan fragment ch=%d flags=%02x dropped", ch, fl);
            }
            if (one || skip) { a->msg = one && ch == CH_VIDEO && a->zc && !a->frag[ch].active ? video_buf(a) : a->single; a->msgn = 0; }
            else { a->msg = a->frag[ch].data; a->msgn = a->frag[ch].n; }
            if (fl & F_ENC) {
                unsigned long long t0 = mono_us();
                left = sz;
                if (a->zc && a->tin_r == a->tin_w) {       /* whole records: straight from rx into the message */
                    size_t outn, used;
                    int d = aa_tls_rx_direct(a->ssl, f + hdr, sz, a->msg + a->msgn, cap - a->msgn, &outn, &used);
                    a->msgn += outn; left -= used; a->rs.direct += outn;
                    if (d == AA_TLS_RX_OVERFLOW) { a->lg("AA rx overflow ch=%d", ch); return -2; }
                    if (d == AA_TLS_RX_BAD_MAC) { a->lg("AA decrypt: record refused (wrong tag, direct)"); return -4; }
                }
                if (left) tin_push(a, f + hdr + (sz - left), left);
                while (left) {
                    int r = mbedtls_ssl_read(a->ssl, a->msg + a->msgn, cap + 1 - a->msgn);
                    if (r > 0) {
                        a->msgn += (size_t)r; a->rs.tls += (unsigned long)r;
                        if (a->msgn > cap) { a->lg("AA rx overflow ch=%d", ch); return -2; }
                        continue;
                    }
                    if (r == MBEDTLS_ERR_SSL_WANT_READ) break;
                    { char e[96]; mbedtls_strerror(r, e, sizeof e); a->lg("AA decrypt -0x%04x %s", -r, e); }
                    return -4;
                }
                a->rs.us += mono_us() - t0;
            } else {
                if (a->msgn + sz > cap) { a->lg("AA rx overflow"); return -2; }
                memcpy(a->msg + a->msgn, f + hdr, sz);
                a->msgn += sz;
            }
            rx_consume(a, hdr + sz);
            if (skip) continue;
            a->msg_ch = ch; a->msg_flags = fl;
            if (one) return 1;
            a->frag[ch].n = a->msgn;
            if (fl & F_LAST) { a->frag[ch].active = 0; a->frag[ch].n = 0; return 1; }
        }
        if (waited >= timeout_ms) return 0;
        {
            /* in slices of at most 100 ms, and never longer than the caller asked for */
            int slice = timeout_ms - waited < 100 ? timeout_ms - waited : 100;
            int r;
            rx_room(a);
            r = a->t->recv(a->t->ctx, a->rx + a->rxn, (int)(sizeof a->rx - a->rxn), slice);
            if (r < 0) { a->lg("AA transport recv error %d", r); return -1; }
            if (r == 0) waited += slice; else a->rxn += (size_t)r;
        }
    }
}

static int verify_any(void *p, mbedtls_x509_crt *crt, int depth, uint32_t *flags)
{
    aa_t *a = (aa_t *)p;
    char subj[128];
    mbedtls_x509_dn_gets(subj, sizeof subj, &crt->subject);
    a->lg("AA phone cert depth=%d flags=0x%x subject=%s", depth, (unsigned)*flags, subj);
    *flags = 0;
    return 0;
}

extern int cicaa_entropy(void *d, unsigned char *o, size_t n, size_t *olen);

/* ---------------- service discovery response ---------------- */
/* ---- v49: input + projection control from the plugin (any thread) ----
 * Only the AA session thread writes to TLS: plugin calls enqueue, the main
 * loop drains every <=100 ms. kind 1 = key (value 1 down / 0 up),
 * kind 2 = relative (rotary, value = signed steps). */
#include <pthread.h>
static pthread_mutex_t g_inmu = PTHREAD_MUTEX_INITIALIZER;
static struct { int kind, code, val, speed, course, alt, fl; } g_inq[32];
static unsigned g_inw, g_inr;
static volatile int g_proj = 1;        /* 1 projected (AA on screen), 0 native */
static volatile int g_proj_req;        /* 1 = plugin asks projection back */
int cicaa_input(int kind, int code, int value)
{
    int ok = 0;
    pthread_mutex_lock(&g_inmu);
    if (g_inw - g_inr < 32) { unsigned i = g_inw++ % 32; g_inq[i].kind = kind; g_inq[i].code = code; g_inq[i].val = value; ok = 1; }
    pthread_mutex_unlock(&g_inmu);
    return ok ? 0 : -1;
}
/* FULL10: a position with what the CIC knows more of it. lat / lon in CIC units (2^32 = 360 degrees), speed in cm/s,
 * course in 0.01 degree clockwise from north, altitude in m; fl: CICAA_LOC_* for the last three. */
int cicaa_location(int lat, int lon, int speed, int course, int alt, int fl)
{
    int ok = 0;
    pthread_mutex_lock(&g_inmu);
    if (g_inw - g_inr < 32) {
        unsigned i = g_inw++ % 32;
        g_inq[i].kind = CICAA_IN_LOCATION_EX; g_inq[i].code = lat; g_inq[i].val = lon;
        g_inq[i].speed = speed; g_inq[i].course = course; g_inq[i].alt = alt; g_inq[i].fl = fl; ok = 1;
    }
    pthread_mutex_unlock(&g_inmu);
    return ok ? 0 : -1;
}
int cicaa_projection(void) { return g_proj; }
void cicaa_project(void) { g_proj_req = 1; }
/* Microphone / AA voice (aa_mic.h). The plugin calls cicaa_mic_hold(1) when the AA picture
 * is shown and (0) when it is gone, and polls cicaa_speech_want(): 1 = audio connection 0x31
 * (car microphone + speech output) is needed now; it requests/releases 0x31 on the HMI thread. */
#ifndef CICAA_HOST_TEST
void cicaa_audio_mode(void) { g_dsp_audio = AAP_DSP_AUDIO() ? 1 : 0; }
void cicaa_mic_hold(int on)
{
    if (!on || g_dsp_audio) { if (g_mic_cap_run || g_mic_hold) mic_hold(0); }
    if (!on || !g_dsp_audio) { if (nv_g_mic_cap_run || nv_g_mic_hold) nv_mic_hold(0); }
    if (on) { if (g_dsp_audio) nv_mic_hold(1); else mic_hold(1); }
}
/* BT Audio: 1 = 0x31. AA Audio on the music DSP: 1 = microphone connection 0x2E, 2 = voice connection 0x58. */
int cicaa_speech_want(void) { return g_dsp_audio ? nv_g_speech_want : g_speech_want; }
/* Plugin (HMI thread): microphone connection 0x2E granted / going; voice connection 0x58 granted / about to go. After
 * the first call FABNavi is only written while 0x58 is granted. */
void cicaa_mic_connection(int on) { nv_g_mic_gate = 1; nv_g_mic_conn = on != 0; }
void cicaa_voice_connection(int on)
{
    nv_g_voice_gate = 1; if (on && !nv_g_voice_conn) nv_g_voice_conn_ms = nv_mic_ms(); nv_g_voice_conn = on != 0;
    if (nv_g_mic_lg) nv_g_mic_lg("voice: connection 0x58 %s", on ? "granted" : "released");
}
#else
void cicaa_audio_mode(void) {}
void cicaa_mic_hold(int on) { mic_hold(on); }
int cicaa_speech_want(void) { return g_speech_want; }
#endif
static void pb_s32(pb_t *p, int f, int v)          /* int32 varint, negative = 10 bytes */
{
    unsigned long lo = (unsigned long)v; int i;
    pb_var(p, (unsigned long)f << 3);
    if (v >= 0) { pb_var(p, lo); return; }
    for (i = 0; i < 4; ++i) { p->b[p->n++] = (unsigned char)((lo & 0x7f) | 0x80); lo >>= 7; }
    /* bits 28..31 of v plus sign-extension ones */
    p->b[p->n++] = (unsigned char)((lo & 0x0f) | 0x70 | 0x80);
    for (i = 0; i < 4; ++i) p->b[p->n++] = 0xff;
    p->b[p->n++] = 0x01;
}
static unsigned long long mono_us(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long)t.tv_sec * 1000000ULL + (unsigned long long)t.tv_nsec / 1000ULL;
}
static void input_drain(aa_t *a);
/* Optional settings (AAP_VIDEO_TXT, AAP_DRIVER_TXT), read at every connection. */
static int read_small(const char *path, char *b, int size)
{
    int n, fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    n = read(fd, b, size - 1); close(fd);
    if (n < 0) n = 0;
    b[n] = 0; return n;
}
/* video.txt: "margin_w margin_h [dpi]". The phone draws its UI in
 * (800 - margin_w) x (480 - margin_h); a different shape needs a matching geom.txt.
 * Example for a full 1280x480 screen with the right proportions on a CIC whose video
 * scaler only takes ~600 px wide sources (E60): video.txt "200 256 96" and
 * geom.txt "100 128 600 224 0 0 1280 480".
 * Margins above 600 x 320 (UI smaller than 200 x 160) or dpi outside 60..400 are
 * ignored and the defaults kept. Returns 1 when video.txt set the margins. */
static int g_video_topleft;
static int video_cfg(unsigned *mw, unsigned *mh, unsigned *dpi)
{
    char b[64]; unsigned v[3]; int k = 0; const char *p = b;
    *mw = AAP_MARGIN_W; *mh = AAP_MARGIN_H; *dpi = AAP_DPI; g_video_topleft = 1;
    /* full_video.txt (plugin, Full screen mode) wins over the user's video.txt */
    if (!read_small(AAP_FULL_VIDEO, b, sizeof b) && !read_small(AAP_VIDEO_TXT, b, sizeof b)) return 0;
    /* optional 4th word "topleft": keep the UI area in the top-left corner (ui_config) as
       with the built-in margins. The DSP shows only the left 720 columns of the 800x480
       stream, so a centred area can be at most ~600 px wide, a top-left one 720 px:
       "80 210 116 topleft" + geom.txt "0 0 720 270 0 0 1280 480" = full screen, 8:3. */
    g_video_topleft = strstr(b, "top") != 0;
    while (*p && k < 3) {
        while (*p && (*p < '0' || *p > '9')) ++p;
        if (!*p) break;
        v[k] = 0;
        while (*p >= '0' && *p <= '9') { if (v[k] < 100000) v[k] = v[k] * 10 + (unsigned)(*p - '0'); ++p; }
        ++k;
    }
    if (k >= 3 && v[2] >= 60 && v[2] <= 400) *dpi = v[2];
    if (k >= 2 && v[0] <= 600 && v[1] <= 320) { *mw = v[0]; *mh = v[1]; return 1; }
    return 0;
}
/* gps.txt: "off" = do not announce LOCATION and do not forward the CIC position
 * (the phone then uses its own GPS). Read at each connection. */
static int g_gps_off;
static int gps_off(void)
{
    char b[16]; const char *p = b;
    if (!read_small(AAP_GPS_TXT, b, sizeof b)) return 0;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    return (p[0] == 'o' || p[0] == 'O') && (p[1] == 'f' || p[1] == 'F');
}
/* driver.txt: "right" for right-hand drive; anything else (or no file) = left. */
static int driver_right(void)
{
    char b[16]; const char *p = b;
    if (!read_small(AAP_DRIVER_TXT, b, sizeof b)) return 0;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    return *p == 'r' || *p == 'R';
}
static int send_sd_response(aa_t *a)
{
    pb_t sd, ch, sub, cfg, item;
    unsigned mw, mh, dpi; int vfile, rhd = driver_right();
    g_gps_off = gps_off();
    memset(&sd, 0, sizeof sd);
    /* channel 2: sensor DRIVING_STATUS(13). NIGHT_DATA(10) is no longer announced: 1.0
       always reported "day", which overrides the phone's automatic day/night. Without the
       sensor the phone follows its own setting (automatic = by sunset). */
    memset(&ch, 0, sizeof ch); memset(&sub, 0, sizeof sub);
    memset(&item, 0, sizeof item); pb_u(&item, 1, 13); pb_msg(&sub, 1, &item);
    /* LOCATION(1): the CIC's own position (dead reckoning with wheel/gyro sensors, so it
       stays good in tunnels, car parks and street canyons) is forwarded from the plugin,
       see input_drain(). The phone uses it for navigation instead of its own GPS. */
    if (!g_gps_off) { memset(&item, 0, sizeof item); pb_u(&item, 1, 1); pb_msg(&sub, 1, &item); }
    pb_u(&ch, 1, CH_SENSOR); pb_msg(&ch, 2, &sub); pb_msg(&sd, 1, &ch);
    /* channel 3: video H.264 800x480, 30 fps (v19). Default: UI area 720x360 in the
       top-left corner (see aap_paths.h). video.txt overrides margins/dpi; then the UI is
       centred by the phone (no ui_config) and geom.txt must match. */
    vfile = video_cfg(&mw, &mh, &dpi);
    memset(&ch, 0, sizeof ch); memset(&sub, 0, sizeof sub); memset(&cfg, 0, sizeof cfg);
    /* v19: field 2 frame_rate 2 = 30 fps (1 = 60 fps, what v13-v18 requested). */
    pb_u(&cfg, 1, AAP_VIDEO_RES); pb_u(&cfg, 2, 2); pb_u(&cfg, 3, mw); pb_u(&cfg, 4, mh); pb_u(&cfg, 5, dpi);
    /* VideoConfiguration field 11 ui_config { 1 margins { 2 bottom, 4 right } }: AA puts
       its UI area in the top-left corner instead of centring it. */
    if (!vfile || g_video_topleft) {
        pb_t ins, ui; memset(&ins, 0, sizeof ins); memset(&ui, 0, sizeof ui);
        pb_u(&ins, 2, vfile ? mh : AAP_UI_MARGIN_BOTTOM); pb_u(&ins, 4, vfile ? mw : AAP_UI_MARGIN_RIGHT);
        pb_msg(&ui, 1, &ins); pb_msg(&cfg, 11, &ui);
    }
    pb_u(&sub, 1, 3 /* VIDEO */); pb_msg(&sub, 4, &cfg); pb_u(&sub, 5, 1);
    pb_u(&ch, 1, CH_VIDEO); pb_msg(&ch, 3, &sub); pb_msg(&sd, 1, &ch);
    /* channel 1: input - rotary/DPAD keycodes, touch 800x480 */
    memset(&ch, 0, sizeof ch); memset(&sub, 0, sizeof sub); memset(&cfg, 0, sizeof cfg);
    {   static const unsigned kc[] = {3, 4, 19, 20, 21, 22, 23, 65536, 84, 85, 87, 88, 126, 127};
        /* FULL11: phone, music and navigation screens of AA (CIC keys TEL, MEDIA, NAV; only with hardkeys.on) */
        static const unsigned hk[] = {5, 65537, 65538};
        unsigned i; for (i = 0; i < sizeof kc / sizeof kc[0]; ++i) pb_u(&sub, 1, kc[i]);
        if (access(AAP_HARDKEYS_ON, 0) == 0) for (i = 0; i < sizeof hk / sizeof hk[0]; ++i) pb_u(&sub, 1, hk[i]); }
    /* v57b: no touchscreen_config -> AA uses rotary (non-touch) UI. */
    pb_u(&ch, 1, CH_INPUT); pb_msg(&ch, 4, &sub); pb_msg(&sd, 1, &ch);
    audio_discovery(&sd);
    pb_str(&sd, 2, "CIC");            /* head_unit_name */
    pb_str(&sd, 3, "BMW CIC");        /* car_model */
    pb_str(&sd, 4, "2010");           /* car_year */
    pb_str(&sd, 5, "0000000001");     /* car_serial */
    /* driver_position (current AA protocol): 0 = left, 1 = right. Phones read the old
     * value 1 ("left_hand_drive = true") as RIGHT and put the rail on the wrong side. */
    pb_u(&sd, 6, rhd ? 1 : 0);
    pb_str(&sd, 7, "CIC lab");        /* headunit_manufacturer */
    pb_str(&sd, 8, "CIC HIGH");       /* headunit_model */
    pb_str(&sd, 9, "1");              /* sw_build */
    pb_str(&sd, 10, "1.0");           /* sw_version */
    pb_u(&sd, 11, 0);
    pb_u(&sd, 12, 0);
    if (send_msg(a, CH_CONTROL, 0, M_SD_RESP, sd.b, sd.n)) {
        a->lg("AA SERVICE_DISCOVERY_RESPONSE send failed");return -1;
    }
    a->lg("AA tx SERVICE_DISCOVERY_RESPONSE %u bytes (input/sensor/video + %s%sspeech/system + mic descriptor; capture unavailable)", (unsigned)sd.n, g_usb_media ? (g_aac ? "AAC-LC media(v56)/" : "PCM media/") : "", "PCM ");
    a->lg("AA video margins %u x %u (UI %u x %u), dpi %u, driver %s, %s", mw, mh, AAP_VIDEO_W - mw, AAP_VIDEO_H - mh, dpi, rhd ? "right" : "left", vfile ? (g_video_topleft ? "video.txt (top-left)" : "video.txt (centred)") : "built-in (top-left)");
    a->lg("V17 BT1 media %s", g_usb_media ? "over USB ch4 -> DSP (default v54)" : "NOT announced (BT Audio mode): phone uses Bluetooth A2DP");
    return 0;
}

static void send_sensor_events(aa_t *a)
{
    pb_t ev, s;
    memset(&ev, 0, sizeof ev); memset(&s, 0, sizeof s);
    pb_u(&s, 1, 0);                    /* driving status UNRESTRICTED (parked) */
    pb_msg(&ev, 13, &s);
    send_msg(a, CH_SENSOR, 0, SENSOR_EVENT, ev.b, ev.n);
    a->lg("AA tx sensor event (driving=parked)");
}

/* full2: video ACKs with backpressure. max_unacked asked from the phone (video setup). */
#define VIDEO_MAX_UNACKED 2
/* Send the ACKs the ledger releases (aa_video.c), in order, with the current session id as
   a full varint. force_all: everything still pending (stream stop / new stream start), so
   no ACK is ever lost. Called on every pass of the session loop (<= 20 ms). */
static int video_ack_drain(aa_t *a, int force_all)
{
    unsigned long age; int k = 0;
    while (k < 64 && av_ack_take(force_all, &age)) {
        pb_t ack; memset(&ack, 0, sizeof ack);
        pb_u(&ack, 1, a->vsession); pb_u(&ack, 2, 1);
        if (send_msg(a, CH_VIDEO, 0, AV_ACK, ack.b, ack.n)) return -1;
        ++k; ++a->vacked;
        if (age && (++a->vforced_logged <= 5 || a->vforced_logged % 100 == 0))
            a->lg("V62 video ACK forced after %lu ms: frame not read by the DSP side in time (%lu forced so far)",
                  age, a->vforced_logged);
        if (a->vacked % 300 == 0) {
            av_ack_stats s; unsigned long d;
            av_ack_get_stats(&s);
            d = a->vacked - a->vack_last; a->vack_last = a->vacked;
            a->lg("V62 video ACK: acked %lu, pending %u (max %u), ring backlog %lu AUs / %lu KB, ACK delay avg %lu max %lu ms, forced %lu, flushed %lu, session %lu",
                  a->vacked, s.pending, s.max_pending, s.ring_unread_aus, s.ring_unread_kb,
                  d ? s.delay_sum_ms / d : 0UL, s.delay_max_ms, s.forced, s.flushed, a->vsession);
            /* FULL11g: what the receive path did for those pictures (all channels) */
            a->lg("RX %lu pictures: direct %lu KB, mbedtls %lu KB, decrypt %lu ms = %lu ns/byte, rx moved %lu KB, pictures handed over %lu copied %lu",
                  d, a->rs.direct / 1024, a->rs.tls / 1024, (unsigned long)(a->rs.us / 1000),
                  a->rs.direct + a->rs.tls ? (unsigned long)(a->rs.us * 1000 / (a->rs.direct + a->rs.tls)) : 0UL,
                  a->rs.moved / 1024, a->rs.given, a->rs.copied);
            memset(&a->rs, 0, sizeof a->rs);
        }
    }
    return 0;
}

static int on_video(aa_t *a, int id, const unsigned char *p, size_t n)
{
    size_t off = (id == AV_MEDIA_TS) ? 8 : 0;   /* u64 timestamp first */
    unsigned char head[48];                       /* the buffer may be gone after av_push_own */
    size_t hn = n > off ? n - off : 0;
    if (hn > sizeof head) hn = sizeof head;
    if (a->vframes < 3 && hn) memcpy(head, p + off, hn);
    int own = a->vb && a->msg == a->vb + AV_BUF_HEAD;
    if (n < off || av_push_own(id, own ? &a->vb : 0, p, n)) {
        a->lg("V13 VIDEO_REJECTED id=%d bytes=%u; no ACK",id,(unsigned)n);
        return -1;
    }
    if (own && !a->vb) ++a->rs.given; else ++a->rs.copied;
    if (a->vfd >= 0 && a->vbytes < 16UL * 1024 * 1024) {
        write(a->vfd, p + off, n - off);
        a->vbytes += n - off;
    }
    /* v26 CAP1: one record per AA message, keeps boundaries + timestamp.
       record = 'V' id(1) ts(8, raw BE, 0 if none) len(4 BE) payload */
    if (a->cfd >= 0 && a->cbytes < 32UL * 1024 * 1024) {
        unsigned char h[14]; size_t len = n - off;
        memset(h, 0, sizeof h);
        h[0] = 'V'; h[1] = (unsigned char)id;
        if (off) memcpy(h + 2, p, 8);
        h[10] = (unsigned char)(len >> 24); h[11] = (unsigned char)(len >> 16);
        h[12] = (unsigned char)(len >> 8);  h[13] = (unsigned char)len;
        if (write(a->cfd, h, sizeof h) == (int)sizeof h && write(a->cfd, p + off, len) == (int)len)
            a->cbytes += sizeof h + len;
        else { close(a->cfd); a->cfd = -1; }
    }
    if (a->vframes < 3) hexline(a, "AA video", head, hn);
    ++a->vframes;
    if (a->vframes % 30 == 1)
        a->lg("AA video frames=%lu bytes=%lu", a->vframes, a->vbytes);
    /* full2: no ACK here. av_push() put the message in the ACK ledger; video_ack_drain()
       acks it once the DSP side has read the frame (backpressure for the phone). */
    if (video_ack_drain(a, 0)) return -1;
    /* v47 LIVE1: reader (cicaalive) attached late -> force a fresh IDR by
       toggling video focus native(2) -> projected(1). */
    if (av_native_want_idr()) {
        pb_t f; memset(&f, 0, sizeof f); pb_u(&f, 1, 2); pb_u(&f, 2, 0);
        send_msg(a, CH_VIDEO, 0, AV_VIDEO_FOCUS_IND, f.b, f.n);
        memset(&f, 0, sizeof f); pb_u(&f, 1, 1); pb_u(&f, 2, 0);
        send_msg(a, CH_VIDEO, 0, AV_VIDEO_FOCUS_IND, f.b, f.n);
        a->lg("V47 IDR request: video focus toggled for late reader");
    }
    return 0;
}

/* dispatch one decrypted message; returns 1 to stop */
/* v49: send queued iDrive input as InputEventIndication (msg 0x8001, ch 1):
 * {1 timestamp_us, 4 KeyEvent{1 Key{1 keycode, 2 down, 3 meta, 4 longpress}},
 *  6 RelativeEvent{1 Rel{1 keycode, 2 delta}}}. Also projection re-request. */
static void input_drain(aa_t *a)
{
    MIC_PICK(mic_poll)(a);                     /* car microphone -> channel 7 while the phone listens */
    for (;;) {
        int kind, code, val, speed, course, alt, fl = 0; pb_t ev, outer, item; unsigned long long ts;
        pthread_mutex_lock(&g_inmu);
        if (g_inr == g_inw) { pthread_mutex_unlock(&g_inmu); break; }
        { unsigned i = g_inr++ % 32; kind = g_inq[i].kind; code = g_inq[i].code; val = g_inq[i].val;
          speed = g_inq[i].speed; course = g_inq[i].course; alt = g_inq[i].alt;
          if (kind == CICAA_IN_LOCATION_EX) { kind = CICAA_IN_LOCATION; fl = g_inq[i].fl; } }
        pthread_mutex_unlock(&g_inmu);
        if (kind == CICAA_IN_BYEBYE) {
            /* Disconnect button: ByeByeRequest{1 reason = 1 USER_SELECTION} on the control
               channel. The phone closes AA cleanly and answers SHUTDOWN_RESPONSE (0x10),
               which ends the session (dispatch). Before, AA kept running on the phone
               after the CIC side stopped. */
            memset(&ev, 0, sizeof ev); pb_u(&ev, 1, 1);
            send_msg(a, CH_CONTROL, 0, M_SHUTDOWN_REQ, ev.b, ev.n);
            a->lg("V58 disconnect: SHUTDOWN_REQUEST sent");
            continue;
        }
        if (kind == CICAA_IN_LOCATION) {
            /* V61: CIC position from the plugin (RHMI data model vehicle.location, text
               "lat,lon" in CIC units: 2^32 = 360 degrees) -> SensorEvent{1 LocationData{
               1 timestamp, 2 latitude_e7, 3 longitude_e7, 4 accuracy_e3}} on the sensor
               channel. e7 = raw * 360e7 / 2^32 = (raw * 1.8e9) >> 31. Accuracy is reported
               as 10 m. Only sent once video runs (the session is fully up). The plugin
               delivers about one position per second. Car test: AA navigation followed the
               car smoothly, also in tunnels and an underground car park. */
            static unsigned gps_sent;
            int lat_e7 = (int)(((long long)code * 1800000000LL) >> 31);
            int lon_e7 = (int)(((long long)val * 1800000000LL) >> 31);
            if (!a->vframes || g_gps_off) continue;
            memset(&ev, 0, sizeof ev); memset(&item, 0, sizeof item);
            ts = mono_us();
            pb_u(&item, 1, (unsigned long)(ts & 0xffffffffUL));
            pb_s32(&item, 2, lat_e7); pb_s32(&item, 3, lon_e7); pb_u(&item, 4, 10000);
            /* FULL10: 5 altitude_e2 (0.01 m), 6 speed_e3 (mm/s), 7 bearing_e6 (degrees * 10^6). */
            if (fl & CICAA_LOC_ALT) pb_s32(&item, 5, alt * 100);
            if (fl & CICAA_LOC_SPEED) pb_s32(&item, 6, speed * 10);
            if (fl & CICAA_LOC_COURSE) pb_s32(&item, 7, course * 10000);
            pb_msg(&ev, 1, &item);
            send_msg(a, CH_SENSOR, 0, SENSOR_EVENT, ev.b, ev.n);
            if (++gps_sent == 1 || !(gps_sent & 63))
                a->lg("V61 GPS -> phone #%u lat_e7=%d lon_e7=%d speed=%d course=%d alt=%d flags=%d", gps_sent, lat_e7, lon_e7, fl ? speed : 0, fl ? course : 0, fl ? alt : 0, fl);
            continue;
        }
        memset(&ev, 0, sizeof ev); memset(&outer, 0, sizeof outer); memset(&item, 0, sizeof item);
        ts = mono_us();
        pb_var(&ev, (1UL << 3)); pb_var(&ev, (unsigned long)(ts & 0xffffffffUL));   /* 32-bit us, wraps after 71 min */
        pb_u(&item, 1, (unsigned long)code);
        if (kind == CICAA_IN_KEY) { pb_u(&item, 2, val ? 1 : 0); pb_u(&item, 3, 0); pb_u(&item, 4, 0); pb_msg(&outer, 1, &item); pb_msg(&ev, 4, &outer); }
        else { pb_s32(&item, 2, val); pb_msg(&outer, 1, &item); pb_msg(&ev, 6, &outer); }
        send_msg(a, CH_INPUT, 0, 0x8001, ev.b, ev.n);
        a->lg("V49 input kind=%d code=%d val=%d", kind, code, val);
    }
    {   /* IDR request of a (re)attached cicaalive: answered here, every <= 100 ms. 1.0 only
           checked it in on_video(), i.e. when the phone sent a frame - which it does not do
           while the screen is static, so the picture stayed black after a display restart. */
        int idr = av_native_want_idr();
        if (idr || g_proj_req) {
            pb_t f; g_proj_req = 0; g_proj = 1;
            if (idr) {                     /* NATIVE -> PROJECTED forces a fresh IDR */
                memset(&f, 0, sizeof f); pb_u(&f, 1, 2); pb_u(&f, 2, 0);
                send_msg(a, CH_VIDEO, 0, AV_VIDEO_FOCUS_IND, f.b, f.n);
            }
            memset(&f, 0, sizeof f); pb_u(&f, 1, 1); pb_u(&f, 2, 0);
            send_msg(a, CH_VIDEO, 0, AV_VIDEO_FOCUS_IND, f.b, f.n);
            a->lg("V49 focus PROJECTED (plugin / IDR request)");
        }
    }
}
static int dispatch(aa_t *a, int *stage, char *summary, size_t sn)
{
    int ch = a->msg_ch, id;
    const unsigned char *b;
    size_t n;
    pb_t r;
    if (a->msgn < 2) return 0;
    id = (a->msg[0] << 8) | a->msg[1];
    b = a->msg + 2; n = a->msgn - 2;
    memset(&r, 0, sizeof r);
    if (aa_audio[0].active && ch == CH_VIDEO && (id == AV_MEDIA || id == AV_MEDIA_TS)) music.video += n;
    if (!((ch == CH_VIDEO || (ch >= 4 && ch <= 6)) &&
          (id == AV_MEDIA || id == AV_MEDIA_TS)))
        a->lg("AA rx ch=%d flags=0x%02x msg=0x%04x %s len=%u", ch, a->msg_flags, id,
              ch == CH_CONTROL || (a->msg_flags & F_CONTROL) ? ctlname(id) : "service", (unsigned)n);
    if ((a->msg_flags & F_CONTROL) && id == M_CH_OPEN_REQ) {     /* channel open on service channel */
        if (ch >= 4 && ch <= 6 && audio_open(a,ch)) {
            pb_u(&r,1,1);send_msg(a,ch,1,M_CH_OPEN_RESP,r.b,r.n);return 1;
        }
        pb_u(&r, 1, 0);                                         /* STATUS OK */
        send_msg(a, ch, 1, M_CH_OPEN_RESP, r.b, r.n);
        a->lg("AA channel %d opened", ch);
        if (ch == CH_SENSOR) send_sensor_events(a);
        return 0;
    }
    if (ch == CH_CONTROL) {
        switch (id) {
        case M_SD_REQ:
            hexline(a, "AA SD request", b, n);
            if (send_sd_response(a)) return 1;
            if (*stage < 4) *stage = 4;
            snprintf(summary, sn, "SD answered; waiting for channels");
            return 0;
        case M_PING_REQ:
            pb_u(&r, 1, 0);   /* timestamp */
            send_msg(a, CH_CONTROL, 0, M_PING_RESP, r.b, r.n);
            return 0;
        case M_AUDIO_FOCUS_REQ: {
            unsigned long focus;int present;unsigned state;
            if(audio_uint(b,n,1,&focus,&present) || !present || focus<1 || focus>4) return 1;
            /* RELEASE=4 -> LOSS=3, GAIN_TRANSIENT=2, GAIN_NAVI=3 -> guidance=7. */
            state=focus==4?3:focus==3?7:(unsigned)focus;
            pb_u(&r,1,state);
            a->lg("AA audio focus request=%lu state=%u (usb_media=%d speech_want=%d)",focus,state,g_usb_media,cicaa_speech_want());
            hexline(a, "AA audio focus body", b, n);
            return send_msg(a,CH_CONTROL,0,M_AUDIO_FOCUS_RESP,r.b,r.n)!=0;
        }
        case M_NAV_FOCUS_REQ:
            pb_u(&r, 1, 2);   /* PROJECTED */
            send_msg(a, CH_CONTROL, 0, M_NAV_FOCUS_RESP, r.b, r.n);
            return 0;
        case M_SHUTDOWN_REQ:
            send_msg(a, CH_CONTROL, 0, M_SHUTDOWN_RESP, 0, 0);
            a->lg("AA phone requested shutdown");
            return 1;
        case M_SHUTDOWN_RESP:                 /* answer to our Disconnect (V58) */
            a->lg("V58 phone confirmed shutdown");
            return 1;
        default:
            hexline(a, "AA ctrl body", b, n);
            return 0;
        }
    }
    if (ch >= 4 && ch <= 6) return audio_dispatch(a,ch,id,b,n);
    if (ch == 7) return MIC_PICK(microphone_dispatch)(a,id,b,n);
    if (ch == CH_SENSOR && id == SENSOR_START_REQ) {
        pb_u(&r, 1, 0);
        send_msg(a, CH_SENSOR, 0, SENSOR_START_RESP, r.b, r.n);
        send_sensor_events(a);
        return 0;
    }
    if (ch == CH_INPUT && id == INPUT_BINDING_REQ) {
        pb_u(&r, 1, 0);
        send_msg(a, CH_INPUT, 0, INPUT_BINDING_RESP, r.b, r.n);
        if (*stage < 5) *stage = 5;
        return 0;
    }
    if (ch == CH_VIDEO) {
        if (id == AV_SETUP_REQ) {
            hexline(a, "AA video setup", b, n);
            pb_u(&r, 1, 2);   /* MEDIA_STATUS READY [I] */
            pb_u(&r, 2, VIDEO_MAX_UNACKED);   /* max_unacked (full2: 2, was 1) */
            pb_u(&r, 3, 0);   /* configs: index 0 */
            send_msg(a, CH_VIDEO, 0, AV_SETUP_RESP, r.b, r.n);
            memset(&r, 0, sizeof r);
            pb_u(&r, 1, 1);   /* VIDEO_FOCUS_MODE FOCUSED */
            pb_u(&r, 2, 0);   /* unrequested=false */
            send_msg(a, CH_VIDEO, 0, AV_VIDEO_FOCUS_IND, r.b, r.n);
            a->lg("AA video setup answered + focus given");
            return 0;
        }
        if (id == AV_START) {
            unsigned long sid = 0; int has = 0;
            hexline(a, "AA video start", b, n);
            /* full2: ACKs still pending belong to the old session id */
            if (video_ack_drain(a, 1)) return 1;
            /* field 1 = session id, a protobuf varint: 128 and up take two bytes
               ("08 80 01"); 1.1.2-cpl4 read b[1] & 0x7f = 0 there, the phone then got ACKs
               for session 0, slowed to ~3 fps and stopped reading USB. */
            if (audio_uint(b, n, 1, &sid, &has) || !has)
                a->lg("V62 video start without a readable session id: keeping %lu", a->vsession);
            else a->vsession = sid;
            if (av_open(a->lg, AAP_VIDEO_W, AAP_VIDEO_H)) { snprintf(summary,sn,"V13 adapter not available"); return 1; }
            if (*stage < 6) *stage = 6;
            snprintf(summary, sn, "VIDEO START session %lu", a->vsession);
            return 0;
        }
        if (id == AV_STOP) {
            av_close();
            a->lg("AA video stop + V13 adapter closed");
            return video_ack_drain(a, 1) != 0;   /* full2: ACK whatever is still pending */
        }
        if (id == AV_VIDEO_FOCUS_REQ) {
            /* v49: VideoFocusRequest {1 disp, 2 mode, 3 reason}; mode 2 = NATIVE =
             * user pressed the AA "exit to car" button. */
            unsigned long mode = 0; int has = 0;
            hexline(a, "AA video focus request", b, n);
            if (audio_uint(b, n, 2, &mode, &has) || !has) mode = 1;
            g_proj = (mode == 2) ? 0 : 1;
            pb_u(&r, 1, g_proj ? 1 : 2); pb_u(&r, 2, 0);
            send_msg(a, CH_VIDEO, 0, AV_VIDEO_FOCUS_IND, r.b, r.n);
            a->lg("V49 video focus -> %s", g_proj ? "PROJECTED" : "NATIVE (exit to car)");
            return 0;
        }
        if (id == AV_MEDIA || id == AV_MEDIA_TS) {
            if (on_video(a, id, b, n)) { snprintf(summary,sn,"V13 video adapter error (see log)"); return 1; }
            if (*stage < 7) *stage = 7;
            snprintf(summary, sn, "VIDEO H.264 received: %lu frames, %lu bytes", a->vframes, a->vbytes);
            return 0;
        }
    }
    hexline(a, "AA unhandled body", b, n);
    return 0;
}

int aa_session(aa_transport_t *t, const aa_pki_t *pki, aa_log_fn lg, aa_status_fn st,
               char *summary, size_t sn)
{
    aa_t *a = &g_aa;
    mbedtls_entropy_context ent;
    mbedtls_ctr_drbg_context rng;
    mbedtls_x509_crt crt;
    mbedtls_pk_context key;
    mbedtls_ssl_config cfg;
    mbedtls_ssl_context ssl;
    unsigned char body[8];
    int stage = 0, rc, i, idle = 0;
    char e[100];

    memset(a, 0, sizeof *a);
    audio_reset();
    av_ack_reset();
    a->t = t; a->lg = lg; a->vfd = -1; a->cfd = -1;
    mbedtls_entropy_init(&ent); mbedtls_ctr_drbg_init(&rng);
    mbedtls_x509_crt_init(&crt); mbedtls_pk_init(&key);
    mbedtls_ssl_config_init(&cfg); mbedtls_ssl_init(&ssl);
    snprintf(summary, sn, "no response from phone");

    /* 1. version */
    st("AA: VERSION_REQUEST");
    body[0] = 0; body[1] = 1; body[2] = 0; body[3] = 1;
    if (send_msg(a, CH_CONTROL, 0, M_VER_REQ, body, 4)) { lg("AA send version failed"); goto out; }
    rc = read_msg(a, 5000);
    if (rc != 1) { lg("AA no VERSION_RESPONSE rc=%d", rc); goto out; }
    hexline(a, "AA rx", a->msg, a->msgn);
    if (a->msgn >= 8 && ((a->msg[0] << 8) | a->msg[1]) == M_VER_RESP) {
        int maj = (a->msg[2] << 8) | a->msg[3], min = (a->msg[4] << 8) | a->msg[5];
        int stt = (a->msg[6] << 8) | a->msg[7];
        lg("AA VERSION_RESPONSE %d.%d status=%d (%s)", maj, min, stt, stt == 0 ? "MATCH" : "MISMATCH");
        snprintf(summary, sn, "version %d.%d %s", maj, min, stt == 0 ? "OK" : "MISMATCH");
        if (stt != 0) goto out;
        stage = 1;
    } else { lg("AA unexpected message instead of version"); goto out; }

    /* 2. TLS (head unit = client) */
    st("AA: TLS handshake");
    rc = cicaa_gcm_select(access(AAP_FASTCRYPTO_OFF, 0) != 0);
    lg("AA CRYPTO %s", rc > 0 ? "FAST (AES-GCM -O3, 8-bit table; check passed)" :
       rc ? "OLD: the fast one FAILED its check" : "OLD (fastcrypto.off)");
    lg("AA GCM receive kernel: %s", cicaa_gcm_kernel(access(AAP_SH4CRYPTO_OFF, 0) != 0));
    a->zc = access(AAP_ZEROCOPY_OFF, 0) != 0;
    lg("AA RX %s", a->zc ? "direct (records straight into the message, pictures handed over)" : "as FULL11f (zerocopy.off)");
    mbedtls_entropy_add_source(&ent, cicaa_entropy, 0, 32, MBEDTLS_ENTROPY_SOURCE_STRONG);
    if ((rc = mbedtls_ctr_drbg_seed(&rng, mbedtls_entropy_func, &ent, (const unsigned char *)"cicaa", 5))) { lg("AA drbg -0x%04x", -rc); goto out; }
    if ((rc = mbedtls_x509_crt_parse(&crt, pki->crt, pki->crt_len))) { mbedtls_strerror(rc, e, sizeof e); lg("AA HU cert parse -0x%04x %s", -rc, e); goto out; }
    if ((rc = mbedtls_pk_parse_key(&key, pki->key, pki->key_len, 0, 0, mbedtls_ctr_drbg_random, &rng))) { mbedtls_strerror(rc, e, sizeof e); lg("AA HU key parse -0x%04x %s", -rc, e); goto out; }
    {   char subj[160]; mbedtls_x509_dn_gets(subj, sizeof subj, &crt.subject);
        lg("AA HU cert (%s): %s", pki->origin, subj); }
    mbedtls_ssl_config_defaults(&cfg, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    mbedtls_ssl_conf_min_tls_version(&cfg, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&cfg, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_authmode(&cfg, MBEDTLS_SSL_VERIFY_OPTIONAL);
    mbedtls_ssl_conf_verify(&cfg, verify_any, a);
    mbedtls_ssl_conf_rng(&cfg, mbedtls_ctr_drbg_random, &rng);
    {   static const int suites[] = {MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
                                     MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
                                     MBEDTLS_TLS_RSA_WITH_AES_128_GCM_SHA256,
                                     MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA, 0};
        mbedtls_ssl_conf_ciphersuites(&cfg, suites); }
    if ((rc = mbedtls_ssl_conf_own_cert(&cfg, &crt, &key))) { lg("AA own cert -0x%04x", -rc); goto out; }
    if ((rc = mbedtls_ssl_setup(&ssl, &cfg))) { lg("AA ssl setup -0x%04x", -rc); goto out; }
    mbedtls_ssl_set_bio(&ssl, a, bio_send, bio_recv, 0);
    for (i = 0; i < 60; ++i) {
        rc = mbedtls_ssl_handshake(&ssl);
        if (a->tout_n) {
            lg("AA tx SSL_HANDSHAKE %u bytes", (unsigned)a->tout_n);
            if (send_msg(a, CH_CONTROL, 0, M_SSL, a->tout, a->tout_n)) { lg("AA send ssl failed"); goto out; }
            a->tout_n = 0;
        }
        if (rc == 0) break;
        if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
            mbedtls_strerror(rc, e, sizeof e);
            lg("AA TLS FAIL -0x%04x %s (phone alert = HU certificate rejected?)", -rc, e);
            snprintf(summary, sn, "version OK, TLS failed -0x%04x", -rc);
            goto out;
        }
        if (rc == MBEDTLS_ERR_SSL_WANT_READ) {
            int r = read_msg(a, 8000);
            if (r != 1) { lg("AA TLS waiting phone rc=%d", r); snprintf(summary, sn, "version OK, TLS no response"); goto out; }
            if (a->msgn >= 2 && ((a->msg[0] << 8) | a->msg[1]) == M_SSL) {
                lg("AA rx SSL_HANDSHAKE %u bytes", (unsigned)(a->msgn - 2));
                tin_push(a, a->msg + 2, a->msgn - 2);
            } else hexline(a, "AA rx (no SSL) ", a->msg, a->msgn);
        }
    }
    if (rc != 0) { lg("AA TLS did not finish"); goto out; }
    lg("AA TLS_OK %s %s verify=0x%x", mbedtls_ssl_get_version(&ssl), mbedtls_ssl_get_ciphersuite(&ssl),
       (unsigned)mbedtls_ssl_get_verify_result(&ssl));
    stage = 2;
    snprintf(summary, sn, "TLS OK %s", mbedtls_ssl_get_ciphersuite(&ssl));

    /* 3. AUTH_COMPLETE in clear; afterwards everything is encrypted */
    body[0] = 0x08; body[1] = 0x00;
    if (send_msg(a, CH_CONTROL, 0, M_AUTH, body, 2)) goto out;
    lg("AA tx AUTH_COMPLETE");
    stage = 3;
    a->ssl = &ssl;
    a->enc = 1;
#ifdef CICAA_HOST_TEST
    a->vfd = open("aa_video.h264", O_WRONLY | O_CREAT | O_TRUNC | 0x8000, 0644);
#else
    a->vfd = -1;   /* v49: no 16 MB HDD dump during live use */
#endif
#ifdef CICAA_HOST_TEST
    a->cfd = open("aa_video.cap", O_WRONLY | O_CREAT | O_TRUNC | 0x8000, 0644);
#else
    a->cfd = -1;
#endif
    if (a->cfd >= 0 && write(a->cfd, "CICCAP01", 8) == 8) a->cbytes = 8;
    else if (a->cfd >= 0) { close(a->cfd); a->cfd = -1; }
    st("AA: session active");

    /* 4.. main loop: up to 10 min or 60 s of silence. read_msg() waits at most 20 ms, so
       iDrive input queued while the phone sends nothing (static screen) leaves after
       <= 20 ms instead of <= 100 ms; 3000 empty passes are still 60 s. */
    g_proj = 1; g_proj_req = 0;
    for (i = 0; idle < 3000; ++i) {
        int r;
        if (av_failed()) { snprintf(summary,sn,"V13 video backend failure (see log)"); break; }
        input_drain(a);
        if (video_ack_drain(a, 0)) { lg("AA video ACK send failed"); break; }
        r = read_msg(a, 20);
        if (r == 0) { ++idle; continue; }
        if (r < 0) {
            lg("AA session read rc=%d", r);
            g_aa_lost = 1;
            /* A broken record (-4) only ends our read side; our keys to write are still good. Without a goodbye the phone
               keeps this session open and ignores the next TLS handshake until it is plugged in again (upstream V61). */
            if (r == -4) {
                pb_t ev; memset(&ev, 0, sizeof ev); pb_u(&ev, 1, 1);
                lg(send_msg(a, CH_CONTROL, 0, M_SHUTDOWN_REQ, ev.b, ev.n) ? "V61 session lost: SHUTDOWN_REQUEST failed"
                                                                         : "V61 session lost: SHUTDOWN_REQUEST sent");
                usleep(300000);
            }
            break;
        }
        idle = 0;
        if (dispatch(a, &stage, summary, sn)) break;
        if (stage >= 7 && a->vframes % 60 == 0) {
            char m[96];
            snprintf(m, sizeof m, "AA: video %lu frames %lu KB", a->vframes, a->vbytes / 1024);
            st(m);
        }
    }
out:
    if (a->interleaved || a->orphans) lg("AA rx interleaved=%u orphans=%u", a->interleaved, a->orphans);
    for (i = 0; i < 256; ++i) if (i != CH_VIDEO) { free(a->frag[i].data); a->frag[i].data = 0; }
    if (aa_audio[0].active) music_report(a, mono_us());
    mic_session_end();
#ifndef CICAA_HOST_TEST
    nv_mic_session_end();
#endif
    audio_close();
    av_close();
    av_native_release();
    if (a->vb) { av_buf_put(a->vb); a->vb = 0; }
    av_buf_trim();
    if (a->vfd >= 0) close(a->vfd);
    if (a->cfd >= 0) close(a->cfd);
    lg("AA stage=%d summary=%s video_frames=%lu video_bytes=%lu cap_bytes=%lu", stage, summary, a->vframes, a->vbytes, a->cbytes);
    a->ssl = 0; a->enc = 0;
    mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&cfg);
    mbedtls_pk_free(&key); mbedtls_x509_crt_free(&crt);
    mbedtls_ctr_drbg_free(&rng); mbedtls_entropy_free(&ent);
    return stage;
}
