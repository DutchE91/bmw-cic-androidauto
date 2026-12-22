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
 *              to the phone. BACK held leaves AA (it keeps running); pressing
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
class Parcel;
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
    void addHandler(unsigned, unsigned, const Delegate<bool, const Parcel&, void, void, void>&);
    void addHandlerWithMap(unsigned, const Delegate<bool, const Map<unsigned, Variant>&, void, void, void>&);
    void addHandlerWithMap(unsigned, unsigned, const Delegate<bool, const Map<unsigned, Variant>&, void, void, void>&);
    void updateModel(unsigned, const char*);
    void updateModel(unsigned, const BasicString<unsigned short>&);
    void triggerEvent(unsigned);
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
int rename(const char*, const char*);
long lseek(int, long, int);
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
int kill(int, int);
int waitpid(int, int*, int);
int shm_open(const char*, int, ...);
void* mmap(void*, unsigned int, int, int, int, long);
int* __get_errno_ptr(void);
}
#define errno (*__get_errno_ptr())
#define ECHILD 10
#define EINTR 4
#define P_NOWAIT 1
#define WNOHANG 0x0040
#ifndef O_RDONLY
#define O_RDONLY 0
#endif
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
typedef void (*U16Model)(bmw::PluginApp*, unsigned, const void*);   /* updateModel(unsigned, const BasicString<ushort>&) */
static struct { U16Ctor ctor; U16Dtor dtor; U16Model um; } g_u16;   /* .bss: 0 until u16_init() */
static int g_fw2010 = 0;   /* 1 = HmiMain without addHandlerWithMap (C13): parcel handlers + TUI key hook */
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
        g_u16.um = (U16Model)dlsym(self, "_ZN3bmw9PluginApp11updateModelEjRKNS_11BasicStringItEE");
    }
}
static void ui(bmw::PluginApp* a, unsigned m, const char* v) {
    v = tr(v);
    const unsigned char* p = reinterpret_cast<const unsigned char*>(v ? v : "");
    if (g_u16.ctor && g_u16.dtor && g_u16.um) {
        unsigned short w[200]; unsigned n = 0;
        while (*p && n + 1 < sizeof w / sizeof w[0]) w[n++] = (unsigned short)utf8_next(&p);
        w[n] = 0;
        unsigned ws[4] = {0, 0, 0, 0};          /* bmw::BasicString<unsigned short> (one pointer) */
        g_u16.ctor(ws, w);
        { UiGuard g; g_u16.um(a, m, ws); }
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
static void daynight_on_logs();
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
static volatile int g_user_off = 0;        /* Disconnect pressed: no autoconnect until Connect */
/* FULL11 */
static fn_int g_aa_lost = 0;               /* libcicaa: the last session broke */
static volatile int g_recover_n = 0, g_recover_hidden = 0;   /* reconnect after that: attempts left; AA was off screen */
static volatile int g_auto_again = 0;      /* session ended by Switch Audio / Full screen: autoconnect starts the next */
static int g_dra_mode = 0;                 /* this session: AA audio through the music DSP (AAP_DSP_AUDIO at its start) */
static int g_aa_audio = 0;                 /* AA Audio chosen under Switch Audio (aaaudio.on) */
static fn_void g_aa_project = 0;
typedef int (*fn_location)(int, int, int, int, int, int);
static fn_location g_aa_location = 0;      /* FULL10 libcicaa: position with speed / course / altitude */
static fn_int g_aa_vready = 0;           /* CPL build: libcicaa cicaa_video_ready() */
static volatile int g_aa_polling = 0;
static volatile int g_live_disp = 0;      /* AA video on screen (not while parked) */
static volatile int g_live_user = 0;      /* user wants AA on screen */
static volatile int g_focus_left = 0;     /* AA was left (aa_screen.h) and may come back by itself */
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
static long scr_now() { return mono_ms(); }
static int scr_op_app();                       /* HmiMain's active application, -1 not known */
/* FULL11f: "[seconds since the CIC started, app: HmiMain's active application]" before every line about leaving and coming back. */
static void scr_log(const char* a, const char* b) {
    if (!g_logs) return;
    char t[240]; long m = scr_now(); int ms = (int)(m % 1000);
    unsigned n = put_str(t, 0, "["); n = put_int(t, n, (int)(m / 1000));
    n = put_str(t, n, ms < 10 ? ".00" : ms < 100 ? ".0" : "."); n = put_int(t, n, ms);
    n = put_str(t, n, " app "); n = put_int(t, n, scr_op_app()); n = put_str(t, n, "] ");
    n = put_str(t, n, a); n = put_str(t, n, b); t[n] = 0; alog(t);
}
static void scr_log_val(const char* a, int v) { char b[16]; b[put_int(b, 0, v)] = 0; char t[96]; unsigned n = put_str(t, 0, a); t[put_str(t, n, "=")] = 0; scr_log(t, b); }
static void scr_op_project();                  /* the phone shows its own screen (Exit): ask for AA again */
static int scr_op_park();                      /* L1 and the display list back to HmiMain, the route runs on; 0: cannot */
static void scr_op_open_page();                /* page 210 */
static void scr_op_main_page();                /* the plugin page */
static void scr_op_home(int how);              /* BMW main menu, on the HMI thread a moment later. 1: leave AA for it, 2: once more */
static int scr_home_page(const char* page);    /* aa_screen.h (a declaration there would not compile in test_screen.ps1) */
static int scr_op_hmi_list();                  /* display list {256}; 0: taken by HmiMain */
static void scr_op_hmi_own();                  /* HmiMain re-applies its own list */
#include "aa_screen.h"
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
static int cam_busy();
static int g_page_events = 1;                 /* 0: focus.off (page events exactly as FULL9) */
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
                if ((i == 11 && type == 16) || ((i == 4 || i == 12 || i == 13) && type == 19)) valid |= 1u << i;
            }
        }
    }
    key_dispatch(focus, values, valid);
}
/* Page 210 lost / got the focus, or was hidden / shown. on: 1 got it, 0 lost it, -1 the event does not say. */
static void page_event(int on, const char* what) {
    scr_log_val(what, on);
    scr_page_event(on, cam_busy());
}
static void key_dispatch(int focus, const unsigned* values, unsigned valid) {
    if (!focus) {
        int down = !(valid & (1u << 12)) || values[12] != 0;
        if ((valid & (1u << 11)) && (values[11] & 0xffff) == 2) {      /* BACK let go: short = Android Auto's, 0.8 s = out */
            int r = scr_back_key(down);
            if (r == 1 && g_aa_input && g_keymap[2]) { g_aa_input(CICAA_IN_KEY, g_keymap[2], 1); g_aa_input(CICAA_IN_KEY, g_keymap[2], 0); }
            if (r != 2) return;
        }
        /* First key on the (empty) AA page after AA was left: bring the picture back instead of sending the key to the phone. */
        if (g_focus_left && !g_live_user && g_aa_polling) {
            if (down && scr_now() - g_left_ms > 1500 && !cam_busy()) scr_return("key on the AA page");
            return;
        }
        aa_forward_key(values, valid);
        return;
    }
    /* Parameter 4 (bool) of the focus event: 1 got it, 0 lost it. */
    page_event(g_page_events && (valid & (1u << 4)) ? values[4] != 0 : -1, "focus event, gained");
}
static bool onKeys(void*, const KeyMap& map) { key_sample(0, &map); return false; }
static bool onFocus(void*, const KeyMap& map) { key_sample(1, &map); return false; }
/* Event 11 of the page, parameter 23 (bool): shown / hidden. Comes on every build, also where focus events do not. */
static bool onVisible(void*, const KeyMap& map) {
    unsigned hash = 0;
    if (reinterpret_cast<const unsigned*>(&map)[1] == 0) return false;
    const unsigned char* node = static_cast<const unsigned char*>(map.getAssocAt(23, hash));
    if (!node) return false;
    const bmw::Variant* value = reinterpret_cast<const bmw::Variant*>(node + 12);
    const unsigned* container = *reinterpret_cast<const unsigned* const*>(value);
    if (container && value->type() == 19) page_event(reinterpret_cast<const unsigned char*>(container)[4] != 0, "page event, visible");
    return false;
}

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
#include "cic_builds.h"
/* The name CarPlay's per-build rows (cic_builds.h) have for the running HmiMain. Two builds have another name here;
 * their 31 shared addresses, fingerprints and offsets are equal (checked), so it is the same HmiMain. */
static const char* build_row_name() {
    if (!g_iba_profile) return 0;
    if (g_iba_profile->xlat == kXlatC13) return "B1009-500-1019C (US E9x, Build 91)";
    if (g_iba_profile->xlat == kXlatF10Q) return "B1107-501-1123Q (Build 41)";
    return g_iba_profile->name;
}
/* FULL9 (upstream beterFlowControl): B1003-500-0947B's COSQNXGFLayerMgr has one virtual less, so SetAlpha /
 * GetAlpha sit lm_slot_delta slots off 14 / 15; its connection master's members sit pxy_delta bytes off. Both 0
 * for every other profile. */
static unsigned lm_slot(unsigned s) { return s + (g_iba_profile ? g_iba_profile->lm_slot_delta : 0); }
static int iba_has_row(const IbaProfile* p, unsigned long a) {
    if (!p->xlat) return 1;                                /* 9283417A: the addresses as written */
    for (unsigned i = 0; i < p->nxlat; ++i) if (p->xlat[i].from == a) return 1;
    return 0;
}
/* FULL9: the 24 fingerprints every profile translates (upstream's iba_firmware.h + iba_marshal.h). The other 23
 * of FULL7's 47 belong to HmiMain's video route (AuxIn file select, video connection master, video sink,
 * rectangles, layer helper): the profiles taken from the CarPlay port have no rows for them. */
static const unsigned long kIbaCore[] = {
    0x08201c58UL, 0x082c2148UL, 0x08d6ed6cUL, 0x08b9d1b0UL, 0x08d6ebbcUL, 0x08ae34e4UL, 0x08af0210UL, 0x08af0278UL,
    0x08aecdf4UL, 0x08aecd98UL, 0x08aec82cUL, 0x08b9d308UL, 0x08b9d460UL, 0x08d1ae64UL, 0x08d1a2fcUL, 0x082c2268UL,
    0x08d1f8c4UL, 0x08d1b368UL, 0x08d1ef70UL, 0x08d1b450UL, 0x0820cbe0UL,
    0x08d5c528UL, 0x08d5f9a4UL, 0x08d5fce4UL };
/* Vtables of the video route the plugin compares (iba_check): no fingerprint, but a row is needed too. */
static const unsigned long kIbaVideoVtables[] = { 0x09207650UL, 0x0922767cUL, 0x092276c0UL, 0x09227ab4UL };
static int iba_core(unsigned long a) {
    for (unsigned i = 0; i < sizeof kIbaCore / sizeof kIbaCore[0]; ++i) if (kIbaCore[i] == a) return 1;
    return 0;
}
/* 1 = the selected profile translates every video-route address (9283417A, E60, F30, C16A, F10 1123B, E90 C13,
 * F10 1123Q): FULL7's sink checks run as before. 0 = they are off and the video-route code is never called
 * (no untranslated HmiMain address is ever called). */
static int g_iba_vroute = 0;
static int iba_sig_ok(const IbaProfile* p, unsigned long a, const unsigned char* bytes) {
    for (unsigned i = 0; i < p->nfix; ++i) if (p->fix[i].from == a) { bytes = p->fix[i].bytes; break; }
    const unsigned char* code = (const unsigned char*)iba_xlat(p, a);
    for (unsigned j = 0; j < 32; ++j) if (code[j] != bytes[j]) return 0;
    return 1;
}
/* One fingerprint for profile selection (FULL9): a core one always (and the profile must have its row), a
 * video-route one only when the profile has a row for it. A profile with every row (C13, 9283417A, ...) is
 * therefore checked on all 47, exactly as FULL7. */
static int iba_fp_ok(const IbaProfile* p, unsigned long a, const unsigned char* bytes) {
    if (!iba_has_row(p, a)) return !iba_core(a);
    return iba_sig_ok(p, a, bytes);
}
static int iba_vroute_rows(const IbaProfile* p) {
    for (unsigned i = 0; i < IBA_N(kIbaAnchors); ++i) if (!iba_has_row(p, kIbaAnchors[i].address)) return 0;
    for (unsigned i = 0; i < IBA_N(kIbaMarshalSigs); ++i) if (!iba_has_row(p, kIbaMarshalSigs[i].address)) return 0;
    for (unsigned i = 0; i < IBA_N(kIbaVideoVtables); ++i) if (!iba_has_row(p, kIbaVideoVtables[i])) return 0;
    return iba_has_row(p, 0x08add9d4UL) && iba_has_row(p, 0x091fda28UL);
}
/* First profile whose anchors and marshal fingerprints all match the running HmiMain. */
static void put_file(const char* path, const char* text);
static const IbaProfile* iba_profile_select() {
    if (g_iba_profile_done) return g_iba_profile;
    g_iba_profile_done = 1;
    for (unsigned p = 0; p < IBA_N(kIbaProfiles); ++p) {
        const IbaProfile* pr = &kIbaProfiles[p];
        int bad = 0;
        for (unsigned i = 0; !bad && i < IBA_N(kIbaAnchors); ++i) bad = !iba_fp_ok(pr, kIbaAnchors[i].address, kIbaAnchors[i].bytes);
        for (unsigned i = 0; !bad && i < IBA_N(kIbaMarshalSigs); ++i) bad = !iba_fp_ok(pr, kIbaMarshalSigs[i].address, kIbaMarshalSigs[i].bytes);
        if (!bad) { g_iba_profile = pr; g_iba_vroute = iba_vroute_rows(pr); put_file(AAP_HMI_PROFILE, pr->name); return pr; }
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
/* A member of the connection master (offsets written for the E9x build, + the profile's pxy_delta). */
static void* iba_cm(unsigned n) { return iba_off(g_iba_cm, n + (g_iba_profile ? g_iba_profile->pxy_delta : 0)); }
/* ProcUnit -> executor: +0x3b8 on the C13 HmiMain (B1009-500-1019C, AA 1.1.4e, only that one is tried there as
 * in FULL7), elsewhere +0x3c8 first, then upstream's verified scan (iba_capture_pu). */
static unsigned g_exec_offset = 0;
static unsigned iba_pu_exec_off() { return g_exec_offset; }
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
/* The first two: answers to the DSP audio session's own requests (aa_dspaudio.h), 0 in BT Audio mode. */
static int media_result(unsigned short h, int ok);
static int speech_result(int release, unsigned short h, int ok);
static void iba_audio_ack(void*, unsigned short h) { if (!speech_result(0, h, 1) && !media_result(h, 1)) iba_event(IBA_AUDIO, h, 1); }
static void iba_audio_err(void*, unsigned short h, unsigned char) { if (!speech_result(0, h, 0) && !media_result(h, 0)) iba_event(IBA_AUDIO, h, 0); }
static void iba_release_ack(void*, unsigned short h) { if (!speech_result(1, h, 1)) iba_event(IBA_RELEASE, h, 1); }
static void iba_release_err(void*, unsigned short h, unsigned char) { if (!speech_result(1, h, 0)) iba_event(IBA_RELEASE, h, 0); }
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
    alog_val("HmiMain video route rows (0 = sink checks off)", g_iba_vroute);
    return 1;
}
static int iba_list(void* proxy, unsigned offset, void* cb, int property = 0) {
    typedef int (*AddListener)(void*, void*, void*, unsigned);
    if (!iba_before("register listener")) return 0;
    /* + pxy_delta as upstream (non-zero only on B1003-500-0947B, which has only the connection master here) */
    return ((AddListener)(property ? iba_a(0x082c2268UL) : iba_a(0x082c2148UL)))(iba_off(proxy, offset + (g_iba_profile ? g_iba_profile->pxy_delta : 0)), g_iba_target, cb, 0);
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
    if (!g_iba_vroute) {
        /* FULL9: a profile without the video-route rows (upstream's, from the CarPlay port). Only the connection
           master (audio C4 / 0x31) is created, checked and listened to, as upstream does; the AuxIn, video
           connection master and video sink are never created, so their checks (busy sink, route table) are off. */
        if (!g_iba_cm) { iba_ui(app, "CIC connection master missing"); return 0; }
        if (*(unsigned long*)iba_cm(0x6c8) != iba_a(0x0920cbbcUL)) { iba_ui(app, "Unexpected service layout"); return 0; }
    } else {
    g_iba_aux = ((Factory)iba_a(0x08b64d18UL))(38);
    g_iba_vcm = ((Factory)iba_a(0x08ce0fc4UL))(1);
    g_iba_sink = ((Factory)iba_a(0x08ce328cUL))(1);
    if (!(g_iba_cm && g_iba_aux && g_iba_vcm && g_iba_sink)) { iba_ui(app, "CIC video services missing"); return 0; }
    if (*(unsigned long*)iba_cm(0x6c8) != iba_a(0x0920cbbcUL) ||
        *(unsigned long*)iba_off(g_iba_vcm, 0x6c8) != iba_a(0x092276c0UL) ||
        *(unsigned long*)iba_off(g_iba_vcm, 0x760) != iba_a(0x0922767cUL) ||
        *(unsigned long*)iba_off(g_iba_aux, 0x1de4) != iba_a(kIbaSelectVtable) ||
        *(unsigned long*)iba_off(g_iba_sink, 0xa48) != iba_a(kIbaStartVtable)) { iba_ui(app, "Unexpected service layout"); return 0; }
    }
#define IBA_LIST(p, o, f) if (!iba_list(p, o, (void*)&f)) { iba_ui(app, "Could not register listener"); return 0; }
    IBA_LIST(g_iba_cm, 0x754, iba_audio_ack)
    IBA_LIST(g_iba_cm, 0x6f4, iba_audio_err)
    IBA_LIST(g_iba_cm, 0x7ec, iba_release_ack)
    IBA_LIST(g_iba_cm, 0x78c, iba_release_err)
    if (!g_iba_vroute) { g_iba.checked(); alog("CHECK_OK (connection master only)"); return 1; }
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
    if (!g_iba_vroute || !g_iba_sink) return 0;            /* FULL9: never called without the video-route rows */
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
    if (!g_iba_vroute || !g_iba_sink) return 0;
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
        if (g_aa_busy && g_aa_busy() && g_aa_input) { g_auto_again = 1; g_aa_input(CICAA_IN_BYEBYE, 0, 0); alog("Full screen changed: new session"); }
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
    if (!g_iba_vroute || !g_iba_sink) return 0;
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
    if (!g_iba_vroute || !g_iba_sink) { iba_ui(app, "No video route on this HmiMain"); return 0; }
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
    g_dsp_pid = spawnl(P_NOWAIT, AAP_LIVE, AAP_LIVE, "live", g_logs ? AAP_LOGDIR "/cicaalive.log" : "", (char*)0);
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
static void menu_hide_for_video() {
    g_menu_hidden = 1; g_menu_idx = -1; g_menu_hold_on = 0;
    if (g_iba_mgr) {
        int i = menu_find_layer();
        unsigned long* vt = *(unsigned long**)g_iba_mgr;
        if (i >= 0 && vt[lm_slot(14)] == iba_a(0x08af0210UL) && vt[lm_slot(15)] == iba_a(0x08af0278UL)) {
            typedef int (*GetAlpha)(void*, unsigned, unsigned char*);
            typedef void (*SetAlpha)(void*, unsigned, unsigned);
            unsigned char a = 255; if (((GetAlpha)vt[lm_slot(15)])(g_iba_mgr, (unsigned)i, &a)) g_menu_saved = a;
            ((SetAlpha)vt[lm_slot(14)])(g_iba_mgr, (unsigned)i, 0); g_menu_idx = i;
        }
    }
    LmgrShow f = lmgr_show_fn();
    if (f) { int cids[1] = {28}; f(cids, 1, 0); }
    if (g_menu_idx < 0) g_menu_hold_on = 1;   /* fallback: re-assert every 500 ms */
}
static void menu_hold(long now) {
    if (!g_menu_hidden || !g_menu_hold_on || !g_lmgr_show || now - g_menu_last < 500) return;
    g_menu_last = now; int cids[1] = {28}; g_lmgr_show(cids, 1, 0); g_menu_reasserts++;
}
static void menu_restore() {
    if (!g_menu_hidden) return;
    g_menu_hidden = 0;
    if (g_menu_idx >= 0 && g_iba_mgr) {
        unsigned long* vt = *(unsigned long**)g_iba_mgr;
        typedef void (*SetAlpha)(void*, unsigned, unsigned);
        ((SetAlpha)vt[lm_slot(14)])(g_iba_mgr, (unsigned)g_menu_idx, g_menu_saved); g_menu_idx = -1;
    }
    LmgrShow f = lmgr_show_fn();
    if (f && g_menu_hold_on) { int cids[1] = {256}; f(cids, 1, 0); }
    g_menu_reasserts = 0; g_menu_last = 0; g_menu_hold_on = 0;
}
#if AAP_CPL_STYLE
/* ---------------- CarPlay-style picture (test build 1.1.2-cpl1) ----------------
 * Why: on C13 HmiMain never registers the IBA video route of AA (route table conn=0)
 * and switches the VP1 capture off ~1 s after the video layer shows ("dev-videoctrl:
 * VP1: vcap disabled") while the DSP keeps decoding: the picture freezes. CarPlay
 * (cic_cpl) does not use that path: its DSP image writes RGB straight into the Carmine
 * L1 surfaces (libcicplay "RGB route"), the plugin takes L1 (capture unbound) and shows
 * display list {29}. This build does the same with libcicplay's exports, in the order
 * CPPlugin 2026.12.11 uses them (reverse engineered):
 *   cicplay_rgb_start() once the stream runs; every tick cicplay_rgb_poll() and
 *   cicplay_l1_state(); state 1 (ready) -> cicplay_l1_take(); 0 = taken ->
 *   lmgrShowDisplayables({29},1,0) + cicplay_l1_assert("own show"); re-shown when
 *   HmiMain showed its own lists (cicplay_l1_hmi_shows changed, "menu hold").
 *   HmiMain showing cid 28 (camera...) makes libcicplay bind the capture back itself
 *   (state 3); the plugin takes L1 again when it is ready.
 *   Stop: cicplay_rgb_stop() (hands L1 back, surfaces freed when the DSP is idle), then
 *   display list {0x100} so the CIC menu returns. */
typedef int (*CplInt)(void);
typedef int (*CplWho)(const char*);
static CplInt g_cpl_rgb_start = 0, g_cpl_rgb_poll = 0, g_cpl_rgb_stop = 0, g_cpl_l1_state = 0, g_cpl_l1_take = 0, g_cpl_l1_hmi = 0;
static CplWho g_cpl_l1_assert = 0;
typedef void (*CplRelease)(const char*);
static CplRelease g_cpl_l1_release = 0;
static int g_cpl_listed = 0;              /* our list {29} is the one we asked for last */
static int g_cpl_given = 0;               /* HmiMain has its own list back (parked) */
static volatile int g_show_force = 0;     /* Connect: AA must come up, whatever we believed */
static int auto_request(int command);
static int g_cpl_on = 0, g_cpl_last_poll = -9, g_cpl_last_l1 = -9, g_cpl_hmi_seen = -1, g_cpl_holds = 0;
#include "cic_camguard.h"
static int scr_op_app() { return cam_app(); }
static int cpl_load() {
    if (g_cpl_rgb_start) return 1;
    void* h = dlopen(AAP_CPL_LIB, 2 /* RTLD_NOW; libcicaa already loaded it */);
    if (!h) { alog("CPL: libcicplay.so not loadable"); return 0; }
    g_cpl_rgb_poll = (CplInt)dlsym(h, "cicplay_rgb_poll");
    g_cpl_rgb_stop = (CplInt)dlsym(h, "cicplay_rgb_stop");
    g_cpl_l1_state = (CplInt)dlsym(h, "cicplay_l1_state");
    g_cpl_l1_take = (CplInt)dlsym(h, "cicplay_l1_take");
    g_cpl_l1_hmi = (CplInt)dlsym(h, "cicplay_l1_hmi_shows");          /* optional */
    g_cpl_l1_assert = (CplWho)dlsym(h, "cicplay_l1_assert");          /* optional */
    g_cpl_l1_release = (CplRelease)dlsym(h, "cicplay_l1_release");    /* optional: camera guard */
    CplInt start = (CplInt)dlsym(h, "cicplay_rgb_start");
    if (!(start && g_cpl_rgb_poll && g_cpl_rgb_stop && g_cpl_l1_state && g_cpl_l1_take)) { alog("CPL: libcicplay.so lacks the RGB route exports"); return 0; }
    g_cpl_rgb_start = start; alog("CPL: libcicplay RGB route exports found");
    return 1;
}
static void cpl_show_l1(const char* why) {
    LmgrShow f = lmgr_show_fn();
    int rc = -1;
    if (f) { int cids[1] = {29}; rc = f(cids, 1, 0); g_cpl_listed = 1; g_cpl_given = 0; scr_give_cancel(); }
    if (f && rc == 0 && g_cpl_l1_assert) g_cpl_l1_assert(why);
    if (g_cpl_l1_hmi) g_cpl_hmi_seen = g_cpl_l1_hmi();
    if (!f) alog("CPL: lmgrShowDisplayables not found");
    else if (why[0] != 'm' || (++g_cpl_holds % 20) == 1) { alog(why); alog_val("CPL: show list {29} rc", rc); }
}
static int cpl_show_begin(bmw::PluginApp* app) {
    if (!cpl_load()) { g_iba.failed = 1; iba_ui(app, "libcicplay.so missing (install CarPlay)"); return 0; }
    if (!iba_before("CPL rgb_start")) return 0;
    cam_arm();                                 /* without it (checks failed, camguard.off) all as before */
    int rc = g_cpl_rgb_start();
    alog_val("CPL: rgb_start (0 ok, -1 stream off, -3 failed route)", rc);
    if (rc != 0) { g_iba.failed = 1; iba_ui(app, "No picture: DSP route not available"); return 0; }
    g_cpl_on = 1; g_cpl_last_poll = g_cpl_last_l1 = -9; g_cpl_hmi_seen = -1; g_cpl_holds = 0;
    g_cpl_listed = g_cpl_given = 0; scr_give_cancel(); g_parked = 0; g_proj_last = 1; g_exit_page = 0; g_show_force = 0; cam_reset();
    return 1;
}
static void cpl_show_end() {
    if (!g_cpl_on) return;
    g_cpl_on = 0;
    int rc = g_cpl_rgb_stop();
    alog_val("CPL: rgb_stop (L1 handed back)", rc);
    if ((g_cam_b || g_cpl_given) && !g_cpl_listed) { g_cam = 0; alog("CPL: the BMW screen is up already"); return; }   /* or still asked for: auto_tick */
    if (cam_busy()) {                          /* {0x100} alone would drop the camera's layer */
        scr_give_cancel(); cam_give_back(); g_cpl_listed = 0; g_cam = 0; alog("CPL: stopped under a camera/PDC view, HmiMain's own list kept");
        return;
    }
    g_cpl_listed = 0; g_cam = 0;
    scr_give_begin(0);
}
static int scr_op_hmi_list() {
    LmgrShow f = lmgr_show_fn(); int cids[1] = {256};
    if (!f) return 0;                          /* nothing to ask again */
    int rc = f(cids, 1, 0);
    if (g_give_tries < 1) alog_val("CPL: show list {0x100}", rc);
    return rc;
}
static void scr_op_hmi_own() { if (g_cam_b) cam_give_back(); }
/* The picture off the screen, the route and the decoder go on (flips are only noted while L1 is not taken). HMI thread. */
static int scr_op_park() {
    if (!g_cpl_l1_release) { alog("no cicplay_l1_release: the display stops instead"); auto_request(4); return 0; }
    g_cpl_l1_release("AA hidden");
    if (g_cpl_listed) {
        g_cpl_listed = 0; g_cpl_given = 1;
        scr_give_begin(cam_busy());
    }
    g_cpl_hmi_seen = -1;
    return 1;
}
/* Parked and HmiMain's own video layer is asked for (DVD, TV, video from USB): that needs the DSP we decode on. */
static void parked_video_check(int app) {
    static int n = 0;
    if (!g_parked || g_live_user || !g_cam_b || (app >= 11 && app <= 13) || !cam_view_mem()) { n = 0; return; }
    if (++n == 8) { alog("another CIC video while AA is hidden: AA's decoder stops, it starts again with AA"); auto_request(4); }
}
static void cpl_tick(bmw::PluginApp* app) {
    if (!g_cpl_on) return;
    int p = g_cpl_rgb_poll();
    if (p != g_cpl_last_poll) { g_cpl_last_poll = p; alog_val("CPL: rgb_poll (-1 failed, 0 idle, 1 wait, 2 showing, 3 stopping)", p); }
    if (p < 0) { if (!g_iba.stopping && !g_iba.failed) { g_iba.failed = 1; iba_ui(app, "Picture route failed (see cicaa.log)"); } return; }
    int st = g_cpl_l1_state();
    if (st != g_cpl_last_l1) { g_cpl_last_l1 = st; alog_val("CPL: l1_state (0 off, 1 ready, 2 taken, 3 blocked by cid 28, 4 paused)", st); }
    if (g_show_force) {
        /* The Connect button could be pressed, so AA is not on the screen. Nothing may keep it away but a real view. */
        g_show_force = 0;
        int cur = cam_app();
        if (!(cur >= 11 && cur <= 13)) {
            if (g_cam || cam_view_mem()) alog("Connect: camera guard state cleared");
            g_cam = 0; g_cam_c26_ignore = g_cam_b && cam_c26();
        }
        if (g_live_disp) scr_park();
    }
    int view = cam_tick(st);                   /* a camera / PDC view has the screen */
    parked_video_check(g_cam_b ? cam_app() : -1);
    if (!scr_tick(view, g_aa_proj ? g_aa_proj() != 0 : 1)) return;
    if (st == 1) {
        int t = g_cpl_l1_take();
        alog_val("CPL: l1_take (0 taken, 1 later, -1 failed)", t);
        if (t < 0) { if (!g_iba.stopping) { g_iba.failed = 1; iba_ui(app, "L1 take failed"); } return; }
        if (t == 0) cpl_show_l1("own show");
    } else if (st == 2 && g_cpl_l1_hmi && g_cpl_l1_hmi() != g_cpl_hmi_seen) cpl_show_l1("menu hold");
}
#endif
/* Geometry hold + fade-in (HMI thread, every auto_tick ~250 ms while the layer is on).
 * Car finding: right after StartVideo the DVD service sets the sink rectangles back to
 * its own PAL window, sometimes several times during the first second ("full screen for
 * a moment, then the small PAL window"). So the rectangles are compared with what we saw
 * last time and our geometry is applied again whenever someone changed them. The layer
 * is made visible after 4 ticks without a correction, at the latest after 12 ticks. */
static short g_geo_seen[2][4];
static int g_geo_stable = 0, g_geo_ticks = 0, g_geo_visible = 0;
static void geo_read(short r[2][4]) {
    for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j)
        r[i][j] = ((short*)iba_off(g_iba_sink, (i ? 0xbfc : 0xb78) + 124))[j];
}
static void geometry_hold(bmw::PluginApp* app) {
    if (!g_iba_layer || !g_iba_sink || !g_iba_mgr) {
        for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j) g_geo_seen[i][j] = 0;
        g_geo_stable = g_geo_ticks = g_geo_visible = 0;
        return;
    }
    short cur[2][4]; geo_read(cur);
    int changed = 0;
    for (unsigned i = 0; i < 2; ++i) for (unsigned j = 0; j < 4; ++j) if (cur[i][j] != g_geo_seen[i][j]) changed = 1;
    if (changed) { g_geo_stable = 0; iba_apply_geometry(app); geo_read(g_geo_seen); }
    ++g_geo_ticks; ++g_geo_stable;
    if (!g_geo_visible && (g_geo_stable >= 4 || g_geo_ticks >= 12)) {
        unsigned long* vt = *(unsigned long**)g_iba_mgr;
        typedef void (*SetAlpha)(void*, unsigned, unsigned);
        ((SetAlpha)vt[lm_slot(14)])(g_iba_mgr, 26, 255);
        g_geo_visible = 1; alog("video layer visible");
    }
}
/* One step of the native flow (HMI thread only). */
static void iba_do(bmw::PluginApp* app, int stopping) {
    if (pthread_self() != g_iba_tid) { iba_ui(app, "Action outside the HMI thread"); return; }
    if (!g_iba.ready) { if (!stopping) iba_check(app); return; }
    if (g_iba_suspended) { iba_ui(app, "Callback outside the HMI thread"); return; }
    g_iba.expire(mono_ms());
    if (stopping) g_iba.stopping = 1;
    IbaOp op = g_iba.next();
    if (g_iba.stopping && (op == IBA_DISCONNECT || op == IBA_RELEASE || op == IBA_DONE) && !iba_restore_sink(app)) return;
#if AAP_CPL_STYLE
    /* L1 back and cicaalive ended before the audio release (there is no IBA_STOP step). */
    if (g_iba.stopping) { cpl_show_end(); if (!live_reap()) return; }
#endif
    if (op >= IBA_WAIT) return;
    if (op == IBA_AUDIO) {
        if (!file_exists(AAP_LIVE)) { iba_ui(app, "cicaalive missing (reinstall)"); return; }
        /* FULL9: the busy-sink check and the rectangle snapshot need the video-route rows; without them they
           are skipped (as upstream, which dropped them): the picture is on L1, the sink is never touched. */
        if (g_iba_vroute) {
            if (!iba_idle_sink()) return;
            if (!iba_snapshot_rect()) return;
        }
    }
#if AAP_CPL_STYLE
    if (op == IBA_SHOW) {
        if (!live_prepare(app)) return;                 /* CarPlay's cicaalive feeds the DSP */
        if (!g_cpl_on && !cpl_show_begin(app)) return;
        g_iba.issue(op, 0, mono_ms()); g_iba.ack(op, 0, 1);
        return;                                         /* L1 is taken in cpl_tick() */
    }
#endif
    /* Not reached in this CPL build (IBA_SHOW returned above; next() never gives CONNECT / START / STOP /
       DISCONNECT). FULL9: still refused outright without the video-route rows. */
    if (!g_iba_vroute && (op == IBA_SHOW || op == IBA_CONNECT || op == IBA_START || op == IBA_STOP || op == IBA_DISCONNECT)) {
        g_iba.failed = 1; iba_ui(app, "No video route on this HmiMain"); return;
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
        if (vt[lm_slot(14)] != iba_a(0x08af0210UL) || vt[lm_slot(15)] != iba_a(0x08af0278UL)) { g_iba.failed = 1; return; }
        typedef int (*GetAlpha)(void*, unsigned, unsigned char*);
        if (!((GetAlpha)vt[lm_slot(15)])(g_iba_mgr, 26, &g_iba_alpha)) { g_iba.failed = 1; return; }
        g_iba.issue(op, 0, mono_ms());
        typedef void (*SetAlpha)(void*, unsigned, unsigned);
        /* Layer 26 starts transparent; geometry_hold() makes it visible once the CIC has
           stopped changing the rectangles (no flash of a wrong-sized picture). */
        ((SetAlpha)vt[lm_slot(14)])(g_iba_mgr, 26, 0);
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
        ((SetAlpha)vt[lm_slot(14)])(g_iba_mgr, 26, g_iba_alpha);
    }
    if (op == IBA_START && (!iba_idle_sink() || !iba_snapshot_rect())) return;
    if (!iba_before(kIbaNames[op])) return;
    unsigned h = iba_handle();
    if (!g_iba.issue(op, h, mono_ms())) return;
    int rc = 0;
    typedef int (*Connection)(void*, unsigned short, unsigned short);
    typedef int (*VideoConnection)(void*, unsigned short, int, int);
    typedef int (*SinkRun)(void*, unsigned short);
    if (op == IBA_AUDIO) rc = ((Connection)iba_a(0x08b9d308UL))(iba_cm(0x6c8), (unsigned short)h, 0xc4);
    else if (op == IBA_RELEASE) rc = ((Connection)iba_a(0x08b9d460UL))(iba_cm(0x760), (unsigned short)h, 0xc4);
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
static int iba_exec_at(void* pu, unsigned off) {
    unsigned long* ex = *(unsigned long**)iba_off(pu, off);
    return (unsigned long)ex == iba_a(kExecVptr) && ex[5] == iba_a(kExecLoop);   /* ex[5] read only after the vptr matched */
}
static void iba_capture_pu() {
    if (!iba_profile_select()) return;
    void* pu = ((IbaCurrentPU)iba_a(0x08d5c528UL))();
    if (!pu) return;
    unsigned off = 0;
    if (g_iba_profile->xlat == kXlatC13) off = iba_exec_at(pu, 0x3b8u) ? 0x3b8u : 0;   /* C13: exactly FULL7 */
    else {
        /* FULL9 (upstream executor_offset): +0x3c8 first, then every aligned slot 0x100..0x7fc. */
        if (iba_exec_at(pu, 0x3c8u)) off = 0x3c8u;
        for (unsigned i = 0x100; !off && i < 0x800; i += 4) if (i != 0x3c8u && iba_exec_at(pu, i)) off = i;
    }
    if (!off) { alog("HMI: no verified executor, queue disabled"); return; }
    alog_val("HMI: executor offset", off);
    g_exec_offset = off; g_iba_pu = pu; g_iba_marshal_ok = 1;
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
 *  - autoconnect (only when on in the menu, not after Disconnect) and the reconnect after a broken session:
 *    FULL11b: as FULL10, 10 s after the plugin start, then every 2 s, no wait for the CIC to settle. aa_autowatch.h is
 *    only the reconnect after a broken session.
 *  - FULL11, AA Audio only: the music DSP's writer and connections (aa_dspaudio.h).
 * The connection calls must run on the HMI thread: same executor as iba_queue(), own runnable. */
static bool onConnect(void* obj, const bmw::Parcel&);
static unsigned long g_aux_run[16], g_aux_run_vt[12];
static unsigned long g_aux_mtx[16];
static int g_aux_mtx_ok = 0, g_aux_pending = 0, g_bt_speech = 0;
static volatile int g_aux_job_connect = 0, g_aux_job_old = 0;   /* watch token; FULL10's autoconnect */
#include "aa_dspaudio.h"
static unsigned short g_speech_h = 0;
/* BT Audio: connection 0x31, as FULL10. In a DSP audio session only an old 0x31 is released. */
static volatile int g_want_home = 0;
static void go_home_job();
static int bt_speech_want() { return !g_dra_mode && g_live_disp && g_aa_speech_want && g_aa_speech_want(); }
static void speech_apply() {
    int want = bt_speech_want();
    if (want == g_bt_speech) return;
    if (!g_iba_cm) {                                   /* MICDBG: route can never come up */
        static int warned = 0;
        if (!warned) { warned = 1; alog_val("speech: 0x31 wanted but no IBA connection manager", want); }
        return;
    }
    typedef int (*Connection)(void*, unsigned short, unsigned short);
    if (want) {
        g_speech_h = (unsigned short)iba_handle();
        int rc = ((Connection)iba_a(0x08b9d308UL))(iba_cm(0x6c8), g_speech_h, 0x31);
        g_bt_speech = 1; alog_val("speech: request 0x31", rc); alog_val("speech: handle", g_speech_h);
    } else {
        int rc = ((Connection)iba_a(0x08b9d460UL))(iba_cm(0x760), g_speech_h, 0x31);
        g_bt_speech = 0; alog_val("speech: release 0x31", rc);
        if (g_live_disp && g_iba_keep_audio && g_iba.handles[IBA_AUDIO]) {
            rc = ((Connection)iba_a(0x08b9d308UL))(iba_cm(0x6c8), (unsigned short)g_iba.handles[IBA_AUDIO], 0xc4);
            alog_val("speech: C4 again", rc);
        }
    }
}
static int autoconnect_ready();
static int connect_ready();
static bool connect_aa(bmw::PluginApp*, int);
#include "aa_autoconnect.h"
#define AA_USB_NODE "/dev/io-usb/io-usb"
#define AA_AUTO_MARK AAP_DIR "/autostart.run"
#define AA_AUTO_RETRY AAP_DIR "/autostart.retry"
typedef int (*WatchFn)(int);
static WatchFn g_watch;
static volatile int g_auto_session, g_auto_shown, g_auto_ended, g_auto_reset;
static volatile unsigned g_recover_since, g_job_since;
static void auto_clear_marks() { unlink(AA_AUTO_MARK); unlink(AA_AUTO_RETRY); }
static void auto_end(int shown) {
    if (g_auto_session) auto_clear_marks();
    g_auto_shown = shown;
    ++g_auto_ended;
}
static void open_main_job();
static void aux_jobs() {
    int token = g_aux_job_connect;
    if (token) {
        if (g_app && connect_ready() && (g_recover_n || file_exists(AAP_AUTO_ON)) &&
            (unsigned)mono_ms() - g_job_since < 20000u && file_exists(AA_USB_NODE) && g_watch && g_watch(2) == token) {
            g_auto_session = 1;
            put_file(AA_AUTO_MARK, "1");
            if (g_recover_n) { --g_recover_n; alog_val("AA recovery, attempts left", g_recover_n); }
            else alog("autoconnect: USB stable");
            connect_aa(g_app, 1);
            if (!g_aa_polling) auto_end(0);
        }
        g_aux_job_connect = 0;
    }
    if (g_aux_job_old) {
        g_aux_job_old = 0;
        if (g_app && autoconnect_ready()) { alog("autoconnect"); connect_aa(g_app, 0); }
    }
    speech_apply();
    if (g_dra_mode && g_iba_cm && g_iba.ready) { static int tried = 0; if (!tried) { tried = 1; g_iba_tid = pthread_self(); audio_table_init(); } }
    dsp_speech_apply();
    dsess_apply();
    go_home_job();
    open_main_job();
}
static void aux_cb(void* epoch, int, void* runnable) {
    if ((unsigned long)epoch == g_iba_epoch && !auto_is_shutdown() && pthread_self() == g_hmi_tid &&
        runnable == (void*)g_aux_run && ((IbaCurrentPU)iba_a(0x08d5c528UL))() == g_iba_pu) {
        aux_jobs();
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
    int id = ((Add)iba_a(0x08d5f9a4UL))(iba_off(g_iba_pu, iba_pu_exec_off()), (void*)g_iba_epoch, (void*)&aux_cb, 0, (void*)g_aux_run);
    if (id == -1) g_aux_pending = 0;
    pthread_mutex_unlock(g_aux_mtx);
    return id != -1;
}
/* Autoconnect presses Connect only when that would really start a session: not while the
 * previous video is still closing or libcicaa is missing (onConnect would only rewrite the
 * status line every 2 s), not after Disconnect, and only when enabled in the menu. */
static int autoconnect_ready() {
    return !g_aa_polling && !g_user_off && !g_live_disp && file_exists(AAP_AUTO_ON) && file_exists(AAP_LIB) &&
           !auto_busy_control() && !g_iba.owns_resources() && !g_iba_layer && !g_iba_source_changed;
}
static int connect_ready() {
    return !g_aa_polling && !g_user_off && !g_live_disp && !auto_busy_control() && !g_iba.owns_resources() &&
           !g_iba_layer && !g_iba_source_changed &&
#if AAP_CPL_STYLE
           !g_cpl_on &&
#endif
           (!g_aa_busy || !g_aa_busy()) && file_exists(AAP_LIB);
}
static volatile int g_ptt_state = 0;
static volatile int g_aux_stop = 0;
#include "aa_autowatch.h"
static int want_main();
static int g_aux_tid = 0, g_aux_tid_ok = 0;
static void* aux_thread(void*) {
    struct timespec t = {0, 100000000};
    long start = mono_ms(), last_try = 0; int disp = 0, shown_once = 0, reclaim_armed = 0, find_pid = 0, find_done = 0;
    AutoWatch watch; watch.init((unsigned)start);
    while (!g_aux_stop && g_app) {
        nanosleep(&t, 0);
        if (g_aux_stop) break;
        long now = mono_ms();
        /* AA Audio: the search for the AUX input's name (1-1.5 s of reading) once at plugin start, read only into a
           cache; "aux dec2" at the AA start then only checks it. */
        if (!find_done && g_aa_polling) find_done = 1;
        else if (!find_done && now - start >= 2000 && AAP_DSP_AUDIO()) {
            find_done = 1;
            find_pid = spawnl(P_NOWAIT, AAP_AADSP, AAP_AADSP, "aux", "find", g_logs ? AAP_LOGDIR "/aadsp.log" : "", (char*)0);
            if (find_pid < 0) find_pid = 0;
            alog_val("dsp audio: aux find pid", find_pid);
        }
        if (find_pid > 0) { int st = 0; if (waitpid(find_pid, &st, WNOHANG) == find_pid) { alog_val("dsp audio: aux find exit code", (st >> 8) & 0xff); find_pid = 0; } }
        int d = g_live_disp;
        if (d != disp) { disp = d; g_ptt_state = 0; if (g_aa_mic_hold) g_aa_mic_hold(d); }
        /* AA picture back (not the first one of the session): another source may have taken the speakers meanwhile. */
        if (d && !shown_once) shown_once = 1;
        else if (d && reclaim_armed && g_dra_mode) { g_dsess_reclaim = 1; reclaim_armed = 0; }
        if (!d && shown_once) reclaim_armed = 1;
        if (!g_aa_polling) shown_once = reclaim_armed = 0;
        if (g_ptt_at && (!d || !g_aa_polling || (g_aa_speech_want && g_aa_speech_want()))) g_ptt_at = 0;
        if (cam_view_mem()) g_view_ms = now | 1;
        scr_home_watch();
        if (!file_exists(AAP_AUTO_ON)) watch.poll((unsigned)now);
        else {
            if (watch.watching) watch.close();
            if (now - start >= 10000 && now - last_try >= 2000 && autoconnect_ready()) { last_try = now; g_aux_job_old = 1; }
        }
        if (bt_speech_want() != g_bt_speech || g_aux_job_connect || g_aux_job_old || g_want_home || want_main() ||
            speech_needs_tick() || dsess_dirty() || g_dsess_reclaim) aux_queue();
    }
    watch.close();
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
static void scr_op_open_page() { if (g_app) g_app->triggerEvent(EVENT_OPEN_AA); }
static void scr_op_main_page() { g_main_page_ms = mono_ms() | 1; if (g_app) g_app->triggerEvent(EVENT_MAIN); }
static void scr_op_project() { if (g_aa_proj && !g_aa_proj() && g_aa_project) g_aa_project(); }
static void scr_op_home(int how) { g_want_home = how; }
struct NativeBackend {
    bmw::PluginApp* app;
    explicit NativeBackend(bmw::PluginApp* a) : app(a) {}
    IbaState& state() { return g_iba; }
    bool held() { return g_dsp_pid || g_iba_layer ||
#if AAP_CPL_STYLE
        g_cpl_on ||
#endif
        g_iba_source_changed || g_iba.owns_resources() || g_iba.pending(); }
    bool busy() { return held() || g_iba_restore_failed || g_iba_suspended; }
    bool unlimited() { return true; }
    bool preflight(int) {
        if (!file_exists(AAP_LIVE)) { message("cicaalive not installed."); return false; }
#if AAP_CPL_STYLE
        if (!file_exists(AAP_CPL_LIB) || !file_exists(AAP_DSP_IMG)) { message("CarPlay (cic_cpl) not installed."); return false; }
#endif
        return true;
    }
    void select(int) {}
    void prepare() { iba_check(app); }
    bool restart() { iba_restart(); return g_iba.untouched() != 0; }
    void step(int stopping, long) { iba_do(app, stopping); }
    const char* last_message() { return g_iba_msg[0] ? g_iba_msg : "Could not complete the operation."; }
    void message(const char* s) {
        /* AA video on screen -> open our TerminalUI page (iDrive keys come to us). */
        if (str_eq(s, "Player started.")) {
            scr_log("display ON", "");
            if (!g_parked) {
                g_live_disp = 1; g_live_disp_ms = mono_ms();
                /* not over a camera / PDC view: the guard opens the page once the view is gone */
                if (cam_busy()) alog("AA page waits for the end of the camera/PDC view"); else if (g_live_user) app->triggerEvent(EVENT_OPEN_AA);
            }
        }
        else if ((g_live_disp || g_parked) && (str_eq(s, "Stopped.") || str_eq(s, "Error; resources released.") || str_eq(s, "Stopping and releasing resources..."))) {
            int shown = g_live_disp;
            g_live_disp = g_parked = 0; scr_log("display OFF: ", s);
            /* A failed start is tried again by the poll thread: the AA page stays for it. */
            int again = g_auto_player.error && g_aa_polling && g_aa_busy && g_aa_busy() && g_route_fails < SCR_FAILS_MAX;
            if (shown && g_live_user && !again && !cam_busy()) scr_op_main_page();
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
    menu_hold(mono_ms());
    geometry_hold(app);
#if AAP_CPL_STYLE
    cpl_tick(app);
    scr_give_try(cam_busy());
#endif
    pthread_mutex_lock(g_auto_mtx);
    g_auto_need_tick = !g_auto_abort && (g_auto_player.active()
#if AAP_CPL_STYLE
        || g_give_tries >= 0
#endif
        );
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
/* 1 = taken (or a stop), 0 = dropped: the worker is still busy */
static int auto_request(int command) {
    if (!g_auto_ready || auto_is_shutdown()) return 0;
    int previous = 0;
    pthread_mutex_lock(g_auto_mtx);
    if (g_auto_worker) {
        if (command == 4) { g_auto_command = 4; g_auto_abort = 0; }
        pthread_mutex_unlock(g_auto_mtx);
        return command == 4;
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
    return !rc;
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
#if AAP_CPL_STYLE
    if (g_aa_vready) return g_aa_vready();
#endif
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
static void features_log();
static volatile int g_want_main = 0;           /* aux_cb: open the plugin's page */
static void* aa_poll_thread(void*) {
    bmw::PluginApp* app = g_app;
    char st[96];
    int running = 0, fails = 0; long next_try = 0;
    int picture = 0; unsigned picture_ms = 0;
    g_live_user = 1; g_focus_left = 0; g_route_fails = 0; g_hard_key = 0; keymap_load();
    if (g_auto_session && g_recover_hidden) { g_live_user = 0; g_focus_left = 1; g_leave_user = 1; }   /* reconnect in the background */
    alog("=== AA session ===");
    features_log();
    if (!dsp_patch_ensure()) { ui(app, MODEL_STATUS, "Could not load the patched DSP (reinstall)"); }
    while (app) {
        sleep(1);
        status_show(app, snap(g_aa_status(), st, sizeof st));
#if AAP_CPL_STYLE
        if (!picture && g_live_disp && g_cpl_on && g_cpl_last_poll == 2) { picture = 1; picture_ms = (unsigned)mono_ms() | 1u; }
#else
        if (!picture && g_live_disp) { picture = 1; picture_ms = (unsigned)mono_ms() | 1u; }
#endif
        if (picture_ms && g_auto_session && (unsigned)mono_ms() - picture_ms >= 10000u) { auto_clear_marks(); picture_ms = 0; }
        int proj = g_aa_proj ? g_aa_proj() : 1;
        int want = g_live_user && proj;
        /* FULL11b: hiding AA no longer stops the display (aa_screen.h). A display that ended without us (failed route, or
           another CIC video) is started again when AA is wanted; four starts without a picture in a row end that. */
        int busy = auto_busy_control(); long now = mono_ms();
        if (g_live_disp && g_cpl_on && g_cpl_last_poll == 2) g_route_fails = 0;
        fails = g_route_fails;
        if (running && !busy) {
            running = 0; next_try = now + 1000L * fails; alog_val("display ended, starts without a picture", fails);
            if (fails >= SCR_FAILS_MAX && g_live_user) { scr_leave("no picture after four starts, press Connect", 1); g_want_main = 1; }
        }
        if (busy) running = 1;
        else if (want && fails < SCR_FAILS_MAX && now - next_try >= 0 && live_video_ready() && !cam_busy()) {
            ++g_route_fails;
            if (auto_request(1)) { running = 1; alog_val("AA video -> start display, try", g_route_fails); }
            else --g_route_fails;
        }
        if (!g_aa_busy()) break;
    }
    if (auto_busy_control()) { alog("AA ended -> stop display"); auto_request(4); }
    char rs[160]; snap(g_aa_result(), rs, sizeof rs);
    /* FULL11 (upstream issue 45): the session broke (USB fault, not Disconnect) -> twice again by itself. */
    int lost = g_aa_lost && g_aa_lost() && !g_user_off && !file_exists(AAP_USBREC_OFF);
    if (lost && g_auto_session && picture_ms) picture = 0;     /* short flaps count as failed starts */
    if (lost) {
        if (picture || !g_auto_session) { g_recover_n = 2; g_recover_since = (unsigned)mono_ms(); g_recover_hidden = !g_live_user; }
        alog_val("session broke -> reconnect by itself, attempts left", g_recover_n);
    } else if (picture || !g_auto_session || g_user_off) g_recover_n = 0;
    if (!g_recover_n) g_recover_hidden = 0;
    auto_end(picture);
    status_show(app, g_recover_n ? "Reconnecting phone" : rs[0] ? rs : snap(g_aa_status(), st, sizeof st));
    g_aa_polling = 0;
    return 0;
}
static void location_activate(bmw::PluginApp* app);
static void keys_install();
static bool onConnect(void* obj, const bmw::Parcel&) {
    g_aux_job_connect = 0; g_user_off = 0; g_recover_n = g_recover_hidden = 0;
    ++g_auto_reset; auto_clear_marks();
    bmw::PluginApp* app = static_cast<bmw::PluginApp*>(obj);
    alog(g_aa_polling ? "Connect pressed, AA is running" : "Connect pressed");
    return connect_aa(app, 0);
}
static bool connect_aa(bmw::PluginApp* app, int automatic) {
    language_activate(app);
    status_line(app);
    location_activate(app);
    keys_install();
    if (g_aa_polling) {             /* AA running in background -> bring it back */
        scr_return(automatic ? "autoconnect" : "Connect");
        g_show_force = 1;                  /* parked: the next tick (250 ms); no route: the poll thread starts it */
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
        g_aa_vready = (fn_int)dlsym(h, "cicaa_video_ready");     /* CPL build */
        g_aa_mic_hold = (fn_vint)dlsym(h, "cicaa_mic_hold");          /* optional: microphone */
        g_aa_speech_want = (fn_int)dlsym(h, "cicaa_speech_want");
        g_aa_location = (fn_location)dlsym(h, "cicaa_location");      /* optional: FULL10 */
        g_aa_lost = (fn_int)dlsym(h, "cicaa_lost");                   /* optional: FULL11, and the two gates */
        g_aa_voice_conn = (fn_vint)dlsym(h, "cicaa_voice_connection");
        if (g_aa_voice_conn) g_aa_voice_conn(0);                      /* arms the gate before the first prompt */
        g_aa_mic_conn = (fn_vint)dlsym(h, "cicaa_mic_connection");
        if (g_aa_mic_conn) g_aa_mic_conn(0);
        if (!(g_aa_start && g_aa_busy && g_aa_status && g_aa_result)) { g_aa_start = 0; ui(app, MODEL_STATUS, "libcicaa.so incompatible"); return true; }
    }
    if (g_logs) mkdir(AAP_LOGDIR, 0755);
    g_auto_session = automatic;
    /* Same test as cicaa_start() makes: the audio way is fixed for the whole session. */
    int dra = g_dra_mode; g_dra_mode = AAP_DSP_AUDIO(); g_iba_no_c4 = g_dra_mode;
    int rc = g_aa_start();
    if (rc != 0) g_iba_no_c4 = g_dra_mode = dra;
    else alog(g_dra_mode ? "audio of this session: AA Audio, music DSP" : g_aa_audio ? "audio of this session: AA Audio, as FULL10" : "audio of this session: BT Audio");
    if (rc != 0) { ui(app, MODEL_STATUS, rc == 1 ? "Already running" : "Error starting AA"); return true; }
    g_aa_polling = 1;
    if (spawn(&aa_poll_thread) != 0) { g_aa_polling = 0; ui(app, MODEL_STATUS, "Error creating thread"); return true; }
    ui(app, MODEL_STATUS, "Connect the phone via USB...");
    return true;
}
/* The one status line of the page: "Screen: Normal | BT Audio" (+ " | Auto", " | Logs ON").
 * Refreshed when the page opens (also via a programmed
 * favourite button), on Connect and after every button press. It also re-reads the
 * audio mode for the next display start. */
static void status_line(bmw::PluginApp* app) {
    static const char* const kMode[MODE_COUNT] = {"Normal", "Centred", "Left", "Right", "Stretched", "Full screen"};
    g_aa_audio = file_exists(AAP_AAUDIO_ON);
    g_iba_keep_audio = g_aa_audio && !AAP_DSP_AUDIO();       /* the music DSP has its own connection, not C4 */
    static const char* const kBtnText[] = {"Connect", "Disconnect", "Zoom Mode", "Switch Audio", "Logging", "Autoconnect"};
    for (unsigned i = 0; i < sizeof kBtnText / sizeof kBtnText[0]; ++i) ui(app, MODEL_BTN_FIRST + i, kBtnText[i]);
    char b[256]; unsigned n = put_str(b, 0, tr("Screen: "));
    n = put_str(b, n, tr(kMode[screen_mode()]));
    n = put_str(b, n, tr(g_aa_audio ? " | AA Audio" : " | BT Audio"));
    if (file_exists(AAP_AUTO_ON)) n = put_str(b, n, tr(" | Auto"));
    if (g_logs) n = put_str(b, n, tr(" | Logs ON"));
    b[n] = 0;
    ui(app, MODEL_SCREEN, b);
}
static void language_activate(bmw::PluginApp* app);
/* The plugin page got (1) or lost (0) the focus: opened in the CIC menu with AA running, AA shows at once. */
static void main_page_event(int on) { scr_log_val("plugin page, focus", on); scr_main_page_event(on); }
static bool onPageFocus(void* obj, const KeyMap& map) {
    bmw::PluginApp* app = static_cast<bmw::PluginApp*>(obj);
    language_activate(app);
    status_line(app);
    unsigned hash = 0; int on = -1;
    const unsigned char* node = reinterpret_cast<const unsigned*>(&map)[1] ? static_cast<const unsigned char*>(map.getAssocAt(4, hash)) : 0;
    if (node) {
        const bmw::Variant* value = reinterpret_cast<const bmw::Variant*>(node + 12);
        const unsigned* container = *reinterpret_cast<const unsigned* const*>(value);
        if (container && value->type() == 19) on = reinterpret_cast<const unsigned char*>(container)[4] != 0;
    }
    main_page_event(on);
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
static bool onDisconnectButton(void* obj, const bmw::Parcel& p) {
    g_user_off = 1; g_aux_job_connect = 0; g_recover_n = g_recover_hidden = 0;
    return onDisconnect(obj, p);
}
/* Switch Audio: BT Audio <-> AA Audio (aaaudio.on). The media channel is only announced
 * at service discovery, so a running session is ended (like Disconnect); the next
 * Connect uses the new mode. */
static bool onSwitchAudio(void* obj, const bmw::Parcel& p) {
    if (file_exists(AAP_AAUDIO_ON)) unlink(AAP_AAUDIO_ON);
    else { int f = open(AAP_AAUDIO_ON, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (f >= 0) close(f); }
    status_line(static_cast<bmw::PluginApp*>(obj));
    if (g_aa_polling) g_auto_again = 1;
    return onDisconnect(obj, p);
}
static bool onZoom(void* obj, const bmw::Parcel&) {
    screen_mode_next();
    status_line(static_cast<bmw::PluginApp*>(obj));
    return true;
}
/* Autoconnect on/off (autoconnect.on, default off). */
static bool onAuto(void* obj, const bmw::Parcel&) {
    ++g_auto_reset; g_aux_job_connect = 0; auto_clear_marks();
    if (file_exists(AAP_AUTO_ON)) { unlink(AAP_AUTO_ON); g_recover_n = 0; }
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
        if (f >= 0) { close(f); g_logs = 1; alog("=== logs ON, AAPlugin " AAP_VERSION " ==="); daynight_on_logs(); }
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
static int gps_location(int lat, int lon);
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
    if (g_aa_input && g_aa_busy && g_aa_busy() && !gps_location(lat, lon)) g_aa_input(CICAA_IN_LOCATION, lat, lon);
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
        { char lb[64]; unsigned k = put_str(lb, 0, "CIC language: using "); k = put_str(lb, k, kAapLangName[l]); lb[k] = 0; alog(lb); }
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
    if (g_lang_ok && app && !g_lang_act) { g_lang_act = 1; g_vd.activate(app, DATA_LANGUAGE, true); alog("CIC language: data update activated"); }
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
    if (!g_aa_audio || !g_aa_input || !g_aa_busy || !g_aa_busy()) return;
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
 * start. FULL10: the helpers are found by walking the handler's code (ptt_scan.h, CarPlay's), so no per-build address
 * is needed. FULL9 compared the helpers' first bytes, which refused C13 (its valid() starts with another push:
 * "keys voice button hook=0" in every car log). Each press reaches three proxy instances:
 * only the first change of the value sends the key. Car test: C16A. */
typedef void (*PttValid)(void*, int);
typedef int (*PttDecode)(void*, void*, int);
static unsigned long* g_ptt_slot = 0;
static unsigned long g_ptt_orig = 0, g_ptt_valid = 0, g_ptt_dec = 0;
static unsigned long fnv1a(const unsigned char* p, unsigned n) {
    unsigned long h = 0x811c9dc5UL; while (n--) h = (h ^ *p++) * 0x01000193UL; return h;
}
#include "ptt_scan.h"
#include "mfl_roller.h"
#include "cic_extras.h"
#include "aa_hardkeys.h"
static int want_main() { return g_want_main; }
static void open_main_job() {
    if (!g_want_main) return;
    g_want_main = 0;
    if (!g_live_user && !cam_busy()) scr_op_main_page();
}
/* BACK held and let go: AA off the screen, then the BMW main menu (as the CarPlay port's CIC Home). HMI thread. 2: the safety
 * net's second jump, only while AA is still off the screen and the main menu is not there. */
static void go_home_job() {
    int how = g_want_home;
    if (!how) return;
    g_want_home = 0;
    if (cam_busy()) { scr_log("BMW main menu: not under a camera/PDC view", ""); return; }
    if (how == 2) {
        if (g_live_user || scr_op_app() == CIC_APP_MAINMENU) { scr_log("BMW main menu once more: not needed", ""); return; }
        scr_home_jump(-1, 1);
        scr_log(cic_home() ? "BMW main menu opened once more" : "BMW main menu not reachable", "");
        return;
    }
    if (!g_live_disp) return;
    int from = scr_op_app();
    scr_leave("BACK held and let go (BMW main menu)", 1);
#if AAP_CPL_STYLE
    if (g_cpl_on) scr_park();
#endif
    scr_home_jump(from, 0);                    /* before the jump: page events come from inside it */
    if (cic_home()) scr_log("BMW main menu opened", "");
    else { g_home_ms = 0; scr_log("BMW main menu not reachable on this HmiMain: plugin page instead", ""); scr_op_main_page(); }
}
static int ptt_hook(void* self, void* msg) {
    if (((unsigned char*)msg)[8] != 12 || !g_live_disp || !g_aa_input || !g_aa_busy || !g_aa_busy())
        return ((MsgHandler)g_ptt_orig)(self, msg);
    ((PttValid)g_ptt_valid)(self, 0);
    if (!((PttDecode)g_ptt_dec)(msg, (char*)self + 124, 3)) return 0;
    ((PttValid)g_ptt_valid)(self, 1);
    int v = *((const unsigned char*)self + 124), prev = g_ptt_state;
    g_ptt_state = v;
    if (v == 1 && prev != 1) {                         /* 1 = pressed, 0 = released */
        if (g_dra_mode && g_aa_speech_want && !g_aa_speech_want()) {
            g_ptt_at = (unsigned long)mono_ms() | 1UL; aux_queue(); alog("speech: voice button, microphone 0x2E early");
        }
        g_aa_input(CICAA_IN_KEY, 84, 1); g_aa_input(CICAA_IN_KEY, 84, 0);
        alog("PTT -> Google Assistant");
    }
    return 1;
}
static void ptt_install(void* self) {
    unsigned long* vt = self ? (unsigned long*)dlsym(self, "_ZTVN22CPxyControlElementsMFL11CPTTButton1E") : 0;
    unsigned long* slot = vt ? vt + 8 : 0;
    unsigned long fn = slot ? *slot : 0;
    if (file_exists(AAP_PTT_OFF)) { alog("keys voice button: off (ptt.off), BMW voice control"); return; }
    PttFns f = {0, 0, 0};
    int why = fn >= 0x08040000UL && fn < 0x0a000000UL && !(fn & 1) ? ptt_scan((const unsigned char*)fn, PTT_SCAN_BYTES, fn, &f) : -1;
    int ok = why == PTT_SCAN_OK;
    if (ok) { g_ptt_orig = fn; g_ptt_valid = f.valid; g_ptt_dec = f.decode; g_ptt_slot = slot; *slot = (unsigned long)&ptt_hook; }
    else alog_val("keys voice button: handler not recognised, scan", why);
    alog_val("keys voice button hook", ok);
}
static void daynight_install(void* self);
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
    roller_install(self);
    tuiv_install(self);
    gps_install(self);
    daynight_install(self);
    tui_key_install(self);
}
/* FULL7: day/night, LOG ONLY (nothing is sent to the phone yet).
 * CPxyVehicle::CDayNight_ChangeOver, vtable slot 8 = message handler (this, msg); on a status
 * message (msg[8] == 12) it decodes 3 bytes to this+124 (op 15 = invalid). The hook calls the
 * original first (the CIC behaves exactly as before), then logs the 3 bytes when they change.
 * Installed only with Logging on, at the first Connect, and only if the slot holds a handler
 * whose first 64 code bytes match B1009-500-1019C (fnv 0x4f3315ca); restored in aap_destroy. */
static unsigned long* g_dn_slot = 0;
static unsigned long g_dn_orig = 0;
static unsigned g_dn_last = 0xffffffffu;
static int daynight_hook(void* self, void* msg) {
    int rc = ((MsgHandler)g_dn_orig)(self, msg);
    unsigned char op = ((unsigned char*)msg)[8];
    const unsigned char* v = (const unsigned char*)self + 124;
    unsigned now = op == 12 ? (unsigned)v[0] | ((unsigned)v[1] << 8) | ((unsigned)v[2] << 16) : 0xff000000u | op;
    if (now != g_dn_last) {
        g_dn_last = now;
        char b[96]; unsigned n = put_str(b, 0, "DAYNIGHT op="); n = put_int(b, n, op);
        if (op == 12) {
            n = put_str(b, n, " b0="); n = put_int(b, n, v[0]); n = put_str(b, n, " b1="); n = put_int(b, n, v[1]);
            n = put_str(b, n, " b2="); n = put_int(b, n, v[2]);
        }
        n = put_str(b, n, " rc="); n = put_int(b, n, rc); b[n] = 0; alog(b);
    }
    return rc;
}
static void daynight_install(void* self) {
    if (!g_logs || g_dn_slot) return;
    unsigned long* vt = self ? (unsigned long*)dlsym(self, "_ZTVN11CPxyVehicle20CDayNight_ChangeOverE") : 0;
    unsigned long* slot = vt ? vt + 8 : 0;
    unsigned long fn = slot ? *slot : 0;
    int ok = fn >= 0x08040000UL && fn < 0x09200000UL && fnv1a((const unsigned char*)fn, 0x40) == 0x4f3315caUL;
    if (ok) { g_dn_orig = fn; g_dn_slot = slot; *slot = (unsigned long)&daynight_hook; }
    alog_val("daynight log hook", ok);
}
static void daynight_on_logs() { if (g_keys_tried) daynight_install(dlopen(0, 2)); }
static void keys_restore() {
    if (g_dn_slot) { *g_dn_slot = g_dn_orig; g_dn_slot = 0; }
    for (int k = 0; k < 2; ++k) if (g_kh[k].slot) { *g_kh[k].slot = g_kh[k].orig; g_kh[k].slot = 0; }
    if (g_ptt_slot) { *g_ptt_slot = g_ptt_orig; g_ptt_slot = 0; }
    roller_restore(); tuiv_restore(); gps_restore(); tui_key_restore();
}

/* ======================= C13 "2010 framework" (port of AA 1.1.4e) =======================
 * HmiMain B1009-500-1019C has no PluginApp::addHandlerWithMap. Linking it directly makes
 * dlopen fail and the plugin disappears from the menu, so both overloads are looked up
 * at run time. Without them: parcel handlers (page open -> status line) and the
 * controller keys come from a hook on the TerminalUI key handler (C13 profile only,
 * slot/original/code signature checked, restored in aap_destroy). */
static int parcel_flag(const bmw::Parcel& p);
static bool onPageParcel(void* obj, const bmw::Parcel& p) {
    language_activate(static_cast<bmw::PluginApp*>(obj));
    status_line(static_cast<bmw::PluginApp*>(obj));
    main_page_event(parcel_flag(p));
    return false;
}
/* FULL10 (CPPlugin's reading of these parcels): the key event is 6 bytes (field 13, field 12, field 11 big-endian), the
 * focus and visible events 1 byte. In C13's car logs one such event came with every key of the hook below, so where the
 * hook is not installed (the other 2010 builds) the keys come from here; with the hook they are left to it. */
typedef bool (*ParcelReadU8)(const bmw::Parcel*, unsigned char&);
typedef unsigned (*ParcelAvail)(const bmw::Parcel*);
static ParcelReadU8 g_parcel_u8 = 0;
static ParcelAvail g_parcel_avail = 0;
static int tui_hook_on();
static bool onKeysParcel(void*, const bmw::Parcel& p) {
    static int off = -1, bad = 0;
    if (tui_hook_on()) return false;
    if (off < 0) { off = file_exists(AAP_TUIKEYS_OFF); if (off) alog("iDrive keys: off (tuikeys.off)"); }
    if (off) return false;
    unsigned char b[6]; unsigned n = 0, avail = g_parcel_avail ? g_parcel_avail(&p) : 0;
    /* B1003-500-0947B (seen in a car by upstream's testers, their issue 42): 2 bytes, 0 and the key, one per press. */
    if (avail == 2 && g_parcel_u8 && g_parcel_u8(&p, b[0]) && g_parcel_u8(&p, b[1]) && !b[0] && (b[1] == 2 || (b[1] >= 8 && b[1] <= 14))) {
        unsigned k[16];
        for (unsigned i = 0; i < 16; ++i) k[i] = 0;
        k[11] = b[1]; k[12] = 1; key_dispatch(0, k, 3u << 11);
        if (b[1] < 13) { k[12] = 0; key_dispatch(0, k, 3u << 11); }
        return false;
    }
    while (g_parcel_u8 && avail == 6 && n < 6 && g_parcel_u8(&p, b[n])) ++n;
    if (n != 6) { if (avail != 4 && !bad++) alog_val("iDrive keys: parcel not decoded, bytes", (int)avail); return false; }
    unsigned v[16];
    for (unsigned i = 0; i < 16; ++i) v[i] = 0;
    v[13] = b[0] != 0; v[12] = b[1] != 0;
    v[11] = ((unsigned)b[2] << 24) | ((unsigned)b[3] << 16) | ((unsigned)b[4] << 8) | b[5];
    key_dispatch(0, v, 7u << 11);
    return false;
}
static int parcel_flag(const bmw::Parcel& p) {
    unsigned char b = 0;
    return g_parcel_avail && g_parcel_u8 && g_parcel_avail(&p) == 1 && g_parcel_u8(&p, b) ? b != 0 : -1;
}
static bool onFocusParcel(void*, const bmw::Parcel& p) {
    int on = parcel_flag(p);
    if (g_page_events && on >= 0) page_event(on, "focus event, gained"); else alog_val("focus event, not used", on);
    return false;
}
static bool onVisibleParcel(void*, const bmw::Parcel& p) {
    int on = parcel_flag(p);
    if (on >= 0) page_event(on, "page event, visible");
    return false;
}
static void add2(bmw::PluginApp* app, unsigned id, unsigned kind, bool (*stub)(void*, const bmw::Parcel&)) {
    Handler h; h.object = app; h.stub = stub; app->addHandler(id, kind, h);
}
typedef void (*AddMap1)(bmw::PluginApp*, unsigned, const KeyHandler&);
typedef void (*AddMap2)(bmw::PluginApp*, unsigned, unsigned, const KeyHandler&);
static void map_handlers_init(bmw::PluginApp* app, const KeyHandler& keys, const KeyHandler& focus, const KeyHandler& page) {
    AddMap1 m1 = 0; AddMap2 m2 = 0;
    void* h[2]; h[0] = dlopen(0, 2); h[1] = 0;
    for (int i = 0; i < 2 && !(m1 && m2); ++i) {
        if (i == 1) h[1] = dlopen("libAppFramework.A.so", 2);
        if (!h[i]) continue;
        if (!m1) m1 = (AddMap1)dlsym(h[i], "_ZN3bmw9PluginApp17addHandlerWithMapEjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE");
        if (!m2) m2 = (AddMap2)dlsym(h[i], "_ZN3bmw9PluginApp17addHandlerWithMapEjjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE");
    }
    if (m1 && m2) {
        m1(app, AA_KEYS, keys);
        m2(app, AA_SCREEN, 1, focus);
        if (g_page_events) { KeyHandler vis = {app, &onVisible}; m2(app, AA_SCREEN, 11, vis); }
        m2(app, PAGE_MAIN, 1, page);         /* page opened -> fresh status line */
        m2(app, PAGE_MAIN_FIRST, 1, page);
        return;
    }
    g_fw2010 = 1;
    for (int i = 0; i < 2; ++i) if (h[i]) {
        if (!g_parcel_u8) g_parcel_u8 = (ParcelReadU8)dlsym(h[i], "_ZNK3bmw6Parcel9readUInt8ERh");
        if (!g_parcel_avail) g_parcel_avail = (ParcelAvail)dlsym(h[i], "_ZNK3bmw6Parcel9dataAvailEv");
    }
    alog("no addHandlerWithMap (2010 framework): parcel handlers");
    alog_val("2010 framework: parcel readers found", g_parcel_u8 && g_parcel_avail);
    add(app, AA_KEYS, &onKeysParcel);
    add2(app, AA_SCREEN, 1, &onFocusParcel);
    if (g_page_events) add2(app, AA_SCREEN, 11, &onVisibleParcel);
    add2(app, PAGE_MAIN, 1, &onPageParcel);
    add2(app, PAGE_MAIN_FIRST, 1, &onPageParcel);
}

/* TerminalUI key handler of the C13 HmiMain: (this, msg, field11, field12, field13).
 * The hook calls the original first, then feeds the same fields as the map handler
 * (11 = key | detents << 16, 12 = down, 13 = second byte) to key_dispatch. */
static const unsigned char kTuiKeySig[32] = {
    0x86, 0x2f, 0x96, 0x2f, 0xa6, 0x2f, 0xb6, 0x2f, 0xc6, 0x2f, 0xd6, 0x2f, 0xe6, 0x2f, 0xcb, 0xff,
    0x22, 0x4f, 0x52, 0xc7, 0x51, 0xdc, 0x0c, 0x3c, 0xa8, 0x7f, 0xa8, 0x7f, 0xf3, 0x6e, 0x43, 0x6b};
static const unsigned long kTuiSlotC13 = 0x08f857d0UL, kTuiOrigC13 = 0x08ced5bcUL;
typedef int (*TuiKeyFn)(void*, void*, int, int, int);
static unsigned long* g_tui_slot = 0;
static unsigned long g_tui_orig = 0;
static int tui_hook_on() { return g_tui_slot != 0; }
static int tui_key_hook(void* self, void* msg, int f11, int f12, int f13) {
    int r = ((TuiKeyFn)g_tui_orig)(self, msg, f11, f12, f13);
    unsigned v[16];
    for (unsigned i = 0; i < 16; ++i) v[i] = 0;
    v[11] = (unsigned)f11; v[12] = (unsigned char)f12; v[13] = (unsigned char)f13;
    key_dispatch(0, v, (1u << 11) | (1u << 12) | (1u << 13));
    return r;
}
static void tui_hook_install() {
    const IbaProfile* pr = iba_profile_select();
    if (!pr || pr->xlat != kXlatC13) return;
    unsigned long* slot = (unsigned long*)kTuiSlotC13;
    unsigned long orig = *slot;
    int ok = orig == kTuiOrigC13;
    for (unsigned i = 0; ok && i < sizeof kTuiKeySig; ++i)
        if (((const unsigned char*)orig)[i] != kTuiKeySig[i]) ok = 0;
    if (ok) { g_tui_orig = orig; *slot = (unsigned long)&tui_key_hook; g_tui_slot = slot; }
    alog_val("tui key hook", ok ? 1 : (int)*slot);
}
static void tui_hook_restore() {
    if (g_tui_slot) { *g_tui_slot = g_tui_orig; g_tui_slot = 0; }
}

/* FULL10: which extras are switched off on this car, at plugin start and at every session (the hooks log their own
 * result at the first Connect, the camera guard at the first picture). */
static void features_log() {
    static const char* const kF[][2] = {
        {"camera/PDC guard", AAP_CAMGUARD_OFF}, {"TUI video guard", AAP_TUIV_OFF}, {"GPS speed/course", AAP_GPSRAW_OFF},
        {"wheel roller", AAP_ROLLER_OFF}, {"voice button", AAP_PTT_OFF}, {"page events", AAP_FOCUS_OFF}, {"2010 iDrive keys", AAP_TUIKEYS_OFF},
        {"USB recovery", AAP_USBREC_OFF}, {"DSP audio", AAP_AADSP_OFF}, {"fast crypto", AAP_FASTCRYPTO_OFF},
        {"SH4 crypto", AAP_SH4CRYPTO_OFF}, {"zero copy", AAP_ZEROCOPY_OFF}};
    if (!g_logs) return;
    char b[480]; unsigned n = put_str(b, 0, "FEATURES " AAP_VERSION ":");
    for (unsigned i = 0; i < sizeof kF / sizeof kF[0]; ++i) {
        n = put_str(b, n, " "); n = put_str(b, n, kF[i][0]); n = put_str(b, n, file_exists(kF[i][1]) ? "=OFF" : "=on");
    }
    n = put_str(b, n, file_exists(AAP_HARDKEYS_ON) ? " NAV/MEDIA/TEL to AA=on" : " NAV/MEDIA/TEL to AA=OFF");
    b[n] = 0; alog(b);
    /* FULL11g: which decoder the installer put on this car (the checksum in the blob's header) */
    unsigned h[5]; int f = open("/mnt/hbdebug/cpl/h264blob.bin", O_RDONLY);
    if (f < 0) { alog("DECODER none"); return; }
    int got = read(f, h, sizeof h); close(f);
    static const unsigned kNew[] = {0xe89b3f30u, 0x09291fb1u, 0xc38a537du, 0x9aa42142u, 0xee8b30f8u};
    int isnew = 0;
    for (unsigned i = 0; got == (int)sizeof h && i < sizeof kNew / sizeof kNew[0]; ++i) if (h[4] == kNew[i]) isnew = 1;
    alog(isnew ? "DECODER FULL11g (C64x)" : "DECODER other (P3b with p3bblob.on, FULL4L with oldblob.on)");
}
/* FULL11d, as beterFlowControl: at plugin start a log over 4 MB becomes <name>.old (the older .old goes). The installer takes
 * every file of the folder to the stick, .old too. */
static void logs_cap() {
    static const char* const kLogs[] = {AAP_LOGDIR "/plugin.log", AAP_LOGDIR "/cicaa.log",
                                        AAP_LOGDIR "/cicaalive.log", AAP_LOGDIR "/aadsp.log"};
    for (unsigned i = 0; i < sizeof kLogs / sizeof kLogs[0]; ++i) {
        int f = open(kLogs[i], O_RDONLY);
        if (f < 0) continue;
        long n = lseek(f, 0, 2 /* SEEK_END */); close(f);
        if (n <= 4L * 1024 * 1024) continue;
        char old[96]; unsigned k = put_str(old, 0, kLogs[i]); k = put_str(old, k, ".old"); old[k] = 0;
        int rc = rename(kLogs[i], old);
        alog(old); alog_val("  log over 4 MB, renamed to it, rc", rc);
    }
}
extern "C" void* aap_create(bmw::IDispatcher& dispatcher, const char* name,
                            const bmw::Bundle& dependencies, const bmw::Bundle& parameters) {
    if (!name || !*name) return 0;
    bmw::PluginApp* app = new bmw::PluginApp(dispatcher, bmw::BasicString<char>(name), dependencies, parameters);
    if (!app) return 0;
    g_logs = file_exists(AAP_LOGS_ON);
    logs_cap();
    g_page_events = !file_exists(AAP_FOCUS_OFF);
    features_log();
    add(app, ACTION_CONNECT, &onConnect);
    add(app, ACTION_DISCONNECT, &onDisconnectButton);
    add(app, ACTION_ZOOM, &onZoom);
    add(app, ACTION_AUDIO, &onSwitchAudio);
    add(app, ACTION_LOGS, &onLogs);
    add(app, ACTION_AUTO, &onAuto);
    KeyHandler keys = {app, &onKeys}, focus = {app, &onFocus}, page = {app, &onPageFocus};
    map_handlers_init(app, keys, focus, page);
    if (g_fw2010) tui_hook_install();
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
    tui_hook_restore();
    if (g_aux_tid_ok) { g_aux_stop = 1; pthread_join(g_aux_tid, 0); g_aux_tid_ok = 0; }   /* no plugin code may run after unload */
    if (g_dsess_pid > 0) kill(g_dsess_pid, 15);              /* the music DSP's writer does not outlive the plugin */
    auto_runtime_shutdown();
#if AAP_CPL_STYLE
    if (pthread_self() == g_iba_tid) cpl_show_end();
#endif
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
