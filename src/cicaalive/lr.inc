/* lr.inc: layer route, the CarPlay port's way of showing the picture (included by carmine.inc).
 *
 * Car 2026-12-13: with the picture on L1 (registers written by us) every HMI re-compose
 * fought us (striped flashes, re-asserts, black when the list did not hold cid 28). The port
 * instead has the DSP write ARGB8888 into the buffers of a displayable of its own, which the
 * layer manager composes like any other layer ("RGB route: the DSP writes ARGB8888 into the
 * displayable"). Same here:
 *  - lr_init(): register displayable LR_CID 1280x480 with the layer manager, collect the
 *    colour surfaces of its flip chain (lmgrGetVfb word 0, ARGB8888, must be in Carmine VRAM:
 *    their PCI bus addresses go to the DSP) and the surfaces of word 2 (alpha plane): colour
 *    opaque black, alpha 0xff;
 *  - cm_session(): the DSP gets those buffers (back buffer first), pitch 5120, flag ARGB;
 *  - flip thread: a picture in the back buffer -> lmgrUpdateVfb (it becomes the front one);
 *    list {LR_CID} shown at the first picture and every 500 ms (as the port without its HMI
 *    hook), not while the camera view or the fast-switch park is on (the plugin shows 256).
 * L1 registers are not touched. If the displayable cannot be registered or its buffers are
 * not in VRAM, the old L1 route runs (logged). */
#include <dlfcn.h>

#define LR_CID 302
#define LR_MAXB 3

typedef int (*lr_i_v)(void);
typedef int (*lr_reg_f)(int, int, int, int);
typedef int (*lr_i_i)(int);
typedef int (*lr_vfb_f)(int, int *);
typedef int (*lr_show_f)(int *, int, int);
typedef int (*lr_att_f)(gf_surface_t *, gf_dev_t, unsigned);

static struct {
    int ok, shown;
    lr_reg_f reg;
    uint64_t vram_cpu; uint32_t vram_size;
    uint32_t w, h;                      /* size registered */
    lr_i_i unreg, update;
    lr_vfb_f vfb;
    lr_show_f show;
    lr_att_f attach;
    int n;                              /* colour buffers of the flip chain (2..3) */
    int sid[LR_MAXB];
    uint32_t bus[LR_MAXB];              /* PCI bus address of each colour buffer */
    gf_surface_t sf[2 * LR_MAXB]; int nsf;
    uint32_t stride;                    /* bytes per row of the colour buffers */
    int ord[LR_MAXB];                   /* session order: DSP buffer i = lr.sid[ord[i]] */
    uint64_t last_show_us;
    unsigned long shows, flips, misses;
} lr;

static int lr_back_sid(void) { int v[3] = {-1, -1, -1}; return lr.vfb(LR_CID, v) == 0 ? v[0] : -1; }

static int lr_index_of(int sid) { int i; for (i = 0; i < lr.n; i++) if (lr.sid[i] == sid) return i; return -1; }

/* attach a surface by sid and fill it: colour opaque black, alpha 0xff */
static gf_surface_t lr_fill(int sid, gf_surface_info_t *si, int colour)
{
    gf_surface_t s = 0; int y;
    if (lr.attach(&s, cm.dev, (unsigned)sid) != 0 || !s) return 0;
    memset(si, 0, sizeof *si); gf_surface_get_info(s, si);
    if (si->vaddr && si->stride && si->h > 0)
        for (y = 0; y < si->h; y++) {
            uint8_t *l = si->vaddr + (size_t)y * si->stride;
            if (colour && si->stride >= (unsigned)si->w * 4u) { uint32_t *p = (uint32_t *)l; int x; for (x = 0; x < si->w; x++) p[x] = 0xff000000u; }
            else memset(l, 0xff, si->stride);
        }
    if (lr.nsf < 2 * LR_MAXB) lr.sf[lr.nsf++] = s;
    return s;
}

/* register LR_CID at w x h and collect its flip chain; lr.ok on success */
static int lr_register(uint32_t w, uint32_t h)
{
    int rc, k;
    if (lr.w) { lr.unreg(LR_CID); for (k = 0; k < lr.nsf; k++) gf_surface_free(lr.sf[k]); lr.nsf = 0; lr.w = lr.h = 0; }
    lr.ok = 0; lr.n = 0; lr.shown = 0;
    if ((rc = lr.reg(LR_CID, (int)w, (int)h, 0)) != 0) { lg("LR lmgrRegisterDisplayable(%d, %ux%u) %d", LR_CID, (unsigned)w, (unsigned)h, rc); return -1; }
    lr.w = w; lr.h = h;
    /* walk the flip chain: each UpdateVfb makes the next buffer the back one */
    for (k = 0; k < 2 * LR_MAXB && lr.n < LR_MAXB; k++) {
        int v[3] = {-1, -1, -1}; gf_surface_info_t si; uint32_t off;
        if (lr.vfb(LR_CID, v) != 0 || v[0] < 0) break;
        if (lr_index_of(v[0]) >= 0) { if (lr.n >= 2) break; lr.update(LR_CID); continue; }
        if (!lr_fill(v[0], &si, 1)) { lg("LR attach colour sid %d failed", v[0]); break; }
        if (v[2] >= 0) { gf_surface_info_t sa; if (lr_fill(v[2], &sa, 0)) lg("LR alpha sid %d: %dx%d fmt 0x%x -> 0xff", v[2], sa.w, sa.h, sa.format); }
        off = (uint32_t)(si.paddr - lr.vram_cpu);
        lg("LR colour sid %d: %dx%d fmt 0x%x stride %u paddr 0x%llx", v[0], si.w, si.h, si.format, si.stride, (unsigned long long)si.paddr);
        if (si.paddr < lr.vram_cpu || si.paddr - lr.vram_cpu >= lr.vram_size ||
            si.w < (int)w || si.h < (int)h || si.stride < w * 4u || ((off | si.stride) & 3u) ||
            si.stride > (lr.vram_size - off) / h) {
            lg("LR colour sid %d not usable for the DSP (not in VRAM or not %u ARGB)", v[0], (unsigned)w);
            lr.n = 0; break;
        }
        if (lr.n && si.stride != lr.stride) { lg("LR colour sid %d stride %u differs", v[0], si.stride); lr.n = 0; break; }
        {
            int j;
            uint64_t addr = cm.vram_bus + off, span = (uint64_t)h * si.stride;
            if (!addr || addr + span > 0x100000000ULL) return -1;
            for (j = 0; j < lr.n; ++j)
                if (addr < lr.bus[j] + span && lr.bus[j] < addr + span) {
                    lg("LR overlapping surfaces"); return -1;
                }
        }
        lr.stride = si.stride;
        lr.sid[lr.n] = v[0]; lr.bus[lr.n] = (uint32_t)(cm.vram_bus + off); lr.n++;
        if (lr.update(LR_CID) != 0) break;
    }
    if (lr.n < 2) { lg("LR %d usable buffer(s) at %ux%u", lr.n, (unsigned)w, (unsigned)h); lr.n = 0; return -1; }
    lr.ok = 1;
    lg("LR cid %d registered %ux%u: %d buffers in VRAM (bus 0x%08x 0x%08x%s), stride %u ARGB8888%s",
       LR_CID, (unsigned)w, (unsigned)h, lr.n, (unsigned)lr.bus[0], (unsigned)lr.bus[1], lr.n > 2 ? " +1" : "",
       (unsigned)lr.stride, lr.stride == w * 4u ? " (rows contiguous)" : " (one PCI run per row)");
    return 0;
}

static void lr_init(uint64_t vram_cpu, uint32_t vram_size)
{
    void *h, *g; lr_i_v conn; lr_reg_f reg; int rc;
    h = dlopen("libproject_qnxapp_collect_srvlayermanager_client.so", RTLD_NOW);
    if (!h) h = dlopen("/usr/lib/libproject_qnxapp_collect_srvlayermanager_client.so", RTLD_NOW);
    g = dlopen("libgf.so.1", RTLD_NOW);
    if (!h || !g) { lg("LR layer manager client %p / libgf %p not loaded: L1 route", h, g); return; }
    conn = (lr_i_v)dlsym(h, "lmgrComponentConnect");
    reg = (lr_reg_f)dlsym(h, "lmgrRegisterDisplayable");
    lr.unreg = (lr_i_i)dlsym(h, "lmgrUnregisterDisplayable");
    lr.update = (lr_i_i)dlsym(h, "lmgrUpdateVfb");
    lr.vfb = (lr_vfb_f)dlsym(h, "lmgrGetVfb");
    lr.show = (lr_show_f)dlsym(h, "lmgrShowDisplayables");
    lr.attach = (lr_att_f)dlsym(g, "gf_surface_attach_by_sid");
    if (!conn || !reg || !lr.unreg || !lr.update || !lr.vfb || !lr.show || !lr.attach) { lg("LR symbols missing: L1 route"); return; }
    if ((rc = conn()) != 0) { lg("LR lmgrComponentConnect %d: L1 route", rc); return; }
    lr.reg = reg; lr.vram_cpu = vram_cpu; lr.vram_size = vram_size;
    lr_register(CM_W, CM_H);
}

/* session start: DSP buffer 0 = the current back buffer, then the flip chain order */
static void lr_session_order(void)
{
    int b = lr_index_of(lr_back_sid()), i;
    if (b < 0) b = 0;
    for (i = 0; i < lr.n; i++) lr.ord[i] = (b + i) % lr.n;
}

static void lr_show_ours(uint64_t now, int force)
{
    int cid = LR_CID, rc;
    if (!force && now - lr.last_show_us < 500000u) return;
    lr.last_show_us = now;
    rc = lr.show(&cid, 1, 0);
    if (lr.shows++ < 3 || !(lr.shows % 200)) lg("LR show list {%d} rc %d (%lu)", LR_CID, rc, lr.shows);
    lr.shown = 1;
}

/* a new picture in DSP buffer b: present it if it is the back buffer */
static void lr_picture(uint32_t b)
{
    int sid, back = lr_back_sid();
    if (b >= (uint32_t)lr.n) return;
    sid = lr.sid[lr.ord[b]];
    if (sid == back) {
        if (lr.update(LR_CID) != 0) { lr.misses++; return; }
        if (!lr.flips++) lg("LR first picture presented (sid %d)", sid);
    } else if (lr.misses++ < 10 || !(lr.misses % 500))
        lg("LR picture in sid %d but the back buffer is %d: not presented (%lu)", sid, back, lr.misses);
}

static void lr_end(void)
{
    int i;
    if (!lr.w) return;
    lg("LR end: flips %lu, misses %lu, shows %lu; unregister rc %d", lr.flips, lr.misses, lr.shows, lr.unreg(LR_CID));
    for (i = 0; i < lr.nsf; i++) gf_surface_free(lr.sf[i]);
    lr.nsf = 0; lr.ok = 0; lr.n = 0; lr.w = lr.h = 0;
}
