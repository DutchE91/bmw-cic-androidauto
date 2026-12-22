#ifndef AA_DSPAUDIO_H
#define AA_DSPAUDIO_H
/* FULL11: AA Audio through the music DSP (dra300), from upstream beterFlowControl a1a0c91. Only in a session started with
 * AA Audio chosen under Switch Audio (g_dra_mode); in BT Audio mode nothing here asks the CIC for anything. Off with an
 * empty file aadsp.off. All connection calls on the HMI thread (aux_cb). */
static int g_speech_have = 0;                  /* DSP mode: the voice / microphone connection held or asked for */
/* Read HighSyncConnectionTableExt only on the owner thread. The validity
 * getter on C13 and C1A reads the word at +100. Never cache the row pointer. */
static unsigned long g_audio_table_vptr;
static int audio_listed(unsigned id, unsigned* state = 0) {
    if (!g_audio_table_vptr || !g_iba_cm || pthread_self() != g_iba_tid) return -1;
    const unsigned char* table = (const unsigned char*)iba_cm(0x890);
    if (*(const unsigned long*)table != g_audio_table_vptr || !*(const unsigned*)(table+100)) return -1;
    unsigned count = table[116];
    const unsigned char* rows = *(const unsigned char* const*)(table+132);
    if (count && (!rows || ((unsigned long)rows & 3))) return -1;
    for (unsigned i=0; i<count; ++i)
        if (*(const unsigned short*)(rows + i*8) == id) { if (state) *state = *(const unsigned*)(rows + i*8 + 4); return 1; }
    return 0;
}
static void audio_table_changed(void*, void*);
static void audio_table_init() {
    void* self = dlopen(0, 2);
    unsigned long sym = self ? (unsigned long)dlsym(self, "_ZTVN20CPxyConnectionMaster27CHighSyncConnectionTableExtE") : 0;
    if (!sym || (sym & 3) || *(unsigned long*)iba_cm(0x890) != sym + 8) {
        alog("audio: connection table unavailable"); return;
    }
    g_audio_table_vptr = sym + 8;
    alog_val("audio: connection table listener", iba_list(g_iba_cm, 0x890, (void*)&audio_table_changed, 1));
}
/* Audio connection for each speech want level, from the CicHighEceUsaSecond connection table
 * (0x9945e80): 1 (microphone open/hold) 0x2E = eSRC_MIC -> eSNK_SDS (car microphone to the CIC);
 * 2 (AA voice: Assistant answer, navigation prompt) 0x58 = eSRC_NAV_AUTO -> speakers, the native
 * navigation prompt route (libcicaa plays on FABNavi). Neither needs BMW voice control (SVS):
 * 0x31 (eSRC_SDS) + FABSDS only reached the speakers with SVS (issues 44/31). Car OK. */
#define SPEECH_CONN_MIC   0x2E
#define SPEECH_CONN_VOICE 0x58
/* Japan/Asia CICs (CicHighAsnSecond): no AFA navigation, so nothing answers 0x58 and FABNavi
 * stays silent (issue 44). 0x33 = eSRC_TTS -> speakers, same CIC source (FBlock 0xCE) as 0x31,
 * which those cars do answer. aadsp writes the Second's path at plugin start. Untested in a car. */
#define SPEECH_CONN_VOICE_ASN 0x33
static int voice_conn() {
    static int c = 0;
    if (c) return c;
    char b[128] = {0};
    int f = open("/dev/shmem/aap_second", O_RDONLY);
    if (f < 0) return SPEECH_CONN_VOICE;              /* not known yet: ask again next time */
    int n = read(f, b, sizeof b - 1); close(f);
    if (n <= 0) return SPEECH_CONN_VOICE;
    c = SPEECH_CONN_VOICE;
    for (int i = 0; i + 2 < n; ++i)
        if (b[i] == 'A' && b[i + 1] == 's' && b[i + 2] == 'n') { c = SPEECH_CONN_VOICE_ASN; break; }
    alog_val("speech: voice connection for this CIC", c);
    return c;
}
static void dsess_rebuild(const char* why);
static int speech_conn(int want) {
    return want == 2 ? voice_conn() : want ? SPEECH_CONN_MIC : 0;
}
/* Voice/assistant connection while AA's picture is shown; in AA audio mode for the whole
 * session (navigation prompts also over the car's menus, like AA media). In BT audio mode
 * the CIC's own source is left alone outside AA. */
static int speech_scope() { return g_dra_mode && g_aa_polling; }        /* BT Audio: bt_speech_apply() */
/* Speech connections as the CarPlay port (bmw-cic-mmi cpl_hmi.cpp prompt_tick/voice_tick):
 * one request at a time, the next only after the CIC answered (audio ack/error listeners, by
 * handle) or SPEECH_ACK_MS passed (check the table before granting); refused -> retried
 * SPEECH_TRIES times SPEECH_RETRY_MS apart; kept SPEECH_HOLD_MS after the last "wanted".
 * libcicaa writes FABNavi only between cicaa_voice_connection(1) (0x58 granted) and (0) (right
 * before its release). 2026-12-16: the CIC reset at a navigation prompt right after the
 * 0x58 request while FABNavi was already being written. HMI thread only (aux_cb). */
#define SPEECH_ACK_MS   2000
#define SPEECH_HOLD_MS  300
#define SPEECH_RETRY_MS 1000
#define SPEECH_TRIES    3
enum { SP_IDLE = 0, SP_REQ, SP_ON, SP_REL };
static struct { int st, conn, tries; unsigned short h; long since, last_want, retry_at; int want_conn; } g_sp;
static fn_vint g_aa_voice_conn = 0;            /* libcicaa: cicaa_voice_connection (optional) */
static fn_vint g_aa_mic_conn = 0;              /* libcicaa: cicaa_mic_connection (optional): mic voice detection gate */
static void dsess_rebuild(const char* why);
static int speech_in_flight() { return g_sp.st == SP_REQ || g_sp.st == SP_REL; }
/* Cover phone startup only. Never displace a prompt or extend an actual mic session. */
#define SPEECH_PTT_MS 2500u
static volatile unsigned long g_ptt_at;
static int speech_target() {
    if (!speech_scope() || !g_aa_speech_want) return 0;
    int want = g_aa_speech_want();
    unsigned long at = g_ptt_at;
    if (!want && at && g_live_disp && (unsigned long)mono_ms() - at < SPEECH_PTT_MS)
        return SPEECH_CONN_MIC;
    return speech_conn(want);
}
/* aux_thread: does aux_tick have speech work to do? */
static int speech_needs_tick() {
    if (speech_in_flight()) return 1;
    int t = speech_target(), held = g_sp.st == SP_ON ? g_sp.conn : 0;
    if (t == held) return 0;
    return !(t && t == g_sp.want_conn && g_sp.tries >= SPEECH_TRIES);   /* given up for this episode */
}
static void speech_voice_gate(int conn, int on) {
    if (conn == voice_conn() && g_aa_voice_conn) g_aa_voice_conn(on);
    if (conn == SPEECH_CONN_MIC && g_aa_mic_conn) g_aa_mic_conn(on);
}
static void speech_granted() {
    g_sp.st = SP_ON; g_sp.tries = 0; g_sp.last_want = mono_ms(); g_speech_have = g_sp.conn;
    alog_val("speech: granted conn", g_sp.conn);
    speech_voice_gate(g_sp.conn, 1);
}
static void speech_released(int ok) {
    int had = g_sp.conn;
    if (had == SPEECH_CONN_MIC && g_aa_mic_conn) g_aa_mic_conn(0);
    g_sp.st = SP_IDLE; g_sp.conn = 0; g_speech_have = 0;
    alog_val("speech: released conn", had); alog_val("speech: release ok", ok);
    if (!speech_target()) dsess_rebuild("dsp audio: after speech");   /* the voice connection may have suspended ours */
}
static void speech_refused(long now) {
    g_sp.st = SP_IDLE; ++g_sp.tries; g_sp.retry_at = now + SPEECH_RETRY_MS;
    alog_val("speech: refused conn", g_sp.conn); alog_val("speech: attempt", g_sp.tries);
    if (g_sp.tries >= SPEECH_TRIES) alog_val("speech: given up for this episode, conn", g_sp.conn);
    g_sp.conn = 0; g_speech_have = 0;
}
/* From the audio connection listeners: 1 if the answer was ours. */
static int speech_result(int release, unsigned short h, int ok) {
    if (!speech_in_flight() || h != g_sp.h || release != (g_sp.st == SP_REL)) return 0;
    if (pthread_self() != g_iba_tid) { g_iba_suspended = 1; return 1; }
    if (g_sp.st == SP_REQ) { if (ok) { alog_val("speech: confirmed conn", g_sp.conn); alog_val("speech: listed at ACK", audio_listed(g_sp.conn)); speech_granted(); } else speech_refused(mono_ms()); }
    else speech_released(ok);
    return 1;
}
static int speech_issue(int st, int conn) {
    typedef int (*Connection)(void*, unsigned short, unsigned short);
    if (pthread_self() != g_iba_tid) return 0;
    unsigned short h = (unsigned short)iba_handle();
    int rc = st == SP_REL ? ((Connection)iba_a(0x08b9d460UL))(iba_cm(0x760), h, (unsigned short)conn)
                          : ((Connection)iba_a(0x08b9d308UL))(iba_cm(0x6c8), h, (unsigned short)conn);
    alog_val(st == SP_REL ? "speech: release conn" : "speech: request conn", conn);
    alog_val("speech: rc", rc); alog_val("speech: handle", h);
    if (!rc) return 0;
    g_sp.st = st; g_sp.conn = conn; g_sp.h = h; g_sp.since = mono_ms();
    if (st == SP_REQ) g_speech_have = conn;          /* in flight counts as held for the music route */
    return 1;
}
static void dsp_speech_apply() {
    long now = mono_ms();
    int target = speech_target();
    if (target != g_sp.want_conn) { g_sp.want_conn = target; g_sp.tries = 0; g_sp.retry_at = 0; }
    if (speech_in_flight()) {
        if (now - g_sp.since <= SPEECH_ACK_MS) return;
        if (g_sp.st == SP_REQ) {
            int listed = audio_listed(g_sp.conn);
            alog_val("speech: no ACK, listed", listed);
            if (listed == 1) speech_granted();
            else speech_refused(now);
        }
        else {
            int listed = audio_listed(g_sp.conn);
            alog_val("speech: release timeout, listed", listed);
            speech_released(listed == 0);
        }
        return;
    }
    if (!g_iba_cm) {                                   /* MICDBG: route can never come up */
        static int warned = 0;
        if (target && !warned) { warned = 1; alog_val("speech: connection wanted but no IBA connection manager", target); }
        return;
    }
    if (g_iba_suspended) return;
    if (g_sp.st == SP_ON) {
        if (target == g_sp.conn) { g_sp.last_want = now; return; }
        if (!target && now - g_sp.last_want < SPEECH_HOLD_MS) return;
        int conn = g_sp.conn;
        speech_voice_gate(conn, 0);                    /* FABNavi stops before 0x58 goes */
        if (!speech_issue(SP_REL, conn)) { alog("speech: release not sent"); g_sp.st = SP_ON; speech_released(0); }
        return;
    }
    if (!target || g_sp.tries >= SPEECH_TRIES || now - g_sp.retry_at < 0) return;
    if (!speech_issue(SP_REQ, target)) { g_sp.conn = target; speech_refused(now); }
}
/* ---------------- AA audio: media PCM on the music DSP (dra300) ----------------
 * Audio mode "AA" (aaaudio.on): the phone sends media as PCM (aring ch0),
 * aadsp (ring mode) streams it with the system sounds mixed in to a dra300 decoder, and an
 * audio connection of the CIC's own takes that decoder to the speakers. Unlike IBA (C4) the
 * amplifier does not clamp it: volume 0 is silent, full volume is as loud as the CIC's sources.
 * Preferred path: AUX-in 0x80 + decoder 3. "aadsp aux dec2" renames the AUX-in input "AUX1" to "DEC2" in
 * CicHighEceUsaSecond first, so 0x80 plays decoder 3, which no CIC player uses (idea from a
 * third-party CarPlay plugin, 2026.12.9). The name is put back when the display stops.
 * Fallback when that fails: 0x9A (eSRC_ES_HDD_1) + decoder 1, audible in the car
 * (car test) but shared with the CIC's own HDD player.
 * Per AA session: 1) aadsp aux dec2 (own process, may take seconds: never on the HMI thread),
 * 2) writer, 3) ~1.5 s later (decoder ours) the connection; at the session end the reverse.
 * Voice (0x58) and microphone (0x2E) connections stay as they are: navigation prompts and the
 * Assistant keep going through FABNavi. */
/* g_dra_mode: fixed at the start of a session (connect_aa) */
static int g_dsess_pid = 0, g_dsess_conn = 0, g_dsess_old = 0, g_dsess_path = 0;   /* path: 0 none, 1 0x80, 2 0x9A */
static int g_dspaux_pid = 0, g_dspaux_set = 0, g_dspaux_failed = 0;   /* set: AUX1 is DEC2 now */
static char g_dspaux_mode = 0;                                         /* 'd' dec2, 'a' aux1 running */
static long g_dsess_ms = 0, g_dspaux_ms = 0;
static unsigned short g_dsess_h = 0;
/* g_dsess_conn is the requested ID, retained for cleanup even after a timeout.
 * Only a matching callback or a positive table lookup confirms a route. */
enum MediaStatus { MEDIA_IDLE, MEDIA_PENDING, MEDIA_ACK, MEDIA_LISTED, MEDIA_REFUSED, MEDIA_UNKNOWN };
static volatile MediaStatus g_media_status = MEDIA_IDLE;
static volatile unsigned long g_media_since;
static int media_result(unsigned short h, int ok) {
    if (pthread_self() != g_iba_tid || h != g_dsess_h ||
        (g_media_status != MEDIA_PENDING && g_media_status != MEDIA_UNKNOWN)) return 0;
    g_media_status = ok ? MEDIA_ACK : MEDIA_REFUSED;
    alog_val(ok ? "dsp audio: confirmed conn" : "dsp audio: refused conn", g_dsess_conn);
    return 1;
}
static int media_request(int id) {
    typedef int (*Build)(void*, unsigned short, unsigned short);
    g_dsess_h = (unsigned short)iba_handle();
    g_dsess_conn = id;
    g_media_since = mono_ms();
    g_media_status = MEDIA_PENDING;
    int rc = ((Build)iba_a(0x08b9d308UL))(iba_cm(0x6c8), g_dsess_h, (unsigned short)id);
    if (!rc) {
        g_media_status = MEDIA_REFUSED;
        alog_val("dsp audio: request not sent", id);
    }
    return rc;
}
static bool media_check_due() {
    return g_media_status == MEDIA_PENDING && (unsigned long)mono_ms() - g_media_since >= 8000UL;
}
static void media_verify() {
    if (!media_check_due()) return;
    int listed = audio_listed(g_dsess_conn);
    alog_val("dsp audio: no ACK after 8s, listed", listed);
    g_media_status = listed == 1 ? MEDIA_LISTED : MEDIA_UNKNOWN;
}
/* CIC about to sleep and woken within seconds (as the CarPlay port, issue 17 there): our connection stays
 * listed (state 1, mute 0x12 beside it, later state 0) but the head unit has dropped it as its source, so
 * the picture comes back without sound. Seen here; renewed (remove + build) once the table is quiet. */
#define AUDIO_CONN_MUTE 0x12
#define RENEW_QUIET_MS  6000
static volatile int g_renew_seen; static volatile long g_renew_at;
static void audio_table_changed(void*, void*) {
    if (pthread_self() != g_iba_tid || !g_dsess_conn) return;
    unsigned state = 0;
    if (!g_renew_seen && audio_listed(g_dsess_conn, &state) == 1 && state && audio_listed(AUDIO_CONN_MUTE) == 1) {
        g_renew_seen = 1; alog("dsp audio: the CIC was about to sleep, our connection will be renewed");
    }
    if (g_renew_seen) g_renew_at = mono_ms();
    if (g_media_status == MEDIA_UNKNOWN && audio_listed(g_dsess_conn) == 1) {
        g_media_status = MEDIA_LISTED;
        alog_val("dsp audio: listed after timeout", g_dsess_conn);
    }
}

#define DRA_STALL_FLAG "/dev/shmem/aadra_stall"     /* aadsp ring: DSP stopped pulling, rebuild conn */
/* For the whole AA session, not only while the picture is shown: MENU (or any other car
 * screen) hid the picture and the music stopped with it (car test). As with Bluetooth
 * audio, AA media keeps playing in the car's menus until the session ends. */
static int dsess_want() { return g_aa_polling && g_dra_mode && g_iba_cm; }
/* If music was already flowing when AUX was first connected, try the same
 * fresh handle as after speech once. There is no speaker feedback. Never
 * interrupt a prompt, or take the route again after leaving AA. */
#define DRA_SIGNAL_FLAG "/dev/shmem/aadra_signal"
static volatile unsigned long g_start_route_ms;
static bool route_due(unsigned long start, unsigned long now) {
    return start && now - start >= 600UL;
}
static bool route_allowed(unsigned long age, bool shown, bool voice, bool writer, int conn) {
    return age <= 2500UL && shown && !voice && writer && conn == 0x80;
}
static int dsess_dirty() {
    if (media_check_due() || route_due(g_start_route_ms, mono_ms())) return 1;
    if (g_renew_seen && mono_ms() - g_renew_at > RENEW_QUIET_MS) return 1;
    return dsess_want() ? (!g_dsess_conn || g_dspaux_pid || file_exists(DRA_STALL_FLAG))
                        : (g_dsess_pid || g_dsess_conn || g_dsess_old || g_dspaux_pid || g_dspaux_set);
}
static unsigned short dsess_conn_id() { return g_dsess_path == 1 ? 0x80 : 0x9A; }
/* Remove + build our connection again (HMI thread). Car test: after the Assistant voice
 * (0x58) the music DSP stopped consuming; decoder restarts alone never recovered. At most one
 * rebuild per 3 s. */
static void dsess_rebuild(const char* why) {
    static long last = 0;
    typedef int (*Connection)(void*, unsigned short, unsigned short);
    unlink(DRA_STALL_FLAG);
    if (!g_dsess_conn || !g_iba_cm || (last && mono_ms() - last < 3000)) return;
    g_start_route_ms = 0;
    last = mono_ms();
    int rc = ((Connection)iba_a(0x08b9d460UL))(iba_cm(0x760), g_dsess_h, (unsigned short)g_dsess_conn);
    alog(why); alog_val("dsp audio: rebuild remove rc", rc);
    rc = media_request(g_dsess_conn);
    alog_val("dsp audio: rebuild build rc", rc); alog_val("dsp audio: handle", g_dsess_h);
}
/* HMI thread: retain ownership until a later tick reaps the child. */
static int g_dspaux_timed_out;
static int dspaux_poll() {
    if (g_dspaux_pid <= 0) return 0;
    int st = 0, r = waitpid(g_dspaux_pid, &st, WNOHANG);
    if (r < 0 && errno == EINTR) return -1;
    if (r == 0) {
        if (!g_dspaux_timed_out && (unsigned long)mono_ms() - (unsigned long)g_dspaux_ms >= 20000UL) {
            g_dspaux_timed_out = 1;
            int rc = kill(g_dspaux_pid, 9);
            alog_val("dsp audio: aux timeout, kill rc", rc);
        }
        return -1;
    }
    if (r < 0 && errno != ECHILD) return -1;
    g_dspaux_pid = 0;
    int code = r < 0 || (st & 0x7f) ? 255 : (st >> 8) & 0xff;
    alog_val(g_dspaux_mode == 'd' ? "dsp audio: aux dec2 exit code" : "dsp audio: aux aux1 exit code", code);
    if (g_dspaux_mode == 'd') { if (code == 0) g_dspaux_set = 1; else g_dspaux_failed = 1; }
    else g_dspaux_set = 0;              /* aux1 failed (7): AUX-in stays on DEC2 until the CIC restarts; never retried in a loop */
    g_dspaux_mode = 0;
    return 0;
}
static void dspaux_start(const char* mode) {
    if (g_dspaux_pid > 0) return;
    g_dspaux_timed_out = 0;
    mkdir(AAP_LOGDIR, 0755);
    g_dspaux_pid = spawnl(P_NOWAIT, AAP_AADSP, AAP_AADSP, "aux", mode, g_logs ? AAP_LOGDIR "/aadsp.log" : "", (char*)0);
    if (g_dspaux_pid < 0) g_dspaux_pid = 0;
    g_dspaux_ms = mono_ms(); g_dspaux_mode = g_dspaux_pid ? mode[0] : 0;
    if (!g_dspaux_pid) { if (mode[0] == 'd') g_dspaux_failed = 1; else g_dspaux_set = 0; }
    alog(mode[0] == 'd' ? "dsp audio: aux dec2" : "dsp audio: aux aux1"); alog_val("dsp audio: aux pid", g_dspaux_pid);
}
static volatile int g_dsess_reclaim = 0;   /* aux_thread: AA picture back -> take the speakers again */
static void dsess_apply() {
    media_verify();
    if (g_renew_seen) {
        unsigned state = 1;
        if (!dsess_want() || !g_dsess_conn) g_renew_seen = 0;
        else if (mono_ms() - g_renew_at > RENEW_QUIET_MS && g_live_disp && !g_speech_have && !speech_in_flight() &&
                 audio_listed(g_dsess_conn, &state) == 1 && !state && audio_listed(AUDIO_CONN_MUTE) == 0) {
            g_renew_seen = 0;
            dsess_rebuild("dsp audio: renew after the CIC woke up");
        } else if (mono_ms() - g_renew_at > 60000) {
            g_renew_seen = 0; alog("dsp audio: renew not needed (table never settled as after a wake-up)");
        }
    }
    typedef int (*Connection)(void*, unsigned short, unsigned short);
    /* AA shown again: ask for our connection again WITHOUT removing it first. Remove + build
       (dsess_rebuild) cut the music for a moment every time AA came back, also when nothing
       had taken the speakers (car test 2026-12-11). Build alone: no-op while it is still
       ours, takes the speakers back from radio/CD. rc logged to check that in the car. */
    if (!g_live_disp || g_speech_have || g_dsess_reclaim) g_start_route_ms = 0;
    if (g_dsess_reclaim) {
        g_dsess_reclaim = 0;
        if (dsess_want() && g_dsess_conn && g_iba_cm) {
            int rc = media_request(g_dsess_conn);
            alog("dsp audio: AA shown again -> build conn again (no remove)"); alog_val("dsp audio: reclaim build rc", rc);
        }
    }
    if (g_dsess_old > 0) { int st = 0; if (waitpid(g_dsess_old, &st, WNOHANG) != 0) g_dsess_old = 0; }
    if (g_dsess_pid > 0) { int st = 0; if (waitpid(g_dsess_pid, &st, WNOHANG) == g_dsess_pid) { alog_val("dsp audio: writer exited", st); g_dsess_pid = 0; } }
    if (dsess_want()) {
        if (g_dsess_conn && file_exists(DRA_STALL_FLAG)) dsess_rebuild("dsp audio: writer reports stall");
        if (!g_dsess_path) {                                 /* 1) choose the path */
            if (dspaux_poll() == -1) return;                 /* dec2 (or the last display's aux1) still running */
            if (g_dspaux_set) { g_dsess_path = 1; alog("dsp audio: path 0x80 + decoder 3"); }
            else if (g_dspaux_failed) { g_dsess_path = 2; alog("dsp audio: aux dec2 failed -> path 0x9A + decoder 1 (shared with the HDD player)"); }
            else if (!file_exists(AAP_AADSP)) { g_dsess_path = 2; alog("dsp audio: aadsp missing (reinstall)"); }
            else { dspaux_start("dec2"); return; }
        }
        if (!g_dsess_pid && !g_dsess_conn) {                 /* 2) writer */
            if (g_dsess_old || (g_dsess_ms && mono_ms() - g_dsess_ms < 3000)) return;   /* old writer still closing / retry pause */
            if (!file_exists(AAP_AADSP)) return;
            mkdir(AAP_LOGDIR, 0755);
            unlink(DRA_SIGNAL_FLAG);
            g_dsess_pid = spawnl(P_NOWAIT, AAP_AADSP, AAP_AADSP, "ring", g_dsess_path == 1 ? "3" : "1",
                                 g_logs ? AAP_LOGDIR "/aadsp.log" : "", (char*)0);
            if (g_dsess_pid < 0) g_dsess_pid = 0;
            g_dsess_ms = mono_ms(); alog_val("dsp audio: writer pid", g_dsess_pid);
            return;
        }
        if (g_dsess_pid && !g_dsess_conn && mono_ms() - g_dsess_ms >= 1500) {   /* 3) connection */
            const bool early_music = file_exists(DRA_SIGNAL_FLAG);
            int rc = media_request(dsess_conn_id());
            /* Car 2026-12-16: the first build alone left the music silent until the first
               remove + build after a navigation prompt. Always refresh once, with or
               without music yet (a refresh over silence costs nothing). */
            if (route_allowed(0, g_live_disp, g_speech_have, g_dsess_pid > 0, g_dsess_conn)) {
                g_start_route_ms = mono_ms();
                alog(early_music ? "dsp audio: signal before initial AUX connection" : "dsp audio: initial AUX connection, refresh due");
            }
            alog_val("dsp audio: build conn", g_dsess_conn); alog_val("dsp audio: build rc", rc); alog_val("dsp audio: handle", g_dsess_h);
        }
        const unsigned long now = mono_ms();
        if (route_due(g_start_route_ms, now)) {
            const unsigned long age = now - g_start_route_ms;
            g_start_route_ms = 0;
            const bool voice = g_speech_have || (g_aa_speech_want && g_aa_speech_want());
            if (route_allowed(age, g_live_disp, voice, g_dsess_pid > 0, g_dsess_conn))
                dsess_rebuild("dsp audio: startup AUX refresh");
        }
        return;
    }
    g_start_route_ms = 0;
    if (g_dsess_conn && g_iba_cm) {
        int rc = ((Connection)iba_a(0x08b9d460UL))(iba_cm(0x760), g_dsess_h, (unsigned short)g_dsess_conn);
        alog_val("dsp audio: remove conn", g_dsess_conn); alog_val("dsp audio: remove rc", rc);
    }
    g_media_status = MEDIA_IDLE; g_dsess_conn = 0; g_dsess_path = 0;
    if (g_dsess_pid > 0) { kill(g_dsess_pid, 15 /* SIGTERM */); alog_val("dsp audio: stop writer", g_dsess_pid); g_dsess_old = g_dsess_pid; }
    g_dsess_pid = 0; g_dsess_ms = 0; g_dspaux_failed = 0;
    if (dspaux_poll() == -1) return;                         /* dec2 or aux1 still running */
    if (g_dspaux_set && !g_dsess_old) dspaux_start("aux1");  /* writer gone: AUX1 back */
}
#endif
