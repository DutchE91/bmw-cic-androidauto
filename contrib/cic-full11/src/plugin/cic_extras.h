#ifndef CIC_EXTRAS_H
#define CIC_EXTRAS_H
/* FULL10: the other per-build hooks of CPPlugin (cpl_hmi.cpp), adapted to Android Auto: TUI video guard, scroll wheel
 * on F-series steering wheels, GPS speed / course / altitude. Each replaces one entry of a vtable in HmiMain's writable
 * data, only after its checks, at the first Connect; restored in aap_destroy. Each has its own kill switch file. */

/* ---- TUI video guard ----
 * Showing our page 210 makes HmiMain ask for its own TUI video (source 9 on sink 1). While an AA session runs that
 * request is dropped, otherwise it goes to HmiMain's function (not the thunk, which adds the caller's r12 = our GOT). */
static const TuiVideoBuild* g_tuiv_b = 0;
static unsigned long* g_tuiv_slot = 0;
typedef void (*TuiRequestFn)(void*, void*);
static int tuiv_installed() { return g_tuiv_slot != 0; }
static void tuiv_hook(void* view, void* user) {
    if (g_aa_polling || g_cpl_on) { alog("TUI video: request dropped (AA runs)"); return; }
    alog("TUI video: request passed on");
    ((TuiRequestFn)g_tuiv_b->fn)((char*)view - 20, user);
}
static void tuiv_install(void* self) {
    if (g_tuiv_slot) return;
    if (file_exists(AAP_TUIV_OFF)) { alog("TUI video guard: off (tuiv.off)"); return; }
    const char* name = build_row_name(); const TuiVideoBuild* b = 0;
    for (unsigned i = 0; i < IBA_N(kTuiVideoBuilds); ++i) if (name && str_eq(kTuiVideoBuilds[i].profile, name)) b = &kTuiVideoBuilds[i];
    if (!b) { alog("TUI video guard: no addresses for this HmiMain"); return; }
    unsigned long* vt = self ? (unsigned long*)dlsym(self, "_ZTV18CTerminalUIService") : 0;
    unsigned long* slot = vt ? vt + b->word : 0;
    int ok = (unsigned long)vt == b->vtable && *slot == b->thunk &&
             *(const unsigned long*)(b->thunk + 12) == b->thunk_lit && *(const unsigned long*)b->fn == b->fn_sig;
    if (ok) { g_tuiv_b = b; g_tuiv_slot = slot; *slot = (unsigned long)&tuiv_hook; }   /* one aligned store */
    alog_val("TUI video guard installed", ok);
}
static void tuiv_restore() {
    if (g_tuiv_slot && *g_tuiv_slot == (unsigned long)&tuiv_hook) *g_tuiv_slot = g_tuiv_b->thunk;
    g_tuiv_slot = 0;
}

/* ---- scroll wheel on F-series steering wheels (mfl_roller.h) ----
 * Turn = next / previous, push = play / pause on the phone. As the skip keys: HmiMain's handler runs first, and only in
 * AA Audio mode while a session runs does the phone get the key (in BT Audio mode the CIC's Bluetooth source has it). */
static const char* const kRollerVtable[2] = {"_ZTVN22CPxyControlElementsMFL12CRotaryStepsE", "_ZTVN22CPxyControlElementsMFL12CRotaryPressE"};
static unsigned long* g_rol_slot[2] = {0, 0};
static unsigned long g_rol_orig[2] = {0, 0};
static Roller g_rol;
static void media_tap(int code) {
    if (!g_aa_audio || !g_aa_input || !g_aa_busy || !g_aa_busy()) return;
    g_aa_input(CICAA_IN_KEY, code, 1); g_aa_input(CICAA_IN_KEY, code, 0);
}
static int roller_hook(int push, void* self, void* msg) {
    int op = *((const unsigned char*)msg + 8);             /* before the handler: 12 is a status message */
    int rc = ((MsgHandler)g_rol_orig[push])(self, msg);
    if (op != 12 || rc != 1) return rc;
    const char* val = (const char*)self + 124;
    int raw = push ? *(const int*)val : (int)*(const unsigned char*)val;
    unsigned long now = (unsigned long)mono_ms();
    int act = push ? roller_push(&g_rol, self, raw, now) : roller_turn(&g_rol, self, (unsigned)raw, now);
    if (act == ROLLER_DOWN) media_tap(87);                 /* down is next, as in a track list */
    else if (act == ROLLER_UP) media_tap(88);
    else if (act == ROLLER_SHORT_PUSH) media_tap(85);      /* KEYCODE_MEDIA_PLAY_PAUSE */
    if (act != ROLLER_NONE) alog_val(push ? "KEY roller push" : "KEY roller turn", act);
    return rc;
}
static int roller_hook_turn(void* self, void* msg) { return roller_hook(0, self, msg); }
static int roller_hook_push(void* self, void* msg) { return roller_hook(1, self, msg); }
static void roller_install(void* self) {
    if (file_exists(AAP_ROLLER_OFF)) { alog("steering-wheel roller: off (roller.off)"); return; }
    for (int k = 0; k < 2; ++k) {
        if (g_rol_slot[k]) continue;
        unsigned long* vt = self ? (unsigned long*)dlsym(self, kRollerVtable[k]) : 0;
        unsigned long* slot = vt ? vt + 8 : 0;
        unsigned long h = slot ? *slot : 0;
        int ok = h >= 0x08040000UL + ROLLER_GETTER_BYTES && h < 0x0a000000UL && !(h & 1) && roller_code_ok((const unsigned short*)h, k);
        if (ok) { g_rol_orig[k] = h; g_rol_slot[k] = slot; *slot = (unsigned long)(k ? &roller_hook_push : &roller_hook_turn); }
        alog_val(k ? "keys roller push hook" : "keys roller turn hook", ok);
    }
}
static void roller_restore() {
    for (int k = 0; k < 2; ++k) if (g_rol_slot[k]) {
        if (*g_rol_slot[k] == (unsigned long)(k ? &roller_hook_push : &roller_hook_turn)) *g_rol_slot[k] = g_rol_orig[k];
        g_rol_slot[k] = 0;
    }
}

/* ---- GPS speed, course and altitude ----
 * CPxyNavigation::CPos_Position (dead reckoning: gyro and wheel speed; heading 0..255 counter-clockwise from north, speed
 * 0.01 m/s) and ::CGPS_RawData (satellite fix, speed, course, altitude in 10 m), vtable entry 8 of both. HmiMain's
 * handler always runs first. The values go along with the vehicle.location position (onLocation); if that stops for
 * more than 1.3 s while there is a fix (standing still), the last position is sent again about once a second. */
struct GpsExtra { int pos_ok, pos_seen; long pos_ms; int lat, lon; unsigned char hdg; short spd;
                  int raw_ok; long raw_ms; unsigned fix; short rspd; unsigned char rhdg; short alt10;
                  int sent; long sent_ms, onloc_ms; int slat, slon; };
static GpsExtra g_gx;                                       /* .bss; under g_gx_mtx */
static unsigned long g_gx_mtx[16];
static int g_gx_ready = 0;
static const GpsRawBuild* volatile g_gps_b = 0;            /* set once checked; kept after restore */
static unsigned long *g_gps_slot = 0, *g_pos_slot = 0;
static const short kGpsMinCourseSpd = 150;                 /* 1.5 m/s: below it a satellite course wanders */
static const long kPosHoldMs = 10000;                      /* heading kept over a dropout of CPos_Position while stopped */
/* Under g_gx_mtx, and it stays held over the send so that the order of positions is kept. */
static void gps_send(int lat, int lon, long now) {
    int speed = 0, course = 0, alt = 0, fl = 0;
    int raw_fix = g_gx.raw_ok && (unsigned long)(now - g_gx.raw_ms) <= 5000UL && (g_gx.fix == 3 || g_gx.fix == 4);
    int stopped = g_gx.spd > -kGpsMinCourseSpd && g_gx.spd < kGpsMinCourseSpd;
    int hold = !g_gx.pos_ok && g_gx.pos_seen && stopped && (unsigned long)(now - g_gx.pos_ms) <= (unsigned long)kPosHoldMs;
    int raw_moving = raw_fix && g_gx.rspd >= kGpsMinCourseSpd;
    if (g_gx.pos_ok || (hold && !raw_moving)) {
        speed = g_gx.spd > 0 ? g_gx.spd : 0;
        course = (int)((((256u - g_gx.hdg) & 0xffu) * 36000u + 128u) >> 8);
        fl = CICAA_LOC_SPEED | CICAA_LOC_COURSE;
    } else if (raw_moving) {
        speed = g_gx.rspd; course = (int)(((unsigned)g_gx.rhdg * 36000u + 128u) >> 8);
        fl = CICAA_LOC_SPEED | CICAA_LOC_COURSE;
    } else if (raw_fix && g_gx.rspd >= 0) { speed = g_gx.rspd; fl = CICAA_LOC_SPEED; }
    if (course >= 36000) course = 0;
    if (raw_fix && g_gx.fix == 4) { alt = (int)g_gx.alt10 * 10; fl |= CICAA_LOC_ALT; }
    g_gx.sent = 1; g_gx.sent_ms = now; g_gx.slat = lat; g_gx.slon = lon;
    g_aa_location(lat, lon, speed, course, alt, fl);
}
/* onLocation: 1 = sent with the extras, 0 = the caller sends the bare position (as FULL9). */
static int gps_location(int lat, int lon) {
    if (!g_aa_location || !g_gx_ready || !(g_gps_slot || g_pos_slot)) return 0;
    long now = mono_ms();
    pthread_mutex_lock(g_gx_mtx);
    g_gx.onloc_ms = now; gps_send(lat, lon, now);
    pthread_mutex_unlock(g_gx_mtx);
    return 1;
}
static void gps_take_pos(const unsigned char* p, long now) {   /* under g_gx_mtx */
    int lon = *(const int*)(p + 0x80), lat = *(const int*)(p + 0x84);
    if (!lat && !lon) { g_gx.pos_ok = 0; return; }
    if (!g_gx.pos_seen) { alog_val("GPS dead reckoning: first heading (0..255 counter-clockwise)", p[0x88]); alog_val("  speed (cm/s)", *(const short*)(p + 0x8a)); }
    g_gx.lon = lon; g_gx.lat = lat; g_gx.hdg = p[0x88]; g_gx.spd = *(const short*)(p + 0x8a);
    g_gx.pos_ok = g_gx.pos_seen = 1; g_gx.pos_ms = now;
}
static int pos_hook(void* self, void* msg) {
    int rc = ((MsgHandler)g_gps_b->pos_handler)(self, msg);
    if (!self || !msg) return rc;
    const unsigned char* p = (const unsigned char*)self;
    unsigned char op = *((const unsigned char*)msg + 8);
    pthread_mutex_lock(g_gx_mtx);
    if (rc == 1 && op == 0x0c) gps_take_pos(p, mono_ms());
    else if ((op == 0x0f || (op == 0x0c && rc == 0)) && *(const int*)(p + 0x64) == 0) g_gx.pos_ok = 0;
    pthread_mutex_unlock(g_gx_mtx);
    return rc;
}
static int gps_hook(void* self, void* msg) {
    const GpsRawBuild* b = g_gps_b;
    int rc = ((MsgHandler)b->handler)(self, msg);
    if (rc != 1 || !self || !msg || *((const unsigned char*)msg + 8) != 0x0c) return rc;
    const unsigned char* p = (const unsigned char*)self;
    const unsigned char* pos = p - (0x1b28 - 0x0e8c);      /* CPos_Position inside the same CPxyNavigation */
    long now = mono_ms();
    pthread_mutex_lock(g_gx_mtx);
    if (*(const unsigned long*)p == b->vtable + 8 && *(const unsigned long*)pos == b->pos_vtable + 8) {
        if (*(const int*)(pos + 0x64)) gps_take_pos(pos, now); else g_gx.pos_ok = 0;   /* parked since the start: no message yet */
    }
    unsigned fix = *(const unsigned*)(p + 0x84);
    if (!g_gx.raw_ok || fix != g_gx.fix) alog_val("GPS satellite fix", (int)fix);
    g_gx.fix = fix; g_gx.rspd = *(const short*)(p + 0x8a); g_gx.rhdg = p[0x8c]; g_gx.alt10 = *(const short*)(p + 0x8e);
    g_gx.raw_ms = now; g_gx.raw_ok = 1;
    if ((fix == 3 || fix == 4) && g_gx.sent && g_aa_location && g_aa_busy && g_aa_busy() &&
        (unsigned long)(now - g_gx.onloc_ms) >= 1300UL && (unsigned long)(now - g_gx.sent_ms) >= 900UL) {
        if (g_gx.pos_ok) gps_send(g_gx.lat, g_gx.lon, now); else gps_send(g_gx.slat, g_gx.slon, now);
    }
    pthread_mutex_unlock(g_gx_mtx);
    return rc;
}
static unsigned long* gps_slot_ok(void* self, const char* name, unsigned long vtable, unsigned long handler, unsigned long s0, unsigned long s1) {
    unsigned long* vt = self ? (unsigned long*)dlsym(self, name) : 0;
    if (!vt || (unsigned long)vt != vtable || vt[8] != handler) return 0;
    const unsigned long* c = (const unsigned long*)handler;
    return c[0] == s0 && c[1] == s1 ? vt + 8 : 0;
}
static void gps_install(void* self) {
    if (g_gps_slot || g_pos_slot) return;
    if (file_exists(AAP_GPSRAW_OFF)) { alog("GPS speed/course: off (gpsraw.off)"); return; }
    const char* name = build_row_name(); const GpsRawBuild* b = 0;
    for (unsigned i = 0; i < IBA_N(kGpsRawBuilds); ++i) if (name && str_eq(kGpsRawBuilds[i].profile, name)) b = &kGpsRawBuilds[i];
    if (!b) { alog("GPS speed/course: no addresses for this HmiMain"); return; }
    if (!g_gx_ready) g_gx_ready = pthread_mutex_init(g_gx_mtx, 0) == 0;
    if (!g_gx_ready) return;
    unsigned long* gs = gps_slot_ok(self, "_ZTVN14CPxyNavigation12CGPS_RawDataE", b->vtable, b->handler, b->sig0, b->sig1);
    unsigned long* ps = gps_slot_ok(self, "_ZTVN14CPxyNavigation13CPos_PositionE", b->pos_vtable, b->pos_handler, b->pos_sig0, b->pos_sig1);
    g_gps_b = b;                                           /* before a hook can run */
    if (gs) { g_gps_slot = gs; *gs = (unsigned long)&gps_hook; }
    if (ps) { g_pos_slot = ps; *ps = (unsigned long)&pos_hook; }
    alog_val("GPS satellite hook", gs != 0); alog_val("GPS dead-reckoning hook", ps != 0);
}
static void gps_restore() {
    if (g_pos_slot) { if (*g_pos_slot == (unsigned long)&pos_hook) *g_pos_slot = g_gps_b->pos_handler; g_pos_slot = 0; }
    if (g_gps_slot) { if (*g_gps_slot == (unsigned long)&gps_hook) *g_gps_slot = g_gps_b->handler; g_gps_slot = 0; }
}
#endif
