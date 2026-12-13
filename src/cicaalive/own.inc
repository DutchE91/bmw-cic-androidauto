/* Own displayable (car 2026-12-13): while AA is on L1, the layer manager is told to show only
 * a displayable of ours, fully transparent, so it composes nothing that drives L1. Before,
 * it showed cid 28 (HmiMain's DVD video) and each HMI re-compose (menu animation) rewrote
 * L1DA/L1M with its own buffer and format -> striped flashes over AA. The CarPlay port does the
 * same with its cid 29 ("nothing of display 0 but L1"); 29 is theirs, so we register our own
 * (OWN_CID, as aapsplash does with 300). All its surfaces (colour + alpha) are zeroed:
 * black at alpha 0. Lifetime: registered at the first take, shown at every take and again
 * (rate limited) when someone rewrites L1, unregistered at the end of cicaalive. The plugin
 * gives the screen back to the HMI ({256}) when AA closes. Switch: AAP_DIR/ownlayer.off. */
#include <dlfcn.h>

#define OWN_CID 302

typedef int (*own_i_v)(void);
typedef int (*own_reg_f)(int, int, int, int);
typedef int (*own_i_i)(int);
typedef int (*own_vfb_f)(int, int *);
typedef int (*own_show_f)(int *, int, int);
typedef int (*own_att_f)(gf_surface_t *, gf_dev_t, unsigned);

static struct {
    int tried, ok, shown;
    own_i_i unreg, update;
    own_vfb_f vfb;
    own_show_f show;
    own_att_f attach;
    gf_surface_t sf[6]; int nsf; int sid[6];
    uint64_t last_show_us;
    unsigned long shows;
} own;

static void own_collect(void)
{
    int v[3] = {-1, -1, -1}, k, i;
    if (own.vfb(OWN_CID, v) != 0) return;
    for (k = 0; k < 3 && own.nsf < 6; k++) {
        gf_surface_t s = 0; gf_surface_info_t si; int dup = 0;
        if (v[k] < 0) continue;
        for (i = 0; i < own.nsf; i++) if (own.sid[i] == v[k]) dup = 1;
        if (dup) continue;
        if (own.attach(&s, cm.dev, (unsigned)v[k]) != 0 || !s) { lg("OWN attach sid %d (word %d) failed", v[k], k); continue; }
        memset(&si, 0, sizeof si); gf_surface_get_info(s, &si);
        if (si.vaddr && si.stride && si.h > 0) memset(si.vaddr, 0, (size_t)si.stride * (size_t)si.h);
        lg("OWN sid %d (word %d): %dx%d fmt 0x%x stride %u -> zeroed (black, alpha 0)", v[k], k, si.w, si.h, si.format, si.stride);
        own.sid[own.nsf] = v[k]; own.sf[own.nsf++] = s;
    }
}

static void own_init(void)
{
    void *h, *g; own_i_v conn; own_reg_f reg; int rc, i;
    own.tried = 1;
    if (access(AAP_DIR "/ownlayer.off", F_OK) == 0) { lg("OWN layer off (ownlayer.off)"); return; }
    if (access(AAP_FULL_ON, F_OK) && access(AAP_WIDE_ON, F_OK) && access(AAP_RIGHT_ON, F_OK)
        && access(AAP_ZOOM_ON, F_OK) && access(AAP_CENTER_ON, F_OK)) { lg("OWN layer not used: screen mode Normal keeps the CIC menu"); return; }
    h = dlopen("libproject_qnxapp_collect_srvlayermanager_client.so", RTLD_NOW);
    if (!h) h = dlopen("/usr/lib/libproject_qnxapp_collect_srvlayermanager_client.so", RTLD_NOW);
    g = dlopen("libgf.so.1", RTLD_NOW);
    if (!h || !g) { lg("OWN layer manager client %p / libgf %p not loaded", h, g); return; }
    conn = (own_i_v)dlsym(h, "lmgrComponentConnect");
    reg = (own_reg_f)dlsym(h, "lmgrRegisterDisplayable");
    own.unreg = (own_i_i)dlsym(h, "lmgrUnregisterDisplayable");
    own.update = (own_i_i)dlsym(h, "lmgrUpdateVfb");
    own.vfb = (own_vfb_f)dlsym(h, "lmgrGetVfb");
    own.show = (own_show_f)dlsym(h, "lmgrShowDisplayables");
    own.attach = (own_att_f)dlsym(g, "gf_surface_attach_by_sid");
    if (!conn || !reg || !own.unreg || !own.update || !own.vfb || !own.show || !own.attach) { lg("OWN symbols missing"); return; }
    if ((rc = conn()) != 0) { lg("OWN lmgrComponentConnect %d", rc); return; }
    if ((rc = reg(OWN_CID, (int)CM_W, (int)CM_H, 0)) != 0) { lg("OWN lmgrRegisterDisplayable(%d) %d", OWN_CID, rc); return; }
    own_collect();
    for (i = 0; i < 3; i++) { own.update(OWN_CID); own_collect(); }   /* every buffer of the flip chain zeroed */
    own.ok = 1;
    {   /* the plugin's HmiMain list hook shows this cid instead of HmiMain's lists */
        int f = open("/dev/shmem/aap.owncid", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (f >= 0) { char b[12]; int n = snprintf(b, sizeof b, "%d\n", OWN_CID); write(f, b, (size_t)n); close(f); }
    }
    lg("OWN cid %d registered, %d surface(s)", OWN_CID, own.nsf);
}

/* show our list now (force) or, when L1 was rewritten, at most once a second */
static void own_show(int force)
{
    uint64_t t = now_us(); int cid = OWN_CID, rc;
    if (!own.tried) own_init();
    if (!own.ok) return;
    if (!force && t - own.last_show_us < 1000000u) return;
    own.last_show_us = t;
    rc = own.show(&cid, 1, 0);
    if (own.shows++ < 5 || !(own.shows % 50)) lg("OWN show list {%d} rc %d (%lu)", OWN_CID, rc, own.shows);
}

static void own_end(void)
{
    int i;
    if (!own.ok) return;
    unlink("/dev/shmem/aap.owncid");   /* before 256: the plugin's hook must not put 302 back */
    { int hmi = 256; own.show(&hmi, 1, 0); }   /* never leave the screen on our empty layer */
    for (i = 0; i < own.nsf; i++) gf_surface_free(own.sf[i]);
    lg("OWN cid %d unregistered rc %d, shows %lu", OWN_CID, own.unreg(OWN_CID), own.shows);
    own.ok = 0; own.nsf = 0;
}
