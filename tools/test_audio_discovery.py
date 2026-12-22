"""Audio channels announced to the phone per audio mode and CIC type."""
from pathlib import Path
import subprocess
import tempfile

src = (Path(__file__).resolve().parents[1] / "src/libcicaa/aa_audio.h").read_text(encoding="utf-8")
body = src[src.index("static int g_usb_media;"):src.index('#include "aa_mic.h"')]
code = r"""
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define AAP_AAUDIO_ON "aaaudio.on"
#define AAP_SECOND "second"
#define O_RDONLY 0
typedef struct { int ch; } pb_t;
static int usb, got[16]; static const char *second;
static int access_(const char *p, int m) { (void)p; (void)m; return usb ? 0 : -1; }
static int open_(const char *p, int f) { (void)p; (void)f; return second ? 3 : -1; }
static int read_(int f, char *b, unsigned n) { unsigned l = strlen(second); (void)f; if (l > n) l = n; memcpy(b, second, l); return (int)l; }
static int close_(int f) { (void)f; return 0; }
#define access access_
#define open open_
#define read read_
#define close close_
static void pb_u(pb_t *p, int f, unsigned long v) { if (f == 1) p->ch = (int)v; }
static void pb_msg(pb_t *p, int f, const pb_t *s) { (void)p; if (f == 1) got[s->ch]++; }
""" + body + r"""
static int mask(int u, const char *s) {
    pb_t sd; int i, m = 0;
    usb = u; second = s; memset(got, 0, sizeof got); memset(&sd, 0, sizeof sd);
    audio_discovery(&sd);
    for (i = 0; i < 16; i++) { assert(got[i] <= 1); if (got[i]) m |= 1 << i; }
    return m;
}
int main(void) {
    const char *ece = "usr/HBproject/CicHighEceUsaSecond", *asn = "usr/HBproject/CicHighAsnSecond";
    assert(mask(1, ece) == 0xf0 && mask(1, asn) == 0xf0 && mask(1, 0) == 0xf0);   /* ch4..ch7 */
    assert(mask(0, ece) == 0xe0 && mask(0, 0) == 0xe0 && mask(0, "") == 0xe0);    /* no music */
    assert(mask(0, asn) == 0xc0);                                                 /* no music, no voice */
    puts("PASS AA Audio all channels, BT Audio without music, Asian BT Audio also without voice");
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "disc.exe"
    subprocess.run(["gcc", "-std=gnu99", "-x", "c", "-", "-o", exe], input=code.encode(), check=True)
    subprocess.run([exe], check=True)
