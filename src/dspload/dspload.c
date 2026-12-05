/* dspload: helper for the DM642 video DSP and the installer.
 *
 *   dspload patch <out>        read the car's own DSP image, check it is a known
 *                              version (C1A or C13), write a patched copy to <out>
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
/* tools/dsp/avpipe_ready.asm */
#define AVPIPE(o, w0, w1, w2, w3, w4, w5, w6) \
    { (o) + 0x00, w0, 0x01c6b428u }, { (o) + 0x04, w1, 0x01c0c868u }, { (o) + 0x08, w2, 0x020c0264u }, \
    { (o) + 0x0c, w3, 0x000c0362u }, { (o) + 0x10, w4, 0x00004000u }, { (o) + 0x14, w5, 0x0093ea58u }, \
    { (o) + 0x18, w6, 0x02042dd8u }
static const struct Word kC1A[] = {
    { 0x094518L, 0x02016829u, 0x02019029u },   /* width 720 -> 800 */
    { 0x1ddcfcL, 0x02801728u, 0x028019a8u },   /* SPS width in MBs 46 -> 51 */
    { 0x09ba68L, 0x000c0275u, 0x00000001u },   /* no frame dropping after a late frame */
    { 0x0968e8L, 0x0228a358u, 0x0204a358u },   /* "Video Decode Error=" printed at level 1, not 10 */
    AVPIPE(0x098ac8L, 0x0219de28u, 0x02ef2029u, 0x02e9122au, 0x01c66c29u, 0x073e14f5u, 0x02466e2bu, 0x0fbc1fd8u),
};
static const struct Word kC13[] = {
    { 0x0996f8L, 0x02016829u, 0x02019029u },
    { 0x1dc2c4L, 0x02801728u, 0x028019a8u },
    { 0x095db8L, 0x00140274u, 0x00000000u },   /* p-bit 0 here */
    { 0x09b67cL, 0x0228a358u, 0x0204a358u },
    AVPIPE(0x092ee8L, 0x0216de28u, 0x02ec2029u, 0x02e2c22au, 0x01c36c29u, 0x073e14f5u, 0x02436e2bu, 0x0fbc1fd8u),
};
#define N(a) ((int)(sizeof a / sizeof a[0]))
static const struct { const char *name; long size; const struct Word *w; int n; } kImage[] = {
    { "C1A", 2363004L, kC1A, N(kC1A) },
    { "C13", 2356132L, kC13, N(kC13) },
};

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

static int patch(const char *out)
{
    unsigned char *img; long n; int fd, i, k = -1; char tmp[256];
    fd = open(ORIG, O_RDONLY);
    if (fd < 0) { printf("PATCH open %s err=%d\n", ORIG, errno); return 1; }
    n = lseek(fd, 0, SEEK_END); lseek(fd, 0, SEEK_SET);
    for (i = 0; i < N(kImage); i++) if (n == kImage[i].size) k = i;
    if (k < 0) { printf("PATCH unknown DSP image size %ld\n", n); close(fd); return 1; }
    img = malloc(n);
    if (!img) { printf("PATCH malloc %ld failed\n", n); close(fd); return 1; }
    {
        long got = read_full(fd, img, n);
        if (got != n) { printf("PATCH read failed got=%ld want=%ld err=%d\n", got, n, errno); close(fd); free(img); return 1; }
    }
    close(fd);
    for (i = 0; i < kImage[k].n; i++) {               /* check every word first: all or nothing */
        const struct Word *p = &kImage[k].w[i];
        unsigned w = be32(img + p->off);
        if (w != p->old_w && w != p->new_w) { printf("PATCH unknown %s DSP image (0x%lx = 0x%08x)\n", kImage[k].name, p->off, w); free(img); return 1; }
    }
    for (i = 0; i < kImage[k].n; i++) put_be32(img + kImage[k].w[i].off, kImage[k].w[i].new_w);
    printf("PATCH image %s\n", kImage[k].name);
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
    if (!strcmp(mode, "patch") && argc > 2) return patch(argv[2]);
    if (!strcmp(mode, "linked") && argc > 2) return linked(argv[2]);
    if (!strcmp(mode, "on") && argc > 2) {
        struct stat a, b;
        if (!linked(argv[2])) { printf("DSP_ALREADY_LINKED\n"); return 0; }
        if (stat(argv[2], &a) || stat(ORIG, &b) || a.st_size != b.st_size) { printf("DSP_IMAGE_MISSING_OR_SIZE\n"); return 1; }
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
    printf("usage: dspload patch|on|off|linked|verify|sysreboot ...\n");
    return 1;
}
