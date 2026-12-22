/* FULL11: microphone and AA voice while "AA Audio" plays through the music DSP: voice on the navigation prompt output
 * (FABNavi, connection 0x58), microphone over connection 0x2E. This is aa_mic.h of beterFlowControl a1a0c91 (josemalm32)
 * with nv_ before every name of its own, so that our aa_mic.h (BT Audio: FABSDS with 0x31) stays exactly as it was. */
#include <pthread.h>
#include <unistd.h>
#include <errno.h>
#include <sys/select.h>
#include <sys/asoundlib.h>
static unsigned long long mono_us(void);

/* io-audio without blocking, as the CarPlay port's voice_qnx.c (bmw-cic-mmi 91ef794): both devices in
 * non-blocking mode behind select() with timeouts, so a device that stops (its connection taken away, scp
 * holding the clock) never keeps a thread from seeing its stop flag. Before: a blocked read/write/drain
 * kept g_*_alive at 1 and the microphone or the voice never started again in that HmiMain run. */
static int nv_pcm_status(snd_pcm_t *h, int ch)
{
    snd_pcm_channel_status_t st;
    memset(&st, 0, sizeof st); st.channel = ch;
    return snd_pcm_plugin_status(h, &st) < 0 ? -1 : st.status;
}
/* 1 ready (readable capture / writable playback), 0 timeout */
static int nv_pcm_wait(int fd, int capture, int ms)
{
    fd_set set; struct timeval tv;
    if (fd < 0) { usleep((ms < 10 ? ms : 10) * 1000); return 1; }
    FD_ZERO(&set); FD_SET(fd, &set);
    tv.tv_sec = ms / 1000; tv.tv_usec = (ms % 1000) * 1000;
    return select(fd + 1, capture ? &set : NULL, capture ? NULL : &set, NULL, &tv) > 0;
}
/* all n bytes, or -1 when the device takes nothing for 1 s or fails */
static int nv_pcm_write_all(snd_pcm_t *h, int fd, const unsigned char *p, int n, int *xruns, int *ready)
{
    int waited = 0, prepared = 0;
    while (n > 0) {
        int w, st;
        errno = 0;
        w = snd_pcm_plugin_write(h, p, n);
        if (w > 0) { p += w; n -= w; continue; }
        st = nv_pcm_status(h, SND_PCM_CHANNEL_PLAYBACK);
        if (st == SND_PCM_STATUS_UNDERRUN || st == SND_PCM_STATUS_READY) {   /* ran dry or stopped: start again */
            if (st == SND_PCM_STATUS_UNDERRUN) (*xruns)++; else (*ready)++;
            if (prepared++ > 2 || snd_pcm_plugin_prepare(h, SND_PCM_CHANNEL_PLAYBACK) < 0) return -1;
            continue;
        }
        if (w == 0 || errno == EAGAIN || w == -EAGAIN) {
            if (waited >= 1000) return -1;
            nv_pcm_wait(fd, 0, 100); waited += 100;
            continue;
        }
        return -1;
    }
    return 0;
}
/* play out what is queued (at most 1 s), then close; never waits longer */
static void nv_pcm_drain_close(snd_pcm_t *h)
{
    int i;
    for (i = 0; i < 50; i++) {
        snd_pcm_channel_status_t st;
        memset(&st, 0, sizeof st); st.channel = SND_PCM_CHANNEL_PLAYBACK;
        if (snd_pcm_plugin_status(h, &st) < 0 || st.status != SND_PCM_STATUS_RUNNING || st.count <= 0) break;
        usleep(20000);
    }
    if (i < 50) { snd_pcm_nonblock_mode(h, 0); snd_pcm_plugin_playback_drain(h); }   /* nothing left to wait for */
    else snd_pcm_plugin_flush(h, SND_PCM_CHANNEL_PLAYBACK);
    snd_pcm_close(h);
}

#define MIC_CHUNK   1024u          /* bytes per AA packet: 512 samples = 32 ms at 16 kHz */
#define MIC_RING    (64u * 1024u)  /* 2 s of 16 kHz mono */
#define MIC_KEEP    4800u          /* after an ack stall keep the newest 150 ms (16 kHz mono) */
#define MIC_VOICES  4
#define MIC_VOICE   1              /* FACBMIC voice that carries the microphone: 0-based 1 = the
                                      "2" of BMW's Inp_1 = PAL,FACBMIC,2 (1-based). Car log E9x C1A:
                                      speech peaks 32499 on voice 1, voice 2 stays 0/1. */
static int nv_g_mic_voice = MIC_VOICE; /* mic_voice.txt "0".."3" overrides it */
#define nv_VOICE_DEV   0              /* FABNavi: AA voice plays on the navigation prompt output with
                                      connection 0x58 (eSRC_NAV_AUTO), microphone via 0x2E (MIC -> SDS).
                                      Works without BMW voice control (issues 44/31); car OK.
                                      FABSDS + 0x31 only reaches the speakers with SVS. */
#define VOICE_PREFILL 11200u       /* 0.35 s of 16 kHz mono */

static pthread_mutex_t nv_g_mic_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile int nv_g_mic_hold, nv_g_mic_cap_run, nv_g_mic_cap_alive, nv_g_mic_on, nv_g_mic_unacked, nv_g_mic_maxun = 2;
static volatile int nv_g_speech_want, nv_g_play_run, nv_g_play_alive, nv_g_play_prefill;
static volatile unsigned nv_g_play_rpos, nv_g_last_play_ms, nv_g_mic_hold_until, nv_g_play_prefill_ms;
static unsigned char nv_g_mic_ring[MIC_RING];
static volatile unsigned nv_g_mic_w, nv_g_mic_r;
static unsigned long nv_g_mic_sent, nv_g_mic_acks;
static aa_log_fn nv_g_mic_lg;

static unsigned nv_mic_ms(void) { return (unsigned)(mono_us() / 1000ULL); }

/* FABNavi route (issue 44/31): the navigation connection (eSRC_NAV_AUTO, 0x58) carries the
 * voice, the microphone connection (0x2E MIC -> SDS, or 0x31) carries none. While the plugin
 * switches to the voice connection (1-2 s) the PCM stays in the ring and plays afterwards. */
#define VOICE_ROUTE_MS 900u
static volatile unsigned nv_g_voice_route_ms;
/* As the CarPlay port: FABNavi is opened and written only while the plugin reports connection
 * 0x58 granted (cicaa_voice_connection). Writing FABNavi before the CIC built 0x58 is the
 * suspect of a CIC reset at a navigation prompt (2026-12-16, 25 fps load). The PCM waits in
 * the ring meanwhile. nv_g_voice_gate stays 0 with an older plugin that never calls it. */
static volatile int nv_g_voice_gate, nv_g_voice_conn;
static volatile unsigned nv_g_voice_conn_ms;
static int nv_voice_may_write(void) { return !nv_g_voice_gate || nv_g_voice_conn; }

/* ---------- voice output: aring channel 1 (AA channel 5) -> FABSDS ---------- */
static void *nv_voice_thread(void *arg)
{
    snd_pcm_t *pcm = 0; snd_pcm_channel_params_t pp; snd_pcm_channel_setup_t su;
    static unsigned char buf[4096]; unsigned rpos = nv_g_play_rpos, played = 0; int frag, errs = 0, xruns = 0, ready = 0, fd;
    unsigned max_pause = 0, last_write = 0;
    (void)arg;
    if (nv_g_voice_gate && !nv_g_voice_conn && nv_g_mic_lg) nv_g_mic_lg("voice: waiting for connection 0x58 before FABNavi");
    while (nv_g_play_run && !nv_voice_may_write()) {                          /* FABNavi untouched until 0x58 */
        if (g_aring && nv_g_speech_want == 1) nv_g_play_rpos = g_aring->wpos[1];   /* drop the listening beep */
        usleep(10000);
    }
    rpos = nv_g_play_rpos;
    if (!nv_g_play_run) { nv_g_play_alive = 0; return 0; }
    if (!g_aring || snd_pcm_open(&pcm, 0, nv_VOICE_DEV, SND_PCM_OPEN_PLAYBACK) < 0) {
        if (nv_g_mic_lg) nv_g_mic_lg("voice: playback device %d not available", nv_VOICE_DEV);
        nv_g_play_alive = 0; return 0;
    }
    snd_pcm_plugin_set_disable(pcm, PLUGIN_DISABLE_MMAP);
    memset(&pp, 0, sizeof pp);
    pp.channel = SND_PCM_CHANNEL_PLAYBACK; pp.mode = SND_PCM_MODE_BLOCK;
    pp.format.interleave = 1; pp.format.format = SND_PCM_SFMT_S16_LE;
    pp.format.rate = 16000; pp.format.voices = 1;
    pp.start_mode = SND_PCM_START_DATA; pp.stop_mode = SND_PCM_STOP_STOP;
    pp.buf.block.frag_size = 1024; pp.buf.block.frags_min = 1; pp.buf.block.frags_max = 12;  /* ~0.38 s */
    if (snd_pcm_plugin_params(pcm, &pp) < 0 || snd_pcm_plugin_prepare(pcm, SND_PCM_CHANNEL_PLAYBACK) < 0) {
        if (nv_g_mic_lg) nv_g_mic_lg("voice: playback params refused");
        snd_pcm_close(pcm); nv_g_play_alive = 0; return 0;
    }
    memset(&su, 0, sizeof su); su.channel = SND_PCM_CHANNEL_PLAYBACK;
    snd_pcm_plugin_setup(pcm, &su);
    frag = su.buf.block.frag_size;
    if (frag <= 0 || frag > (int)sizeof buf) frag = 1024;
    frag &= ~1;
    snd_pcm_nonblock_mode(pcm, 1);
    fd = snd_pcm_file_descriptor(pcm, SND_PCM_CHANNEL_PLAYBACK);
    nv_g_play_prefill = 1; nv_g_play_prefill_ms = nv_mic_ms();
    if (nv_g_mic_lg) nv_g_mic_lg("voice: AA speech -> playback device %d FABNavi (frag %d)", nv_VOICE_DEV, frag);
    while (nv_g_play_run || g_aring->wpos[1] - rpos >= (unsigned)frag) {
        unsigned w = g_aring->wpos[1], i;
        const unsigned char *d = aring_data((aring_hdr *)g_aring, 1);
        if (w - rpos > ARING_CH) rpos = w - ARING_CH / 2;               /* fell behind */
        if (nv_g_speech_want != 2) {                                       /* mic connection up: FABNavi inaudible */
            if (nv_g_speech_want == 1) { rpos = w; nv_g_play_rpos = rpos; }   /* drop the listening beep */
            usleep(10000); continue;
        }
        if (!nv_voice_may_write()) {                                       /* 0x58 not granted (yet / any more) */
            nv_g_play_prefill_ms = nv_mic_ms(); usleep(10000); continue;
        }
        if (nv_mic_ms() - nv_g_voice_route_ms < VOICE_ROUTE_MS && !(nv_g_voice_gate && nv_mic_ms() - nv_g_voice_conn_ms >= 100u)) {   /* settling */
            nv_g_play_prefill_ms = nv_mic_ms(); usleep(10000); continue;
        }
        if (nv_g_play_prefill && w - rpos < VOICE_PREFILL && g_aring->active[1] && nv_mic_ms() - nv_g_play_prefill_ms < 600) {
            usleep(10000); continue;
        }
        nv_g_play_prefill = 0;
        if (w - rpos < (unsigned)frag) {
            if (w != rpos && !g_aring->active[1]) {                      /* last partial block + silence */
                unsigned k = w - rpos;
                for (i = 0; i < (unsigned)frag; i++) buf[i] = i < k ? d[(rpos + i) & (ARING_CH - 1)] : 0;
                rpos = w; nv_g_play_rpos = rpos;
                if (nv_pcm_write_all(pcm, fd, buf, frag, &xruns, &ready)) errs++;
                nv_g_last_play_ms = nv_mic_ms(); played += k;
            }
            if (w == rpos && nv_mic_ms() - nv_g_last_play_ms > 700) { nv_g_play_prefill = 1; nv_g_play_prefill_ms = nv_mic_ms(); }
            usleep(10000); continue;
        }
        for (i = 0; i < (unsigned)frag; i++) buf[i] = d[(rpos + i) & (ARING_CH - 1)];
        rpos += frag; nv_g_play_rpos = rpos;
        if (nv_pcm_write_all(pcm, fd, buf, frag, &xruns, &ready)) {               /* 1 s without taking data */
            errs++;
            if (errs <= 3 || errs % 50 == 0)
                if (nv_g_mic_lg) nv_g_mic_lg("voice: device takes no data for 1 s (status %d, error %d)",
                                       nv_pcm_status(pcm, SND_PCM_CHANNEL_PLAYBACK), errs);
            snd_pcm_plugin_flush(pcm, SND_PCM_CHANNEL_PLAYBACK); snd_pcm_plugin_prepare(pcm, SND_PCM_CHANNEL_PLAYBACK);
        }
        nv_g_last_play_ms = nv_mic_ms(); played += frag;
        if (last_write && nv_g_last_play_ms - last_write > max_pause) max_pause = nv_g_last_play_ms - last_write;
        last_write = nv_g_last_play_ms;
    }
    nv_pcm_drain_close(pcm);
    if (nv_g_mic_lg) nv_g_mic_lg("voice: stopped, %u bytes played, %d write errors, %d underruns, ready=%d write_gap_ms=%u", played, errs, xruns, ready, max_pause);
    nv_g_play_alive = 0;
    return 0;
}
static void nv_voice_start(void)
{
    pthread_t t; int i;
    if (nv_g_play_run || !g_aring) return;
    for (i = 0; i < 50 && nv_g_play_alive; i++) usleep(10000);
    if (nv_g_play_alive) return;
    nv_g_play_run = 1; nv_g_play_alive = 1;
    if (pthread_create(&t, 0, nv_voice_thread, 0)) { nv_g_play_run = 0; nv_g_play_alive = 0; return; }
    pthread_detach(t);
}

/* Speech mode, evaluated in every session-loop pass (nv_mic_poll, <= 20 ms), so AA voice and
 * prompts can play without capture. Hold the mic route for 4 s unless a reply arrives. */
static unsigned nv_g_last_w1, nv_g_last_voice_ms;
static void nv_speech_tick(void)
{
    unsigned now = nv_mic_ms(); int voice = 0, want, hold;
    if (g_aring) {
        unsigned w1 = g_aring->wpos[1];
        if (w1 != nv_g_last_w1) { nv_g_last_w1 = w1; nv_g_last_voice_ms = now; }
        voice = g_aring->active[1] || (nv_g_play_run && w1 != nv_g_play_rpos) ||
                now - nv_g_last_voice_ms < 1000 || now - nv_g_last_play_ms < 600;
    }
    hold = (int)(nv_g_mic_hold_until - now) > 0;
    want = nv_g_mic_on ? 1 : voice ? 2 : hold ? 1 : 0;   /* 1: microphone connection; 2: voice connection (the answer beats the hold) */
    if (want == 2 && nv_g_speech_want != 2) nv_g_voice_route_ms = now;
    if (want && nv_g_speech_want && !nv_g_play_run) nv_voice_start();   /* voice thread lost: restart */
    if (want && nv_g_speech_want && want != nv_g_speech_want) {
        nv_g_speech_want = want; if (nv_g_mic_lg) nv_g_mic_lg("speech mode -> %s", want == 1 ? "mic" : "voice only");
    }
    if (want && !nv_g_speech_want) {
        if (g_aring && (g_aring->wpos[1] - nv_g_play_rpos > 64000u || (!g_aring->active[1] && now - nv_g_last_voice_ms > 1500)))
            nv_g_play_rpos = g_aring->wpos[1];                              /* only fresh, unplayed speech */
        nv_g_speech_want = want; if (nv_g_mic_lg) nv_g_mic_lg("speech mode ON want=%d (mic_on=%d voice=%d hold=%d cap=%d)", want, nv_g_mic_on, voice, hold, nv_g_mic_cap_run); nv_voice_start();
    } else if (!want && nv_g_speech_want) {
        nv_g_speech_want = 0; if (nv_g_mic_lg) nv_g_mic_lg("speech mode OFF (mic sent=%lu acks=%lu)", nv_g_mic_sent, nv_g_mic_acks); nv_g_play_run = 0;
    }
}

/* Automatic voice detection: while the phone has the microphone open, track the peak of
 * each FACBMIC voice; once one voice clearly carries speech (peak >= MIC_DET_MIN and
 * MIC_DET_RATIO x every other voice) it becomes the microphone voice and is saved as
 * "N auto" in mic_voice.txt. A hand-written mic_voice.txt (no "auto") disables detection.
 * One voice only, never a mix: another voice may be the loudspeaker echo reference. */
#define MIC_DET_MIN   500
#define MIC_DET_RATIO 8
static int nv_g_mic_manual;                       /* mic_voice.txt written by hand */
static volatile int nv_g_det_reset;               /* set at MIC open: new detection window */
static int nv_g_det_done;
static unsigned nv_g_det_peak[MIC_VOICES];
/* As the CarPlay port: voices are compared only while the microphone connection is up (the plugin reports it with
 * cicaa_mic_connection); without it the speech voice is zeros while others carry 1-LSB noise or playback leakage.
 * nv_g_mic_gate stays 0 with an older plugin that never calls it. */
static volatile int nv_g_mic_gate, nv_g_mic_conn;
static void nv_mic_detect(const short *in, int n)
{
    int i, v, best = 0, ok = 1;
    if (nv_g_mic_manual || !nv_g_mic_on || (nv_g_mic_gate && !nv_g_mic_conn)) return;
    if (nv_g_det_reset) { nv_g_det_reset = 0; nv_g_det_done = 0; memset(nv_g_det_peak, 0, sizeof nv_g_det_peak); }
    if (nv_g_det_done) return;
    for (i = 0; i < n; i++)
        for (v = 0; v < MIC_VOICES; v++) {
            int x = in[i * MIC_VOICES + v]; unsigned ax = (unsigned)(x < 0 ? -x : x);
            if (ax > nv_g_det_peak[v]) nv_g_det_peak[v] = ax;
        }
    for (v = 1; v < MIC_VOICES; v++) if (nv_g_det_peak[v] > nv_g_det_peak[best]) best = v;
    if (nv_g_det_peak[best] < MIC_DET_MIN) return;
    for (v = 0; v < MIC_VOICES; v++)
        if (v != best && nv_g_det_peak[v] * MIC_DET_RATIO > nv_g_det_peak[best]) ok = 0;
    if (!ok) return;
    nv_g_det_done = 1;
    if (nv_g_mic_lg) nv_g_mic_lg("mic: detected voice %d (peaks %u %u %u %u)%s", best,
                           nv_g_det_peak[0], nv_g_det_peak[1], nv_g_det_peak[2], nv_g_det_peak[3],
                           best == nv_g_mic_voice ? "" : " -> switching");
    if (best != nv_g_mic_voice) {
        FILE *f;
        nv_g_mic_voice = best;
        f = fopen(AAP_MICVOICE_TXT, "w");
        if (f) { fprintf(f, "%d auto\n", best); fclose(f); }
    }
}

/* ---------- MICDBG: capture level statistics ----------
 * One line per second while the phone has the microphone open, during speech mode and for
 * 3 s after the capture starts; otherwise one line every 10 s. Peak and mean |x| for each of
 * the 4 FACBMIC voices (the microphone should be voice 2), so the log shows whether real
 * sound arrives, only zeros (no mic route) or the voice sits on another slot. */
static unsigned nv_g_md_t0, nv_g_md_last, nv_g_md_err, nv_g_md_reads, nv_g_md_frames;
static unsigned nv_g_md_peak[MIC_VOICES];
static unsigned long nv_g_md_sum[MIC_VOICES];
static void nv_mic_stats(const short *in, int n, int bytes)
{
    int i, v; unsigned now = nv_mic_ms(), per;
    (void)bytes;
    nv_g_md_reads++; nv_g_md_frames += (unsigned)n;
    for (i = 0; i < n; i++)
        for (v = 0; v < MIC_VOICES; v++) {
            int x = in[i * MIC_VOICES + v]; unsigned ax = (unsigned)(x < 0 ? -x : x);
            if (ax > nv_g_md_peak[v]) nv_g_md_peak[v] = ax;
            nv_g_md_sum[v] += ax;
        }
    per = (nv_g_mic_on || nv_g_speech_want || now - nv_g_md_t0 < 3000 || now - nv_g_mic_hold_until < 2000u) ? 1000 : 10000;
    if (now - nv_g_md_last < per) return;
    if (nv_g_mic_lg) {
        unsigned f = nv_g_md_frames ? nv_g_md_frames : 1;
        nv_g_mic_lg("MICDBG cap %us reads=%u frames=%u peak v0=%u v1=%u v2=%u v3=%u mean v0=%lu v1=%lu v2=%lu v3=%lu mic_on=%d speech=%d sent=%lu acks=%lu unacked=%d backlog=%u",
                 (now - nv_g_md_t0) / 1000, nv_g_md_reads, nv_g_md_frames,
                 nv_g_md_peak[0], nv_g_md_peak[1], nv_g_md_peak[2], nv_g_md_peak[3],
                 nv_g_md_sum[0] / f, nv_g_md_sum[1] / f, nv_g_md_sum[2] / f, nv_g_md_sum[3] / f,
                 nv_g_mic_on, nv_g_speech_want, nv_g_mic_sent, nv_g_mic_acks, nv_g_mic_unacked, nv_g_mic_w - nv_g_mic_r);
    }
    nv_g_md_last = now; nv_g_md_reads = nv_g_md_frames = 0;
    for (v = 0; v < MIC_VOICES; v++) { nv_g_md_peak[v] = 0; nv_g_md_sum[v] = 0; }
}

/* ---------- capture: FACBMIC voice 2 -> mono ring ---------- */
static void *nv_mic_thread(void *arg)
{
    snd_pcm_t *pcm = 0; snd_pcm_channel_params_t pp; snd_pcm_channel_setup_t su;
    static short in[4096]; int frag, r, fd; unsigned long total = 0, silence = 0; unsigned last_data;
    (void)arg;
    if (snd_pcm_open(&pcm, 0, 0, SND_PCM_OPEN_CAPTURE) < 0) {
        if (nv_g_mic_lg) nv_g_mic_lg("mic: capture device busy/unavailable");
        nv_g_mic_cap_run = 0; nv_g_mic_cap_alive = 0; return 0;
    }
    snd_pcm_plugin_set_disable(pcm, PLUGIN_DISABLE_MMAP);
    memset(&pp, 0, sizeof pp);
    pp.channel = SND_PCM_CHANNEL_CAPTURE; pp.mode = SND_PCM_MODE_BLOCK;
    pp.format.interleave = 1; pp.format.format = SND_PCM_SFMT_S16_LE;
    pp.format.rate = 16000; pp.format.voices = MIC_VOICES;
    pp.start_mode = SND_PCM_START_DATA; pp.stop_mode = SND_PCM_STOP_STOP;
    pp.buf.block.frag_size = 2048; pp.buf.block.frags_min = 1; pp.buf.block.frags_max = -1;
    if (snd_pcm_plugin_params(pcm, &pp) < 0 || snd_pcm_plugin_prepare(pcm, SND_PCM_CHANNEL_CAPTURE) < 0) {
        if (nv_g_mic_lg) nv_g_mic_lg("mic: capture params refused");
        snd_pcm_close(pcm); nv_g_mic_cap_run = 0; nv_g_mic_cap_alive = 0; return 0;
    }
    memset(&su, 0, sizeof su); su.channel = SND_PCM_CHANNEL_CAPTURE;
    snd_pcm_plugin_setup(pcm, &su);
    frag = su.buf.block.frag_size;
    if (frag <= 0 || frag > (int)sizeof in) frag = 2040;
    frag -= frag % (MIC_VOICES * 2);
    {   FILE *f = fopen(AAP_MICVOICE_TXT, "r"); int v; char tag[8] = "";
        nv_g_mic_voice = MIC_VOICE; nv_g_mic_manual = 0;
        if (f) {
            if (fscanf(f, "%d %7s", &v, tag) >= 1 && v >= 0 && v < MIC_VOICES) {
                nv_g_mic_voice = v; nv_g_mic_manual = strcmp(tag, "auto") != 0;
            }
            fclose(f);
        }
        if (nv_g_mic_lg) nv_g_mic_lg("mic: using FACBMIC voice %d (%s)", nv_g_mic_voice,
                               !f ? "default, auto-detect" : nv_g_mic_manual ? "mic_voice.txt, fixed" : "saved, auto-detect");
    }
    if (nv_g_mic_lg) nv_g_mic_lg("mic: capture started (frag %d, rate %d, voices %d, fmt %d)", frag, su.format.rate, su.format.voices, su.format.format);
    nv_g_md_t0 = nv_mic_ms(); nv_g_md_err = 0;
    snd_pcm_nonblock_mode(pcm, 1);
    fd = snd_pcm_file_descriptor(pcm, SND_PCM_CHANNEL_CAPTURE);
    last_data = nv_mic_ms();
    while (nv_g_mic_cap_run) {
        int i, n;
        nv_pcm_wait(fd, 1, 100);
        /* read even after a timeout: with START_DATA a read may be what starts the capture */
        errno = 0;
        r = snd_pcm_plugin_read(pcm, in, frag);
        if (r <= 0) {
            snd_pcm_channel_status_t st; unsigned now = nv_mic_ms();
            memset(&st, 0, sizeof st); st.channel = SND_PCM_CHANNEL_CAPTURE;
            snd_pcm_plugin_status(pcm, &st);
            /* no data while the phone listens: silence at the same pace (the port's capture thread), so the
               phone's uplink keeps its clock instead of waiting for packets that never come */
            if (nv_g_mic_on && now - last_data >= 100u) {
                unsigned k = (now - last_data) * 32u & ~1u;            /* 16 kHz mono = 32 bytes per ms */
                for (i = 0; i < (int)k; i++) nv_g_mic_ring[(nv_g_mic_w + (unsigned)i) % MIC_RING] = 0;
                nv_g_mic_w += k; silence += k; last_data = now;
            } else if (!nv_g_mic_on) last_data = now;
            if (st.status == SND_PCM_STATUS_OVERRUN || st.status == SND_PCM_STATUS_READY) {
                if (++nv_g_md_err <= 5 || nv_g_md_err % 100 == 0)
                    if (nv_g_mic_lg) nv_g_mic_lg("MICDBG read r=%d status=%d overrun=%d (err #%u)", r, st.status, st.overrun, nv_g_md_err);
                snd_pcm_plugin_prepare(pcm, SND_PCM_CHANNEL_CAPTURE);
            } else if (r < 0 && errno != EAGAIN && r != -EAGAIN) {
                if (++nv_g_md_err <= 5 || nv_g_md_err % 100 == 0)
                    if (nv_g_mic_lg) nv_g_mic_lg("MICDBG read failed r=%d errno=%d status=%d (err #%u)", r, errno, st.status, nv_g_md_err);
                usleep(20000);
            }
            continue;
        }
        last_data = nv_mic_ms();
        n = r / (MIC_VOICES * 2);
        nv_mic_stats(in, n, r);
        nv_mic_detect(in, n);
        for (i = 0; i < n; i++) {                                        /* voice 2 -> ring */
            short s = in[i * MIC_VOICES + nv_g_mic_voice];
            unsigned w = nv_g_mic_w;
            nv_g_mic_ring[w % MIC_RING] = (unsigned char)s; nv_g_mic_ring[(w + 1) % MIC_RING] = (unsigned char)(s >> 8);
            nv_g_mic_w = w + 2;
        }
        total += (unsigned long)r;
    }
    /* Only the microphone side ends here. Clearing nv_g_speech_want/nv_g_play_run killed a
     * navigation prompt that had just started on FABNavi (car 2026-12-06: 2044 of
     * 497400 bytes played). nv_speech_tick() decides about voice output. */
    nv_g_mic_on = 0;
    snd_pcm_plugin_flush(pcm, SND_PCM_CHANNEL_CAPTURE);
    snd_pcm_close(pcm);
    if (nv_g_mic_lg) nv_g_mic_lg("mic: capture stopped, %lu bytes read, %lu bytes of silence fed", total, silence);
    nv_g_mic_cap_alive = 0;
    return 0;
}

/* Session ended (phone gone, possibly mid-voice): no open microphone, no hold, no mic request. */
static void nv_mic_session_end(void)
{
    nv_g_mic_on = 0; nv_g_mic_hold_until = 0; nv_g_mic_unacked = 0;
    nv_g_speech_want = 0; nv_g_play_run = 0;
}

/* Plugin: AA picture shown (1) / gone (0). Capture is held for the whole picture time. */
static void nv_mic_hold(int on)
{
    pthread_mutex_lock(&nv_g_mic_mu);
    nv_g_mic_hold = on;
    if (on && !nv_g_mic_cap_run) {
        pthread_t t; int i;
        for (i = 0; i < 50 && nv_g_mic_cap_alive; i++) usleep(10000);
        if (!nv_g_mic_cap_alive) {
            nv_g_mic_cap_run = 1; nv_g_mic_cap_alive = 1;
            if (pthread_create(&t, 0, nv_mic_thread, 0)) { nv_g_mic_cap_run = 0; nv_g_mic_cap_alive = 0; }
            else pthread_detach(t);
        }
    } else if (!on) {
        /* Picture gone: stop the microphone only. Navigation prompts keep playing on the
         * car nav route outside the AA screen (design rule 2026-12-05). */
        nv_g_mic_cap_run = 0; nv_g_mic_on = 0; nv_g_mic_hold_until = 0;
    }
    pthread_mutex_unlock(&nv_g_mic_mu);
}

/* Channel 7 (AV input): 0x8005 open/close, 0x8004 acks. Called from audio dispatch. */
static int nv_microphone_dispatch(aa_t *a, int id, const unsigned char *b, size_t n)
{
    unsigned long open, maxun; int present; pb_t r;
    nv_g_mic_lg = a->lg;
    if (id == AV_ACK) { if (nv_g_mic_unacked > 0) nv_g_mic_unacked--; nv_g_mic_acks++; return 0; }
    if (id != 0x8005) { hexline(a, "MICDBG ch7 other", b, n); return 0; }
    hexline(a, "MICDBG ch7 0x8005", b, n);
    if (audio_uint(b, n, 1, &open, &present) || open > 1) { a->lg("MICDBG ch7 0x8005 unparsed -> session error"); return 1; }
    if (!open) {
        a->lg("MIC close (%lu frames sent, %lu acks, unacked %d, backlog %u)", nv_g_mic_sent, nv_g_mic_acks, nv_g_mic_unacked, nv_g_mic_w - nv_g_mic_r);
        hexline(a, "MICDBG close body", b, n);
        nv_g_mic_hold_until = nv_mic_ms() + 4000;       /* keep the speech route for the answer */
        nv_g_mic_on = 0;
        return 0;
    }
    if (audio_uint(b, n, 4, &maxun, &present) || !present || !maxun || maxun > 16) maxun = 2;
    memset(&r, 0, sizeof r); pb_u(&r, 1, 0); pb_u(&r, 2, nv_g_mic_cap_run ? 0 : 1);
    if (nv_g_mic_cap_run) {
        nv_g_det_reset = 1; nv_g_mic_r = nv_g_mic_w; nv_g_mic_unacked = 0; nv_g_mic_maxun = (int)maxun; nv_g_mic_sent = nv_g_mic_acks = 0;
        nv_g_mic_on = 1;                             /* capture thread: speech mode -> plugin requests 0x2E */
        a->lg("MIC open (max_unacked=%lu) -> streaming car microphone (usb_media=%d speech_want=%d)", maxun, g_usb_media, nv_g_speech_want);
    } else a->lg("MIC open refused: no AA picture, capture not running");
    return send_msg(a, 7, 0, 0x8006, r.b, r.n) != 0;
}

/* Session loop, every pass: send captured audio (8-byte timestamp + 1024 bytes). */
static void nv_mic_poll(aa_t *a)
{
    int k;
    if (!nv_g_mic_lg) nv_g_mic_lg = a->lg;              /* voice: logs before channel 7 was ever opened */
    nv_speech_tick();
    /* The session thread owns the read cursor. Discard idle capture here too. */
    if (!nv_g_mic_on) nv_g_mic_r = nv_g_mic_w;
    for (k = 0; k < 8 && nv_g_mic_on && nv_g_mic_unacked < nv_g_mic_maxun; k++) {
        static unsigned char p[8 + MIC_CHUNK];
        unsigned long long ts; unsigned i, w = nv_g_mic_w, r = nv_g_mic_r;
        /* The capture thread never waits for the sender: if the phone stopped acking for a
           while the oldest data is stale (and past MIC_RING already overwritten). Keep only
           the newest MIC_KEEP bytes instead of sending seconds of old or wrapped audio. */
        if (w - r > MIC_RING / 2) {
            if (nv_g_mic_lg) nv_g_mic_lg("MIC backlog %u bytes (%u ms) dropped, kept newest %u ms (unacked=%d)",
                                   w - r - MIC_KEEP, (w - r - MIC_KEEP) / 32u, MIC_KEEP / 32u, nv_g_mic_unacked);
            r = w - MIC_KEEP;
        }
        if (w - r < MIC_CHUNK) break;
        ts = mono_us();
        for (i = 0; i < 8; i++) p[i] = (unsigned char)(ts >> (56 - 8 * i));
        for (i = 0; i < MIC_CHUNK; i++) p[8 + i] = nv_g_mic_ring[(r + i) % MIC_RING];
        nv_g_mic_r = r + MIC_CHUNK;
        if (send_msg(a, 7, 0, AV_MEDIA_TS, p, sizeof p)) return;
        nv_g_mic_unacked++; nv_g_mic_sent++;
    }
}
