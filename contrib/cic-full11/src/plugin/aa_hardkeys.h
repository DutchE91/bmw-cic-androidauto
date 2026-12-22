#ifndef AA_HARDKEYS_H
#define AA_HARDKEYS_H
/* FULL11: keys around the controller while Android Auto is on screen (hook from upstream beterFlowControl a1a0c91, there from
 * the CarPlay port). _ZTV23CTerminalUIInputHandler word 5 is handleKeyCode(this, key, pressed, long, steps), checked by its
 * code shape, so no per-build address. If the check fails nothing is hooked.
 * FULL11c: MENU does nothing while AA is on screen, elsewhere it is the CIC's; BACK held 0.8 s and let go = BMW main menu (FULL11f:
 * press and release kept from HmiMain); OPTION opens
 * the plugin page. NAV / CD-MEDIA / TEL work Android Auto only with hardkeys.on, else they are the CIC's. */
#include "tui_key_scan.h"
static const char kTuiKeyVtable[] = "_ZTV23CTerminalUIInputHandler";
static const char kMainMenuCtrlEv[] = "_ZN14CHmiMainMenuL615controllerEventEPK9CHmiEvent";
static const char kAppMgrVtable[] = "_ZTV22CHmiApplicationManager";
enum { CIC_KEY_MENU = 1, CIC_KEY_BACK = 2, CIC_KEY_OPTION = 3, CIC_KEY_MEDIA = 4, CIC_KEY_TEL = 6, CIC_KEY_NAV = 7, CIC_APP_MAINMENU = 15 };
enum { AA_KEY_CALL = 5, AA_KEY_MEDIA = 65537, AA_KEY_NAVIGATION = 65538 };
typedef int (*HkKeyFn)(void*, unsigned, int, int, int*);
static unsigned long g_tk_orig = 0, * g_tk_slot = 0, g_tk_get_appmgr = 0, g_tk_appmgr_vptr = 0;
static int g_tk_appmgr_ok = 0, g_opt_held = 0, g_hk_aa = 0;
static unsigned g_ui_key_held = 0;       /* held: 1 NAV, 2 MEDIA, 4 TEL */
static int tui_code_ptr(unsigned long a) {
#ifdef __SH__
    if (a & 1UL) return 0;
#endif
    return a >= 0x08000000UL && a < 0x0a000000UL;
}
static int aa_key(int code, int down) {
    if (!g_aa_input || !g_aa_busy || !g_aa_busy()) return -1;
    return g_aa_input(CICAA_IN_KEY, code, down);
}
static int hk_installed() { return g_tk_slot != 0; }
/* The BMW main menu: setActiveApp(15) of the checked application manager, as the CarPlay port does. HMI thread. */
static int cic_home() {
    if (!g_tk_appmgr_ok) return 0;
    typedef void* (*GetAppMgr)(); typedef void (*SetActiveApp)(void*, int);
    void* mgr = ((GetAppMgr)g_tk_get_appmgr)();
    if (!mgr || *(unsigned long*)mgr != g_tk_appmgr_vptr) return 0;
    unsigned long fn = ((const unsigned long*)g_tk_appmgr_vptr)[5];
    if (!tui_code_ptr(fn)) return 0;
    ((SetActiveApp)fn)(mgr, CIC_APP_MAINMENU);
    return 1;
}
static void tui_keys_release() {
    if (g_ui_key_held & 1u) aa_key(AA_KEY_NAVIGATION, 0);
    if (g_ui_key_held & 2u) aa_key(AA_KEY_MEDIA, 0);
    if (g_ui_key_held & 4u) aa_key(AA_KEY_CALL, 0);
    g_opt_held = 0; g_ui_key_held = 0;
}
static int hk_key_hook(void* self, unsigned key, int pressed, int is_long, int* steps) {
    unsigned k = key & 0xffffu;
    int active = g_live_disp && !cam_busy();
    if (k == CIC_KEY_MENU) {
        if (scr_menu_key(pressed, active)) return 1;
    } else if (k == CIC_KEY_BACK) {
        int r = scr_back_hw(pressed, active);
        if (r == 2 && g_keymap[2]) { aa_key(g_keymap[2], 1); aa_key(g_keymap[2], 0); }
        if (r) return 1;
    } else if (k == CIC_KEY_OPTION) {
        /* OPTION: back to the plugin's own page. The picture stops, the AA session and its sound go on; Connect shows AA
           again. From that page MENU / OPTION are HmiMain's as usual. */
        if (pressed) {
            if (active) { if (!g_opt_held) { g_opt_held = 1; alog("KEY option down (AA page on release)"); } return 1; }
        } else if (g_opt_held) {
            g_opt_held = 0;
            tui_keys_release();
            scr_leave("OPTION key (plugin page)", 1);
            g_want_main = 1;                                /* our page 210 is empty: open the plugin's page (aux_cb) */
            return 1;
        }
    } else if (g_hk_aa && (k == CIC_KEY_NAV || k == CIC_KEY_MEDIA || k == CIC_KEY_TEL)) {
        unsigned bit = k == CIC_KEY_NAV ? 1u : k == CIC_KEY_MEDIA ? 2u : 4u;
        int code = k == CIC_KEY_NAV ? AA_KEY_NAVIGATION : k == CIC_KEY_MEDIA ? AA_KEY_MEDIA : AA_KEY_CALL;
        if (pressed) {
            if (active) {
                if (!(g_ui_key_held & bit)) {
                    g_ui_key_held |= bit;
                    alog_val(k == CIC_KEY_NAV ? "KEY nav -> AA Maps, rc" : k == CIC_KEY_MEDIA ? "KEY media -> AA media, rc" : "KEY tel -> AA phone, rc",
                             aa_key(code, 1));
                }
                return 1;
            }
        } else if (g_ui_key_held & bit) {
            g_ui_key_held &= ~bit;
            aa_key(code, 0);
            return 1;
        }
    }
    /* From here the key is HmiMain's. The controller's: 8 push, 9..12 tilt, 13 / 14 turn (turns come without "pressed"). */
    if (!g_live_disp && (pressed || k == 13 || k == 14)) scr_user_key(k >= 8 && k <= 14);
    if (pressed && k >= CIC_KEY_MENU && k <= CIC_KEY_NAV && k != CIC_KEY_BACK && k != CIC_KEY_OPTION) {
        if (active) scr_hard_key((int)k); else if (g_cam) g_view_key = 1;
    }
    return ((HkKeyFn)g_tk_orig)(self, key, pressed, is_long, steps);
}
static void tui_key_install(void* self) {
    if (g_tk_slot) return;
    g_hk_aa = file_exists(AAP_HARDKEYS_ON);
    unsigned long* vt = self ? (unsigned long*)dlsym(self, kTuiKeyVtable) : 0;
    unsigned long* slot = vt ? vt + 5 : 0;                 /* _ZTV23CTerminalUIInputHandler + 0x14 */
    unsigned long h = slot ? *slot : 0;
    if (!tui_code_ptr(h)) { alog("tui key hook disabled: no handler"); return; }
    int hrc = tui_key_check_handler((const unsigned char*)h, TUI_HANDLER_SCAN_BYTES);
    if (hrc != TUI_SCAN_OK) { alog_val("tui key hook disabled: handler check rc", hrc); return; }
    unsigned long get_inst = 0, appmgr_vptr = 0; int appmgr_ok = 0;
    void* ctrl_ev = dlsym(self, kMainMenuCtrlEv);
    unsigned long* appvt = (unsigned long*)dlsym(self, kAppMgrVtable);
    unsigned long ce = (unsigned long)ctrl_ev;
    if (tui_code_ptr(ce) && appvt && !((unsigned long)appvt & 3UL)) {
        int arc = tui_key_scan_appmgr((const unsigned char*)ce, TUI_APPMGR_SCAN_BYTES, ce, &get_inst);
        if (arc == TUI_SCAN_OK && tui_code_ptr(get_inst)) {
            typedef void* (*GetAppMgr)();
            void* mgr = ((GetAppMgr)get_inst)();
            appmgr_vptr = (unsigned long)(appvt + 2);
            unsigned long set_fn = mgr && *(unsigned long*)mgr == appmgr_vptr ? appvt[7] : 0;
            if (tui_code_ptr(set_fn)) appmgr_ok = 1;
            else alog("tui key hook: BACK held opens the plugin page (application manager not verified)");
        } else alog_val("tui key hook: BACK held opens the plugin page, appmgr scan rc", arc);
    } else alog("tui key hook: BACK held opens the plugin page (no controllerEvent / appmgr vtable)");
    g_tk_orig = h; g_tk_get_appmgr = get_inst; g_tk_appmgr_vptr = appmgr_vptr; g_tk_appmgr_ok = appmgr_ok;
    g_tk_slot = slot; *slot = (unsigned long)&hk_key_hook;   /* one aligned store */
    alog_val("tui key hook installed, BMW main menu reachable", appmgr_ok);
}
static void tui_key_restore() {
    if (g_tk_slot) {
        if (*g_tk_slot == (unsigned long)&hk_key_hook) *g_tk_slot = g_tk_orig;
        g_tk_slot = 0;
    }
    g_menu_held = 0; g_back_held = 0; g_back_hook = 0; g_back_down = 0;
    tui_keys_release();
}
#endif
