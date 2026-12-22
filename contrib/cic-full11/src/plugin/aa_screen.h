#ifndef AA_SCREEN_H
#define AA_SCREEN_H
/* FULL11b: when Android Auto is on the screen. One place for every way out and every way back, each logged with its cause.
 *
 * Leaving only PARKS the picture: L1 goes back to HmiMain, while the AA session, its sound, cicaalive and the DSP decoder
 * go on. Coming back takes L1 again, so the picture is there at once. FULL10 / FULL11 stopped the decoder instead; in the
 * FULL11 car log (21-12-2026) the restarted decoder got no key frame, and Android Auto never came back.
 *   out:  BACK held 0.8 s and let go (BMW main menu; FULL11c: not MENU, which does nothing while AA is on screen), OPTION (plugin page), Exit in Android Auto, page lost
 *   back: page 210 shown again, the plugin page opened from the menu, Connect, the end of a camera / PDC view (only when
 *         AA was on screen as the view came up)
 * Plain C without pointers to anything of HmiMain: test_screen.ps1 compiles this very file on the PC. scr_op_*: AAPlugin.cpp. */
static volatile int g_parked = 0;              /* the picture route runs, but the screen is HmiMain's */
static volatile int g_leave_user = 0;          /* the last way out was the user's own (not a page lost without a key) */
static volatile long g_left_ms = 0;            /* when AA was left */
static volatile int g_hard_key = 0, g_view_key = 0;   /* last hard key with AA on screen / one pressed during a view */
static volatile long g_hard_key_ms = 0;
static volatile long g_back_down = 0;          /* BACK pressed since, 0 = up */
static volatile int g_back_held = 0;           /* the key hook swallowed the press: the release too */
static volatile int g_back_hook = 0;           /* the key hook carries BACK: page events of BACK are not counted again */
static volatile long g_home_ms = 0;            /* our last jump to the BMW main menu, 0: none or over */
static volatile int g_home_from = -1, g_home_seen = 0, g_home_again = 0;  /* app before it / main menu seen / jumps repeated */
static volatile long g_user_key_ms = 0;        /* last key HmiMain got with AA off the screen */
static volatile int g_ctl_seen = 0;            /* the key hook carries the controller's keys (else no key says nothing) */
static volatile long g_main_page_ms = 0;       /* we opened the plugin page ourselves */
static volatile long g_view_ms = 0;            /* last time a camera / PDC view was seen */
static volatile int g_route_fails = 0;         /* picture starts without a picture in a row */
static int g_proj_last = 1, g_exit_page = 0;
enum { SCR_BACK_MS = 800, SCR_FAILS_MAX = 4, SCR_BOUNCE_MS = 1500, SCR_NOKEY_MS = 10000 };

static const char* scr_key_name(int k) {
    return k == 1 ? "MENU key" : k == 3 ? "OPTION key" : k == 4 ? "CD/MEDIA key" : k == 5 ? "RADIO key" : k == 6 ? "TEL key" :
           k == 7 ? "NAV key" : "hard key";
}
static void scr_leave(const char* why, int by_user) {
    if (g_live_user == 0) return;
    g_live_user = 0; g_focus_left = 1; g_leave_user = by_user; g_left_ms = scr_now(); g_home_ms = 0;
    scr_log("LEAVE AA: ", why);
}
static void scr_return(const char* why) {
    g_live_user = 1; g_focus_left = 0; g_route_fails = 0; g_home_ms = 0;
    scr_op_project();
    scr_log("RETURN AA: ", why);
}
/* A hard key goes to HmiMain while AA is on screen: remembered as the cause of the page loss that may follow. */
static void scr_hard_key(int k) {
    g_hard_key = k; g_hard_key_ms = scr_now();
}
/* FULL11c: MENU does nothing while AA is on screen. 1: swallowed, 0: HmiMain's. A release follows its press, also when a
 * camera / PDC view came up or went in between. */
static int g_menu_held = 0;
static int scr_menu_key(int down, int active) {
    if (down != 0) {
        if (g_menu_held != 0) return 1;
        if (active == 0) return 0;
        g_menu_held = 1;
        scr_log("KEY menu: ignored while AA is on screen (hold BACK 0.8 s and let go to leave)", "");
        return 1;
    }
    if (g_menu_held == 0) return 0;
    g_menu_held = 0;
    return 1;
}
/* Page 210 got the focus / was shown (1), lost it / was hidden (0), -1: the event does not say. view: a camera / PDC view. */
static void scr_page_event(int on, int view) {
    long now = scr_now();
    if (view != 0 && (g_live_disp != 0 || g_parked != 0)) { scr_log("page event under a camera/PDC view: ignored", ""); return; }
    if (on < 0) on = g_live_disp != 0 ? 0 : 1;
    if (on == 0) {
        int key = g_hard_key != 0 && now - g_hard_key_ms < 3000 ? 1 : 0;
        if (g_live_disp == 0 || g_live_user == 0) return;
        if (now - g_live_disp_ms <= 2000 && key == 0) { scr_log("page lost right after AA came up: ignored", ""); return; }
        if (key != 0) scr_leave(scr_key_name(g_hard_key), 1);
        else scr_leave("page lost without a key (camera/PDC, message or another screen)", 0);
        return;
    }
    if (g_live_user != 0 || g_focus_left == 0 || g_aa_polling == 0) return;
    if (scr_home_page("AA page") != 0) return;
    if (g_leave_user != 0 && now - g_left_ms < 1000) { scr_log("page event of the page being left: ignored", ""); return; }
    scr_return("AA page shown again");
}
/* The plugin page (Connect, Disconnect, ...) was opened. Not when we opened it, nor when a view gave it back. */
static void scr_main_page_event(int on) {
    long now = scr_now();
    if (on != 1 || g_live_user != 0 || g_aa_polling == 0) return;
    if (g_main_page_ms != 0 && now - g_main_page_ms < 3000) return;
    if (g_view_ms != 0 && now - g_view_ms < 3000) { scr_log("plugin page back after a camera/PDC view: AA stays away", ""); return; }
    if (scr_home_page("plugin page") != 0) return;
    if (now - g_left_ms < 1000) return;
    scr_return("Android Auto opened in the CIC menu");
}
/* FULL11f: BACK acts when it is LET GO, however long it was held: under 0.8 s it is Android Auto's BACK, else the BMW main menu.
 * FULL11d opened the main menu while BACK was still down; HmiMain then took the release as "page back" and showed the AA page
 * again within a second (5 of 6 in the car). Now the key hook keeps the press AND its release from HmiMain. Where the hook is
 * not there, or does not carry BACK, the page events do the same work; there the page gets the release before we act. */
static int scr_back_up() {                     /* 1: a short BACK for Android Auto */
    long t = g_back_down, held = scr_now() - t;
    g_back_down = 0;
    if (t == 0) return 0;
    scr_log_val("KEY back up, held ms", (int)held);
    if (g_live_disp == 0) { scr_log("KEY back: AA left the screen meanwhile, nothing done", ""); return 0; }
    if (held < SCR_BACK_MS) return 1;
    if (g_view_ms != 0 && g_view_ms - t >= 0) { scr_log("KEY back: a camera/PDC view came up meanwhile, no main menu", ""); return 0; }
    scr_op_home(1);
    return 0;
}
/* Page event. 0: nothing to send, 1: a short BACK for Android Auto, 2: not ours (AA is not on screen). */
static int scr_back_key(int down) {
    if (down != 0) {
        if (g_live_disp == 0) return 2;
        if (g_back_hook == 0 && g_back_down == 0) { g_back_down = scr_now() | 1; scr_log("KEY back down (page event)", ""); }
        return 0;
    }
    return g_back_hook != 0 ? 0 : scr_back_up();
}
/* Key hook. 0: HmiMain's, 1: swallowed, 2: swallowed, and a short BACK for Android Auto. A release follows its press, also when
 * a camera / PDC view came up or went in between. */
static int scr_back_hw(int down, int active) {
    if (down != 0) {
        if (g_back_held != 0) return 1;                    /* repeats while held */
        if (active == 0) return 0;
        g_back_held = 1; g_back_hook = 1; g_back_down = scr_now() | 1;
        scr_log("KEY back down (key hook)", "");
        return 1;
    }
    if (g_back_held == 0) return 0;
    g_back_held = 0;
    return scr_back_up() != 0 ? 2 : 1;
}
/* FULL11f, safety net: HmiMain shows the AA page again right after our jump to the main menu, and nobody asked for it. The main
 * menu is opened once more; after that AA waits for the user (Connect, Android Auto in the menu, a key on the AA page).
 * HMI thread, just before setActiveApp(15). from: the application AA was in. */
static void scr_home_jump(int from, int again) {
    if (again == 0) { g_home_again = 0; g_home_from = from; }
    g_home_seen = 0; g_home_ms = scr_now() | 1;
}
static void scr_home_bounce(const char* why) {
    if (g_home_again == 0) {
        g_home_again = 1;
        scr_log("BOUNCE after BACK, main menu once more: ", why);
        scr_op_home(2);
    } else if (g_home_again == 1 && g_home_seen != 0) {
        g_home_again = 2;
        scr_log("BOUNCE again, AA stays away until the user asks for it: ", why);
    }
}
/* 1: this page event is not the user's (just after the jump, or no key pressed since). */
static int scr_home_page(const char* page) {
    if (g_home_ms == 0) return 0;
    long d = scr_now() - g_home_ms;
    if (d < SCR_BOUNCE_MS) {
        if (scr_op_app() == 15) scr_log("page event with the main menu up: ignored, ", page);
        else scr_home_bounce(page);
        return 1;
    }
    if (g_ctl_seen != 0 && d < SCR_NOKEY_MS && (g_user_key_ms == 0 || g_user_key_ms - g_home_ms < 0)) {
        scr_log("no key since BACK was let go, AA stays away: ", page);
        return 1;
    }
    return 0;
}
/* Every 100 ms: the same, from the active application alone (a page event may come before or without the switch). */
static void scr_home_watch() {
    if (g_home_ms == 0 || g_live_user != 0 || scr_now() - g_home_ms >= SCR_BOUNCE_MS) return;
    int app = scr_op_app();
    if (app == 15) { g_home_seen = 1; return; }
    if (g_home_seen == 0 || app < 0 || app != g_home_from) return;
    if (g_user_key_ms != 0 && g_user_key_ms - g_home_ms >= 0) return;      /* the user is on the way to somewhere */
    scr_home_bounce("AA's application is active again");
}
/* A key HmiMain gets while AA is not on screen. ctl: one of the controller's (the hook carries those too). */
static void scr_user_key(int ctl) {
    g_user_key_ms = scr_now() | 1;
    if (ctl != 0) g_ctl_seen = 1;
}
/* FULL11d: the BMW screen back when AA goes. Outside a camera / PDC view that is the display list {256}, asked again every
 * tick while HmiMain refuses it (it does inside setActiveApp, rc 4). HmiMain's OWN list re-applied there, as FULL11b / FULL11c
 * did, stayed black in a car of beterFlowControl's (OPTION -> main menu, 15-12-2026); the CarPlay port makes the same
 * exception for the 2010 builds (C13). Under a view it is HmiMain's own list, because {256} would drop the camera's layer. */
static int g_give_tries = -1;                  /* the BMW screen is still owed: attempts so far; -1: nothing owed */
static int g_give_plain = 0;                   /* {256} was put up by us (a view that comes up gets HmiMain's own list) */
enum { SCR_GIVE_MAX = 40 };
static void scr_give_try(int view) {
    if (g_give_tries < 0) return;
    if (view != 0) { g_give_tries = -1; g_give_plain = 0; scr_op_hmi_own(); return; }
    int rc = scr_op_hmi_list();
    ++g_give_tries;
    if (rc == 0) {
        scr_log("BMW screen back: list {256} taken", g_give_tries > 1 ? " after a refusal" : "");
        g_give_tries = -1; g_give_plain = 1;
    } else if (g_give_tries == 1) scr_log("BMW screen: list {256} refused, asked again", "");
    else if (g_give_tries >= SCR_GIVE_MAX) {
        scr_log("BMW screen: list {256} refused for 10 s, HmiMain's own list instead", "");
        g_give_tries = -1; g_give_plain = 0; scr_op_hmi_own();
    }
}
static void scr_give_begin(int view) { g_give_tries = 0; scr_give_try(view); }
static void scr_give_cancel() { g_give_tries = -1; g_give_plain = 0; }   /* AA's own list is up, or a view has HmiMain's */
static int scr_park() {
    if (g_parked != 0) return 1;
    if (scr_op_park() == 0) return 0;
    g_parked = 1; g_live_disp = 0;
    scr_log("AA hidden, session, sound and decoder go on", "");
    return 1;
}
/* A view came up. The page can be lost a moment before the view is known: that was the view, not the user. */
static void scr_view_begin() {
    g_view_key = 0;
    if (g_live_user == 0 && g_focus_left != 0 && g_leave_user == 0 && scr_now() - g_left_ms < 5000) {
        g_live_user = 1; g_focus_left = 0;
        scr_log("the page was lost to the camera/PDC view: AA comes back after it", "");
    } else scr_log(g_live_user != 0 ? "camera/PDC view with AA on screen: AA comes back after it" : "camera/PDC view, AA was not on screen", "");
}
/* The view is gone. other: the user chose another screen meanwhile. */
static void scr_view_end(int other) {
    if (g_live_user == 0) { scr_log("camera/PDC view gone, AA was not on screen", ""); return; }
    if (other != 0) { scr_leave("another screen chosen during the camera/PDC view", 1); return; }
    scr_log("RETURN AA: ", "camera/PDC view gone");
    g_live_disp_ms = scr_now();
    if (g_parked == 0) scr_op_open_page();
}
/* Every tick (HMI thread) while the picture route runs. 1: the screen is AA's, L1 may be taken. */
static int scr_tick(int view, int proj) {
    if (g_proj_last != 0 && proj == 0 && g_live_user != 0) { scr_leave("Exit chosen in Android Auto", 1); g_exit_page = 1; }
    g_proj_last = proj;
    if (view != 0) return 0;
    if (g_live_user == 0 || proj == 0) {
        if (scr_park() == 0) return 0;
        if (g_exit_page != 0) { g_exit_page = 0; scr_op_main_page(); }
        return 0;
    }
    g_exit_page = 0;
    if (g_parked != 0) {
        g_parked = 0; g_live_disp = 1; g_live_disp_ms = scr_now();
        scr_op_open_page();
        scr_log("AA shown again with the session and decoder kept", "");
    }
    return 1;
}
#endif
