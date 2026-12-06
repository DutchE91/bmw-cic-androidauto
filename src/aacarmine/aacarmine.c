/* aacarmine: step B test tool, Carmine (Fujitsu MB86297) display 0 layer L1 from the host.
 *
 *   aacarmine dump [log]                         read-only: PCI BARs + display-0 registers
 *   aacarmine pattern <seconds> [opts...] [log]  UYVY colour bars on L1 for <seconds>, then restore
 *       opts: w=<800|1280>   picture width (default 800; height 480)
 *             unbind         unbind the video capture from L1 first, bind it back at the end
 *             matrix         also program the BT.601 limited YC->RGB matrix (restored at the end)
 *
 * Nothing here is car-proven by us yet. Register facts and where they come from
 * (TP = seen in the third-party CarPlay host library libcicplay.so, behaviour only;
 *  DG = devg-carmine.so of the CIC; DS = MB8629x datasheet family):
 *  - Carmine on PCI: vendor 0x10cf, device 0x202b (TP). Display 0 registers at register BAR
 *    (BAR3) + 0x100000, display 1 + 0x140000 (DG, TP maps 4 KB there, PROT_NOCACHE).
 *  - +0x008 HDP: (value & 0xfff) + 1 = active width; checked before any write (TP).
 *  - +0x030 L1M: written 0xc0280000 for a 1280 px UYVY surface = L1C bit 31 + bit 30
 *    + stride/64 in bits 16..23 (0x28 * 64 = 2560 bytes) (TP). Without L1C the layer reads
 *    8 bits/pixel: picture twice as wide, wrong colours (TP log text).
 *  - +0x034 L1DA and +0x038: both written with the buffer's VRAM offset at each flip (TP).
 *  - +0x104 DCM2: written 3 after a flip (bit 0 RUF, latched at vsync; TP waits for RUF to
 *    clear), bit 1 RUM (TP log "RUM").
 *  - +0x120 L1EM: CAOFS field must stay 0, else Cb/Cr swap and 1 px shift (TP log text);
 *    pair 0x120/0x124 per layer (DG).
 *  - +0x1e0..0x1f4 L1YCR0/1, L1YCG0/1, L1YCB0/1 (DG carmine_update_l1_matrix, TP compare).
 *  - Capture: TP unbinds it with gf_vcap_update (display 0, layer -1) and binds it back at
 *    the hand-back; here gf_vcap_bind_to_layer is used (signature known), "unbind" option.
 * Every register written is read first and written back on exit, on SIGINT/SIGTERM too.
 * The surface comes from libgf (gf_surface_create): VRAM the driver owns, freed at the end.
 * Exit codes: 0 ok, 2 usage, 3 no Carmine on PCI, 4 mmap failed, 5 gf failed,
 *             6 HDP check failed or surface unusable (nothing written). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <signal.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <hw/pci.h>

/* ---- libgf (car's libgf.so.1; declarations as in aapsplash) ---- */
typedef unsigned gf_sid_t;
typedef struct _gf_dev *gf_dev_t;
typedef struct _gf_display *gf_display_t;
typedef struct _gf_surface *gf_surface_t;
typedef struct _gf_vcap *gf_vcap_t;
#pragma pack(1)
typedef struct { unsigned ndisplays, flags; const char *description; unsigned vendor_id, device_id;
                 int index; long reserved[3]; } gf_dev_info_t;
typedef struct { unsigned nlayers, main_layer_index; unsigned short xres, yres; unsigned format;
                 int refresh; long reserved[6]; } gf_display_info_t;
typedef struct { gf_sid_t sid; int w, h; unsigned format, stride; unsigned char *vaddr;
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

#define CARMINE_VENDOR 0x10cf          /* Fujitsu */
#define CARMINE_DEVICE 0x202b          /* MB86297 */
#define DISP0          0x100000        /* display 0 inside the register BAR (DG) */
#define REG_WIN        0x1000          /* display 0 window mapped */
#define HDP_OFF        0x008           /* TP */
#define L1M_OFF        0x030           /* TP */
#define L1DA_OFF       0x034           /* TP */
#define L1DA2_OFF      0x038           /* TP: written with L1DA */
#define DCM1_OFF       0x100           /* DS */
#define DCM2_OFF       0x104           /* TP */
#define DCM2_RUF       0x1             /* TP */
#define DCM2_RUM       0x2             /* TP */
#define L1EM_OFF       0x120           /* DG, TP */
#define L1WXY_OFF      0x124           /* DG */
#define L1YC_OFF       0x1e0           /* DG, TP: YCR0 YCR1 YCG0 YCG1 YCB0 YCB1 */
#define L1M_L1C        0xc0000000u     /* TP: value written for UYVY = bits 31,30 + stride */
#define VSIZE          0x8000000       /* VRAM size from carmine-*.conf */

static const uint32_t bt601_limited[6] = {
    0x0000012b, 0x01f00198, 0x079c012b, 0x01f0072f, 0x0204012b, 0x01f00000 };

static FILE *g_log;
static void lg(const char *f, ...)
{
    va_list a;
    va_start(a, f); vfprintf(stdout, f, a); va_end(a); fputc('\n', stdout);
    if (g_log) { va_start(a, f); vfprintf(g_log, f, a); va_end(a); fputc('\n', g_log); fflush(g_log); }
}

static volatile uint32_t *g_regs;      /* register BAR */
static uint64_t g_vram_pci;            /* VRAM BAR (CPU view) */
static int g_pci = -1;
static void *g_pdev;

static uint32_t rd(unsigned off) { return g_regs[off / 4]; }
static void wr(unsigned off, uint32_t v) { g_regs[off / 4] = v; }

/* restore list: every write goes through here */
#define MAXSAVE 16
static struct { unsigned off; uint32_t old; } g_save[MAXSAVE];
static int g_nsave;
static void wr_saved(unsigned off, uint32_t v)
{
    int i;
    for (i = 0; i < g_nsave && g_save[i].off != off; i++) ;
    if (i == g_nsave && g_nsave < MAXSAVE) { g_save[g_nsave].off = off; g_save[g_nsave].old = rd(off); g_nsave++; }
    wr(off, v);
}
/* latch the layer registers at the next vsync and wait for it (RUF clears) */
static void latch(void)
{
    int i;
    wr(DCM2_OFF, rd(DCM2_OFF) | DCM2_RUM | DCM2_RUF);
    for (i = 0; i < 100 && (rd(DCM2_OFF) & DCM2_RUF); i++) {
        struct timespec t = { 0, 1000000 };
        nanosleep(&t, NULL);
    }
    if (rd(DCM2_OFF) & DCM2_RUF) lg("DCM2 RUF still set after 100 ms (DCM2 %08x): no vsync seen", rd(DCM2_OFF));
}
static void restore(void)
{
    int i;
    for (i = g_nsave - 1; i >= 0; i--) wr(g_save[i].off, g_save[i].old);
    if (g_nsave) latch();
    g_nsave = 0;
}

static volatile sig_atomic_t g_stop;
static void on_sig(int s) { (void)s; g_stop = 1; }

static int open_carmine(void)
{
    struct pci_dev_info inf;
    uint64_t regs;
    memset(&inf, 0, sizeof inf);
    inf.VendorId = CARMINE_VENDOR;
    inf.DeviceId = CARMINE_DEVICE;
    if (ThreadCtl(_NTO_TCTL_IO, 0) == -1) { lg("ThreadCtl IO failed"); return 4; }
    g_pci = pci_attach(0);
    if (g_pci == -1) { lg("pci_attach failed"); return 3; }
    g_pdev = pci_attach_device(NULL, PCI_SHARE | PCI_SEARCH_VENDEV, 0, &inf);
    if (!g_pdev) { lg("no Carmine %04x:%04x on PCI", CARMINE_VENDOR, CARMINE_DEVICE); return 3; }
    for (int i = 0; i < 4; i++)
        lg("BAR%d cpu 0x%08llx pci 0x%08llx size 0x%08llx", i,
           (unsigned long long)PCI_MEM_ADDR(inf.CpuBaseAddress[i]),
           (unsigned long long)PCI_MEM_ADDR(inf.PciBaseAddress[i]),
           (unsigned long long)inf.BaseAddressSize[i]);
    g_vram_pci = PCI_MEM_ADDR(inf.CpuBaseAddress[2]);
    regs = PCI_MEM_ADDR(inf.CpuBaseAddress[3]);
    if (inf.BaseAddressSize[3] < DISP0 + REG_WIN) { lg("BAR3 size 0x%llx too small", (unsigned long long)inf.BaseAddressSize[3]); return 4; }
    regs += DISP0;
    g_regs = mmap_device_memory(NULL, REG_WIN, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, regs);
    if (g_regs == MAP_FAILED) { g_regs = NULL; lg("mmap of register BAR 0x%llx failed", (unsigned long long)regs); return 4; }
    return 0;
}

static void close_carmine(void)
{
    if (g_regs) munmap_device_memory((void *)g_regs, REG_WIN);
    if (g_pdev) pci_detach_device(g_pdev);
    if (g_pci != -1) pci_detach(g_pci);
}

static void dump(void)
{
    unsigned o;
    lg("display 0 registers (BAR3 + 0x%x), HDP %u:", DISP0, (rd(HDP_OFF) & 0xfff) + 1);
    for (o = 0; o < 0x200; o += 16)
        lg("  %03x: %08x %08x %08x %08x", o, rd(o), rd(o + 4), rd(o + 8), rd(o + 12));
    lg("DCM1 %08x DCM2 %08x L1M %08x L1DA %08x +38 %08x L1EM %08x (CAOFS %x) L1WXY %08x",
       rd(DCM1_OFF), rd(DCM2_OFF), rd(L1M_OFF), rd(L1DA_OFF), rd(L1DA2_OFF), rd(L1EM_OFF),
       rd(L1EM_OFF) & 0x1fff, rd(L1WXY_OFF));
    lg("L1YC %08x %08x %08x %08x %08x %08x", rd(L1YC_OFF), rd(L1YC_OFF + 4), rd(L1YC_OFF + 8),
       rd(L1YC_OFF + 12), rd(L1YC_OFF + 16), rd(L1YC_OFF + 20));
}

/* UYVY colour bars, 75 % (BT.601 limited), white frame so the edges are visible */
static void fill_bars(unsigned char *p, unsigned stride, unsigned w, unsigned h)
{
    static const unsigned char yuv[8][3] = {
        {180,128,128}, {162,44,142}, {131,156,44}, {112,72,58},
        {84,184,198}, {65,100,212}, {35,212,114}, {16,128,128} };
    unsigned x, y;
    for (y = 0; y < h; y++) {
        unsigned char *l = p + y * stride;
        for (x = 0; x < w; x += 2) {
            const unsigned char *c = yuv[x * 8 / w];
            unsigned char Y = c[0];
            if (y < 4 || y >= h - 4 || x < 4 || x >= w - 4) Y = 235;
            l[x * 2 + 0] = Y == 235 ? 128 : c[1];
            l[x * 2 + 1] = Y;
            l[x * 2 + 2] = Y == 235 ? 128 : c[2];
            l[x * 2 + 3] = Y;
        }
    }
}

static int pattern(int secs, unsigned w, int unbind, int matrix)
{
    gf_dev_t dev = NULL;
    gf_display_t disp = NULL;
    gf_surface_t surf = NULL;
    gf_vcap_t vcap = NULL;
    gf_dev_info_t di;
    gf_display_info_t dpi;
    gf_surface_info_t si;
    unsigned h = 480, bpp, sw, hdp;
    uint32_t vram_off;
    int rc = 0, i;

    if (gf_dev_attach(&dev, (const char *)0, &di) != 0) { lg("gf_dev_attach failed"); return 5; }
    if (gf_display_attach(&disp, dev, 0, &dpi) != 0) { lg("gf_display_attach failed"); rc = 5; goto out; }
    lg("display 0: %ux%u format 0x%08x layers %u main %u", dpi.xres, dpi.yres, dpi.format, dpi.nlayers, dpi.main_layer_index);
    /* The surface only reserves VRAM: allocate it in the display's own format and size it so
     * one line holds w UYVY pixels (2 bytes each). */
    bpp = (dpi.format >> 8 & 0xff) ? (dpi.format >> 8 & 0xff) : 4;
    if (bpp != 2 && bpp != 4) bpp = 4;
    sw = w * 2 / bpp;
    if (gf_surface_create(&surf, dev, sw, h, dpi.format, NULL, 0) != 0) { lg("gf_surface_create %ux%u failed", sw, h); rc = 5; goto out; }
    gf_surface_get_info(surf, &si);
    lg("surface sid %u %dx%d stride %u vaddr %p paddr 0x%llx", si.sid, si.w, si.h, si.stride, si.vaddr, si.paddr);
    if (si.stride < w * 2 || (si.stride & 63) || si.stride / 64 > 0xff) {
        lg("stride %u unusable for L1 (need >= %u, multiple of 64)", si.stride, w * 2); rc = 6; goto out;
    }
    fill_bars(si.vaddr, si.stride, w, h);
    vram_off = (uint32_t)(si.paddr - g_vram_pci);
    lg("VRAM offset 0x%08x", vram_off);

    hdp = (rd(HDP_OFF) & 0xfff) + 1;
    if (hdp != dpi.xres || vram_off >= VSIZE) {
        lg("HDP %u at display 0 + 0x08, display %u, VRAM offset 0x%x: not display 0's registers, nothing written",
           hdp, dpi.xres, vram_off);
        rc = 6; goto out;
    }
    if (unbind) {
        if (gf_vcap_attach(&vcap, dev, 0, 0) != 0) { lg("gf_vcap_attach failed (continuing bound)"); vcap = NULL; }
        else if (gf_vcap_bind_to_layer(vcap, -1) != 0) lg("gf_vcap_bind_to_layer(-1) failed");
        else lg("capture unbound from L1");
    }
    if (matrix)
        for (i = 0; i < 6; i++) wr_saved(L1YC_OFF + 4 * i, bt601_limited[i]);
    wr_saved(L1DA_OFF, vram_off);
    wr_saved(L1DA2_OFF, vram_off);
    wr_saved(L1M_OFF, L1M_L1C | (si.stride / 64) << 16);
    latch();
    lg("L1 -> test pattern for %d s: L1M %08x L1DA %08x +38 %08x L1EM %08x DCM2 %08x", secs,
       rd(L1M_OFF), rd(L1DA_OFF), rd(L1DA2_OFF), rd(L1EM_OFF), rd(DCM2_OFF));
    for (i = 0; i < secs * 10 && !g_stop; i++) {
        struct timespec t = { 0, 100000000 };
        if (i % 10 == 0 && (rd(L1DA_OFF) != vram_off || (rd(L1M_OFF) & L1M_L1C) != L1M_L1C))
            lg("t=%ds L1 not ours any more: L1M %08x L1DA %08x", i / 10, rd(L1M_OFF), rd(L1DA_OFF));
        nanosleep(&t, NULL);
    }
    restore();
    lg("registers restored: L1M %08x L1DA %08x", rd(L1M_OFF), rd(L1DA_OFF));
out:
    restore();
    if (vcap) { if (gf_vcap_bind_to_layer(vcap, 1) != 0) lg("gf_vcap_bind_to_layer(1) failed"); gf_vcap_detach(vcap); }
    if (surf) gf_surface_free(surf);
    if (dev) gf_dev_detach(dev);
    return rc;
}

int main(int argc, char **argv)
{
    int rc, secs = 0, unbind = 0, matrix = 0, i;
    unsigned w = 800;
    const char *logp = NULL;

    if (argc < 2) goto usage;
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    if (!strcmp(argv[1], "dump")) {
        if (argc > 2) logp = argv[2];
    } else if (!strcmp(argv[1], "pattern") && argc > 2) {
        secs = atoi(argv[2]);
        if (secs < 1 || secs > 120) goto usage;
        for (i = 3; i < argc; i++) {
            if (!strncmp(argv[i], "w=", 2)) w = strtoul(argv[i] + 2, NULL, 0);
            else if (!strcmp(argv[i], "unbind")) unbind = 1;
            else if (!strcmp(argv[i], "matrix")) matrix = 1;
            else logp = argv[i];
        }
        if (w != 800 && w != 1280) goto usage;
    } else goto usage;
    if (logp) g_log = fopen(logp, "a");

    rc = open_carmine();
    if (!rc) {
        dump();
        if (secs) rc = pattern(secs, w, unbind, matrix);
    }
    close_carmine();
    lg("exit %d", rc);
    if (g_log) fclose(g_log);
    return rc;
usage:
    fprintf(stderr, "usage: aacarmine dump [log]\n"
                    "       aacarmine pattern <1..120 s> [w=800|1280] [unbind] [matrix] [log]\n");
    return 2;
}
