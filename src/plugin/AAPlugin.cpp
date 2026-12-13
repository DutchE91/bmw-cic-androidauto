/* AAPlugin: Android Auto for the BMW CIC HIGH (QNX 6.3.2, SH4, HmiMain 9283417A).
 *
 * One HMI page: [Connect] [Disconnect] [Zoom Mode] [Switch Audio] [Logging] + one status
 * line "Screen: ...".
 *
 *  Connect  -> dlopen libcicaa.so (AA protocol over USB, TLS, channels) and start it.
 *           -> patched DM642 DSP image is linked in RAM (dspload on) once per boot.
 *           -> when the first phone video arrives: native HMI video route
 *              (audio C4, video source 8 -> sink 1, StartVideo, geometry, layer 26,
 *              menu layer alpha 0) and the cicaalive process feeds the DSP.
 *           -> our TerminalUI page (210) takes the iDrive: rotary/push/directions go
 *              to the phone. MENU leaves AA (it keeps running); pressing
 *              Connect again brings it back. The AA "exit" icon also leaves.
 *  Disconnect -> ends the AA session on the phone too (ByeByeRequest).
 *  Switch Audio -> BT Audio (default: phone music over Bluetooth, CIC source kept) or
 *              AA Audio (all AA audio over USB -> DSP); takes effect at the next Connect.
 *  Zoom Mode -> Normal / Centred / Left / Right / Stretched / Full screen (see screen_mode()).
 *  Keys     -> in AA Audio mode the steering-wheel and panel skip keys go to the phone
 *              as media next/previous (see key_hook()).
 *  GPS      -> the CIC position (RHMI data model vehicle.location) goes to the phone
 *              while AA runs (see onLocation()).
 *  Logging  -> creates/removes /mnt/hbdebug/aap/logs.on. Nothing is written
 *              anywhere unless it is ON; then logs go to /mnt/hbdebug/aap/logs/.
 *
 * Private HmiMain ABI (fixed addresses) is checked against code signatures before
 * any call; on mismatch nothing is touched. Addresses are written for the E9x build
 * and translated for other known builds (iba_profiles.h). Native HMI services are only used on
 * the HMI ProcUnit thread (marshalled through the HMI executor). */
namespace bmw {
class IDispatcher;
class Bundle;
class Parcel {
public:
    explicit Parcel(bool);          /* libCoreFramework: one bool value (component property) */
    ~Parcel();                      /* libAppFramework */
private:
    unsigned int reserved[64];      /* native object is ~20 bytes */
};
class Variant { public: unsigned int type() const; };
template <class K, class V> class Map {
public:
    void* getAssocAt(const K&, unsigned int&) const;
};
template <class T> class BasicString {
public:
    explicit BasicString(const T*);
    BasicString(const BasicString&);
    ~BasicString();
    const T* c_str() const;
    unsigned int length() const;
private:
    T* data;
};
/* Verified layout: operator() == stub(object, parcel). object != 0. */
template <class R, class A1, class A2, class A3, class A4> class Delegate {
public:
    void* object;
    R (*stub)(void*, A1);
};
class PluginApp {
public:
    void updateModel(unsigned, int);
    PluginApp(IDispatcher&, BasicString<char>, const Bundle& dependencies, const Bundle& parameters);
    void addHandler(unsigned, const Delegate<bool, const Parcel&, void, void, void>&);
    /* addHandlerWithMap is resolved at run time (map_handlers_init): the 2010 framework
       (E90 C13, B1009) does not have it. */
    void addHandler(unsigned, unsigned, const Delegate<bool, const Parcel&, void, void, void>&);
    void updateModel(unsigned, const char*);
    void updateModel(unsigned, const BasicString<unsigned short>&);
    void triggerEvent(unsigned);
    void setProperty(unsigned component, unsigned property, const Parcel&);
private:
    unsigned int reserved[128];   /* deliberately oversized (native layout >= 268 B) */
};
}

#include "aap_paths.h"

/* QNX 6.3 libc (no C++ runtime headers available for this target). */
extern "C" {
int open(const char*, int, ...);
int write(int, const void*, unsigned int);
int close(int);
int read(int, void*, unsigned int);
int unlink(const char*);
int mkdir(const char*, int);
int access(const char*, int);
struct timespec { long tv_sec; long tv_nsec; };
int clock_gettime(int, struct timespec*);
int nanosleep(const struct timespec*, struct timespec*);
unsigned int sleep(unsigned int);
int pthread_create(int*, const void*, void* (*)(void*), void*);
int pthread_detach(int);
int pthread_join(int, void**);
int pthread_self(void);
int pthread_mutex_init(void*, const void*);
int pthread_mutex_lock(void*);
int pthread_mutex_unlock(void*);
void* dlopen(const char*, int);
void* dlsym(void*, const char*);
int spawnl(int, const char*, const char*, ...);
int waitpid(int, int*, int);
int kill(int, int);
int shm_open(const char*, int, ...);
void* mmap(void*, unsigned int, int, int, int, long);
int* __get_errno_ptr(void);
}
#define errno (*__get_errno_ptr())
#define ECHILD 10
#define EINTR 4
#define P_NOWAIT 1
#define WNOHANG 0x0040
#define O_WRONLY 0x0001
#define O_APPEND 0x0008
#define O_CREAT  0x0100
#define O_TRUNC  0x0200

typedef char pointer_must_be_32_bits[sizeof(void*) == 4 ? 1 : -1];
typedef bmw::Delegate<bool, const bmw::Parcel&, void, void, void> Handler;
typedef char delegate_must_be_two_words[sizeof(Handler) == 8 ? 1 : -1];

/* IDs must match AAPlugin.xml. 185 and 204 keep their numbers from the first release
 * but have new jobs (185 was Logs, 204 the toolbar Back button of the AA page). */
enum {
    ACTION_BACK_MAIN = 3,          /* hmiAction -> page 10 */
    ACTION_CONNECT = 181, ACTION_ZOOM = 185, ACTION_LOGS = 204, ACTION_DISCONNECT = 187,
    ACTION_AUDIO = 189, ACTION_AUTO = 191,
    MODEL_STATUS = 182,            /* connection status text (kept, no label on the page) */
    MODEL_SCREEN = 186,
    BTN_DISCONNECT = 15,           /* AAPlugin.xml button id of Disconnect */
    MODEL_BTN_FIRST = 240,         /* 240..245: button labels, same order as kBtnText */            /* "Screen: <mode>[ | Logs ON]" line */
    PAGE_MAIN = 10, PAGE_MAIN_FIRST = 11,
    AA_SCREEN = 210, AA_KEYS = 211,
    EVENT_OPEN_AA = 202, EVENT_MAIN = 206
};

/* ---------------- small helpers (no printf in the plugin) ---------------- */
static unsigned int put_int(char* buf, unsigned int pos, int v) {
    char tmp[12]; unsigned int n = 0;
    unsigned int u = v < 0 ? (unsigned int)(-v) : (unsigned int)v;
    if (v < 0) buf[pos++] = '-';
    do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    while (n) buf[pos++] = tmp[--n];
    return pos;
}
static unsigned int put_str(char* buf, unsigned int pos, const char* s) {
    while (*s) buf[pos++] = *s++;
    return pos;
}
static unsigned int str_eq(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
static void copy_str(char* to, const char* from, unsigned cap) {
    unsigned i = 0; for (; from && from[i] && i + 1 < cap; ++i) to[i] = from[i]; to[i] = 0;
}
static long mono_ms() {
    struct timespec t; clock_gettime(2 /* CLOCK_MONOTONIC */, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}
static int file_exists(const char* p) { return access(p, 0) == 0; }

/* ---------------- logging: only while logs.on exists ---------------- */
static volatile int g_logs = 0;
static int alog(const char* s) {
    if (!g_logs) return 1;
    int f = open(AAP_LOGDIR "/plugin.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (f < 0) return 1;
    {   /* time stamp (monotonic, s.ms): leaving AA took ~10 s, which step? */
        unsigned long ms = (unsigned long)mono_ms();
        char p[24]; int k = 0; char d[12]; int m = 0; unsigned long s0 = ms / 1000UL;
        do { d[m++] = (char)('0' + s0 % 10); s0 /= 10; } while (s0);
        while (m) p[k++] = d[--m];
        p[k++] = '.'; p[k++] = (char)('0' + ms % 1000 / 100); p[k++] = (char)('0' + ms % 100 / 10); p[k++] = (char)('0' + ms % 10); p[k++] = ' ';
        write(f, p, k);
    }
    unsigned n = 0; while (s[n]) ++n;
    write(f, s, n); write(f, "\n", 1); close(f);
    return 1;
}
static void alog_val(const char* tag, int value) {
    if (!g_logs) return;
    char b[112]; unsigned n = put_str(b, 0, tag); n = put_str(b, n, "="); n = put_int(b, n, value); b[n] = 0; alog(b);
}

/* ---------------- UI: serialise worker-thread updates ---------------- */
static bmw::PluginApp* g_app = 0;
static unsigned long g_ui_mtx[16];
static volatile int g_ui_ready = 0;
static int g_hmi_tid = -1;
struct UiGuard {
    int locked;
    UiGuard() : locked(0) { if (g_ui_ready && pthread_self() != g_hmi_tid) { pthread_mutex_lock(g_ui_mtx); locked = 1; } }
    ~UiGuard() { if (locked) pthread_mutex_unlock(g_ui_mtx); }
};
#include "aap_i18n.h"
/* Every model text goes out translated (English texts are the keys, see aap_i18n.h).
 * Texts are UTF-8. updateModel(unsigned, const char*) widens each byte as Latin-1, so
 * they are sent as UTF-16 through updateModel(unsigned, const BasicString<ushort>&)
 * (approach from PR #38 by 0lfu). The BasicString<ushort> constructor/destructor come
 * from dlsym; without them the char* call gets Latin-1 bytes (the accents of
 * es/de/fr/it/nl/pt still show) and '?' for anything else. */
typedef void (*U16Ctor)(void*, const unsigned short*);
typedef void (*U16Dtor)(void*);
static struct { U16Ctor ctor; U16Dtor dtor; } g_u16;   /* .bss: 0 until u16_init() */
static unsigned utf8_next(const unsigned char** pp) {
    const unsigned char* p = *pp; unsigned c = *p++;
    if (c >= 0xc0u && c < 0xe0u && (p[0] & 0xc0u) == 0x80u) { c = ((c & 0x1fu) << 6) | (p[0] & 0x3fu); p += 1; }
    else if (c >= 0xe0u && c < 0xf0u && (p[0] & 0xc0u) == 0x80u && (p[1] & 0xc0u) == 0x80u) {
        c = ((c & 0x0fu) << 12) | ((p[0] & 0x3fu) << 6) | (p[1] & 0x3fu); p += 2;
    } else if (c >= 0x80u) c = '?';
    *pp = p; return c;
}
static void u16_init() {
    void* self = dlopen(0, 2);
    if (self) {
        g_u16.ctor = (U16Ctor)dlsym(self, "_ZN3bmw11BasicStringItEC1EPKt");
        g_u16.dtor = (U16Dtor)dlsym(self, "_ZN3bmw11BasicStringItED1Ev");
    }
}
static void ui(bmw::PluginApp* a, unsigned m, const char* v) {
    v = tr(v);
    const unsigned char* p = reinterpret_cast<const unsigned char*>(v ? v : "");
    if (g_u16.ctor && g_u16.dtor) {
        unsigned short w[200]; unsigned n = 0;
        while (*p && n + 1 < sizeof w / sizeof w[0]) w[n++] = (unsigned short)utf8_next(&p);
        w[n] = 0;
        unsigned ws[4] = {0, 0, 0, 0};          /* bmw::BasicString<unsigned short> (one pointer) */
        g_u16.ctor(ws, w);
        { UiGuard g; a->updateModel(m, *reinterpret_cast<const bmw::BasicString<unsigned short>*>(ws)); }
        g_u16.dtor(ws);
        return;
    }
    char b[200]; unsigned n = 0;
    while (*p && n + 1 < sizeof b) { unsigned c = utf8_next(&p); b[n++] = (char)(c <= 0xffu ? c : '?'); }
    b[n] = 0;
    UiGuard g; a->updateModel(m, b);
}
static int spawn(void* (*fn)(void*)) {
    int tid = 0; int rc = pthread_create(&tid, 0, fn, 0);
    if (rc == 0) pthread_detach(tid);
    return rc;
}
static const char* snap(const char* src, char* buf, unsigned int cap) {
    unsigned int i = 0;
    if (src) for (; i + 1 < cap && src[i]; ++i) buf[i] = src[i];
    buf[i] = 0; return buf;
}
static void status_line(bmw::PluginApp* app);
static void language_activate(bmw::PluginApp* app);
static void add(bmw::PluginApp* app, unsigned id, bool (*stub)(void*, const bmw::Parcel&)) {
    Handler h; h.object = app; h.stub = stub; app->addHandler(id, h);
}

/* ---------------- libcicaa (AA protocol) ---------------- */
typedef int (*fn_int)(void);
typedef const char* (*fn_str)(void);
typedef int (*fn_input)(int, int, int);
typedef void (*fn_void)(void);
static fn_int g_aa_start = 0, g_aa_busy = 0, g_aa_proj = 0;
static fn_str g_aa_status = 0, g_aa_result = 0;
static fn_input g_aa_input = 0;
typedef void (*fn_vint)(int);
static fn_vint g_aa_mic_hold = 0;          /* libcicaa: hold the car microphone while AA is shown */
static fn_int g_aa_speech_want = 0;        /* libcicaa: 1 = audio connection 0x31 needed */
static fn_int g_aa_lost = 0;               /* libcicaa: last session broke (optional export) */
/* Reconnect after a broken session (issue 45), also with Autoconnect off: attempts left, and
 * whether AA was off screen when it broke (then it comes back in the background). */
static volatile int g_recover_n = 0, g_recover_hidden = 0;
static volatile int g_user_off = 0;        /* Disconnect pressed: no autoconnect until Connect */
static fn_void g_aa_project = 0;
static volatile int g_aa_polling = 0;
static volatile int g_live_disp = 0;      /* AA video on screen */
static volatile int g_live_user = 0;      /* user wants AA on screen */
static volatile int g_focus_left = 0;     /* AA display was left by a focus loss (MENU, PDC...) */
/* Camera guard (issues 47, 31): HmiMain's own video (reverse camera / PDC view) on the sink. */
static int g_cam_view = 0, g_cam_resume = 0;
static long g_cam_gone_ms = 0;
static void auto_request(int command);
static volatile int g_park_want = 0;
static void park_tick(bmw::PluginApp* app);
static long g_live_disp_ms = 0;

/* ---------------- iDrive -> Android keycodes ---------------- */
/* TerminalUI (car-verified): field11 low16 = key, high16 = detents; field12 != 0 = down.
 * CIC keys: 8 push, 9 north, 10 south, 11 west, 12 east, 13/14 rotary, 2 back. */
static unsigned short g_keymap[64];
static void keymap_load() {
    for (int i = 0; i < 64; ++i) g_keymap[i] = 0;
    g_keymap[2] = 4;  g_keymap[8] = 23;                       /* BACK, DPAD_CENTER */
    g_keymap[9] = 19; g_keymap[10] = 20; g_keymap[11] = 21; g_keymap[12] = 22;   /* DPAD up/down/left/right */
    int f = open(AAP_KEYMAP, 0);
    if (f < 0) return;
    char b[512]; int n = read(f, b, sizeof b - 1); close(f);
    if (n <= 0) return;
    b[n] = 0;
    int vals[2], k = 0, v = 0, in = 0;
    for (int i = 0; i <= n; ++i) {
        char c = b[i];
        if (c >= '0' && c <= '9') { v = v * 10 + (c - '0'); in = 1; continue; }
        if (in) { vals[k++] = v; v = 0; in = 0; }
        if (k == 2) { if (vals[0] < 64) g_keymap[vals[0]] = (unsigned short)vals[1]; k = 0; }
        if (c == '\n') k = 0;
    }
}
static void aa_forward_key(const unsigned* v, unsigned valid) {
    if (!g_live_disp || !g_aa_input || !(valid & (1u << 11))) return;
    unsigned key = v[11] & 0xffff, steps = v[11] >> 16; if (!steps) steps = 1;
    unsigned f12 = (valid & (1u << 12)) ? v[12] : 1;
    int down = f12 != 0;
    if (g_logs) {
        char b[80]; unsigned n = put_str(b, 0, "KEY "); n = put_int(b, n, (int)key);
        n = put_str(b, n, " steps="); n = put_int(b, n, (int)steps); n = put_str(b, n, " down="); n = put_int(b, n, down); b[n] = 0; alog(b);
    }
    if (key == 13) g_aa_input(CICAA_IN_REL, 65536, (int)steps);          /* rotary clockwise */
    else if (key == 14) g_aa_input(CICAA_IN_REL, 65536, -(int)steps);    /* rotary counter-clockwise */
    else if (key < 64 && g_keymap[key]) g_aa_input(CICAA_IN_KEY, g_keymap[key], down);
}
typedef bmw::Map<unsigned, bmw::Variant> KeyMap;
typedef bmw::Delegate<bool, const KeyMap&, void, void, void> KeyHandler;
static void key_dispatch(int focus, const unsigned* values, unsigned valid);
static void key_sample(int focus, const KeyMap* map) {
    unsigned values[16], valid = 0;
    for (unsigned i = 0; i < 16; ++i) values[i] = 0;
    /* const getAssocAt returns an existing node; Variant is node+12. Types 16/19 verified. */
    if (map && reinterpret_cast<const unsigned*>(map)[1] != 0) {
        for (unsigned i = 0; i < 16; ++i) {
            unsigned hash = 0;
            const unsigned char* node = static_cast<const unsigned char*>(map->getAssocAt(i, hash));
            if (!node) continue;
            const bmw::Variant* value = reinterpret_cast<const bmw::Variant*>(node + 12);
            const unsigned* container = *reinterpret_cast<const unsigned* const*>(value);
            if (!container) continue;
            unsigned type = value->type();
            if (type == 16 || type == 19) {
                values[i] = type == 19 ? reinterpret_cast<const unsigned char*>(container)[4] : container[1];
                if ((i == 11 && type == 16) || ((i == 12 || i == 13) && type == 19)) valid |= 1u << i;
            }
        }
    }
    key_dispatch(focus, values, valid);
}
static void key_dispatch(int focus, const unsigned* values, unsigned valid) {
    if (!focus) {
        /* First key on the (empty) AA page after a focus loss: bring the picture back
           instead of sending the key to the phone (fallback for the focus path below). */
        if (g_focus_left && !g_live_user && g_aa_polling) { g_live_user = 1; g_focus_left = 0; alog("key -> resume AA display"); return; }
        aa_forward_key(values, valid);
        return;
    }
    /* Camera guard: reverse gear moves the focus to HmiMain's camera / PDC view and back. Those
       page events are held back while the view is on screen and 2 s after it, so the AA
       display is neither closed under the camera nor left closed after it (issues 47, 31). */
    if (g_cam_view || (g_cam_gone_ms && (unsigned long)(mono_ms() - g_cam_gone_ms) < 2000UL)) { alog("camera guard: page event held back"); return; }
    /* MENU / leaving our page while AA is shown -> back to the car UI (AA keeps running).
       Applied 1.5 s later by cam_tick(), unless the camera view shows up meanwhile. */
    if (g_live_disp) {
        /* Car 2026-12-13: held 1.5 s, then applied by an HMI tick queued behind HmiMain's own
           menu transition: 6.8 s from MENU to the menu. Hiding (fast switch) is cheap and
           undone by "focus back", so it is done here at once (this handler runs on the HMI
           thread, as park_tick does). Reverse camera: cam_tick() still takes over. */
        if ((unsigned long)(mono_ms() - g_live_disp_ms) > 2000UL) {
            g_live_user = 0; g_focus_left = 1; g_park_want = 1;
            alog("focus lost -> AA hidden at once");
            park_tick(0);              /* park branch does not use app */
        }
        return;
    }
    /* Focus came back to the AA page (end of PDC/reverse camera, BACK from the menu, an
       OPTION overlay closed...): resume the display by itself, the session never stopped. */
    if (g_focus_left && g_aa_polling) { g_focus_left = 0; g_live_user = 1; alog("focus back -> resume AA display"); }
}
static bool onKeys(void*, const KeyMap& map) { key_sample(0, &map); return false; }
static bool onFocus(void*, const KeyMap& map) { key_sample(1, &map); return false; }

/* ======================= native HMI video route ======================= */
#include "iba_state.h"
#include "iba_firmware.h"
#include "iba_marshal.h"
#include "iba_profiles.h"
/* HmiMain build profile (iba_profiles.h). 0 until iba_profile_select() found one;
 * until then iba_a() returns the E9x address unchanged. */
static const IbaProfile* g_iba_profile = 0;
static int g_iba_profile_done = 0;
static unsigned long iba_xlat(const IbaProfile* p, unsigned long a) {
    for (unsigned i = 0; p && i < p->nxlat; ++i) if (p->xlat[i].from == a) return p->xlat[i].to;
    return a;
}
static unsigned long iba_a(unsigned long a) { return iba_xlat(g_iba_profile, a); }
static int iba_sig_ok(const IbaProfile* p, unsigned long a, const unsigned char* bytes) {
    for (unsigned i = 0; i < p->nfix; ++i) if (p->fix[i].from == a) { bytes = p->fix[i].bytes; break; }
    const unsigned char* code = (const unsigned char*)iba_xlat(p, a);
    for (unsigned j = 0; j < 32; ++j) if (code[j] != bytes[j]) return 0;
    return 1;
}
/* First profile whose anchors and marshal fingerprints all match the running HmiMain. */
static void put_file(const char* path, const char* text);
static const IbaProfile* iba_profile_select() {
    if (g_iba_profile_done) return g_iba_profile;
    g_iba_profile_done = 1;
    for (unsigned p = 0; p < IBA_N(kIbaProfiles); ++p) {
        const IbaProfile* pr = &kIbaProfiles[p];
        int bad = 0;
        for (unsigned i = 0; !bad && i < IBA_N(kIbaAnchors); ++i) bad = !iba_sig_ok(pr, kIbaAnchors[i].address, kIbaAnchors[i].bytes);
        for (unsigned i = 0; !bad && i < IBA_N(kIbaMarshalSigs); ++i) bad = !iba_sig_ok(pr, kIbaMarshalSigs[i].address, kIbaMarshalSigs[i].bytes);
        if (!bad) { g_iba_profile = pr; put_file(AAP_HMI_PROFILE, pr->name); return pr; }
    }
    put_file(AAP_HMI_PROFILE, "UNKNOWN");   /* installer then copies the flash to the stick */
    return 0;
}
static int auto_busy_control();
static void auto_tick(bmw::PluginApp*);
static int auto_is_shutdown();
static void auto_fail_control(const char*);
static const char* volatile g_iba_msg = "";
static void iba_ui(bmw::PluginApp*, const char* s) { g_iba_msg = s; alog(s); }
static IbaState g_iba;
static unsigned long g_iba_target[5];   /* CDelegateTarget: vptr + 16-byte list */
static int g_iba_target_live = 0, g_iba_checked = 0;
static int g_iba_tid = -1;
static int g_iba_sig_bad = 0;
static void *g_iba_cm = 0, *g_iba_aux = 0, *g_iba_vcm = 0, *g_iba_sink = 0;
static void* g_iba_mgr = 0;
static unsigned g_iba_sequence = 0;
static unsigned char g_iba_alpha = 0;
static int g_iba_layer = 0, g_iba_source_changed = 0, g_iba_previous_source = 0;
static int g_iba_suspended = 0;
static short g_iba_rect[2][4];
static int g_iba_restore_sent = 0, g_iba_restore_failed = 0;
static const char* const kIbaNames[] = {"check", "request audio C4", "select file",
 "connect video 8->1", "start video", "show layer", "stop video",
 "disconnect video", "release audio", "waiting for ACK", "video running", "finished", "failed"};
/* HmiMain LayerToolkit helper (enable layer 26), as the factory USB player uses it. */
static const unsigned long kLayerHelper = 0x08add9d4UL;
static void* iba_off(void* p, unsigned n) { return (char*)p + n; }
static int iba_before(const char* tag) {
    if (g_logs) { char b[112]; unsigned n = put_str(b, 0, "BEFORE "); n = put_str(b, n, tag); b[n] = 0; alog(b); }
    if (pthread_self() != g_iba_tid) { g_iba.failed = 1; return 0; }
    return 1;
}
static int iba_event(IbaOp op, unsigned h, int ok) {
    if (pthread_self() != g_iba_tid) { g_iba_suspended = 1; return 0; }
    int accepted = g_iba.ack(op, h, ok);
    if (accepted) { alog_val(kIbaNames[op], ok); }
    return accepted;
}
static void iba_audio_ack(void*, unsigned short h) { iba_event(IBA_AUDIO, h, 1); }
static void iba_audio_err(void*, unsigned short h, unsigned char) { iba_event(IBA_AUDIO, h, 0); }
static void iba_release_ack(void*, unsigned short h) { iba_event(IBA_RELEASE, h, 1); }
static void iba_release_err(void*, unsigned short h, unsigned char) { iba_event(IBA_RELEASE, h, 0); }
static void iba_file_ack(void*) {}
static void iba_file_err(void*, unsigned char) {}
static void iba_conn_ack(void*, unsigned short h, int src, int sink) { if (src == 8 && sink == 1) iba_event(IBA_CONNECT, h, 1); }
static void iba_conn_err(void*, unsigned short h, unsigned char) { iba_event(IBA_CONNECT, h, 0); }
static void iba_disconn_ack(void*, unsigned short h, int src, int sink) { if (src == 8 && sink == 1) iba_event(IBA_DISCONNECT, h, 1); }
static void iba_disconn_err(void*, unsigned short h, unsigned char) { iba_event(IBA_DISCONNECT, h, 0); }
static void iba_start_ack(void*, unsigned short h) { iba_event(IBA_START, h, 1); }
static void iba_start_err(void*, unsigned short h, unsigned char) { iba_event(IBA_START, h, 0); }
static void iba_stop_ack(void*, unsigned short h) { iba_event(IBA_STOP, h, 1); }
static void iba_stop_err(void*, unsigned short h, unsigned char) { iba_event(IBA_STOP, h, 0); }
static void iba_deck(void*, void*) {}
static int iba_signatures() {
    const IbaProfile* pr = iba_profile_select();
    if (!pr) {   /* report the first anchor that differs from the E9x build */
        for (unsigned i = 0; i < IBA_N(kIbaAnchors); ++i)
            if (!iba_sig_ok(&kIbaProfiles[0], kIbaAnchors[i].address, kIbaAnchors[i].bytes)) {
                g_iba_sig_bad = (int)kIbaAnchors[i].address; alog_val("SIGNATURE_MISMATCH", g_iba_sig_bad); break;
            }
        return 0;
    }
    if (g_logs) { char b[112]; unsigned n = put_str(b, 0, "HmiMain profile "); n = put_str(b, n, pr->name); b[n] = 0; alog(b); }
    return 1;
}
static int iba_list(void* proxy, unsigned offset, void* cb, int property = 0) {
    typedef int (*AddListener)(void*, void*, void*, unsigned);
    if (!iba_before("register listener")) return 0;
    return ((AddListener)(property ? iba_a(0x082c2268UL) : iba_a(0x082c2148UL)))(iba_off(proxy, offset), g_iba_target, cb, 0);
}
static int iba_check(bmw::PluginApp* app) {
    if (g_iba_checked) return g_iba.ready;
    if (g_iba_tid == -1) g_iba_tid = pthread_self();
    g_iba_checked = 1;
    if (!iba_before("firmware check")) { iba_ui(app, "Wrong HMI thread"); return 0; }
    if (!iba_signatures()) { iba_ui(app, "Different HmiMain: not compatible"); return 0; }
    typedef void* (*Factory)(unsigned);
    typedef void (*Ctor)(void*);
    ((Ctor)iba_a(0x08201c58UL))(g_iba_target); g_iba_target_live = 1;
    g_iba_cm = ((Factory)iba_a(0x08b9d1b0UL))(0);
    g_iba_aux = ((Factory)iba_a(0x08b64d18UL))(38);
    g_iba_vcm = ((Factory)iba_a(0x08ce0fc4UL))(1);
    g_iba_sink = ((Factory)iba_a(0x08ce328cUL))(1);
    if (!(g_iba_cm && g_iba_aux && g_iba_vcm && g_iba_sink)) { iba_ui(app, "CIC video services missing"); return 0; }
    if (*(unsigned long*)iba_off(g_iba_cm, 0x6c8) != iba_a(0x0920cbbcUL) ||
        *(unsigned long*)iba_off(g_iba_vcm, 0x6c8) != iba_a(0x092276c0UL) ||
        *(unsigned long*)iba_off(g_iba_vcm, 0x760) != iba_a(0x0922767cUL) ||
        *(unsigned long*)iba_off(g_iba_aux, 0x1de4) != iba_a(kIbaSelectVtable) ||
        *(unsigned long*)iba_off(g_iba_sink, 0xa48) != iba_a(kIbaStartVtable)) { iba_ui(app, "Unexpected service layout"); return 0; }
#define IBA_LIST(p, o, f) if (!iba_list(p, o, (void*)&f)) { iba_ui(app, "Could not register listener"); return 0; }
    IBA_LIST(g_iba_cm, 0x754, iba_audio_ack)
    IBA_LIST(g_iba_cm, 0x6f4, iba_audio_err)
    IBA_LIST(g_iba_cm, 0x7ec, iba_release_ack)
    IBA_LIST(g_iba_cm, 0x78c, iba_release_err)
    IBA_LIST(g_iba_aux, 0x1e70, iba_file_ack)
    IBA_LIST(g_iba_aux, 0x1e04, iba_file_err)
    if (!iba_list(g_iba_aux, 0xde0, (void*)&iba_deck, 1) ||
        !iba_list(g_iba_sink, 0x748, (void*)&iba_deck, 1) ||
        !iba_list(g_iba_sink, 0x7c8, (void*)&iba_deck, 1) ||
        !iba_list(g_iba_sink, 0xc80, (void*)&iba_deck, 1) ||
        !iba_list(g_iba_sink, 0xb78, (void*)&iba_deck, 1) ||
        !iba_list(g_iba_sink, 0xbfc, (void*)&iba_deck, 1) ||
        !iba_list(g_iba_vcm, 0x7f8, (void*)&iba_deck, 1)) { iba_ui(app, "Property subscription failed"); return 0; }
    IBA_LIST(g_iba_vcm, 0x754, iba_conn_ack)
    IBA_LIST(g_iba_vcm, 0x6f4, iba_conn_err)
    IBA_LIST(g_iba_vcm, 0x7ec, iba_disconn_ack)
    IBA_LIST(g_iba_vcm, 0x78c, iba_disconn_err)
    IBA_LIST(g_iba_sink, 0xad4, iba_start_ack)
    IBA_LIST(g_iba_sink, 0xa74, iba_start_err)
    IBA_LIST(g_iba_sink, 0xb6c, iba_stop_ack)
    IBA_LIST(g_iba_sink, 0xb0c, iba_stop_err)
#undef IBA_LIST
    g_iba.checked(); alog("CHECK_OK"); return 1;
}
static unsigned iba_handle() {
    typedef unsigned short (*Role)();
    unsigned h = ((((Role)iba_a(0x08d6ebbcUL))() & 0xffffU) << 4) | 0xf000U;
    return (h + (g_iba_sequence++ & 15U)) & 0xffffU;
}
static int iba_idle_sink() {
    typedef int (*Get)(void*, int*); int source = -1;
    if (!iba_before("read current video source")) return 0;
    typedef int (*ValidSource)(void*);
    if (!((ValidSource)iba_a(0x08d1ae64UL))(iba_off(g_iba_sink, 0xc80))) return 0;
    int rc = ((Get)iba_a(0x08ce4890UL))(iba_off(g_iba_sink, 0xc80), &source);
    alog_val("current source", source);
    int own = g_iba.result[IBA_CONNECT] == 1;
    if (!rc || (source != 0 && !(own && source == 8))) { iba_ui(g_app, "Video screen busy with another source"); return 0; }
    typedef int (*Valid)(void*);
    typedef int (*Table)(void*, int, int*);
    void* table = iba_off(g_iba_vcm, 0x7f8);
    if (!((Valid)iba_a(0x08d1ae64UL))(table)) return 0;
    int connected = -1;
    if (!((Table)iba_a(0x08ce160cUL))(table, 1, &connected) || connected != (own ? 8 : 0)) {
        /* car: connect ACK but table stays 0 until video starts; only that case continues */
        if (!(own && connected == 0 && source == 0)) { iba_ui(g_app, "Unexpected video table"); return 0; }
    }
    if (!own) g_iba_previous_source = source;
    return 1;
}
static int iba_rect_valid(unsigned offset) {
    typedef int (*Valid)(void*);
    return ((Valid)iba_a(0x08d1ae64UL))(iba_off(g_iba_sink, offset)) != 0;
}
static int iba_snapshot_rect() {
    if (!iba_before("snapshot rectangles")) return 0;
    if (!iba_rect_valid(0xb78) || !iba_rect_valid(0xbfc)) return 0;
    for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j)
        g_iba_rect[i][j] = ((short*)iba_off(g_iba_sink, (i ? 0xbfc : 0xb78) + 124))[j];
    return 1;
}
static int g_dsp_pid = 0;
static int g_dsp_attempted = 0;
/* Screen mode (Zoom Mode button), stored as files so it survives a CIC restart:
 *   none      -> 0 Normal:      720x360 area shown 960x480 at x 256, CIC menu/arcs visible
 *   center.on -> 1 Centred:     same size centred (x 160), CIC menu hidden, black sides
 *   zoom.on   -> 2 Left:        same size at the left edge
 *   right.on  -> 3 Right:       same size at the right edge
 *   wide.on   -> 4 Stretched:   stretched to the full 1280 px width (distorted)
 *   full.on   -> 5 Full screen: the phone draws an 8:3 area (full_video.txt "80 210 116 topleft"
 *                -> 720x270 in the top-left corner) that is scaled to 1280x480 without
 *                distortion (full_geom.txt). 720 px is the widest the DSP shows of the 800x480
 *                stream, so this is the sharpest full-screen picture. The phone takes a new
 *                area only at connection time: switching into or out of it ends the session
 *                (like Switch Audio) and autoconnect starts the next one.
 * The CIC menu layer is hidden in every mode except Normal. */
enum { MODE_NORMAL, MODE_CENTRED, MODE_LEFT, MODE_RIGHT, MODE_STRETCHED, MODE_FULL, MODE_COUNT };
static int screen_mode() {
    if (file_exists(AAP_FULL_ON)) return MODE_FULL;
    if (file_exists(AAP_WIDE_ON)) return MODE_STRETCHED;
    if (file_exists(AAP_RIGHT_ON)) return MODE_RIGHT;
    if (file_exists(AAP_ZOOM_ON)) return MODE_LEFT;
    return file_exists(AAP_CENTER_ON) ? MODE_CENTRED : MODE_NORMAL;
}
static void put_file(const char* path, const char* text) {
    int f = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f >= 0) { unsigned n = 0; while (text[n]) ++n; write(f, text, n); close(f); }
}
static unsigned num_put(char* b, unsigned n, unsigned v) {
    char t[12]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) b[n++] = t[--k];
    return n;
}
/* Full screen on: full_video.txt + full_geom.txt from fullscreen.txt ("margin_w margin_h dpi")
 * or the built-in 80 210 116; off: both removed. They take precedence over the user's
 * video.txt / geom.txt, which are never touched. */
static void full_files(int on) {
    if (!on) { unlink(AAP_FULL_VIDEO); unlink(AAP_FULL_GEOM); return; }
    unsigned v[3] = {AAP_FULL_MARGINS}, t[3] = {0, 0, 0}; int k = 0;
    int f = open(AAP_FULL_TXT, 0);
    if (f >= 0) {
        char b[64]; int n = read(f, b, sizeof b - 1); close(f);
        for (int i = 0; i < n && k < 3; ++i) {
            if (b[i] < '0' || b[i] > '9') continue;
            while (i < n && b[i] >= '0' && b[i] <= '9') t[k] = t[k] * 10 + (unsigned)(b[i++] - '0');
            ++k;
        }
        if (k >= 2 && t[0] <= 600 && t[1] <= 320) { v[0] = t[0]; v[1] = t[1]; }
        if (k >= 3 && t[2] >= 60 && t[2] <= 400) v[2] = t[2];
    }
    char b[64]; unsigned n = 0;
    n = num_put(b, n, v[0]); b[n++] = ' '; n = num_put(b, n, v[1]); b[n++] = ' '; n = num_put(b, n, v[2]);
    n = put_str(b, n, " topleft\n"); b[n] = 0;
    put_file(AAP_FULL_VIDEO, b);
    n = put_str(b, 0, "0 0 "); n = num_put(b, n, 800 - v[0]); b[n++] = ' '; n = num_put(b, n, 480 - v[1]);
    n = put_str(b, n, " 0 0 1280 480\n"); b[n] = 0;
    put_file(AAP_FULL_GEOM, b);
}
static void screen_mode_next() {
    static const char* const kFile[MODE_COUNT] = {0, AAP_CENTER_ON, AAP_ZOOM_ON, AAP_RIGHT_ON, AAP_WIDE_ON, AAP_FULL_ON};
    int old = screen_mode(), m = (old + 1) % MODE_COUNT;
    unlink(AAP_CENTER_ON); unlink(AAP_ZOOM_ON); unlink(AAP_RIGHT_ON); unlink(AAP_WIDE_ON); unlink(AAP_FULL_ON);
    if (m) { int f = open(kFile[m], O_WRONLY | O_CREAT | O_TRUNC, 0644); if (f >= 0) close(f); }
    if ((old == MODE_FULL) != (m == MODE_FULL)) {
        full_files(m == MODE_FULL);
        if (g_aa_busy && g_aa_busy() && g_aa_input) { g_aa_input(CICAA_IN_BYEBYE, 0, 0); alog("Full screen changed: new session"); }
    }
}
static void geom_load(short* g) {
    static const short def[MODE_COUNT][8] = {AAP_GEOM_NORMAL, AAP_GEOM_CENTRED, AAP_GEOM_LEFT, AAP_GEOM_RIGHT, AAP_GEOM_STRETCHED, AAP_GEOM_FULL};
    int m = screen_mode();
    for (int i = 0; i < 8; ++i) g[i] = def[m][i];
    /* Full screen: full_geom.txt; otherwise geom.txt (optional, e.g. with video.txt on an E60)
       replaces the built-in geometry */
    int f = open(m == MODE_FULL ? AAP_FULL_GEOM : AAP_GEOM_TXT, 0);
    if (f < 0) return;
    char b[80]; int n = read(f, b, sizeof b - 1); close(f);
    if (n <= 0) return;
    b[n] = 0; int k = 0, v = 0, neg = 0, in = 0; short t[8];
    for (int i = 0; i <= n && k < 8; ++i) {
        char c = b[i];
        if (c >= '0' && c <= '9') { v = v * 10 + (c - '0'); in = 1; }
        else if (c == '-' && !in) neg = 1;
        else if (in) { t[k++] = (short)(neg ? -v : v); v = 0; neg = 0; in = 0; }
    }
    if (k == 8) for (int i = 0; i < 8; ++i) g[i] = t[i];
}
static int iba_apply_geometry(bmw::PluginApp*) {
    /* The BMW DVD service never publishes norm/format here (we feed the DSP ourselves):
     * native PAL geometry is the fallback if the scaler refuses the AA rectangle. */
    typedef void* (*Factory)(); typedef int (*Geometry)(void*, short, short, short, short*);
    if (!iba_before("geometry")) return 0;
    void* defs = ((Factory)iba_a(0x08938a00UL))(); if (!defs) return 0;
    short native[2][4];
    int ok = ((Geometry)iba_a(0x08938b60UL))(defs, 1, 0, 0, native[0]) && ((Geometry)iba_a(0x08938b60UL))(defs, 2, 0, 0, native[1]);
    short g[8]; geom_load(g);
    typedef int (*Rect)(void*, short, short, short, short);
    int okin = ((Rect)iba_a(0x08ce4408UL))(iba_off(g_iba_sink, 0xb78), g[0], g[1], g[2], g[3]);
    int okout = okin && ((Rect)iba_a(0x08ce464cUL))(iba_off(g_iba_sink, 0xbfc), g[4], g[5], g[6], g[7]);
    if (!okout) {
        alog("AA geometry refused -> native DVD window");
        if (!ok) return 0;
        if (!((Rect)iba_a(0x08ce4408UL))(iba_off(g_iba_sink, 0xb78), native[0][0], native[0][1], native[0][2], native[0][3])) return 0;
        if (!((Rect)iba_a(0x08ce464cUL))(iba_off(g_iba_sink, 0xbfc), native[1][0], native[1][1], native[1][2], native[1][3])) return 0;
    }
    return 1;
}
static int iba_route_ours(bmw::PluginApp* app) {
    typedef int (*Valid)(void*); typedef int (*Get)(void*, int*); typedef int (*Table)(void*, int, int*);
    void* src = iba_off(g_iba_sink, 0xc80); void* table = iba_off(g_iba_vcm, 0x7f8);
    if (!((Valid)iba_a(0x08d1ae64UL))(src) || !((Valid)iba_a(0x08d1ae64UL))(table)) { iba_ui(app, "Waiting for video route"); return 0; }
    int current = -1, connection = -1;
    if (!((Get)iba_a(0x08ce4890UL))(src, &current) || !((Table)iba_a(0x08ce160cUL))(table, 1, &connection)) return 0;
    int own_table_lag = connection == 0 && g_iba.result[IBA_CONNECT] == 1;
    if ((current != 0 && current != 8) || (connection != 8 && !own_table_lag)) { iba_ui(app, "Video route changed by another client"); return 0; }
    return 1;
}
static int iba_restore_sink(bmw::PluginApp* app) {
    if (!g_iba_source_changed) return 1;
    if (g_iba_restore_failed) { iba_ui(app, "Video restore failed; restart the CIC"); return 0; }
    typedef int (*SetSource)(void*, int, unsigned char);
    typedef int (*Rect)(void*, short, short, short, short);
    if (!g_iba_restore_sent) {
        if (!iba_route_ours(app)) return 0;
        if (!iba_before("restore sink")) return 0;
        g_iba_restore_sent = 1;
        for (unsigned i = 0; i < 2; ++i) {
            short* r = g_iba_rect[i];
            if (!((Rect)(i ? iba_a(0x08ce464cUL) : iba_a(0x08ce4408UL)))(iba_off(g_iba_sink, i ? 0xbfc : 0xb78), r[0], r[1], r[2], r[3])) { g_iba_restore_failed = 1; return 0; }
        }
        if (!((SetSource)iba_a(0x08ce48e0UL))(iba_off(g_iba_sink, 0xc80), g_iba_previous_source, 0)) { g_iba_restore_failed = 1; return 0; }
    }
    typedef int (*Get)(void*, int*); int source = -1;
    int rc = ((Get)iba_a(0x08ce4890UL))(iba_off(g_iba_sink, 0xc80), &source);
    if (!rc || source != g_iba_previous_source || !iba_rect_valid(0xb78) || !iba_rect_valid(0xbfc)) return 0;
    for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j)
        if (g_iba_rect[i][j] != ((short*)iba_off(g_iba_sink, (i ? 0xbfc : 0xb78) + 124))[j]) return 0;
    g_iba_source_changed = 0; alog("sink restored"); return 1;
}
/* cicaalive feeds the DM642 from its own process (never decoded in HmiMain). */
static int live_spawn() {
    unlink(AAP_STOP);
    if (!iba_before("spawn cicaalive")) return 0;
    /* argv[3] "c13": the 2010 C13 DSP (3.40) logs StartRefClk / first PTS at debug levels 30..60
       (E9x 4.05: 10), so cicaalive must raise the DSP debug level to see the clock start. */
    const char* dsp = g_iba_profile && g_iba_profile->xlat == kXlatC13 ? "c13" : "";
    g_dsp_pid = spawnl(P_NOWAIT, AAP_LIVE, AAP_LIVE, "live", g_logs ? AAP_LOGDIR "/cicaalive.log" : "", dsp, (char*)0);
    alog_val("cicaalive pid", g_dsp_pid);
    if (g_dsp_pid <= 0) { g_dsp_pid = 0; return 0; }
    return 1;
}
static int live_prepare(bmw::PluginApp* app) {
    if (!g_dsp_attempted) {
        g_dsp_attempted = 1;
        if (!live_spawn()) { g_iba.failed = 1; iba_ui(app, "Could not start cicaalive"); return 0; }
        return 0;   /* next tick shows the layer */
    }
    if (!g_dsp_pid) return 0;
    int status = 0; int r = waitpid(g_dsp_pid, &status, WNOHANG);
    int error = r < 0 ? errno : 0;
    if (r == 0) return 1;
    if (r < 0 && error != ECHILD) { if (error != EINTR) g_iba.failed = 1; return 0; }
    g_dsp_pid = 0; g_iba.failed = 1; iba_ui(app, "cicaalive ended before showing video"); return 0;
}
static int live_reap() {
    if (!g_dsp_pid) return 1;
    int f = open(AAP_STOP, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (f >= 0) close(f);
    int st = 0; int r = waitpid(g_dsp_pid, &st, WNOHANG);
    int error = r < 0 ? errno : 0;
    if (r < 0 && error != ECHILD) return 0;
    if (r == g_dsp_pid || r < 0) { g_dsp_pid = 0; alog_val("cicaalive exit status", st); return 1; }
    return 0;
}
/* The HMI menu (cid 256) sits above the video layer (cid 28): give the logical layer
 * whose cid is 256 alpha 0 while AA is shown (HMI then composes cid 28 only). */
typedef int (*LmgrShow)(int*, int, int);
static LmgrShow g_lmgr_show = 0;
static int g_menu_hidden = 0, g_menu_idx = -1, g_menu_hold_on = 0, g_menu_reasserts = 0;
static unsigned char g_menu_saved = 255;
static long g_menu_last = 0;
static int l1_cid() {
    static int c = -1;
    if (c < 0) {
        c = 28;   /* car 2026-12-13: {29} = black (cid 29 is the port's own displayable, not ours) */
        int f = open(AAP_DIR "/l1cid.txt", 0 /* O_RDONLY */);
        if (f >= 0) { char b[8]; int n = read(f, b, sizeof b - 1); close(f);
            if (n > 0) { int v = 0, i = 0; while (i < n && b[i] >= '0' && b[i] <= '9') v = v * 10 + (b[i++] - '0'); if (i && v > 0 && v < 0x1000) c = v; } }
    }
    return c;
}
static int text_ptr(unsigned long v) { return v >= 0x08000000UL && v < 0x09000000UL; }
static LmgrShow lmgr_show_fn() {
    if (g_lmgr_show) return g_lmgr_show;
    void* h = dlopen("libproject_qnxapp_collect_srvlayermanager_client.so", 2);
    if (!h) h = dlopen("/usr/lib/libproject_qnxapp_collect_srvlayermanager_client.so", 2);
    if (h) g_lmgr_show = (LmgrShow)dlsym(h, "lmgrShowDisplayables");
    return g_lmgr_show;
}
static int menu_find_layer() {
    if (!g_iba_mgr) return -1;
    for (int i = 0; i < 28; i++) {
        unsigned char* e = (unsigned char*)g_iba_mgr + 16 * i;
        void* obj = *(void**)(e + 12); int cid = -1;
        if (obj) {
            unsigned long* vt = *(unsigned long**)obj;
            if (text_ptr((unsigned long)vt) || ((unsigned long)vt >= 0x09000000UL && (unsigned long)vt < 0x0a000000UL))
                if (text_ptr(vt[17])) { typedef int (*Cid)(void*); cid = ((Cid)vt[17])(obj); }
        }
        if (cid == 256) return i;
    }
    return -1;
}
/* HmiMain show-list hook (the CarPlay port's cicplay_l1_hmi_shows): the import slot of
 * lmgrShowDisplayables in HmiMain's modules (found through _r_debug) points to hmi_show.
 * While AA video is up (g_menu_hidden) every list HmiMain shows on display 0 is replaced by
 * ours before it reaches the layer manager: no HMI re-compose of L1 on a menu animation, no
 * striped flash. Camera / PDC (g_cam_view): HmiMain's lists go through untouched.
 * Car 2026-12-13: the first version read the target of EVERY relocation of every module
 * (loader and libc too) and HmiMain died in that scan. Now, like the port: only import
 * relocations (R_SH_GLOB_DAT / R_SH_JMP_SLOT) whose symbol NAME is lmgrShowDisplayables,
 * patched only when the slot already holds the client's function; one log line per module. */
extern "C" {
struct aap_lm { unsigned long l_addr; char* l_name; long* l_ld; struct aap_lm* l_next; struct aap_lm* l_prev; };
struct aap_rdebug { int r_version; struct aap_lm* r_map; };
extern struct aap_rdebug _r_debug;
}
static LmgrShow g_hmi_real = 0;
static int g_hmi_hook_tried = 0;
static unsigned long g_hmi_subst = 0;
static int str_has(const char* s, const char* t) {
    for (; s && *s; s++) { const char *a = s, *b = t; while (*a && *b && *a == *b) { a++; b++; } if (!*b) return 1; }
    return 0;
}
static int our_cid() {
    int f = open("/dev/shmem/aap.owncid", 0);
    if (f >= 0) { char b[8]; int n = read(f, b, sizeof b - 1); close(f);
        int v = 0, i = 0; while (i < n && b[i] >= '0' && b[i] <= '9') v = v * 10 + (b[i++] - '0');
        if (i && v > 0 && v < 0x1000) return v; }
    return l1_cid();
}
static int hmi_show(int* cids, int n, int disp) {
    if (!g_hmi_real) return -1;
    if (!g_menu_hidden || g_cam_view || disp != 0 || !cids || n <= 0) return g_hmi_real(cids, n, disp);
    int ours[1] = {our_cid()};
    if (g_hmi_subst++ < 10 || !(g_hmi_subst % 50)) { alog_val("HMI hook: HmiMain list replaced, its first cid", cids[0]); alog_val("HMI hook: replaced", (int)g_hmi_subst); }
    return g_hmi_real(ours, 1, disp);
}
/* Memory access for the hook through /proc/self/as: a bad address gives an error, never a
   fault in HmiMain (car 2026-12-13: two HmiMain crashes while scanning its main module). */
extern "C" long lseek(int, long, int);
static int g_as_fd = -1;
static int as_rw(unsigned long addr, void* buf, unsigned n, int wr) {
    if (g_as_fd < 0) g_as_fd = open("/proc/self/as", 2 /* O_RDWR */);
    if (g_as_fd < 0 || addr < 0x1000UL || addr >= 0x80000000UL) return -1;
    if (lseek(g_as_fd, (long)addr, 0) != (long)addr) return -1;
    int r = wr ? write(g_as_fd, buf, n) : read(g_as_fd, buf, n);
    return r == (int)n ? 0 : -1;
}
static int as_u32(unsigned long addr, unsigned long* v) { return as_rw(addr, v, 4, 0); }
static void hmi_hook_install() {
    if (g_hmi_hook_tried) return;
    g_hmi_hook_tried = 1;
    LmgrShow real = lmgr_show_fn();
    if (!real) { alog("HMI hook: lmgrShowDisplayables not found"); return; }
    g_hmi_real = real;
    alog_val("HMI hook: client function", (int)(unsigned long)real);
    int slots = 0, mods = 0;
    for (struct aap_lm* m = _r_debug.r_map; m && mods < 128; m = m->l_next, mods++) {
        const char* nm = m->l_name ? m->l_name : "";
        if (!m->l_ld || str_has(nm, "ldqnx") || str_has(nm, "libc.so") || str_has(nm, "AAPlugin")
            || str_has(nm, "libcicaa") || str_has(nm, "srvlayermanager_client")) continue;
        /* the main program (first link map, ET_EXEC) has absolute addresses: no base */
        unsigned long base = (m == _r_debug.r_map) ? 0UL : m->l_addr;
        alog(*nm ? nm : "HMI hook: module (main)");
        alog_val("HMI hook:   l_addr", (int)m->l_addr);
        unsigned long symtab = 0, strtab = 0, rela = 0, relasz = 0, jmp = 0, jmpsz = 0, pltrel = 7;
        for (unsigned long dp = (unsigned long)m->l_ld, i = 0; i < 256; i++, dp += 8) {
            unsigned long tag, val;
            if (as_u32(dp, &tag) || as_u32(dp + 4, &val)) { tag = 0; alog("HMI hook:   dynamic not readable"); }
            if (!tag) break;
            unsigned long v = (val && val < base) ? val + base : val;   /* base-relative d_ptr */
            switch (tag) {
            case 6: symtab = v; break;
            case 5: strtab = v; break;
            case 7: rela = v; break;
            case 8: relasz = val; break;
            case 23: jmp = v; break;
            case 2: jmpsz = val; break;
            case 20: pltrel = val; break;
            }
        }
        if (!symtab || !strtab || pltrel != 7) continue;   /* SH: RELA only */
        unsigned long tabs[2][2] = { {rela, relasz}, {jmp, jmpsz} };
        for (int k = 0; k < 2; k++) {
            if (!tabs[k][0] || !tabs[k][1] || tabs[k][1] > 0x100000) continue;
            for (unsigned long o = 0; o + 12 <= tabs[k][1]; o += 12) {
                unsigned long r[2];   /* r_offset, r_info */
                if (as_rw(tabs[k][0] + o, r, 8, 0)) { alog("HMI hook:   relocations not readable"); break; }
                unsigned type = (unsigned)(r[1] & 0xff), sym = (unsigned)(r[1] >> 8);
                if ((type != 0xa3 && type != 0xa4) || !sym) continue;   /* R_SH_GLOB_DAT, R_SH_JMP_SLOT */
                unsigned long st_name; char sn[24];
                if (as_u32(symtab + 16UL * sym, &st_name) || as_rw(strtab + st_name, sn, sizeof sn, 0)) continue;
                sn[sizeof sn - 1] = 0;
                if (!str_eq(sn, "lmgrShowDisplayables")) continue;
                unsigned long slot = (r[0] < base) ? r[0] + base : r[0], cur = 0;
                alog_val("HMI hook:   import slot", (int)slot);
                /* as the port: patch only a slot that already holds the client's function */
                if (as_u32(slot, &cur) || cur != (unsigned long)real) { alog_val("HMI hook:   slot holds", (int)cur); alog("HMI hook:   not the client's function: not patched"); continue; }
                unsigned long hv = (unsigned long)hmi_show;
                if (as_rw(slot, &hv, 4, 1)) { alog("HMI hook:   slot write failed"); continue; }
                slots++; alog_val("HMI hook:   slot redirected, reloc type", (int)type);
            }
        }
    }
    alog_val("HMI hook: modules", mods); alog_val("HMI hook: import slots redirected", slots);
}
static void menu_hide_for_video() {
    hmi_hook_install();
    g_menu_hidden = 1; g_menu_idx = -1; g_menu_hold_on = 0;
    if (g_iba_mgr) {
        int i = menu_find_layer();
        unsigned long* vt = *(unsigned long**)g_iba_mgr;
        if (i >= 0 && vt[14] == iba_a(0x08af0210UL) && vt[15] == iba_a(0x08af0278UL)) {
            typedef int (*GetAlpha)(void*, unsigned, unsigned char*);
            typedef void (*SetAlpha)(void*, unsigned, unsigned);
            unsigned char a = 255; if (((GetAlpha)vt[15])(g_iba_mgr, (unsigned)i, &a)) g_menu_saved = a;
            ((SetAlpha)vt[14])(g_iba_mgr, (unsigned)i, 0); g_menu_idx = i;
        }
    }
    /* Step B (L1 route, always on): cicaalive drives Carmine L1 itself. The layer manager must
       compose nothing of display 0 but L1, else every HMI re-compose (menu animation) rewrites
       L1DA/L1M with its own buffer and format -> striped flashes (car 2026-12-13). The CarPlay
       port shows list {29} for this; HmiMain's own lists come back on every menu change, so the
       list is asserted again every 500 ms (menu_hold). l1cid.txt overrides the cid (28 = old way). */
    LmgrShow f = lmgr_show_fn();
    if (f) { int cids[1] = {l1_cid()}; int rc = f(cids, 1, 0); alog_val("L1 show list cid", cids[0]); alog_val("L1 show list rc", rc); }
    /* car 2026-12-13: asserting the list every 500 ms made the layer manager rewrite L1 each
       time (34 re-asserts in 32 s): only the old fallback (alpha not reachable) repeats it */
    if (g_menu_idx < 0) g_menu_hold_on = 1;
}
static void menu_hold(long now) {
    if (g_cam_view || !g_menu_hidden || !g_menu_hold_on || !g_lmgr_show || now - g_menu_last < 500) return;
    g_menu_last = now; int cids[1] = {l1_cid()}; g_lmgr_show(cids, 1, 0); g_menu_reasserts++;
}
static void menu_restore() {
    if (!g_menu_hidden) return;
    g_menu_hidden = 0;
    if (g_menu_idx >= 0 && g_iba_mgr) {
        unsigned long* vt = *(unsigned long**)g_iba_mgr;
        typedef void (*SetAlpha)(void*, unsigned, unsigned);
        ((SetAlpha)vt[14])(g_iba_mgr, (unsigned)g_menu_idx, g_menu_saved); g_menu_idx = -1;
    }
    LmgrShow f = lmgr_show_fn();
    if (f) { int cids[1] = {256}; f(cids, 1, 0); alog("L1 show list back to HMI (256)"); }
    g_menu_reasserts = 0; g_menu_last = 0; g_menu_hold_on = 0;
}
/* Camera guard (HMI thread, every auto_tick ~250 ms). Issue 47: with AA on screen the reverse
 * camera came up zoomed (geometry_hold put the AA rectangles back over the camera's), without
 * its side menus (cid 256 at alpha 0), and R -> D sometimes ended black with a frozen CIC (the
 * focus loss closed the AA display while the camera owned the sink). Issue 31: after reverse
 * the CIC stayed in its menu. The idea follows a third-party CarPlay plugin (2026.12.9), which
 * hands the picture back while HmiMain shows cid 28 for its own camera.
 * HmiMain's camera / PDC video sets the DVD sink source to something else than ours (8):
 *  - view on screen: no geometry corrections, CIC menu and layer 26 alpha back to HmiMain's,
 *    no IBA step on the sink (iba_do waits), focus events held back;
 *  - view gone, source 8 again: our geometry and the fade-in are applied again (AA picture back);
 *  - view gone, source left at 0: the display is closed normally and started again. */
static void geo_reset();
static void cam_tick() {
    long now = mono_ms();
    int cur = -1;
    if ((g_iba_layer || g_iba_source_changed) && g_iba_sink) {
        typedef int (*Valid)(void*); typedef int (*Get)(void*, int*);
        void* src = iba_off(g_iba_sink, 0xc80);
        if (!((Valid)iba_a(0x08d1ae64UL))(src) || !((Get)iba_a(0x08ce4890UL))(src, &cur)) cur = -1;
    }
    static int last = -2;
    if (cur != last) { last = cur; alog_val("camera guard: sink source", cur); }   /* car test: which source the camera uses */
    typedef void (*SetAlpha)(void*, unsigned, unsigned);
    if (cur > 0 && cur != 8 && !g_cam_view) {
        g_cam_view = 1; g_cam_gone_ms = 0;
        { int f = open(AAP_CAM_FLAG, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (f >= 0) close(f); }   /* step B: cicaalive gives L1 back */
        alog_val("camera guard: view on screen, sink source", cur);
        menu_restore();
        if (g_iba_layer && g_iba_mgr) ((SetAlpha)(*(unsigned long**)g_iba_mgr)[14])(g_iba_mgr, 26, g_iba_alpha);
    } else if (g_cam_view && cur >= 0 && (cur == 0 || cur == 8)) {
        g_cam_view = 0; g_cam_gone_ms = now;
        unlink(AAP_CAM_FLAG);
        alog_val("camera guard: view gone, sink source", cur);
        if (cur == 8 && g_iba_layer) {
            geo_reset();                                     /* our rectangles again, fade-in again */
            if (g_iba_mgr) ((SetAlpha)(*(unsigned long**)g_iba_mgr)[14])(g_iba_mgr, 26, 0);
            if (screen_mode() != MODE_NORMAL) menu_hide_for_video();
        } else if (g_live_disp) {
            alog("camera guard: video source not given back -> display closed and started again");
            g_live_user = 0; g_cam_resume = 1;
        }
    }
    /* g_cam_resume: aa_poll_thread starts the display again once the close has finished */
}
/* Geometry hold + fade-in (HMI thread, every auto_tick ~250 ms while the layer is on).
 * Car finding: right after StartVideo the DVD service sets the sink rectangles back to
 * its own PAL window, sometimes several times during the first second ("full screen for
 * a moment, then the small PAL window"). So the rectangles are compared with what we saw
 * last time and our geometry is applied again whenever someone changed them. The layer
 * is made visible after 4 ticks without a correction, at the latest after 12 ticks. */
static short g_geo_seen[2][4];
static int g_geo_stable = 0, g_geo_ticks = 0, g_geo_visible = 0;
static void geo_reset() {
    for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j) g_geo_seen[i][j] = 0;
    g_geo_stable = g_geo_ticks = g_geo_visible = 0;
}
static void geo_read(short r[2][4]) {
    for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j)
        r[i][j] = ((short*)iba_off(g_iba_sink, (i ? 0xbfc : 0xb78) + 124))[j];
}
/* Fast switch (fastswitch.on): leaving AA only hides layer 26 and gives Carmine L1 back
 * (AAP_PARK_FLAG, cicaalive); IBA, cicaalive, the DSP session and the decoder keep running,
 * so coming back is immediate (no IBA start, no new DSP session, no IDR wait). */
/* g_park_want: defined above (key_dispatch hides AA at once) */
static int g_parked = 0;
static volatile int g_park_drop = 0;     /* display being stopped while hidden: forget, never re-show */
static void park_tick(bmw::PluginApp* app) {
    if (g_park_drop) { g_park_drop = 0; g_parked = 0; g_park_want = 0; unlink(AAP_PARK_FLAG); return; }
    if (g_park_want == g_parked || !g_iba_mgr) return;
    unsigned long* vt = *(unsigned long**)g_iba_mgr;
    typedef void (*SetAlpha)(void*, unsigned, unsigned);
    typedef void (*Enable)(int);
    if (g_park_want) {
        if (!g_iba_layer) return;
        int fd = open(AAP_PARK_FLAG, O_WRONLY | O_CREAT | O_TRUNC, 0666); if (fd >= 0) close(fd);
        menu_restore();
        ((SetAlpha)vt[14])(g_iba_mgr, 26, g_iba_alpha);
        ((Enable)iba_a(kLayerHelper))(0);
        g_parked = 1; g_live_disp = 0; alog("fast switch: AA hidden, decoder keeps running");
    } else {
        unlink(AAP_PARK_FLAG);
        ((Enable)iba_a(kLayerHelper))(1);
        ((SetAlpha)vt[14])(g_iba_mgr, 26, 255);
        if (screen_mode() != MODE_NORMAL) menu_hide_for_video();
        g_parked = 0; g_live_disp = 1; g_live_disp_ms = mono_ms();
        alog("fast switch: AA shown again");
        app->triggerEvent(EVENT_OPEN_AA);
    }
}
static void geometry_hold(bmw::PluginApp* app) {
    if (g_parked) return;                /* fast switch: layer hidden on purpose */
    if (!g_iba_layer || !g_iba_sink || !g_iba_mgr) {
        for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j) g_geo_seen[i][j] = 0;
        g_geo_stable = g_geo_ticks = g_geo_visible = 0;
        return;
    }
    if (g_cam_view) return;              /* the camera's own rectangles: never "corrected" (issue 47) */
    short cur[2][4]; geo_read(cur);
    int changed = 0;
    for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j) if (cur[i][j] != g_geo_seen[i][j]) changed = 1;
    if (changed) { g_geo_stable = 0; iba_apply_geometry(app); geo_read(g_geo_seen); }
    ++g_geo_ticks; ++g_geo_stable;
    if (!g_geo_visible && (g_geo_stable >= 4 || g_geo_ticks >= 12)) {
        unsigned long* vt = *(unsigned long**)g_iba_mgr;
        typedef void (*SetAlpha)(void*, unsigned, unsigned);
        ((SetAlpha)vt[14])(g_iba_mgr, 26, 255);
        g_geo_visible = 1; alog("video layer visible");
    }
}
/* One step of the native flow (HMI thread only). */
static void iba_do(bmw::PluginApp* app, int stopping) {
    if (pthread_self() != g_iba_tid) { iba_ui(app, "Action outside the HMI thread"); return; }
    if (!g_iba.ready) { if (!stopping) iba_check(app); return; }
    if (g_iba_suspended) { iba_ui(app, "Callback outside the HMI thread"); return; }
    if (g_cam_view) return;              /* camera guard: the sink is HmiMain's until the view is gone */
    g_iba.expire(mono_ms());
    if (stopping) g_iba.stopping = 1;
    IbaOp op = g_iba.next();
    if (g_iba.stopping && (op == IBA_DISCONNECT || op == IBA_RELEASE || op == IBA_DONE) && !iba_restore_sink(app)) return;
    if (op >= IBA_WAIT) return;
    if (op == IBA_AUDIO) {
        if (!file_exists(AAP_LIVE)) { iba_ui(app, "cicaalive missing (reinstall)"); return; }
        if (!iba_idle_sink()) return;
        if (!iba_snapshot_rect()) return;
    }
    if (op == IBA_SHOW) {
        if (*(unsigned long*)iba_a(0x091fda28UL) != 0) { g_iba.failed = 1; iba_ui(app, "Video layer busy with another client"); return; }
        if (!iba_route_ours(app)) return;
        if (!live_prepare(app)) return;
        if (!iba_apply_geometry(app)) return;
        if (!iba_before("show layer26")) return;
        typedef void* (*Draw)(); void* draw = ((Draw)iba_a(0x08ae34e4UL))();
        if (!draw) { g_iba.failed = 1; return; }
        unsigned long* vt = *(unsigned long**)draw;
        if (vt[20] != iba_a(kIbaLayerManagerGetter)) { g_iba.failed = 1; return; }
        typedef void* (*Manager)(void*); g_iba_mgr = ((Manager)vt[20])(draw);
        if (!g_iba_mgr) { g_iba.failed = 1; return; }
        vt = *(unsigned long**)g_iba_mgr;
        if (vt[14] != iba_a(0x08af0210UL) || vt[15] != iba_a(0x08af0278UL)) { g_iba.failed = 1; return; }
        typedef int (*GetAlpha)(void*, unsigned, unsigned char*);
        if (!((GetAlpha)vt[15])(g_iba_mgr, 26, &g_iba_alpha)) { g_iba.failed = 1; return; }
        g_iba.issue(op, 0, mono_ms());
        typedef void (*SetAlpha)(void*, unsigned, unsigned);
        /* Layer 26 starts transparent; geometry_hold() makes it visible once the CIC has
           stopped changing the rectangles (no flash of a wrong-sized picture). */
        ((SetAlpha)vt[14])(g_iba_mgr, 26, 0);
        typedef void (*Enable)(int); ((Enable)iba_a(kLayerHelper))(1); g_iba_layer = 1;
        g_iba.ack(op, 0, 1);
        if (screen_mode() != MODE_NORMAL) menu_hide_for_video();   /* Normal keeps the CIC menu visible */
        return;
    }
    if (g_iba.stopping && !live_reap()) return;
    if (op == IBA_STOP && !iba_route_ours(app)) return;
    if (op == IBA_STOP && g_iba_layer) {
        if (!iba_before("hide layer26")) return;
        menu_restore();
        typedef void (*Enable)(int); ((Enable)iba_a(kLayerHelper))(0); g_iba_layer = 0;
        unsigned long* vt = *(unsigned long**)g_iba_mgr;
        typedef void (*SetAlpha)(void*, unsigned, unsigned);
        ((SetAlpha)vt[14])(g_iba_mgr, 26, g_iba_alpha);
    }
    if (op == IBA_START && (!iba_idle_sink() || !iba_snapshot_rect())) return;
    if (!iba_before(kIbaNames[op])) return;
    unsigned h = iba_handle();
    if (!g_iba.issue(op, h, mono_ms())) return;
    int rc = 0;
    typedef int (*Connection)(void*, unsigned short, unsigned short);
    typedef int (*VideoConnection)(void*, unsigned short, int, int);
    typedef int (*SinkRun)(void*, unsigned short);
    if (op == IBA_AUDIO) rc = ((Connection)iba_a(0x08b9d308UL))(iba_off(g_iba_cm, 0x6c8), (unsigned short)h, 0xc4);
    else if (op == IBA_RELEASE) rc = ((Connection)iba_a(0x08b9d460UL))(iba_off(g_iba_cm, 0x760), (unsigned short)h, 0xc4);
    else if (op == IBA_CONNECT) rc = ((VideoConnection)iba_a(0x08ce111cUL))(iba_off(g_iba_vcm, 0x6c8), (unsigned short)h, 8, 1);
    else if (op == IBA_DISCONNECT) rc = ((VideoConnection)iba_a(0x08ce135cUL))(iba_off(g_iba_vcm, 0x760), (unsigned short)h, 8, 1);
    else if (op == IBA_START) {
        typedef int (*SetSource)(void*, int, unsigned char);
        g_iba_source_changed = 1;
        rc = ((SetSource)iba_a(0x08ce48e0UL))(iba_off(g_iba_sink, 0xc80), 8, 0);
        if (rc) rc = ((SinkRun)iba_a(0x08ce40e4UL))(iba_off(g_iba_sink, 0xa48), (unsigned short)h);
    } else if (op == IBA_STOP) rc = ((SinkRun)iba_a(0x08ce42c0UL))(iba_off(g_iba_sink, 0xae0), (unsigned short)h);
    alog_val(kIbaNames[op], rc);
    if (!rc) g_iba.ack(op, h, 0);
}
static void iba_restart() {
    if (g_dsp_pid || g_iba_layer || g_iba_source_changed || g_iba_restore_failed || g_iba_suspended) return;
    if (!g_iba.restart()) return;
    g_iba_restore_sent = 0; g_iba_previous_source = 0; g_dsp_attempted = 0;
}

/* HmiMain services are per thread: every native step is queued to the HMI ProcUnit
 * of the thread that ran plugin create, through the factory executor (as IBA does). */
static void* g_iba_pu = 0;
static int g_iba_marshal_ok = 0;
static volatile int g_iba_pending = 0;
static unsigned long g_iba_queue_mtx[16];
static int g_iba_queue_ready = 0;
static unsigned long g_iba_epoch = 0;
static unsigned long g_iba_run[16];
static void iba_run_noop(void*) {}
static unsigned long g_iba_run_vt[12];
static const unsigned long kExecVptr = 0x0922d2b8UL, kExecLoop = 0x08d5fce4UL;
typedef void* (*IbaCurrentPU)();
/* CProcUnit executor member: 0x3c8 on E9x-family builds, 0x3b8 on the 2010 C13 build
 * (C13 HmiMain: pu+0x3b8 passed to the executor add, same pattern as E9x pu+0x3c8). */
static unsigned long iba_pu_exec_off() { return g_iba_profile && g_iba_profile->xlat == kXlatC13 ? 0x3b8UL : 0x3c8UL; }
static void iba_capture_pu() {
    if (!iba_profile_select()) return;
    void* pu = ((IbaCurrentPU)iba_a(0x08d5c528UL))();
    if (!pu) return;
    unsigned long* ex = *(unsigned long**)iba_off(pu, iba_pu_exec_off());
    if ((unsigned long)ex != iba_a(kExecVptr) || ex[5] != iba_a(kExecLoop)) return;
    g_iba_pu = pu; g_iba_marshal_ok = 1;
}
static void iba_cb(void* epoch, int, void* runnable) {
    pthread_mutex_lock(g_iba_queue_mtx);
    if ((unsigned long)epoch != g_iba_epoch || auto_is_shutdown()) { g_iba_pending = 0; pthread_mutex_unlock(g_iba_queue_mtx); return; }
    pthread_mutex_unlock(g_iba_queue_mtx);
    int pu_ok = pthread_self() == g_hmi_tid && runnable == (void*)g_iba_run && ((IbaCurrentPU)iba_a(0x08d5c528UL))() == g_iba_pu;
    if (!pu_ok) { g_iba_msg = "HMI thread not verified"; auto_fail_control("CIC thread not verified."); }
    else { g_iba_tid = pthread_self(); auto_tick(g_app); }
    pthread_mutex_lock(g_iba_queue_mtx); g_iba_pending = 0; pthread_mutex_unlock(g_iba_queue_mtx);
}
static int iba_queue() {
    if (!g_iba_marshal_ok || !g_iba_queue_ready) return 0;
    pthread_mutex_lock(g_iba_queue_mtx);
    if (g_iba_pending) { pthread_mutex_unlock(g_iba_queue_mtx); return 0; }
    for (unsigned i = 0; i < 16; ++i) g_iba_run[i] = 0;
    for (unsigned i = 0; i < 12; ++i) g_iba_run_vt[i] = (unsigned long)&iba_run_noop;
    g_iba_run[0] = (unsigned long)g_iba_run_vt;
    g_iba_pending = 1;
    typedef int (*Add)(void*, void*, void*, int, void*);
    int id = ((Add)iba_a(0x08d5f9a4UL))(iba_off(g_iba_pu, iba_pu_exec_off()), (void*)g_iba_epoch, (void*)&iba_cb, 0, (void*)g_iba_run);
    if (id == -1) g_iba_pending = 0;
    pthread_mutex_unlock(g_iba_queue_mtx);
    return id != -1;
}

/* ---------------- microphone route + autoconnect (second HMI-thread job) ----------------
 * A small thread (started in aap_create) watches three things every 100 ms:
 *  - AA picture on/off -> cicaa_mic_hold(): libcicaa keeps the car microphone (io-audio
 *    FACBMIC) open while AA is shown, because BMW's speech service grabs it as soon as
 *    connection 0x31 comes up and the first opener wins.
 *  - cicaa_speech_want(): libcicaa needs audio connection 0x31 (car microphone + speech output)
 *    while the phone listens or AA voice plays. 0x31 replaces C4 (music mutes, as with BMW
 *    voice control); after the release C4 does not come back by itself, so it is requested
 *    again (AA Audio mode only; in BT Audio mode the CIC's own source plays on).
 *  - autoconnect: 10 s after the plugin start, then every 2 s while no AA session runs, the
 *    Connect button is pressed for the user (only when Autoconnect is on in the menu, not after Disconnect).
 * The connection calls must run on the HMI thread: same executor as iba_queue(), own runnable. */
static bool onConnect(void* obj, const bmw::Parcel&);
static unsigned long g_aux_run[16], g_aux_run_vt[12], g_aux_parcel[16];
static unsigned long g_aux_mtx[16];
static int g_aux_mtx_ok = 0, g_aux_pending = 0, g_speech_have = 0;
static volatile int g_aux_job_connect = 0;
static unsigned short g_speech_h = 0;
/* Audio connection for each speech want level, from the CicHighEceUsaSecond connection table
 * (0x9945e80): 1 (microphone open/hold) 0x2E = eSRC_MIC -> eSNK_SDS (car microphone to the CIC);
 * 2 (AA voice: Assistant answer, navigation prompt) 0x58 = eSRC_NAV_AUTO -> speakers, the native
 * navigation prompt route (libcicaa plays on FABNavi). Neither needs BMW voice control (SVS):
 * 0x31 (eSRC_SDS) + FABSDS only reached the speakers with SVS (issues 44/31). Car OK. */
#define SPEECH_CONN_MIC   0x2E
#define SPEECH_CONN_VOICE 0x58
static void dsess_rebuild(const char* why);
static int speech_conn(int want) {
    return want == 2 ? SPEECH_CONN_VOICE : want ? SPEECH_CONN_MIC : 0;
}
/* Voice/assistant connection while AA's picture is shown; in AA audio mode for the whole
 * session (navigation prompts also over the car's menus, like AA media). In BT audio mode
 * the CIC's own source is left alone outside AA. */
static int g_dra_mode;
static int speech_scope() { return g_dra_mode ? g_aa_polling : g_live_disp; }
static void speech_apply() {
    int want = speech_scope() && g_aa_speech_want ? g_aa_speech_want() : 0;
    int conn = speech_conn(want);
    if (conn == g_speech_have) return;
    if (!g_iba_cm) {                                   /* MICDBG: route can never come up */
        static int warned = 0;
        if (!warned) { warned = 1; alog_val("speech: connection wanted but no IBA connection manager", conn); }
        return;
    }
    typedef int (*Connection)(void*, unsigned short, unsigned short);
    int had = g_speech_have;
    if (had) {
        int rc = ((Connection)iba_a(0x08b9d460UL))(iba_off(g_iba_cm, 0x760), g_speech_h, (unsigned short)had);
        g_speech_have = 0; alog_val("speech: release conn", had); alog_val("speech: release rc", rc);
    }
    if (conn) {
        g_speech_h = (unsigned short)iba_handle();
        int rc = ((Connection)iba_a(0x08b9d308UL))(iba_off(g_iba_cm, 0x6c8), g_speech_h, (unsigned short)conn);
        g_speech_have = conn; alog_val("speech: request conn", conn); alog_val("speech: request rc", rc); alog_val("speech: handle", g_speech_h);
    } else if (had) {
        dsess_rebuild("dsp audio: after speech");    /* the voice connection may have suspended ours */
    }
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
/* g_dra_mode (aaaudio.on, set by status_line) is declared above speech_apply() */
static int g_dsess_pid = 0, g_dsess_conn = 0, g_dsess_old = 0, g_dsess_path = 0;   /* path: 0 none, 1 0x80, 2 0x9A */
static int g_dspaux_pid = 0, g_dspaux_set = 0, g_dspaux_failed = 0;   /* set: AUX1 is DEC2 now */
static char g_dspaux_mode = 0;                                         /* 'd' dec2, 'a' aux1 running */
static long g_dsess_ms = 0, g_dspaux_ms = 0;
static unsigned short g_dsess_h = 0;
#define DRA_STALL_FLAG "/dev/shmem/aadra_stall"     /* aadsp ring: DSP stopped pulling, rebuild conn */
/* For the whole AA session, not only while the picture is shown: MENU (or any other car
 * screen) hid the picture and the music stopped with it (car test). As with Bluetooth
 * audio, AA media keeps playing in the car's menus until the session ends. */
static int dsess_want() { return g_aa_polling && g_dra_mode && g_iba_cm; }
static int dsess_dirty() {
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
    last = mono_ms();
    int rc = ((Connection)iba_a(0x08b9d460UL))(iba_off(g_iba_cm, 0x760), g_dsess_h, (unsigned short)g_dsess_conn);
    alog(why); alog_val("dsp audio: rebuild remove rc", rc);
    g_dsess_h = (unsigned short)iba_handle();
    rc = ((Connection)iba_a(0x08b9d308UL))(iba_off(g_iba_cm, 0x6c8), g_dsess_h, (unsigned short)g_dsess_conn);
    alog_val("dsp audio: rebuild build rc", rc); alog_val("dsp audio: handle", g_dsess_h);
}
/* aadsp aux still running? Reaps it and keeps g_dspaux_set in step: 1 while running, 0 done. */
static int dspaux_poll() {
    if (g_dspaux_pid <= 0) return 0;
    int st = 0, r = waitpid(g_dspaux_pid, &st, WNOHANG);
    if (r == 0) {
        if (mono_ms() - g_dspaux_ms < 20000) return -1;
        kill(g_dspaux_pid, 9); alog("dsp audio: aadsp aux took over 20 s, killed");
        waitpid(g_dspaux_pid, &st, 0); st = 0xff00;
    }
    g_dspaux_pid = 0;
    int code = r < 0 ? 255 : (st >> 8) & 0xff;
    alog_val(g_dspaux_mode == 'd' ? "dsp audio: aux dec2 exit code" : "dsp audio: aux aux1 exit code", code);
    if (g_dspaux_mode == 'd') { if (code == 0) g_dspaux_set = 1; else g_dspaux_failed = 1; }
    else g_dspaux_set = 0;              /* aux1 failed (7): AUX-in stays on DEC2 until the CIC restarts; never retried in a loop */
    g_dspaux_mode = 0;
    return 0;
}
static void dspaux_start(const char* mode) {
    mkdir(AAP_LOGDIR, 0755);
    g_dspaux_pid = spawnl(P_NOWAIT, AAP_AADSP, AAP_AADSP, "aux", mode, g_logs ? AAP_LOGDIR "/aadsp.log" : "", (char*)0);
    if (g_dspaux_pid < 0) g_dspaux_pid = 0;
    g_dspaux_ms = mono_ms(); g_dspaux_mode = g_dspaux_pid ? mode[0] : 0;
    if (!g_dspaux_pid) { if (mode[0] == 'd') g_dspaux_failed = 1; else g_dspaux_set = 0; }
    alog(mode[0] == 'd' ? "dsp audio: aux dec2" : "dsp audio: aux aux1"); alog_val("dsp audio: aux pid", g_dspaux_pid);
}
static volatile int g_dsess_reclaim = 0;   /* aux_thread: AA picture back -> take the speakers again */
static void dsess_apply() {
    typedef int (*Connection)(void*, unsigned short, unsigned short);
    /* AA shown again: ask for our connection again WITHOUT removing it first. Remove + build
       (dsess_rebuild) cut the music for a moment every time AA came back, also when nothing
       had taken the speakers (car test 2026-12-11). Build alone: no-op while it is still
       ours, takes the speakers back from radio/CD. rc logged to check that in the car. */
    if (g_dsess_reclaim) {
        g_dsess_reclaim = 0;
        if (dsess_want() && g_dsess_conn && g_iba_cm) {
            int rc = ((Connection)iba_a(0x08b9d308UL))(iba_off(g_iba_cm, 0x6c8), g_dsess_h, (unsigned short)g_dsess_conn);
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
            g_dsess_pid = spawnl(P_NOWAIT, AAP_AADSP, AAP_AADSP, "ring", g_dsess_path == 1 ? "3" : "1",
                                 g_logs ? AAP_LOGDIR "/aadsp.log" : "", (char*)0);
            if (g_dsess_pid < 0) g_dsess_pid = 0;
            g_dsess_ms = mono_ms(); alog_val("dsp audio: writer pid", g_dsess_pid);
            return;
        }
        if (g_dsess_pid && !g_dsess_conn && mono_ms() - g_dsess_ms >= 1500) {   /* 3) connection */
            g_dsess_h = (unsigned short)iba_handle();
            g_dsess_conn = dsess_conn_id();
            int rc = ((Connection)iba_a(0x08b9d308UL))(iba_off(g_iba_cm, 0x6c8), g_dsess_h, (unsigned short)g_dsess_conn);
            alog_val("dsp audio: build conn", g_dsess_conn); alog_val("dsp audio: build rc", rc); alog_val("dsp audio: handle", g_dsess_h);
        }
        return;
    }
    if (g_dsess_conn && g_iba_cm) {
        int rc = ((Connection)iba_a(0x08b9d460UL))(iba_off(g_iba_cm, 0x760), g_dsess_h, (unsigned short)g_dsess_conn);
        alog_val("dsp audio: remove conn", g_dsess_conn); alog_val("dsp audio: remove rc", rc);
    }
    g_dsess_conn = 0; g_dsess_path = 0;
    if (g_dsess_pid > 0) { kill(g_dsess_pid, 15 /* SIGTERM */); alog_val("dsp audio: stop writer", g_dsess_pid); g_dsess_old = g_dsess_pid; }
    g_dsess_pid = 0; g_dsess_ms = 0; g_dspaux_failed = 0;
    if (dspaux_poll() == -1) return;                         /* dec2 or aux1 still running */
    if (g_dspaux_set && !g_dsess_old) dspaux_start("aux1");  /* writer gone: AUX1 back */
}
static int autoconnect_ready();
static int recover_ready();
static void aux_cb(void* epoch, int, void* runnable) {
    if ((unsigned long)epoch == g_iba_epoch && !auto_is_shutdown() && pthread_self() == g_hmi_tid &&
        runnable == (void*)g_aux_run && ((IbaCurrentPU)iba_a(0x08d5c528UL))() == g_iba_pu) {
        if (g_aux_job_connect) {
            g_aux_job_connect = 0;
            if (g_app && autoconnect_ready()) { alog("autoconnect"); onConnect(g_app, *reinterpret_cast<const bmw::Parcel*>(g_aux_parcel)); }
            else if (g_app && recover_ready()) {
                --g_recover_n; alog_val("reconnect after a broken session, attempts left", g_recover_n);
                onConnect(g_app, *reinterpret_cast<const bmw::Parcel*>(g_aux_parcel));
            }
        }
        speech_apply();
        dsess_apply();
    }
    pthread_mutex_lock(g_aux_mtx); g_aux_pending = 0; pthread_mutex_unlock(g_aux_mtx);
}
static int aux_queue() {
    if (!g_iba_marshal_ok || !g_aux_mtx_ok) return 0;
    pthread_mutex_lock(g_aux_mtx);
    if (g_aux_pending) { pthread_mutex_unlock(g_aux_mtx); return 0; }
    for (unsigned i = 0; i < 16; ++i) g_aux_run[i] = 0;
    for (unsigned i = 0; i < 12; ++i) g_aux_run_vt[i] = (unsigned long)&iba_run_noop;
    g_aux_run[0] = (unsigned long)g_aux_run_vt;
    g_aux_pending = 1;
    typedef int (*Add)(void*, void*, void*, int, void*);
    int id = ((Add)iba_a(0x08d5f9a4UL))(iba_off(g_iba_pu, 0x3c8), (void*)g_iba_epoch, (void*)&aux_cb, 0, (void*)g_aux_run);
    if (id == -1) g_aux_pending = 0;
    pthread_mutex_unlock(g_aux_mtx);
    return id != -1;
}
/* Autoconnect presses Connect only when that would really start a session: not while the
 * previous video is still closing or libcicaa is missing (onConnect would only rewrite the
 * status line every 2 s), not after Disconnect, and only when enabled in the menu. */
static int connect_ready() {
    return !g_aa_polling && !g_user_off && !g_live_disp && file_exists(AAP_LIB) &&
           !auto_busy_control() && !g_iba.owns_resources() && !g_iba_layer && !g_iba_source_changed;
}
static int autoconnect_ready() { return file_exists(AAP_AUTO_ON) && connect_ready(); }
static int recover_ready() { return g_recover_n > 0 && connect_ready(); }
static volatile int g_ptt_state = 0;
static volatile int g_aux_stop = 0;
static int g_aux_tid = 0, g_aux_tid_ok = 0;
static void* aux_thread(void*) {
    struct timespec t = {0, 100000000};
    long start = mono_ms(), last_try = 0; int disp = 0, shown_once = 0, reclaim_armed = 0;
    while (!g_aux_stop && g_app) {
        nanosleep(&t, 0);
        if (g_aux_stop) break;
        int d = g_live_disp;
        if (d != disp) { disp = d; g_ptt_state = 0; if (g_aa_mic_hold) g_aa_mic_hold(d); }
        int want = speech_scope() && g_aa_speech_want ? g_aa_speech_want() : 0;
        /* AA picture back (not the first one of the session) in AA audio mode: another
           source (radio, CD...) may have taken the speakers meanwhile -> connection again. */
        if (d && !shown_once) shown_once = 1;
        else if (d && reclaim_armed && g_dra_mode) { g_dsess_reclaim = 1; reclaim_armed = 0; }
        if (!d && shown_once) reclaim_armed = 1;
        if (!g_aa_polling) shown_once = reclaim_armed = 0;
        if (speech_conn(want) != g_speech_have || dsess_dirty() || g_dsess_reclaim) aux_queue();
        long now = mono_ms();
        if (now - last_try >= 3000 && recover_ready()) { last_try = now; g_aux_job_connect = 1; aux_queue(); }
        else if (now - start >= 10000 && now - last_try >= 2000 && autoconnect_ready()) {
            last_try = now; g_aux_job_connect = 1; aux_queue();
        }
    }
    if (disp && g_aa_mic_hold) g_aa_mic_hold(0);
    return 0;
}

/* ---------------- automatic flow (start -> playing -> stop) ---------------- */
#include "auto_player.h"
static unsigned long g_auto_mtx[16];
static int g_auto_ready = 0, g_auto_shutdown = 1, g_auto_worker = 0, g_auto_joinable = 0, g_auto_tid = 0;
static int g_auto_command = 0, g_auto_need_tick = 0, g_auto_abort = 0;
static char g_auto_text[160];
static AutoPlayer g_auto_player;
static int auto_is_shutdown() {
    if (!g_auto_ready) return 1;
    pthread_mutex_lock(g_auto_mtx); int v = g_auto_shutdown; pthread_mutex_unlock(g_auto_mtx); return v;
}
static int auto_busy_control() {
    if (!g_auto_ready) return 0;
    pthread_mutex_lock(g_auto_mtx); int v = g_auto_worker; pthread_mutex_unlock(g_auto_mtx); return v;
}
static void auto_publish(const char* s) {
    pthread_mutex_lock(g_auto_mtx);
    int changed = !str_eq(g_auto_text, s);
    copy_str(g_auto_text, s, sizeof g_auto_text);
    pthread_mutex_unlock(g_auto_mtx);
    if (changed) alog(s);
}
static void auto_fail_control(const char* s) {
    pthread_mutex_lock(g_auto_mtx); g_auto_abort = 1; g_auto_need_tick = 0; g_auto_command = 0; pthread_mutex_unlock(g_auto_mtx);
    auto_publish(s);
}
static int auto_pending() {
    pthread_mutex_lock(g_iba_queue_mtx); int p = g_iba_pending; pthread_mutex_unlock(g_iba_queue_mtx); return p;
}
struct NativeBackend {
    bmw::PluginApp* app;
    explicit NativeBackend(bmw::PluginApp* a) : app(a) {}
    IbaState& state() { return g_iba; }
    bool held() { return g_dsp_pid || g_iba_layer || g_iba_source_changed || g_iba.owns_resources() || g_iba.pending(); }
    bool busy() { return held() || g_iba_restore_failed || g_iba_suspended; }
    bool unlimited() { return true; }
    bool preflight(int) { if (!file_exists(AAP_LIVE)) { message("cicaalive not installed."); return false; } return true; }
    void select(int) {}
    void prepare() { iba_check(app); }
    bool restart() { iba_restart(); return g_iba.untouched() != 0; }
    void step(int stopping, long) { iba_do(app, stopping); }
    const char* last_message() { return g_iba_msg[0] ? g_iba_msg : "Could not complete the operation."; }
    void message(const char* s) {
        /* AA video on screen -> open our TerminalUI page (iDrive keys come to us). */
        if (str_eq(s, "Player started.")) { g_live_disp = 1; g_live_disp_ms = mono_ms(); g_recover_n = 0; alog("display ON"); app->triggerEvent(EVENT_OPEN_AA); }
        else if (g_live_disp && (str_eq(s, "Stopped.") || str_eq(s, "Error; resources released.") || str_eq(s, "Stopping and releasing resources..."))) {
            g_live_disp = 0; alog("display OFF");
            if (g_live_user) app->triggerEvent(EVENT_MAIN);
        }
        auto_publish(s);
    }
    int helper_status() {
        if (!g_dsp_pid) return 2;
        int st = 0; int r = waitpid(g_dsp_pid, &st, WNOHANG); int error = r < 0 ? errno : 0;
        if (r == 0) return 0;
        if (r < 0 && error != ECHILD) return 0;
        g_dsp_pid = 0; alog_val("cicaalive exit", st);
        return r < 0 || st != 0 ? 2 : 1;
    }
};
static void auto_tick(bmw::PluginApp* app) {
    pthread_mutex_lock(g_auto_mtx);
    int command = g_auto_command; g_auto_command = 0; int abort = g_auto_abort;
    pthread_mutex_unlock(g_auto_mtx);
    NativeBackend b(app); long now = mono_ms();
    if (abort) { g_auto_player.phase = AUTO_BLOCKED; auto_publish("CIC not responding; restart the CIC."); }
    else {
        if (command == 1) g_auto_player.begin(b, 0, now);
        else if (command == 4) g_auto_player.stop(b, now);
        g_auto_player.tick(b, now);
    }
    cam_tick();
    menu_hold(mono_ms());
    park_tick(app);
    geometry_hold(app);
    pthread_mutex_lock(g_auto_mtx);
    /* Also keep ticking while the camera view is on (cam_tick() watches it) and while a
       park / unpark is pending. MENU parks in the focus handler itself (key_dispatch). */
    g_auto_need_tick = !g_auto_abort && (g_auto_player.active() || g_cam_view || g_park_want != g_parked || g_park_drop);
    pthread_mutex_unlock(g_auto_mtx);
}
static void* auto_worker(void*) {
    struct timespec pause = {0, 250000000}; long waiting = 0; int queue_failed = 0;
    for (;;) {
        pthread_mutex_lock(g_auto_mtx); int shutdown = g_auto_shutdown, need = g_auto_need_tick || g_auto_command; pthread_mutex_unlock(g_auto_mtx);
        int finish = shutdown;
        if (!shutdown && !need && !auto_pending()) finish = 1;
        if (!finish && auto_pending()) {
            if (!waiting) waiting = mono_ms();
            if ((unsigned long)(mono_ms() - waiting) > 15000UL) {
                pthread_mutex_lock(g_auto_mtx); g_auto_abort = 1; g_auto_need_tick = 0; g_auto_command = 0; pthread_mutex_unlock(g_auto_mtx);
                auto_publish("CIC not responding."); finish = 1;
            }
        } else if (!finish) {
            waiting = 0;
            if (!iba_queue()) { if (++queue_failed >= 4) { auto_publish("Cannot communicate with the CIC."); finish = 1; } }
            else queue_failed = 0;
        }
        if (finish) {
            pthread_mutex_lock(g_auto_mtx);
            if (!g_auto_shutdown && g_auto_command) { g_auto_abort = 0; g_auto_need_tick = 1; waiting = 0; queue_failed = 0; }
            else { g_auto_worker = 0; pthread_mutex_unlock(g_auto_mtx); return 0; }
            pthread_mutex_unlock(g_auto_mtx);
        } else nanosleep(&pause, 0);
    }
}
/* command 1 = start display, 4 = stop display */
static void auto_request(int command) {
    if (!g_auto_ready || auto_is_shutdown()) return;
    int previous = 0;
    pthread_mutex_lock(g_auto_mtx);
    if (g_auto_worker) {
        if (command == 4) { g_auto_command = 4; g_auto_abort = 0; }
        pthread_mutex_unlock(g_auto_mtx);
        return;
    }
    if (g_auto_joinable) { previous = g_auto_tid; g_auto_joinable = 0; }
    g_auto_worker = 1; g_auto_command = command; g_auto_need_tick = 1; g_auto_abort = 0;
    pthread_mutex_unlock(g_auto_mtx);
    if (previous) pthread_join(previous, 0);
    pthread_mutex_lock(g_auto_mtx);
    int rc = pthread_create(&g_auto_tid, 0, &auto_worker, 0);
    if (rc) { g_auto_worker = 0; g_auto_need_tick = 0; g_auto_command = 0; }
    else g_auto_joinable = 1;
    pthread_mutex_unlock(g_auto_mtx);
}
static void auto_runtime_init() {
    if (!g_auto_ready) g_auto_ready = pthread_mutex_init(g_auto_mtx, 0) == 0;
    if (!g_iba_queue_ready) g_iba_queue_ready = pthread_mutex_init(g_iba_queue_mtx, 0) == 0;
    if (!g_auto_ready || !g_iba_queue_ready) return;
    pthread_mutex_lock(g_iba_queue_mtx); ++g_iba_epoch; if (!g_iba_epoch) ++g_iba_epoch; pthread_mutex_unlock(g_iba_queue_mtx);
    pthread_mutex_lock(g_auto_mtx); g_auto_shutdown = 0; g_auto_worker = 0; g_auto_command = 0; g_auto_need_tick = 0; g_auto_abort = 0; g_auto_text[0] = 0; pthread_mutex_unlock(g_auto_mtx);
    g_auto_player.reset();
}
static void auto_runtime_shutdown() {
    if (!g_auto_ready) return;
    pthread_mutex_lock(g_auto_mtx); g_auto_shutdown = 1; int tid = g_auto_joinable ? g_auto_tid : 0; g_auto_joinable = 0; pthread_mutex_unlock(g_auto_mtx);
    if (tid && tid != pthread_self()) pthread_join(tid, 0);
}

/* ======================= AA session ======================= */
/* Patched DSP image linked once per boot (RAM link; a CIC reboot restores stock). */
static int dsp_patch_ensure() {
    int pid = spawnl(P_NOWAIT, AAP_DSPLOAD, AAP_DSPLOAD, "linked", AAP_DSP_IMG, (char*)0);
    int st = -1;
    if (pid > 0) { for (int i = 0; i < 40 && waitpid(pid, &st, WNOHANG) != pid; ++i) { struct timespec t = {0, 50000000}; nanosleep(&t, 0); } }
    if (pid > 0 && st == 0) { alog("DSP patch already linked"); return 1; }
    if (!file_exists(AAP_DSP_IMG)) { alog("DSP image missing (reinstall)"); return 0; }
    pid = spawnl(P_NOWAIT, AAP_DSPLOAD, AAP_DSPLOAD, "on", AAP_DSP_IMG, (char*)0);
    if (pid <= 0) { alog("DSP patch: spawn failed"); return 0; }
    st = -1;
    for (int i = 0; i < 80; ++i) {               /* <= 20 s */
        if (waitpid(pid, &st, WNOHANG) == pid) break;
        struct timespec t = {0, 250000000}; nanosleep(&t, 0);
    }
    alog_val("DSP patch status", st);
    return st == 0;
}
static volatile unsigned* g_ring = 0;
/* 1 when libcicaa has published SPS/PPS (cfg_len > 0) for the running session.
 * 1.0 also waited for a NEW frame after the display stop. Android Auto sends no frame
 * while the screen does not change, so after OPTION/MENU -> Connect the picture often
 * did not come back until the map moved. cicaalive asks for an IDR when it attaches
 * (want_idr), and libcicaa now answers that request at once (input_drain). */
static int live_video_ready() {
    if (!g_ring) {
        int fd = shm_open("/cicaa_live", 0 /* O_RDONLY */);
        if (fd < 0) return 0;
        void* m = mmap(0, 4096, 0x100 /* QNX PROT_READ */, 1 /* MAP_SHARED */, fd, 0);
        close(fd);
        if (m == (void*)-1) return 0;
        g_ring = (volatile unsigned*)m;
    }
    /* ring_hdr: magic[0] size[1] wpos[2] rpos[3] reader_pid[4] want_idr[5] cfg_gen[6] cfg_len[7] frames_in[8] */
    if (g_ring[0] != 0x4c495631u) return 0;
    return g_ring[7] > 0;
}
static void status_show(bmw::PluginApp* app, const char* aa) {
    char line[400], v[160];
    pthread_mutex_lock(g_auto_mtx); copy_str(v, g_auto_text, sizeof v); pthread_mutex_unlock(g_auto_mtx);
    char stage[160];
    unsigned n = put_str(line, 0, aa ? tr_stage(aa, stage, sizeof stage) : "");
    if (v[0] && !str_eq(v, "Player started.")) { n = put_str(line, n, " | "); n = put_str(line, n, tr(v)); }
    line[n] = 0;
    ui(app, MODEL_STATUS, line);
}
static void* aa_poll_thread(void*) {
    bmw::PluginApp* app = g_app;
    char st[96];
    int live_req = 0;
    g_live_user = 1; keymap_load();
    if (g_recover_n && g_recover_hidden) { g_live_user = 0; g_focus_left = 1; }   /* reconnect in the background */
    alog("=== AA session ===");
    if (!dsp_patch_ensure()) { ui(app, MODEL_STATUS, "Could not load the patched DSP (reinstall)"); }
    while (app) {
        sleep(1);
        status_show(app, snap(g_aa_status(), st, sizeof st));
        int proj = g_aa_proj ? g_aa_proj() : 1;
        if (g_cam_resume && !live_req && !g_live_disp && !g_iba_layer && !g_iba_source_changed && !g_iba.owns_resources()) {
            g_cam_resume = 0; g_live_user = 1; g_focus_left = 0; alog("camera guard: AA display started again");
        }
        int want = g_live_user && proj;
        if (want && live_req && g_park_want) {                 /* fast switch: back */
            g_park_want = 0; alog("AA video -> show again (fast switch)"); auto_request(0);
        } else if (want && !live_req && live_video_ready()) {
            live_req = 1; alog("AA video -> start display"); auto_request(1);
        } else if (!want && live_req && proj && !g_park_want && g_live_disp) {
            g_park_want = 1; alog("user left AA -> hide only (fast switch)"); auto_request(0);
        } else if (!want && live_req && (!proj || !g_park_want)) {
            live_req = 0; if (g_park_want) g_park_drop = 1; g_park_want = 0; unlink(AAP_PARK_FLAG);
            alog(proj ? "user left AA -> stop display" : "AA exit -> stop display");
            auto_request(4);
        }
        if (!g_aa_busy()) break;
    }
    if (live_req) { if (g_park_want) g_park_drop = 1; g_park_want = 0; unlink(AAP_PARK_FLAG); alog("AA ended -> stop display"); auto_request(4); }
    if (g_aa_lost && g_aa_lost() && !g_user_off) {
        if (!g_recover_n) { g_recover_n = 3; g_recover_hidden = !live_req; }
        alog_val("session broke -> reconnect by itself, attempts left", g_recover_n);
    } else g_recover_n = 0;
    char rs[160]; snap(g_aa_result(), rs, sizeof rs);
    status_show(app, rs[0] ? rs : snap(g_aa_status(), st, sizeof st));
    g_aa_polling = 0;
    status_line(app);                  /* Disconnect hidden again */
    return 0;
}
static void location_activate(bmw::PluginApp* app);
static void keys_install();
static bool onConnect(void* obj, const bmw::Parcel&) {
    bmw::PluginApp* app = static_cast<bmw::PluginApp*>(obj);
    g_user_off = 0;
    language_activate(app);
    status_line(app);
    location_activate(app);
    keys_install();
    if (g_aa_polling) {             /* AA running in background -> bring it back */
        g_live_user = 1;
        if (g_aa_proj && !g_aa_proj() && g_aa_project) g_aa_project();
        /* Start the display right here as well: if the poll thread's earlier request was
           dropped (worker still closing after a quick OPTION -> Connect), pressing Connect
           again now always brings AA back. auto_request() ignores it while busy. */
        if (!g_live_disp && live_video_ready()) auto_request(1);
        return true;
    }
    if (auto_busy_control() || g_iba.owns_resources() || g_iba_layer || g_iba_source_changed) {
        ui(app, MODEL_STATUS, "Closing previous video, wait a few seconds");
        return true;
    }
    if (!g_aa_start) {
        if (!file_exists(AAP_LIB)) { ui(app, MODEL_STATUS, "libcicaa.so missing (install)"); return true; }
        void* h = dlopen(AAP_LIB, 2 /* RTLD_NOW */);
        if (!h) { ui(app, MODEL_STATUS, "Could not load libcicaa.so"); return true; }
        g_aa_start = (fn_int)dlsym(h, "cicaa_start");
        g_aa_busy = (fn_int)dlsym(h, "cicaa_busy");
        g_aa_status = (fn_str)dlsym(h, "cicaa_status");
        g_aa_result = (fn_str)dlsym(h, "cicaa_result");
        g_aa_input = (fn_input)dlsym(h, "cicaa_input");
        g_aa_proj = (fn_int)dlsym(h, "cicaa_projection");
        g_aa_project = (fn_void)dlsym(h, "cicaa_project");
        g_aa_mic_hold = (fn_vint)dlsym(h, "cicaa_mic_hold");          /* optional: microphone */
        g_aa_speech_want = (fn_int)dlsym(h, "cicaa_speech_want");
        g_aa_lost = (fn_int)dlsym(h, "cicaa_lost");
        if (!(g_aa_start && g_aa_busy && g_aa_status && g_aa_result)) { g_aa_start = 0; ui(app, MODEL_STATUS, "libcicaa.so incompatible"); return true; }
    }
    if (g_logs) mkdir(AAP_LOGDIR, 0755);
    int rc = g_aa_start();
    if (rc != 0) { ui(app, MODEL_STATUS, rc == 1 ? "Already running" : "Error starting AA"); return true; }
    g_aa_polling = 1;
    if (spawn(&aa_poll_thread) != 0) { g_aa_polling = 0; ui(app, MODEL_STATUS, "Error creating thread"); return true; }
    ui(app, MODEL_STATUS, "Connect the phone via USB...");
    status_line(app);                  /* Disconnect shown */
    return true;
}
/* The one status line of the page: "Screen: Normal | BT Audio" (+ " | Auto", " | Logs ON").
 * Refreshed when the page opens (also via a programmed
 * favourite button), on Connect and after every button press. It also re-reads the
 * audio mode for the next display start. */
static void status_line(bmw::PluginApp* app) {
    static const char* const kMode[MODE_COUNT] = {"Normal", "Centred", "Left", "Right", "Stretched", "Full screen"};
    g_dra_mode = file_exists(AAP_AAUDIO_ON);
    g_iba_keep_audio = 0;               /* IBA C4 always released: AA media plays on the music DSP */
    static const char* const kBtnText[] = {"Connect", "Disconnect", "Zoom Mode", "Switch Audio", "Logging", "Autoconnect"};
    /* Toggle buttons show their state in the label ("Logging: ON"): no need to read the
       status line to know what a press will change. */
    const char* state[sizeof kBtnText / sizeof kBtnText[0]] = {0, 0, tr(kMode[screen_mode()]), g_dra_mode ? "AA" : "BT",
                                                               g_logs ? "ON" : "OFF", file_exists(AAP_AUTO_ON) ? "ON" : "OFF"};
    for (unsigned i = 0; i < sizeof kBtnText / sizeof kBtnText[0]; ++i) {
        if (!state[i]) { ui(app, MODEL_BTN_FIRST + i, kBtnText[i]); continue; }
        char l[96]; unsigned k = put_str(l, 0, tr(kBtnText[i]));
        k = put_str(l, k, ": "); k = put_str(l, k, state[i]); l[k] = 0;
        ui(app, MODEL_BTN_FIRST + i, l);
    }
    {   /* Disconnect only while AA is connected. RHMI component property 3 = visible. */
        UiGuard g;
        bmw::Parcel visible(g_aa_polling != 0);
        app->setProperty(BTN_DISCONNECT, 3, visible);
    }
    char b[128]; unsigned n = put_str(b, 0, tr("Screen: "));
    n = put_str(b, n, tr(kMode[screen_mode()]));
    n = put_str(b, n, tr(g_dra_mode ? " | AA Audio" : " | BT Audio"));
    if (file_exists(AAP_AUTO_ON)) n = put_str(b, n, tr(" | Auto"));
    if (g_logs) n = put_str(b, n, tr(" | Logs ON"));
    b[n] = 0;
    ui(app, MODEL_SCREEN, b);
}
static void language_activate(bmw::PluginApp* app);
static bool onPageFocus(void* obj, const KeyMap&) {
    bmw::PluginApp* app = static_cast<bmw::PluginApp*>(obj);
    language_activate(app);
    status_line(app);
    return false;
}
/* Disconnect: ask libcicaa to end the AA session properly (ByeByeRequest). The phone
 * closes AA, the poll thread sees the session end and stops the display. A later
 * Connect works without re-plugging the cable (libcicaa V59/V60). */
static bool onDisconnect(void*, const bmw::Parcel&) {
    if (g_aa_busy && g_aa_busy() && g_aa_input) { g_aa_input(CICAA_IN_BYEBYE, 0, 0); alog("Disconnect pressed"); }
    return true;
}
/* The Disconnect button (not Switch Audio, which also ends the session): no autoconnect
 * until Connect is pressed again. */
static bool onDisconnectButton(void* obj, const bmw::Parcel& p) { g_user_off = 1; g_recover_n = 0; return onDisconnect(obj, p); }
/* Switch Audio: BT Audio <-> AA Audio (aaaudio.on: PCM on the music DSP, see dsess_apply).
 * The media channel is only announced at service discovery, so a running session is ended
 * (like Disconnect); the next Connect uses the new mode. */
static bool onSwitchAudio(void* obj, const bmw::Parcel& p) {
    if (file_exists(AAP_AAUDIO_ON)) unlink(AAP_AAUDIO_ON);
    else { int f = open(AAP_AAUDIO_ON, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (f >= 0) close(f); }
    status_line(static_cast<bmw::PluginApp*>(obj));
    return onDisconnect(obj, p);
}
static bool onZoom(void* obj, const bmw::Parcel&) {
    screen_mode_next();
    status_line(static_cast<bmw::PluginApp*>(obj));
    return true;
}
/* Autoconnect on/off (autoconnect.on, default off). */
static bool onAuto(void* obj, const bmw::Parcel&) {
    if (file_exists(AAP_AUTO_ON)) unlink(AAP_AUTO_ON);
    else { int f = open(AAP_AUTO_ON, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (f >= 0) close(f); g_user_off = 0; }
    status_line(static_cast<bmw::PluginApp*>(obj));
    return true;
}
static bool onLogs(void* obj, const bmw::Parcel&) {
    bmw::PluginApp* app = static_cast<bmw::PluginApp*>(obj);
    if (g_logs) { unlink(AAP_LOGS_ON); g_logs = 0; }
    else {
        mkdir(AAP_LOGDIR, 0755);
        int f = open(AAP_LOGS_ON, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (f >= 0) { close(f); g_logs = 1; alog("=== logs ON, AAPlugin " AAP_VERSION " ==="); }
    }
    status_line(app);
    return true;
}

/* ======================= CIC position -> phone ======================= */
/* AAPlugin.xml: <raDataRequestModel id="230" modelType="vehicle.location" />. The names
 * are the RHMI ones of this HmiMain (CLocationProvider; others: vehicle.speed,
 * vehicle.acceleration, vehicle.mileage_in_km, vehicle.tankrange, mmi.units, ...). The
 * value arrives as a wide string "lat,lon" in CIC units (2^32 = 360 degrees), about once
 * per second, also in an underground car park (dead reckoning), "0,0" right after a CIC
 * start. Like the Today/PIM apps: handler registered at create, the update activated
 * on Connect.
 * The PluginApp/Parcel/BasicString<ushort> functions are looked up with dlsym, exactly
 * as in the build tested in the car: if a firmware lacks one of them the plugin still
 * loads and only the position forwarding is off. */
enum { DATA_LOCATION = 230, DATA_LANGUAGE = 231 };
typedef void (*AddDataUpdateHandler)(bmw::PluginApp*, unsigned, const Handler&);
typedef void (*ActivateDataUpdate)(bmw::PluginApp*, unsigned, bool);
typedef bool (*ReadWString)(const bmw::Parcel*, void*);
typedef bool (*ReadUInt32)(const bmw::Parcel*, unsigned*);
typedef void (*WStringFn)(void*);
typedef const unsigned short* (*WStringCStr)(const void*);
static struct { ActivateDataUpdate activate; ReadWString read; WStringFn ctor, dtor; WStringCStr c_str; int ok; } g_vd;
static unsigned g_gps_n = 0;
static ReadUInt32 g_lang_u32;
static int g_lang_ok, g_lang_act;
static long g_gps_log_ms = 0;
static int parse_int(const char** p, int* v) {
    const char* s = *p; int neg = 0, any = 0; unsigned u = 0;
    if (*s == '-') { neg = 1; ++s; }
    while (*s >= '0' && *s <= '9') { u = u * 10 + (unsigned)(*s++ - '0'); any = 1; }
    *v = neg ? -(int)u : (int)u; *p = s; return any;
}
static bool onLocation(void*, const bmw::Parcel& parcel) {
    unsigned ws[4] = {0, 0, 0, 0};          /* bmw::BasicString<unsigned short> (one pointer) */
    char text[64]; unsigned n = 0;
    ++g_gps_n;
    g_vd.ctor(ws);
    const unsigned short* w = g_vd.read(&parcel, ws) ? g_vd.c_str(ws) : 0;
    for (; w && w[n] && n + 1 < sizeof text; ++n) text[n] = (char)w[n];
    text[n] = 0;
    g_vd.dtor(ws);
    if (g_logs && (unsigned long)(mono_ms() - g_gps_log_ms) >= 1000UL) {
        char b[96]; unsigned k = put_str(b, 0, "GPS n="); k = put_int(b, k, (int)g_gps_n);
        k = put_str(b, k, " "); k = put_str(b, k, w ? text : "(read failed)"); b[k] = 0;
        alog(b); g_gps_log_ms = mono_ms();
    }
    const char* p = text; int lat, lon;
    if (!w || !parse_int(&p, &lat) || *p++ != ',' || !parse_int(&p, &lon)) return true;
    if (!lat && !lon) return true;           /* no position yet (right after a CIC start) */
    if (g_aa_input && g_aa_busy && g_aa_busy()) g_aa_input(CICAA_IN_LOCATION, lat, lon);
    return true;
}
/* RHMI data model mmi.language (raDataRequestModel 231): the CIC system language, read
 * without HmiMain addresses, so it works on every profile (approach from PR #38 by 0lfu).
 * Sent as a UInt32 (a number as wide string is accepted too); see aap_lang_from_cic().
 * Activated when the page opens and on Connect; a change relabels the page. */
static bool onLanguage(void* obj, const bmw::Parcel& parcel) {
    unsigned v = 0; int ok = 0;
    if (g_lang_u32 && g_lang_u32(&parcel, &v)) ok = 1;
    else if (g_vd.ok) {
        unsigned ws[4] = {0, 0, 0, 0};
        char text[16]; unsigned n = 0;
        g_vd.ctor(ws);
        const unsigned short* w = g_vd.read(&parcel, ws) ? g_vd.c_str(ws) : 0;
        for (; w && w[n] && n + 1 < sizeof text; ++n) text[n] = (char)w[n];
        text[n] = 0;
        g_vd.dtor(ws);
        const char* p = text; int iv = 0;
        if (w && parse_int(&p, &iv) && iv > 0) { v = (unsigned)iv; ok = 1; }
    }
    if (!ok) { alog("CIC language: unreadable mmi.language update"); return true; }
    if ((int)v != g_lang_raw) {
        g_lang_raw = (int)v;
        alog_val("CIC language (mmi.language)", (int)v);
        int l = aap_lang_from_cic((int)v);
        if (l != g_lang) { g_lang = l; if (obj) status_line(static_cast<bmw::PluginApp*>(obj)); }
    }
    return true;
}
static void location_init(bmw::PluginApp* app) {
    void* self = dlopen(0, 2);
    AddDataUpdateHandler add = 0;
    if (self) {
        add = (AddDataUpdateHandler)dlsym(self, "_ZN3bmw9PluginApp20addDataUpdateHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE");
        g_vd.activate = (ActivateDataUpdate)dlsym(self, "_ZN3bmw9PluginApp18activateDataUpdateEjb");
        g_vd.read = (ReadWString)dlsym(self, "_ZNK3bmw6Parcel11readWStringERNS_11BasicStringItEE");
        g_vd.ctor = (WStringFn)dlsym(self, "_ZN3bmw11BasicStringItEC1Ev");
        g_vd.dtor = (WStringFn)dlsym(self, "_ZN3bmw11BasicStringItED1Ev");
        g_vd.c_str = (WStringCStr)dlsym(self, "_ZNK3bmw11BasicStringItE5c_strEv");
        g_lang_u32 = (ReadUInt32)dlsym(self, "_ZNK3bmw6Parcel10readUInt32ERj");
    }
    if (add && g_vd.activate && g_vd.read && g_vd.ctor && g_vd.dtor && g_vd.c_str) {
        Handler h; h.object = app; h.stub = &onLocation;
        add(app, DATA_LOCATION, h);
        g_vd.ok = 1;
    }
    if (add && g_vd.activate && (g_lang_u32 || g_vd.ok)) {
        Handler hl; hl.object = app; hl.stub = &onLanguage;
        add(app, DATA_LANGUAGE, hl);
        g_lang_ok = 1;
    }
    alog_val("GPS data update", g_vd.ok);
    alog_val("CIC language data update", g_lang_ok);
}
static void location_activate(bmw::PluginApp* app) {
    if (g_vd.ok) g_vd.activate(app, DATA_LOCATION, true);
}
static void language_activate(bmw::PluginApp* app) {
    if (g_lang_ok && app && !g_lang_act) { g_lang_act = 1; g_vd.activate(app, DATA_LANGUAGE, true); }
}

/* ======================= steering-wheel / panel skip keys -> phone ======================= */
/* In AA Audio mode the music comes from the phone over USB, but the CIC sends the skip
 * keys to its own active entertainment source: they never reach the plugin (TerminalUI
 * only gets the controller). HmiMain exports the proxy classes by name, so the plugin
 * replaces one entry of their vtables (in HmiMain's writable data, no code is patched):
 *   CPxyControlElementsMFL::CSearchSwitch1   steering-wheel search keys
 *   CPxyCECenterStack::CPushButtonSkip       |<< >>| under the CD/DVD slot
 * vtable[8] is the message handler (this, msg). The hook calls the original first (the
 * CIC behaves exactly as before), then reads the key state with the class getter
 * (this, int*): 1 / 2 = pressed, 0 = released, every state arrives twice.
 * Steering wheel: 1 = next, 2 = previous. Panel: 1 = previous, 2 = next.
 * Only in AA Audio mode and while a session runs, the state goes to the phone as media
 * key 87 NEXT / 88 PREVIOUS (down, then up on release); duplicates are dropped. In BT
 * Audio mode nothing is sent: the CIC's Bluetooth source gets the keys as always.
 * Safety: installed at the first Connect (not at create, so a mistake cannot cause a
 * boot loop), only if the vtable entry and the first 12 bytes of the getter match the
 * running HmiMain (addresses written for 9283417A, translated by iba_a() for the other
 * known builds); restored in aap_destroy. */
typedef int (*MsgHandler)(void*, void*);
typedef void (*KeyGetter)(void*, int*);
static const unsigned long kKeyGetterSig[3] = {0x2f962f86UL, 0x2fe62fc6UL, 0xc70e4f22UL};
struct KeyHook {
    const char* vtable; unsigned long orig, getter; MsgHandler hook;
    unsigned long* slot; const char* tag;
};
static int key_hook_mfl(void*, void*);
static int key_hook_panel(void*, void*);
static KeyHook g_kh[2] = {
    {"_ZTVN22CPxyControlElementsMFL14CSearchSwitch1E", 0x08ba0bb0UL, 0x08ba0b60UL, &key_hook_mfl, 0, "KEY mfl"},
    {"_ZTVN17CPxyCECenterStack15CPushButtonSkipE", 0x08b935dcUL, 0x08b9358cUL, &key_hook_panel, 0, "KEY panel"},
};
static int g_keys_tried = 0, g_key_held = 0;
static void key_forward(int v) {
    if (!g_dra_mode || !g_aa_input || !g_aa_busy || !g_aa_busy()) return;
    int code = v == 1 ? 87 : v == 2 ? 88 : 0;             /* KEYCODE_MEDIA_NEXT / _PREVIOUS */
    if (!code) {                                           /* released */
        if (v == 0 && g_key_held) { g_aa_input(CICAA_IN_KEY, g_key_held, 0); g_key_held = 0; }
        return;
    }
    if (code == g_key_held) return;                        /* repeated state */
    if (g_key_held) g_aa_input(CICAA_IN_KEY, g_key_held, 0);
    g_aa_input(CICAA_IN_KEY, code, 1);
    g_key_held = code;
}
static int key_hook(int which, void* self, void* msg) {
    int rc = ((MsgHandler)g_kh[which].orig)(self, msg);   /* CIC first, unchanged */
    int v = -1;
    ((KeyGetter)g_kh[which].getter)(self, &v);
    alog_val(g_kh[which].tag, v);
    if (which == 1 && (v == 1 || v == 2)) v = 3 - v;      /* panel: 1 = previous, 2 = next */
    key_forward(v);
    return rc;
}
static int key_hook_mfl(void* self, void* msg) { return key_hook(0, self, msg); }
static int key_hook_panel(void* self, void* msg) { return key_hook(1, self, msg); }
/* Steering-wheel voice button (CPxyControlElementsMFL::CPTTButton1) -> Google Assistant
 * (AA keycode 84) while the AA picture is shown; otherwise BMW voice control as usual.
 * Its message handler (vtable slot 6) is generated code: on a status message (op 12) it
 * calls valid(this,0), decode(msg, this+124, 3), valid(this,1) and notifies two listener
 * lists. For AA we do the same but skip the notification, so BMW voice control does not
 * start. The helper addresses are read from the handler's own calls (checked by code
 * signature), so no per-build address is needed. Each press reaches three proxy instances:
 * only the first change of the value sends the key. Car test: C16A. */
typedef void (*PttValid)(void*, int);
typedef int (*PttDecode)(void*, void*, int);
static unsigned long* g_ptt_slot = 0;
static unsigned long g_ptt_orig = 0, g_ptt_valid = 0, g_ptt_dec = 0;
static unsigned long fnv1a(const unsigned char* p, unsigned n) {
    unsigned long h = 0x811c9dc5UL; while (n--) h = (h ^ *p++) * 0x01000193UL; return h;
}
static unsigned long call_target(unsigned long fn, unsigned bsrf_off, unsigned lit_off) {
    return fn + bsrf_off + 4 + *(const unsigned long*)(fn + lit_off);   /* mov.l @(lit),r1; bsrf r1 */
}
static int ptt_hook(void* self, void* msg) {
    if (((unsigned char*)msg)[8] != 12 || !g_live_disp || !g_aa_input || !g_aa_busy || !g_aa_busy())
        return ((MsgHandler)g_ptt_orig)(self, msg);
    ((PttValid)g_ptt_valid)(self, 0);
    if (!((PttDecode)g_ptt_dec)(msg, (char*)self + 124, 3)) return 0;
    ((PttValid)g_ptt_valid)(self, 1);
    int v = *(int*)((char*)self + 124), prev = g_ptt_state;
    g_ptt_state = v;
    if (v == 1 && prev != 1) {                         /* 1 = pressed, 0 = released */
        g_aa_input(CICAA_IN_KEY, 84, 1); g_aa_input(CICAA_IN_KEY, 84, 0);
        alog("PTT -> Google Assistant");
    }
    return 1;
}
static void ptt_install(void* self) {
    unsigned long* vt = self ? (unsigned long*)dlsym(self, "_ZTVN22CPxyControlElementsMFL11CPTTButton1E") : 0;
    unsigned long* slot = vt ? vt + 8 : 0;
    unsigned long fn = slot ? *slot : 0;
    int ok = fn >= 0x08040000UL && fn < 0x09200000UL && fnv1a((const unsigned char*)fn, 0x9c) == 0xe48a3b07UL;
    unsigned long valid = 0, dec = 0, notify = 0;
    if (ok) {
        valid = call_target(fn, 0x3e, 0xa0); dec = call_target(fn, 0x4a, 0xa4); notify = call_target(fn, 0x62, 0xac);
        ok = valid == call_target(fn, 0x58, 0xa8) && notify == call_target(fn, 0x6c, 0xb0) &&
             fnv1a((const unsigned char*)valid, 16) == 0xe29bb935UL && fnv1a((const unsigned char*)notify, 16) == 0x0d76613cUL &&
             fnv1a((const unsigned char*)dec, 16) == 0xd73400f9UL;
    }
    if (ok) { g_ptt_orig = fn; g_ptt_valid = valid; g_ptt_dec = dec; g_ptt_slot = slot; *slot = (unsigned long)&ptt_hook; }
    alog_val("keys voice button hook", ok);
}
static void keys_install() {
    if (g_keys_tried) return;
    g_keys_tried = 1;
    iba_profile_select();                                  /* iba_a() needs the build profile */
    void* self = dlopen(0, 2);
    for (int k = 0; k < 2; ++k) {
        KeyHook& h = g_kh[k];
        unsigned long* vt = self ? (unsigned long*)dlsym(self, h.vtable) : 0;
        unsigned long* slot = vt ? vt + 8 : 0;             /* vtable symbol + 32 bytes */
        h.orig = iba_a(h.orig); h.getter = iba_a(h.getter);  /* this HmiMain build */
        const unsigned long* g = (const unsigned long*)h.getter;
        int ok = slot && *slot == h.orig && g[0] == kKeyGetterSig[0] && g[1] == kKeyGetterSig[1] && g[2] == kKeyGetterSig[2];
        if (ok) { h.slot = slot; *slot = (unsigned long)h.hook; }   /* one aligned store */
        alog_val(k ? "keys panel hook" : "keys mfl hook", ok ? 1 : slot ? (int)*slot : 0);
    }
    ptt_install(self);
}
static void keys_restore() {
    for (int k = 0; k < 2; ++k) if (g_kh[k].slot) { *g_kh[k].slot = g_kh[k].orig; g_kh[k].slot = 0; }
    if (g_ptt_slot) { *g_ptt_slot = g_ptt_orig; g_ptt_slot = 0; }
}

/* bmw::PluginApp::addHandlerWithMap exists from the 2011 framework on (E9x 9283417A, E60,
 * F30). The 2010 one (E90 C13, B1009-500-1019C) has only the Parcel handlers, and its
 * HmiMain has no CTerminalUIApp, so the terminalUI key/focus maps are never sent there.
 * Linking the symbol would stop the plugin from loading on C13: it is looked up instead.
 * Without it the page event is taken through the Parcel handler (same ids) and the
 * terminalUI ids only log what arrives, for a first car test. Keys still work through
 * the panel / steering-wheel hooks (keys_install). */
typedef void (*AddMap1)(bmw::PluginApp*, unsigned, const KeyHandler&);
typedef void (*AddMap2)(bmw::PluginApp*, unsigned, unsigned, const KeyHandler&);
static bool onPageParcel(void* obj, const bmw::Parcel&) { status_line(static_cast<bmw::PluginApp*>(obj)); return false; }
static bool onTuiParcel(void*, const bmw::Parcel&) { alog("terminalUI parcel event (no map framework)"); return false; }
static void add2(bmw::PluginApp* app, unsigned id, unsigned sub, bool (*stub)(void*, const bmw::Parcel&)) {
    Handler h; h.object = app; h.stub = stub; app->addHandler(id, sub, h);
}
static void map_handlers_init(bmw::PluginApp* app, const KeyHandler& keys, const KeyHandler& focus, const KeyHandler& page) {
    AddMap1 m1 = 0; AddMap2 m2 = 0;
    /* Global scope first (HmiMain exports its own PluginApp, which is what a direct link
       bound to), then the library by name. */
    const char* kM1 = "_ZN3bmw9PluginApp17addHandlerWithMapEjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE";
    const char* kM2 = "_ZN3bmw9PluginApp17addHandlerWithMapEjjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE";
    void* hs[2] = {dlopen(0, 2 /* RTLD_NOW */), 0};
    for (int i = 0; i < 2 && !(m1 && m2); ++i) {
        if (i == 1) hs[1] = dlopen("libAppFramework.A.so", 2);
        if (!hs[i]) continue;
        m1 = (AddMap1)dlsym(hs[i], kM1);
        m2 = (AddMap2)dlsym(hs[i], kM2);
    }
    if (m1 && m2) {
        m1(app, AA_KEYS, keys);
        m2(app, AA_SCREEN, 1, focus);
        m2(app, PAGE_MAIN, 1, page);          /* page opened -> fresh status line */
        m2(app, PAGE_MAIN_FIRST, 1, page);
        return;
    }
    alog("no addHandlerWithMap (2010 framework): parcel handlers");
    add(app, AA_KEYS, &onTuiParcel);
    add2(app, AA_SCREEN, 1, &onTuiParcel);
    add2(app, PAGE_MAIN, 1, &onPageParcel);
    add2(app, PAGE_MAIN_FIRST, 1, &onPageParcel);
}

/* E90 C13 (B1009) iDrive keys. Its HmiMain has no CTerminalUIApp, so the terminalUI key
 * map never reaches the plugin. CTerminalUIState::onKeyInputEvent(component, key, f12, f13)
 * (0x08ced5bc) builds exactly that map (fields 11, 12, 13, as on E9x) and is bound as a
 * signal slot through its GOT entry 0x08f857d0 (R_SH_GLOB_DAT). The entry is replaced
 * before the AA terminalUI state is created, so the state connects our function; it
 * calls the original first and then feeds the same values to key_dispatch(). Only with
 * the C13 profile and only if the GOT entry and the first 32 bytes of the function
 * match; otherwise nothing is touched. */
typedef void (*TuiKeyFn)(void*, void*, int, int, int);
static unsigned long* g_tui_slot = 0;
static unsigned long g_tui_orig = 0;
static const unsigned char kTuiKeySig[32] = {
    0x86,0x2f,0x96,0x2f,0xa6,0x2f,0xb6,0x2f,0xc6,0x2f,0xd6,0x2f,0xe6,0x2f,0xcb,0xff,
    0x22,0x4f,0x52,0xc7,0x51,0xdc,0x0c,0x3c,0xa8,0x7f,0xa8,0x7f,0xf3,0x6e,0x43,0x6b};
static void tui_key_hook(void* self, void* component, int key, int f12, int f13) {
    ((TuiKeyFn)g_tui_orig)(self, component, key, f12, f13);   /* CIC first, unchanged */
    unsigned v[16];
    for (int i = 0; i < 16; ++i) v[i] = 0;
    v[11] = (unsigned)key; v[12] = (unsigned)(f12 & 0xff); v[13] = (unsigned)(f13 & 0xff);
    key_dispatch(0, v, (1u << 11) | (1u << 12) | (1u << 13));
}
static void tui_hook_install() {
    const IbaProfile* p = iba_profile_select();
    if (!p || p->xlat != kXlatC13) return;
    unsigned long* slot = (unsigned long*)0x08f857d0UL;
    const unsigned char* code = (const unsigned char*)0x08ced5bcUL;
    int ok = *slot == 0x08ced5bcUL;
    for (int i = 0; ok && i < 32; ++i) ok = code[i] == kTuiKeySig[i];
    if (ok) { g_tui_orig = *slot; g_tui_slot = slot; *slot = (unsigned long)&tui_key_hook; }   /* one aligned store */
    alog_val("tui key hook", ok ? 1 : (int)*slot);
}
static void tui_hook_restore() {
    if (g_tui_slot) { *g_tui_slot = g_tui_orig; g_tui_slot = 0; }
}

extern "C" void* aap_create(bmw::IDispatcher& dispatcher, const char* name,
                            const bmw::Bundle& dependencies, const bmw::Bundle& parameters) {
    if (!name || !*name) return 0;
    bmw::PluginApp* app = new bmw::PluginApp(dispatcher, bmw::BasicString<char>(name), dependencies, parameters);
    if (!app) return 0;
    g_logs = file_exists(AAP_LOGS_ON);
    add(app, ACTION_CONNECT, &onConnect);
    add(app, ACTION_DISCONNECT, &onDisconnectButton);
    add(app, ACTION_ZOOM, &onZoom);
    add(app, ACTION_AUDIO, &onSwitchAudio);
    add(app, ACTION_LOGS, &onLogs);
    add(app, ACTION_AUTO, &onAuto);
    KeyHandler keys = {app, &onKeys}, focus = {app, &onFocus}, page = {app, &onPageFocus};
    map_handlers_init(app, keys, focus, page);
    tui_hook_install();                                  /* E90 C13 only */
    location_init(app);
    u16_init();
    g_hmi_tid = pthread_self();
    g_ui_ready = (pthread_mutex_init(g_ui_mtx, 0) == 0);
    g_app = app;
    auto_runtime_init();
    iba_capture_pu();     /* HMI ProcUnit of the loading thread, for native calls */
    full_files(screen_mode() == MODE_FULL);          /* Full screen files match the stored mode */
    if (!g_aux_mtx_ok) g_aux_mtx_ok = pthread_mutex_init(g_aux_mtx, 0) == 0;
    g_aux_stop = 0;
    if (!g_aux_tid_ok) g_aux_tid_ok = pthread_create(&g_aux_tid, 0, &aux_thread, 0) == 0;   /* microphone route, autoconnect */
    /* No updateModel here: the adapter is not started yet (XML text= is the prefix). */
    return app;
}

extern "C" void aap_destroy(void* app) {
    if (!app) return;
    keys_restore();
    if (g_aux_tid_ok) { g_aux_stop = 1; pthread_join(g_aux_tid, 0); g_aux_tid_ok = 0; }   /* no plugin code may run after unload */
    tui_hook_restore();
    auto_runtime_shutdown();
    if (g_iba_target_live && pthread_self() == g_iba_tid) {
        typedef void (*Dtor)(void*); ((Dtor)iba_a(0x08d6ed6cUL))(g_iba_target); g_iba_target_live = 0;
    }
    g_app = 0;
    typedef void (*DeletingDestructor)(void*);
    DeletingDestructor* nativeVtable = *reinterpret_cast<DeletingDestructor**>(app);
    nativeVtable[1](app);   /* native deleting destructor: framework allocator + cleanup */
}

extern "C" {
struct CicPluginAppInfo {
    unsigned int opaque[3];
    void* (*create)(bmw::IDispatcher&, const char*, const bmw::Bundle&, const bmw::Bundle&);
    void (*destroy)(void*);
};
typedef char descriptor_must_be_20_bytes[sizeof(CicPluginAppInfo) == 20 ? 1 : -1];
CicPluginAppInfo pluginAppInfo = {{0, 0, 0}, &aap_create, &aap_destroy};
}
