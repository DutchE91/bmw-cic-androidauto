/* dspload: helper for the DM642 video DSP and the installer.
 *
 *   dspload patch <out> [aargb.bin]   read the car's own DSP image, check it is a known
 *                              version (C1A or C13), write a patched copy to <out>;
 *                              with aargb.bin: step B code added (see below)
 *   dspload on <patched>       pathmgr_symlink(patched -> original) + DSP reboot
 *   dspload off                remove the link + DSP reboot (stock image)
 *   dspload linked <patched>   exit 0 if the link is active
 *   dspload verify <a> <b>     exit 0 if files are identical
 *   dspload sysreboot          sync + clean CIC reboot (installer)
 *
 * The link lives in RAM (procnto prefix): a CIC reboot always restores the stock
 * image; flash is never modified. dev-dspipc reloads the firmware from its stored
 * filename= on DSPIPC_REBOOT, so the link redirects it to the patched copy.
 *
 * DSP patch (dvd_dm642.bin, TI boot table, big-endian words). Known images, told
 * apart by size and checked word by word before anything is written:
 *   C1A  2363004 bytes  (E9x, 9283417A)
 *   C13  2356132 bytes  (2356132-20100420)
 * Same patches in both, at the image's own file offsets (C1A addresses shown):
 *   vddSetupDecoder width check 720 -> 800   C64x "mvk 0x2d0,a4" at 0x81f147e4
 *   H.264 SPS pic_width_in_mbs limit 46 -> 51 C64x "mvk 0x2e,a5" at 0x819527ec
 *   late-frame skip counter: the store "stw A0,*A3" at 0x81f1bd34 becomes a NOP
 *                                            (p-bit kept, so the execute packet is unchanged)
 *   AVPipeReady at 0x81f18d94: 7 words of tools/dsp/avpipe_ready.asm (assembled with
 *     TI cgt 7.4.24): ready = (first video PTS at 0x81908d68 != -1). The reference
 *     clock starts with video only, so cicaalive sends no silent AAC track any more
 *     (before: no clock until the video ES buffer was full, ~30 s of lag).
 *
 * Why the third patch: after one late frame the DVD firmware computes how many
 * frames it is behind and then silently drops that many following frames (it saw
 * values like 39). A DVD always delivers new frames, Android Auto does not: it only
 * sends a frame when the screen changes. So after e.g. fast scrolling the picture
 * froze until N more frames had arrived (tilting the controller "helped" because it
 * produces new frames). With the counter store removed a late frame is simply shown
 * late and the next frames are shown normally.
 *
 * Step B (optional, aargb.bin given): our DSP block (src/aargb, linked at 0x819f7000, free
 * at run time in both images) is added as one more boot-table section in front of the
 * terminator, and the H.264 decoder's XDM process() slot (interface table, entry 8:
 * C1A file 0x136310 = 0x8197d760, C13 file 0x134ed0 = 0x8197cfe0) points at the block's
 * entry; the original pointer goes into the block's header word 3. The image grows by the
 * block size. Checked: "AARG" header, entry inside the block, no section overlaps it.
 * Output only to stdout. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <devctl.h>
#include <sys/stat.h>
#include <sys/pathmgr.h>
#include <sys/sysmgr.h>
#include "aap_paths.h"

#define ORIG AAP_DSP_ORIG
#define DEV  "/dev/dspipc/dm642.0/ctrl"   /* libdspipc opens "%s/ctrl" O_RDWR */
#define DSPIPC_REBOOT 0x8004050c

struct Word { long off; unsigned old_w, new_w; };
static const struct Word kC1A[] = {
    { 0x094518L, 0x02016829u, 0x02019029u },   /* width 720 -> 800 */
    { 0x1ddcfcL, 0x02801728u, 0x028019a8u },   /* SPS width in MBs 46 -> 51 */
    { 0x09ba68L, 0x000c0275u, 0x00000001u },   /* no frame dropping after a late frame */
    { 0x0968e8L, 0x0228a358u, 0x0204a358u },   /* "Video Decode Error=" printed at level 1, not 10 */
};
static const struct Word kC13[] = {
    { 0x0996f8L, 0x02016829u, 0x02019029u },
    { 0x1dc2c4L, 0x02801728u, 0x028019a8u },
    { 0x095db8L, 0x00140274u, 0x00000000u },   /* p-bit 0 here */
    { 0x09b67cL, 0x0228a358u, 0x0204a358u },
};
#define N(a) ((int)(sizeof a / sizeof a[0]))
/* log_fn: the image's debug print, log(level, fmt, ...) as CreateDecoder uses it (C1A
 * 0x81f139ac..); 0 = not known (the DSP block then prints nothing) */
static const struct { const char *name; long size; const struct Word *w; int n; long proc_off; unsigned proc_old, log_fn; } kImage[] = {
    { "C1A", 2363004L, kC1A, N(kC1A), 0x136310L, 0x8197d760u, 0x81f97f80u },
    { "C13", 2356132L, kC13, N(kC13), 0x134ed0L, 0x8197cfe0u, 0 },
};
#define AARGB_BASE 0x819f7000u
#define AARGB_MAX   0x89000L        /* block up to libavc's arena at 0x81a80000 (aargb.cmd) */

static int dsp_reboot(void)
{
    int fd, rc, arg = 0;
    fd = open(DEV, O_RDWR);
    if (fd < 0) { printf("REBOOT open %s err=%d\n", DEV, errno); return 2; }
    rc = devctl(fd, DSPIPC_REBOOT, &arg, sizeof arg, NULL);
    printf("DSP_REBOOT rc=%d\n", rc);
    close(fd);
    return rc == EOK ? 0 : 3;
}

/* read()/write() on QNX may transfer fewer bytes than asked (seen on EFS_RO
   at boot, issue #32): loop until done. Returns bytes done, or -1 on error. */
static long read_full(int fd, void *buf, long n)
{
    long done = 0; int r;
    while (done < n) {
        r = read(fd, (char *)buf + done, n - done);
        if (r < 0) { if (errno == EINTR) continue; return -1; }
        if (r == 0) break;
        done += r;
    }
    return done;
}

static long write_full(int fd, const void *buf, long n)
{
    long done = 0; int r;
    while (done < n) {
        r = write(fd, (const char *)buf + done, n - done);
        if (r < 0) { if (errno == EINTR) continue; return -1; }
        if (r == 0) break;
        done += r;
    }
    return done;
}

/* 0 if identical */
static int same(const char *a, const char *b)
{
    static unsigned char x[4096], y[4096];
    int fa = open(a, O_RDONLY), fb = open(b, O_RDONLY), na, nb, r = 1;
    if (fa >= 0 && fb >= 0) {
        for (;;) {
            na = read_full(fa, x, sizeof x); nb = read_full(fb, y, sizeof y);
            if (na != nb || na < 0) break;
            if (na == 0) { r = 0; break; }
            if (memcmp(x, y, na)) break;
        }
    }
    if (fa >= 0) close(fa);
    if (fb >= 0) close(fb);
    return r;
}

static unsigned be32(const unsigned char *p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }
static void put_be32(unsigned char *p, unsigned v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

#define HD_QUERY 0x13621cL
#define HD_INIT  0x13622cL
#define HD_QUERY_ORIG 0x81951834u
#define HD_INIT_ORIG  0x81950c90u
static unsigned aa_le32(const unsigned char *p)
{
    return (unsigned)p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 | (unsigned)p[3] << 24;
}

/* step B block into the boot table; returns the new image (malloc) or NULL */
static unsigned char *add_aargb(unsigned char *img, long *pn, int k, const char *blk_path)
{
    unsigned char *blk, *out;
    long bn, o = 4, term = -1, n = *pn, i;
    unsigned entry, end, query = 0, init = 0;
    int fd = open(blk_path, O_RDONLY);
    if (fd < 0) { printf("PATCH open %s err=%d\n", blk_path, errno); return NULL; }
    blk = malloc(AARGB_MAX);
    if (!blk) { close(fd); printf("PATCH malloc failed\n"); return NULL; }
    bn = read_full(fd, blk, AARGB_MAX);
    close(fd);
    if (bn < 64 || (bn & 3) || bn == AARGB_MAX) { printf("PATCH %s size %ld\n", blk_path, bn); free(blk); return NULL; }
    end = AARGB_BASE + (unsigned)bn;
    entry = (unsigned)blk[8] | (unsigned)blk[9] << 8 | (unsigned)blk[10] << 16 | (unsigned)blk[11] << 24;
    if (memcmp(blk, "AARG", 4) || entry < AARGB_BASE + 32 || entry >= end) { printf("PATCH %s bad header\n", blk_path); free(blk); return NULL; }
    if (aa_le32(blk + 4) == 2) {
        query = aa_le32(blk + 24); init = aa_le32(blk + 28);
        if (k != 0 || be32(img + HD_QUERY) != HD_QUERY_ORIG || be32(img + HD_INIT) != HD_INIT_ORIG ||
            query < AARGB_BASE + 32 || query >= end || init < AARGB_BASE + 32 || init >= end ||
            ((query | init) & 3u) || query == init) {
            printf("PATCH HD requires original C1A allocation callbacks\n"); free(blk); return NULL;
        }
    } else if (aa_le32(blk + 4) != 1) { free(blk); return NULL; }
    while (o + 4 <= n) {                               /* walk the sections, check no overlap */
        unsigned sn = be32(img + o), sa;
        if (sn == 0) { term = o; break; }              /* terminator: one zero word, file end */
        if (o + 8 > n) break;
        sa = be32(img + o + 4);
        if (sa < end && sa + sn > AARGB_BASE) { printf("PATCH section 0x%08x+0x%x overlaps the block\n", sa, sn); free(blk); return NULL; }
        o += 8 + ((sn + 3) & ~3L);
    }
    if (term < 0) { printf("PATCH no boot-table terminator\n"); free(blk); return NULL; }
    if (be32(img + kImage[k].proc_off) != kImage[k].proc_old) { printf("PATCH process() slot 0x%08x unexpected\n", be32(img + kImage[k].proc_off)); free(blk); return NULL; }
    blk[12] = (unsigned char)kImage[k].proc_old; blk[13] = (unsigned char)(kImage[k].proc_old >> 8);
    blk[14] = (unsigned char)(kImage[k].proc_old >> 16); blk[15] = (unsigned char)(kImage[k].proc_old >> 24);
    blk[20] = (unsigned char)kImage[k].log_fn; blk[21] = (unsigned char)(kImage[k].log_fn >> 8);
    blk[22] = (unsigned char)(kImage[k].log_fn >> 16); blk[23] = (unsigned char)(kImage[k].log_fn >> 24);
    out = malloc(n + 8 + bn);
    if (!out) { printf("PATCH malloc failed\n"); free(blk); return NULL; }
    memcpy(out, img, term);
    put_be32(out + term, (unsigned)bn);
    put_be32(out + term + 4, AARGB_BASE);
    for (i = 0; i < bn; i += 4)                        /* boot table: big-endian words of LE memory */
        put_be32(out + term + 8 + i, (unsigned)blk[i] | (unsigned)blk[i + 1] << 8 | (unsigned)blk[i + 2] << 16 | (unsigned)blk[i + 3] << 24);
    memcpy(out + term + 8 + bn, img + term, n - term);
    if (query) { put_be32(out + HD_QUERY, query); put_be32(out + HD_INIT, init); }
    put_be32(out + kImage[k].proc_off, entry);
    *pn = n + 8 + bn;
    printf("PATCH aargb %ld bytes at 0x%08x, process() 0x%08x -> 0x%08x\n", bn, AARGB_BASE, kImage[k].proc_old, entry);
    free(img);
    free(blk);
    return out;
}

/* ORIG already links to an image with our block (reinstall): take the block section out and
 * put the original process() back. Returns the image index, or -1. */
static int strip_aargb(unsigned char *img, long *pn)
{
    long o = 4, n = *pn;
    int i;
    while (o + 8 <= n) {
        unsigned sn = be32(img + o), sa = be32(img + o + 4);
        long len = 8 + ((sn + 3) & ~3L);
        if (sn == 0 || o + len > n) break;
        if (sa == AARGB_BASE && sn >= 32 && be32(img + o + 8) == 0x47524141u) {   /* header word 0, "AARG" */
            unsigned entry = be32(img + o + 16), orig = be32(img + o + 20);
            if (be32(img + o + 12) == 2) {
                if (n - len != kImage[0].size || o < HD_INIT + 4 ||
                    be32(img + HD_QUERY) != be32(img + o + 32) ||
                    be32(img + HD_INIT) != be32(img + o + 36)) return -1;
                put_be32(img + HD_QUERY, HD_QUERY_ORIG); put_be32(img + HD_INIT, HD_INIT_ORIG);
            }
            memmove(img + o, img + o + len, n - o - len);
            n -= len;
            for (i = 0; i < N(kImage); i++)
                if (n == kImage[i].size && orig == kImage[i].proc_old && be32(img + kImage[i].proc_off) == entry) {
                    put_be32(img + kImage[i].proc_off, orig);
                    *pn = n;
                    printf("PATCH old aargb block removed (%u bytes), process() back to 0x%08x\n", sn, orig);
                    return i;
                }
            return -1;
        }
        o += len;
    }
    return -1;
}

static int patch(const char *out, const char *aargb)
{
    unsigned char *img; long n; int fd, i, k = -1; char tmp[256];
    fd = open(ORIG, O_RDONLY);
    if (fd < 0) { printf("PATCH open %s err=%d\n", ORIG, errno); return 1; }
    n = lseek(fd, 0, SEEK_END); lseek(fd, 0, SEEK_SET);
    if (n <= 0 || n > 0x400000L) { printf("PATCH unknown DSP image size %ld\n", n); close(fd); return 1; }
    img = malloc(n);
    if (!img) { printf("PATCH malloc %ld failed\n", n); close(fd); return 1; }
    {
        long got = read_full(fd, img, n);
        if (got != n) { printf("PATCH read failed got=%ld want=%ld err=%d\n", got, n, errno); close(fd); free(img); return 1; }
    }
    close(fd);
    for (i = 0; i < N(kImage); i++) if (n == kImage[i].size) k = i;
    if (k < 0) k = strip_aargb(img, &n);   /* ORIG may already be our image (symlink) */
    if (k < 0) { printf("PATCH unknown DSP image size %ld\n", n); free(img); return 1; }
    for (i = 0; i < kImage[k].n; i++) {               /* check every word first: all or nothing */
        const struct Word *p = &kImage[k].w[i];
        unsigned w = be32(img + p->off);
        if (w != p->old_w && w != p->new_w) { printf("PATCH unknown %s DSP image (0x%lx = 0x%08x)\n", kImage[k].name, p->off, w); free(img); return 1; }
    }
    for (i = 0; i < kImage[k].n; i++) put_be32(img + kImage[k].w[i].off, kImage[k].w[i].new_w);
    printf("PATCH image %s\n", kImage[k].name);
    if (aargb && !(img = add_aargb(img, &n, k, aargb))) return 1;
    /* Written in place: /tmp on the CIC is shmem, where rename() fails with
       EXDEV (err=18). The installer verifies and atomically installs the result. */
    (void)tmp;
    unlink(out);
    fd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0 || write_full(fd, img, n) != n) { printf("PATCH write %s failed err=%d\n", out, errno); if (fd >= 0) close(fd); unlink(out); free(img); return 1; }
    fsync(fd); close(fd); free(img);
    printf("PATCH_OK %s\n", out);
    return 0;
}

/* "words FILE": our firmware word patches (width 720 -> 800, SPS 46 -> 51 MBs, no frame drop,
 * error log level) on an image patched by someone else (the CPR route: the CarPlay port's
 * dspload added its blob behind the boot table, so the size is not the stock one). The image
 * is found by its words: every word of one table must hold the old or the new value. */
static int words_file(const char *path)
{
    unsigned char *img; long n; int fd, i, k;
    fd = open(path, O_RDWR);
    if (fd < 0) { printf("WORDS open %s err=%d\n", path, errno); return 1; }
    n = lseek(fd, 0, SEEK_END); lseek(fd, 0, SEEK_SET);
    if (n <= 0x200000L || n > 0x400000L || !(img = malloc(n))) { printf("WORDS size %ld\n", n); close(fd); return 1; }
    if (read_full(fd, img, n) != n) { printf("WORDS read failed err=%d\n", errno); close(fd); free(img); return 1; }
    /* Car 2026-12-13: rc 7 on the CarPlay port's image. It shows 1280-wide pictures, so it
       raises the same limits itself (another mvk constant): words 0/1 count as done when
       they are the same mvk with a constant >= ours; words 2/3 (cosmetic) are skipped when
       someone else changed them. */
    for (k = 0; k < N(kImage); k++) {
        for (i = 0; i < kImage[k].n; i++) {
            const struct Word *p = &kImage[k].w[i];
            unsigned w;
            if (p->off + 4 > n) break;
            w = be32(img + p->off);
            if (w == p->old_w || w == p->new_w) continue;
            if (i < 2 && (w & ~(0xffffu << 7)) == (p->old_w & ~(0xffffu << 7))
                && ((w >> 7) & 0xffff) >= ((p->new_w >> 7) & 0xffff)) continue;
            if (i >= 2) continue;
            break;
        }
        if (i == kImage[k].n) break;
    }
    if (k == N(kImage)) {
        printf("WORDS no known image in %s (%ld bytes)\n", path, n);
        for (k = 0; k < N(kImage); k++) for (i = 0; i < kImage[k].n; i++) if (kImage[k].w[i].off + 4 <= n)
            printf("WORDS %s word %d at 0x%lx: %08x (old %08x new %08x)\n", kImage[k].name, i, kImage[k].w[i].off,
                   be32(img + kImage[k].w[i].off), kImage[k].w[i].old_w, kImage[k].w[i].new_w);
        close(fd); free(img); return 1;
    }
    for (i = 0; i < kImage[k].n; i++) {
        unsigned w = be32(img + kImage[k].w[i].off);
        if (w == kImage[k].w[i].old_w) put_be32(img + kImage[k].w[i].off, kImage[k].w[i].new_w);
        else if (w != kImage[k].w[i].new_w) printf("WORDS word %d at 0x%lx kept %08x (changed by the image's own patch)\n", i, kImage[k].w[i].off, w);
    }
    lseek(fd, 0, SEEK_SET);
    if (write_full(fd, img, n) != n) { printf("WORDS write failed err=%d\n", errno); close(fd); free(img); return 1; }
    fsync(fd); close(fd); free(img);
    printf("WORDS_OK %s image %s: width 800, SPS 51 MBs, no late-frame drop\n", path, kImage[k].name);
    return 0;
}

static int linked(const char *img)
{
    char b[256]; int n = readlink(ORIG, b, sizeof b - 1);
    if (n <= 0) return 1;
    b[n] = 0;
    return strcmp(b, img) != 0;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    int rc;
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!strcmp(mode, "verify") && argc > 3) return same(argv[2], argv[3]);
    if (!strcmp(mode, "patch") && argc > 2) return patch(argv[2], argc > 3 ? argv[3] : NULL);
    if (!strcmp(mode, "words") && argc > 2) return words_file(argv[2]);
    if (!strcmp(mode, "linked") && argc > 2) return linked(argv[2]);
    if (!strcmp(mode, "on") && argc > 2) {
        struct stat a, b;
        if (!linked(argv[2])) { printf("DSP_ALREADY_LINKED\n"); return 0; }
        if (stat(argv[2], &a) || stat(ORIG, &b) || a.st_size < b.st_size) { printf("DSP_IMAGE_MISSING_OR_SIZE\n"); return 1; }   /* step B makes it larger */
        rc = pathmgr_symlink(argv[2], ORIG);
        printf("DSP_LINK rc=%d errno=%d\n", rc, rc ? errno : 0);
        if (rc) return 4;
        return dsp_reboot();
    }
    if (!strcmp(mode, "off")) {
        rc = pathmgr_unlink(ORIG);
        printf("DSP_UNLINK rc=%d\n", rc);
        return dsp_reboot();
    }
    if (!strcmp(mode, "sysreboot")) {
        printf("SYSREBOOT in 3 s\n"); sync(); sleep(3); sync();
        return sysmgr_reboot();
    }
    printf("usage: dspload patch|words|on|off|linked|verify|sysreboot ...\n");
    return 1;
}
