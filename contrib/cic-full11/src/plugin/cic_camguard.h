#ifndef CIC_CAMGUARD_H
#define CIC_CAMGUARD_H
/* FULL10: camera / PDC guard for the L1 picture (from CPPlugin's, cpl_hmi.cpp "camera guard"; 20 HmiMain builds).
 *
 * The AA picture is on Carmine layer L1 with our display list {29}; HmiMain's reverse camera, PDC and night vision
 * pages stay hidden under it, because "menu hold" puts our list back whenever HmiMain shows its own. While the active
 * application is 11..13 (parking / PDC / rear and top view, side view, night vision), L1 is blocked by cid 28, or the
 * layer 26 counter is not 0, the screen is HmiMain's:
 *   - L1 is handed back (cicplay_l1_release: capture bound back) and HmiMain re-applies its OWN list (never {256}
 *     alone, which would drop the camera's cid 28);
 *   - nothing of ours is taken or shown, page events are not taken as MENU; the AA session and its sound go on;
 *   - once the view is gone (2 ticks, and HmiMain is back in our application, or 2 s later at most) page 210 is
 *     opened again and L1 is taken back, if AA was on screen when the view came up. FULL11b: "the user went elsewhere" is a
 *     hard key pressed during the view (only without the key hook: HmiMain staying in another application).
 * All HmiMain calls on the HMI thread (cpl_tick, ~250 ms). Every address is checked first; if a check fails there is
 * no guard and AA runs as before. Off with an empty file camguard.off. */
static const CamBuild* g_cam_b = 0;            /* checked: the guard works */
static void* g_cam_mgr = 0;                    /* COSQNXGFLayerMgr */
static void* g_cam_draw = 0;
static volatile int g_cam = 0;                 /* a view has the screen (until it has been gone for a moment) */
static int g_cam_tried = 0, g_cam_off = 0, g_cam_last = -1, g_cam_app = -1, g_cam_applog = -2;
static int g_cam_c26_ignore = 0;               /* the layer 26 counter was already up when the picture started */
static int hk_installed();
static int tuiv_installed();

/* HMI thread, before the first picture. */
static void cam_arm() {
    if (g_cam_tried) return;
    g_cam_tried = 1;
    if (file_exists(AAP_CAMGUARD_OFF)) { alog("camera guard: off (camguard.off)"); return; }
    const char* name = build_row_name();
    const CamBuild* b = 0;
    for (unsigned i = 0; i < IBA_N(kCamBuilds); ++i) if (name && str_eq(kCamBuilds[i].profile, name)) b = &kCamBuilds[i];
    if (!b) { alog("camera guard: no addresses for this HmiMain"); return; }
    if (!g_cpl_l1_release) { alog("camera guard: libcicplay without cicplay_l1_release"); return; }
    typedef void* (*Draw)(); void* draw = ((Draw)iba_a(0x08ae34e4UL))();
    unsigned long* dvt = draw ? *(unsigned long**)draw : 0;
    typedef void* (*Manager)(void*);
    void* mgr = dvt && dvt[20] == iba_a(kIbaLayerManagerGetter) ? ((Manager)dvt[20])(draw) : 0;
    unsigned long* mvt = mgr ? *(unsigned long**)mgr : 0;
    void* self = dlopen(0, 2);
    unsigned long* appvt = self ? (unsigned long*)dlsym(self, "_ZTV22CHmiApplicationManager") : 0;
    int app_ok = appvt && (unsigned long)appvt + 8 == b->app_vptr && *(unsigned long*)b->appmgr == b->app_vptr;
    int mgr_ok = mvt && mvt[lm_slot(14)] == iba_a(0x08af0210UL) && mvt[lm_slot(18)] == b->commit &&
                 *(const unsigned long*)b->commit == b->commit_sig0 && *(const unsigned long*)(b->commit + 4) == b->commit_sig1;
    int draw_ok = dvt && dvt[11] == b->draw_begin && dvt[9] == b->draw_end;
    if (app_ok && mgr_ok && draw_ok) { g_cam_mgr = mgr; g_cam_draw = draw; g_cam_b = b; }
    alog_val("camera guard armed", g_cam_b ? 1 : 0);
    if (!g_cam_b) alog_val("camera guard: checks failed (1 application manager, 2 layer manager, 4 draw object)",
                           (app_ok ? 0 : 1) | (mgr_ok ? 0 : 2) | (draw_ok ? 0 : 4));
}
/* The active application (word at +60 of the static application manager), -1 if it is not what was checked. */
static int cam_app() {
    if (!g_cam_b || *(unsigned long*)g_cam_b->appmgr != g_cam_b->app_vptr) return -1;
    return (int)((volatile unsigned long*)g_cam_b->appmgr)[15];
}
static int cam_c26() { return *(volatile unsigned long*)iba_a(0x091fda28UL) != 0; }
/* A view, from HmiMain's memory alone (any thread). On the 2010 builds our own page asks for TUI video unless the TUI
 * video guard is installed, so the counter counts there only with it. */
static int cam_view_mem() {
    if (!g_cam_b) return 0;
    int app = cam_app();
    if (app < 0) return 0;
    if (app >= 11 && app <= 13) return 1;
    return (!g_cam_b->need_tuiv || tuiv_installed()) && !g_cam_c26_ignore && cam_c26();
}
/* Page events under a view are the view's, not the user's (any thread). */
static int cam_busy() { return g_cam_b && (g_cam || cam_view_mem()); }
/* HmiMain re-applies its own list: dirty flag (mgr + 4) and commit, inside its draw begin / end. */
static void cam_give_back() {
    unsigned long* vt = *(unsigned long**)g_cam_mgr; unsigned long* dvt = *(unsigned long**)g_cam_draw;
    typedef int (*Begin)(void*); typedef void (*End)(void*); typedef void (*Commit)(void*);
    int d = ((Begin)dvt[11])(g_cam_draw);
    unsigned long* dirty = (unsigned long*)g_cam_mgr + 1;
    if (*dirty != 1) *dirty = 1;
    ((Commit)vt[lm_slot(18)])(g_cam_mgr);
    if (d == 1) ((End)dvt[9])(g_cam_draw);
    if (*dirty == 1) {   /* not applied: at least menu and camera */
        LmgrShow f = lmgr_show_fn(); int cids[2] = {256, 28}; int rc = f ? f(cids, 2, 0) : -1;
        alog_val("camera guard: HmiMain did not re-apply, list {256, 28} rc", rc);
    }
}
static void cam_reset() {   /* a picture starts */
    g_cam = 0; g_cam_off = 0; g_cam_last = -1; g_cam_app = -1; g_cam_applog = -2;
    int app = cam_app();
    /* Counter already up with no view on screen: not a camera's (else AA would never come up). */
    g_cam_c26_ignore = g_cam_b && !(app >= 11 && app <= 13) && cam_c26();
    if (g_cam_c26_ignore) alog("camera guard: layer 26 counter already up, not used until it is 0");
}
/* HMI thread, every tick while the picture route runs, before L1 is taken or our list is shown again. st: cicplay_l1_state.
 * 1: a view has the screen. */
static int cam_tick(int st) {
    if (!g_cam_b) return 0;
    int cur = cam_app();
    if (cur != g_cam_applog) { g_cam_applog = cur; alog_val("active application", cur); }
    if (g_cam_c26_ignore && !cam_c26()) g_cam_c26_ignore = 0;
    int v = st == 3 || cam_view_mem();
    if (v != g_cam_last) {
        g_cam_last = v; alog_val("camera guard: view on screen", v);
        alog_val("  active application", cur); alog_val("  layer 26 counter", cam_c26()); alog_val("  l1_state", st);
    }
    if (v) {
        g_cam_off = 0;
        int first = !g_cam;
        g_cam = 1;
        if (first) scr_view_begin();
        if (first || st == 2 || st == 4) g_cpl_l1_release("AA camera guard: view on screen");
        if (g_cpl_listed || g_give_plain || g_give_tries >= 0) {
            g_cpl_listed = 0; g_cpl_given = 1; scr_give_cancel(); cam_give_back();
            alog("camera guard: AA off the screen, HmiMain's own list re-applied");
        }
        g_cpl_hmi_seen = -1;
        return 1;
    }
    if (!g_cam) { g_cam_app = cur; return 0; }
    ++g_cam_off;
    int other = g_cam_app >= 0 && cur >= 0 && cur != g_cam_app;
    if (g_cam_off < 2 || (other && g_cam_off < 8)) return 1;
    g_cam = 0;
    alog_val("camera guard: view gone, active application", cur);
    scr_view_end(hk_installed() ? g_view_key != 0 : other);
    return 0;
}
#endif
