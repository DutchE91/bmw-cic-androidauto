#ifndef AA_AUTOWATCH_H
#define AA_AUTOWATCH_H
/* The reconnect after a broken session (USB fault), from upstream beterFlowControl a1a0c91: bounded, and only once the phone is
 * steady on USB. usbrec.off: none. FULL11b: no wait for the CIC to finish loading any more; autoconnect is FULL10's
 * (aux_thread). Only aux_thread opens / closes the watcher. */
static void load_lib() {
    static void* lib = 0;
    if (lib || !file_exists(AAP_LIB)) return;
    lib = dlopen(AAP_LIB, 2);
    if (lib) {
        g_watch = (WatchFn)dlsym(lib, "cicaa_watch");
    }
}
struct AutoWatch {
    AaAuto state;
    unsigned tick, usb_since;
    int watching, usb_up, ended, reset, blocked, checked;
    void init(unsigned now) {
        state.init(now); state.ready = 1; tick = now; usb_since = 0;
        watching = usb_up = blocked = checked = 0;
        ended = g_auto_ended; reset = g_auto_reset;
    }
    void close() {
        g_aux_job_connect = 0;
        if (watching) g_watch(0);
        watching = 0; state.reset_watch();
    }
    void poll(unsigned now) {
        if (now - tick < 1000) return;
        tick = now;
        if (reset != g_auto_reset) {
            reset = g_auto_reset; blocked = state.paused = state.failures = 0;
            state.reset_watch();
        }
        if (ended != g_auto_ended) {
            ended = g_auto_ended;
            state.ended(now, g_auto_shown, g_auto_session, g_recover_n != 0);
            /* Switch Audio / Full screen ended it on purpose: the next session starts by itself, as FULL10 */
            if (g_auto_again) { g_auto_again = 0; state.paused = 0; }
            if (state.paused) alog("autoconnect: waiting for unplug or manual Connect");
        }
        if (g_aa_polling || g_user_off || g_aux_stop) {
            if (watching) close();
            return;
        }
        if (g_recover_n && now - g_recover_since >= 600000u) {
            g_recover_n = g_recover_hidden = 0; alog("AA recovery window expired");
        }
        if (blocked || !g_recover_n) { close(); return; }
        if (!checked) {
            checked = 1;
            if (file_exists(AA_AUTO_MARK)) {
                if (file_exists(AA_AUTO_RETRY)) {
                    blocked = 1; alog("autoconnect paused: two interrupted starts"); return;
                }
                put_file(AA_AUTO_RETRY, "1"); unlink(AA_AUTO_MARK);
                alog("autoconnect: retry after interrupted start");
            }
        }
        if (!file_exists(AA_USB_NODE)) { usb_up = 0; close(); return; }
        if (!usb_up) { usb_since = now; usb_up = 1; }
        if (now - usb_since < 2000u || !state.can_watch(now)) return;
        if (!g_watch) {
            load_lib();
            if (!g_watch) { state.observe(now, -1, false); alog("autoconnect: USB watch unavailable"); return; }
        }
        if (!connect_ready()) return;
        int token = g_watch(1);
        if (token == -2) { watching = 1; return; }
        if (token < 0) alog("autoconnect: USB watch failed");
        else watching = 1;
        if (!state.observe(now, token, g_recover_n != 0)) { g_aux_job_connect = 0; return; }
        if (g_aux_job_connect && now - g_job_since >= 20000u) {
            g_aux_job_connect = 0; state.paused = 1; alog("autoconnect: HMI timeout"); return;
        }
        if (!g_aux_job_connect) {
            g_job_since = now; g_aux_job_connect = token; aux_queue();
        }
    }
};
#endif
