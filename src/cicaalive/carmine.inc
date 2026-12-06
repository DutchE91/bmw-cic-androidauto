/* carmine.inc: step B host side in cicaalive (included by cicaalive.c).
 *
 * On (AAP_CARMINE_TXT = "on"): 3 UYVY buffers 1280x480 + a status surface in Carmine VRAM
 * (libgf), their PCI bus addresses go to the DSP block (src/aargb) in a config SEI in front
 * of every IDR. The DSP writes each decoded picture into the next buffer and then the
 * status block; a flip thread polls the status and points display-0 layer L1 at the newest
 * buffer (L1M with L1C + stride, L1DA, +0x38, DCM2 RUM|RUF), after unbinding the video
 * capture from L1. Nothing is touched before the first picture has arrived: if the DSP part
 * does not work, the step-A picture (HMI video route) simply stays.
 * L1 is given back (registers restored, capture bound again) while the reverse camera is
 * shown (the plugin keeps AAP_CAM_FLAG while HmiMain shows its camera / PDC view) and at the
 * end of the session; taken again 1.5 s after the camera view has gone.
 * Register facts: docs/STEP_B_CARMINE.md (and src/aacarmine, the test tool). */
#include <sys/neutrino.h>
#include <hw/pci.h>


typedef struct _gf_dev *gf_dev_t;
typedef struct _gf_display *gf_display_t;
typedef struct _gf_surface *gf_surface_t;
typedef struct _gf_vcap *gf_vcap_t;
#pragma pack(1)
typedef struct { unsigned ndisplays, flags; const char *description; unsigned vendor_id, device_id;
                 int index; long reserved[3]; } gf_dev_info_t;
typedef struct { unsigned nlayers, main_layer_index; unsigned short xres, yres; unsigned format;
                 int refresh; long reserved[6]; } gf_display_info_t;
typedef struct { unsigned sid; int w, h; unsigned format, stride; unsigned char *vaddr;
                 unsigned long long paddr; int ncolors; void *colors; unsigned flags;
                 long reserved[6]; } gf_surface_info_t;
#pragma pack()
extern int gf_dev_attach(gf_dev_t *, const char *, gf_dev_info_t *);
extern void gf_dev_detach(gf_dev_t);
extern int gf_display_attach(gf_display_t *, gf_dev_t, unsigned, gf_display_info_t *);
extern int gf_surface_create(gf_surface_t *, gf_dev_t, unsigned, unsigned, unsigned, const void *, unsigned);
extern void gf_surface_free(gf_surface_t);
extern gf_surface_info_t *gf_surface_get_info(gf_surface_t, gf_surface_info_t *);
extern int gf_vcap_attach(gf_vcap_t *, gf_dev_t, int, unsigned);
extern void gf_vcap_detach(gf_vcap_t);
extern int gf_vcap_bind_to_layer(gf_vcap_t, int);

#define CM_W        1280u             /* buffer width (px): the picture goes at its left */
#define CM_H        480u
#define CM_DISP0    0x100000u
#define CM_HDP      0x008
#define CM_L1M      0x030
#define CM_L1DA     0x034
#define CM_L1DA2    0x038
#define CM_DCM2     0x104
#define CM_L1EM     0x120
#define CM_L1M_L1C  0xc0000000u

static const uint8_t cm_uuid[16] = {   /* same as src/aargb/aargb.c */
    0x6a, 0x8e, 0x41, 0x0c, 0x93, 0x5b, 0x4d, 0x27, 0xa1, 0x3e, 0x58, 0xc0, 0x2f, 0x77, 0x19, 0xd4 };

static struct {
    int on, ready, taken, quit;
    volatile uint32_t *regs;
    int pci; void *pdev;
    uint64_t vram_cpu, vram_bus;
    gf_dev_t dev; gf_vcap_t vcap;
    gf_surface_t surf[4];
    gf_surface_info_t si[4];
    uint32_t off[4];                 /* VRAM offsets: 0..2 pictures, 3 status */
    uint32_t session, w, h;
    uint32_t saved_l1m, saved_l1da, saved_l1da2;
    unsigned char sei[160]; uint32_t sei_n;
    pthread_t th;
    unsigned long flips, takes, gives;
} cm;

static uint64_t cm_sei_us;          /* last config SEI sent */

static uint32_t cm_rd(unsigned o) { return cm.regs[o / 4]; }
static void cm_wr(unsigned o, uint32_t v) { cm.regs[o / 4] = v; }
static void cm_latch(void)
{
    int i;
    cm_wr(CM_DCM2, cm_rd(CM_DCM2) | 3u);
    for (i = 0; i < 50 && (cm_rd(CM_DCM2) & 1u); i++) usleep(1000);
}

static void cm_take(void)
{
    if (cm.taken) return;
    if (cm.vcap && gf_vcap_bind_to_layer(cm.vcap, -1) != 0) lg("CARMINE capture unbind refused");
    cm.saved_l1m = cm_rd(CM_L1M); cm.saved_l1da = cm_rd(CM_L1DA); cm.saved_l1da2 = cm_rd(CM_L1DA2);
    cm_wr(CM_L1M, CM_L1M_L1C | (cm.si[0].stride / 64u) << 16);
    cm.taken = 1; cm.takes++;
    lg("CARMINE L1 taken (L1M %08x L1DA %08x before, L1EM %08x)", (unsigned)cm.saved_l1m,
       (unsigned)cm.saved_l1da, (unsigned)cm_rd(CM_L1EM));
}

static void cm_give(const char *why)
{
    if (!cm.taken) return;
    cm_wr(CM_L1M, cm.saved_l1m); cm_wr(CM_L1DA, cm.saved_l1da); cm_wr(CM_L1DA2, cm.saved_l1da2);
    cm_latch();
    if (cm.vcap && gf_vcap_bind_to_layer(cm.vcap, 1) != 0) lg("CARMINE capture bind back refused");
    cm.taken = 0; cm.gives++;
    lg("CARMINE L1 given back (%s)", why);
}

static void *cm_thread(void *u)
{
    volatile uint32_t *stv = (volatile uint32_t *)cm.si[3].vaddr;
    uint32_t last_seq = 0, cam_gone_ms = 0, last_log = 0, t = 0;
    int have_pic = 0;
    (void)u;
    while (!cm.quit) {
        int cam = access(AAP_CAM_FLAG, F_OK) == 0;
        uint32_t magic = stv[0], session = stv[4], seq = stv[2], buf = stv[3];
        usleep(2000); t += 2;
        if (magic != 0x53524141u || session != cm.session) continue;
        if (t - last_log >= 5000u) {
            last_log = t;
            lg("CARMINE st seq=%u buf=%u nbufs=%u ysz=%u csz=%u pitch=%u fmt=%u pcierr=%u pciis=%08x rc=%d outid=%u calls=%u Y=%08x skip=%u cfgs=%u | flips=%lu taken=%d",
               (unsigned)seq, (unsigned)buf, (unsigned)stv[5], (unsigned)stv[6], (unsigned)stv[7], (unsigned)stv[8],
               (unsigned)stv[9], (unsigned)stv[10], (unsigned)stv[11], (int)stv[12], (unsigned)stv[13],
               (unsigned)stv[14], (unsigned)stv[15], (unsigned)stv[18], (unsigned)stv[19], cm.flips, cm.taken);
        }
        if (cam) { cam_gone_ms = 0; cm_give("camera"); continue; }
        if (!cam_gone_ms) cam_gone_ms = t ? t : 1;
        if (seq == last_seq || buf > 2) continue;
        if (!have_pic) { have_pic = 1; lg("CARMINE first picture from the DSP (seq %u)", (unsigned)seq); }
        last_seq = seq;
        if (!cm.taken) {
            if (t - cam_gone_ms < 1500u && cm.gives) continue;   /* after the camera: wait 1.5 s */
            cm_take();
        }
        cm_wr(CM_L1DA, cm.off[buf]); cm_wr(CM_L1DA2, cm.off[buf]);
        cm_latch();
        cm.flips++;
    }
    cm_give("session end");
    return 0;
}

/* once per process: PCI, registers, gf surfaces */
static int cm_init(void)
{
    struct pci_dev_info inf;
    gf_dev_info_t di; gf_display_info_t dpi; gf_display_t disp;
    unsigned bpp, i;
    memset(&inf, 0, sizeof inf);
    inf.VendorId = 0x10cf; inf.DeviceId = 0x202b;
    if (ThreadCtl(_NTO_TCTL_IO, 0) == -1) { lg("CARMINE ThreadCtl failed"); return -1; }
    if ((cm.pci = pci_attach(0)) == -1) { lg("CARMINE pci_attach failed"); return -1; }
    if (!(cm.pdev = pci_attach_device(NULL, PCI_SHARE | PCI_SEARCH_VENDEV, 0, &inf))) { lg("CARMINE not on PCI"); return -1; }
    cm.vram_cpu = PCI_MEM_ADDR(inf.CpuBaseAddress[2]);
    cm.vram_bus = PCI_MEM_ADDR(inf.PciBaseAddress[2]);
    if (inf.BaseAddressSize[3] < CM_DISP0 + 0x1000) { lg("CARMINE BAR3 too small"); return -1; }
    cm.regs = mmap_device_memory(NULL, 0x1000, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0,
                                 PCI_MEM_ADDR(inf.CpuBaseAddress[3]) + CM_DISP0);
    if (cm.regs == MAP_FAILED) { cm.regs = 0; lg("CARMINE register map failed"); return -1; }
    if (gf_dev_attach(&cm.dev, (const char *)0, &di) != 0) { lg("CARMINE gf_dev_attach failed"); return -1; }
    if (gf_display_attach(&disp, cm.dev, 0, &dpi) != 0) { lg("CARMINE gf_display_attach failed"); return -1; }
    if ((cm_rd(CM_HDP) & 0xfff) + 1 != dpi.xres) {
        lg("CARMINE HDP %u != display %u: not display 0's registers, off", (unsigned)(cm_rd(CM_HDP) & 0xfff) + 1, dpi.xres);
        return -1;
    }
    bpp = (dpi.format >> 8 & 0xff) == 2 ? 2 : 4;
    for (i = 0; i < 4; i++) {
        unsigned w = i < 3 ? CM_W * 2 / bpp : 64, h = i < 3 ? CM_H : 4;
        if (gf_surface_create(&cm.surf[i], cm.dev, w, h, dpi.format, NULL, 0) != 0) { lg("CARMINE surface %u failed", i); return -1; }
        gf_surface_get_info(cm.surf[i], &cm.si[i]);
        cm.off[i] = (uint32_t)(cm.si[i].paddr - cm.vram_cpu);
        if (cm.si[i].stride & 63) { lg("CARMINE stride %u not a multiple of 64", cm.si[i].stride); return -1; }
        lg("CARMINE surface %u stride %u VRAM 0x%08x bus 0x%08x", i, cm.si[i].stride, (unsigned)cm.off[i],
           (unsigned)(cm.vram_bus + cm.off[i]));
    }
    if (gf_vcap_attach(&cm.vcap, cm.dev, 0, 0) != 0) { cm.vcap = 0; lg("CARMINE gf_vcap_attach failed (capture stays bound)"); }
    return 0;
}

/* called with the stream size from every header */
static void cm_session(unsigned w, unsigned h)
{
    static int tried;
    char txt[16] = "";
    unsigned i, y;
    if (!tried) {
        FILE *fp = fopen(AAP_CARMINE_TXT, "r");
        tried = 1;
        if (fp) { if (fscanf(fp, "%15s", txt) != 1) txt[0] = 0; fclose(fp); }
        cm.on = !strcmp(txt, "on");
        if (!cm.on) return;
        lg("CARMINE step B on");
        if (cm_init()) { lg("CARMINE init failed: step A picture only"); cm.on = 0; return; }
        for (i = 0; i < 3; i++)                      /* black, UYVY */
            for (y = 0; y < CM_H; y++) {
                uint32_t *l = (uint32_t *)(cm.si[i].vaddr + y * cm.si[i].stride), x;
                for (x = 0; x < CM_W / 2; x++) l[x] = 0x10801080u;
            }
        memset(cm.si[3].vaddr, 0, 64);
        cm.ready = 1;
        if (pthread_create(&cm.th, 0, cm_thread, 0)) { lg("CARMINE thread failed"); cm.ready = 0; }
    }
    if (!cm.ready) return;
    if (w > 800) w = 800;
    cm.w = w & ~1u; cm.h = h > CM_H ? CM_H : h;
    cm.session = (uint32_t)now_us() | 1u;
    {   /* SEI NAL, AVC 4-byte length: 06 | 05 size | UUID | "AAB1" 12 x " %08x" | 80 */
        char txt2[4 + 12 * 9 + 1];
        uint32_t v[12], p = 4, plen, k;
        v[0] = cm.session; v[1] = cm.w; v[2] = cm.h; v[3] = 0; v[4] = 0; v[5] = 3;
        v[6] = (uint32_t)(cm.vram_bus + cm.off[3]);
        v[7] = (uint32_t)(cm.vram_bus + cm.off[0]); v[8] = (uint32_t)(cm.vram_bus + cm.off[1]);
        v[9] = (uint32_t)(cm.vram_bus + cm.off[2]); v[10] = 0; v[11] = cm.si[0].stride;
        { FILE *fp = fopen(AAP_CARMINE_TXT, "r");   /* "on [pitch] [fmt]": DSP overrides */
          if (fp) { unsigned a = 0, b = 0; char on[8]; if (fscanf(fp, "%7s %u %u", on, &a, &b) >= 2) { v[3] = a; v[4] = b; } fclose(fp); } }
        memcpy(txt2, "AAB1", 4);
        for (k = 0; k < 12; k++) { sprintf(txt2 + 4 + k * 9, " %08x", (unsigned)v[k]); }
        plen = 16 + 4 + 12 * 9;                       /* < 255: one size byte */
        cm.sei[p++] = 0x06; cm.sei[p++] = 0x05; cm.sei[p++] = (unsigned char)plen;
        memcpy(cm.sei + p, cm_uuid, 16); p += 16;
        memcpy(cm.sei + p, txt2, 4 + 12 * 9); p += 4 + 12 * 9;
        cm.sei[p++] = 0x80;
        cm.sei[0] = 0; cm.sei[1] = 0; cm.sei[2] = (unsigned char)((p - 4) >> 8); cm.sei[3] = (unsigned char)(p - 4);
        cm.sei_n = p;
    }
    lg("CARMINE session %08x: %ux%u, buffers bus 0x%08x 0x%08x 0x%08x status 0x%08x",
       (unsigned)cm.session, (unsigned)cm.w, (unsigned)cm.h, (unsigned)(cm.vram_bus + cm.off[0]),
       (unsigned)(cm.vram_bus + cm.off[1]), (unsigned)(cm.vram_bus + cm.off[2]), (unsigned)(cm.vram_bus + cm.off[3]));
}

static void cm_stop(void)
{
    int i;
    if (!cm.ready) return;
    cm.quit = 1;
    pthread_join(cm.th, 0);
    lg("CARMINE end: flips %lu, taken %lu, given back %lu", cm.flips, cm.takes, cm.gives);
    if (cm.vcap) gf_vcap_detach(cm.vcap);
    for (i = 0; i < 4; i++) if (cm.surf[i]) gf_surface_free(cm.surf[i]);
    if (cm.dev) gf_dev_detach(cm.dev);
    if (cm.regs) munmap_device_memory((void *)cm.regs, 0x1000);
    if (cm.pdev) pci_detach_device(cm.pdev);
    if (cm.pci != -1) pci_detach(cm.pci);
    cm.ready = 0;
}
