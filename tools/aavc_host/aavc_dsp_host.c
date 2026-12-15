/* aavc_dsp_host: src/aavc/aavc_dsp.c (the DSP glue around libavc) run on the PC.
 * Feeds an Annex B file the way the DSP gets AA: SPS/PPS once through aavc_set_sps_pps()
 * (as from the host's SEI), every other NAL as one AVC-format call (4-byte length).
 *   aavc_dsp_host <stream.h264> [out.yuv]
 * Prints pictures, checksum (same formula as aavc_host) and the arena peak. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "aavc_dsp.h"

/* AAVC_LARGE_ARENA=1 is for profiling only. */
#define ARENA (16u << 20)
#if AAVC_LINK_BYTES > ARENA
#error Host backing array too small
#endif
uint32_t aavc_host_bytes = AAVC_LINK_BYTES, aavc_host_failed;
uint32_t aavc_host_budget(void);
void aavc_host_alloc_log(uint32_t offset, int32_t bytes)
{
    if (getenv("AAVC_ALLOC_LOG")) printf("alloc %u %d\n", offset, bytes);
}
uint8_t aa_zero_start[1], aa_zero_end[1];
uint8_t aa_cinit[8];                       /* empty .cinit: size 0 */
uint8_t aa_arena_start[ARENA] __attribute__((aligned(128)));
uint8_t aa_stack_top[1];   /* end: see aavc_dsp.c AAVC_HOST */

int32_t aavc_on_stack(int32_t (*fn)(void *), void *arg, void *top) { (void)top; return fn(arg); }

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    FILE *f = fopen(argv[1], "rb"), *yf = argc > 2 ? fopen(argv[2], "wb") : 0;
    uint8_t *bs, *nal, sp[256];
    long n, i, s, e;
    uint32_t sum = 0, spn = 0, pics = 0;
    if (!f) return 2;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    bs = malloc((size_t)n); nal = malloc((size_t)n + 4);
    if (fread(bs, 1, (size_t)n, f) != (size_t)n) return 2;
    if (getenv("AAVC_LARGE_ARENA") && !strcmp(getenv("AAVC_LARGE_ARENA"), "1"))
        aavc_host_bytes = ARENA;
    printf("arena budget %u B, host pointers %u bits\n", aavc_host_budget(), (unsigned)(8 * sizeof(void *)));
    aavc_boot();
    if (getenv("AAVC_SPLIT")) {
        static uint8_t bank[AAVC_EXT_BYTES] __attribute__((aligned(128)));
        aavc_external(bank);
    }
    for (s = 0; s + 3 < n && !(bs[s] == 0 && bs[s + 1] == 0 && bs[s + 2] == 1); s++) ;
    while (!aavc_host_failed && s + 3 < n) {
        s += 3;
        for (e = s; e + 3 <= n && !(bs[e] == 0 && bs[e + 1] == 0 && (bs[e + 2] == 1 || (bs[e + 2] == 0 && e + 3 < n && bs[e + 3] == 1))); e++) ;
        if (e + 3 > n) e = n;
        {
            long len = e - s, t = bs[s] & 31;
            if (t == 7 || t == 8) {                       /* SPS / PPS: to the "SEI" */
                if (spn + 4 + len <= sizeof sp) { sp[spn] = 0; sp[spn + 1] = 0; sp[spn + 2] = 0; sp[spn + 3] = 1;
                    memcpy(sp + spn + 4, bs + s, (size_t)len); spn += 4 + (uint32_t)len; }
                if (t == 8) { aavc_set_sps_pps(sp, spn); spn = 0; }
            } else {
                aavc_pic_t pic;
                int raw = getenv("RAWNAL") != 0;     /* bare NAL per call, as the car's framework does */
                if (raw && (t == 1 || t == 5) && len > 1 && (bs[s+1] & 0x80) && getenv("AAVC_SLICES"))
                    aavc_begin_au((uint32_t)atoi(getenv("AAVC_SLICES")));
                nal[0] = (uint8_t)(len >> 24); nal[1] = (uint8_t)(len >> 16); nal[2] = (uint8_t)(len >> 8); nal[3] = (uint8_t)len;
                memcpy(nal + 4, bs + s, (size_t)len);
                if (aavc_decode(raw ? nal + 4 : nal, (uint32_t)len + (raw ? 0 : 4), &pic) > 0) {
                    /* same checksum as before: planar Y, then Cb, then Cr, rows without pitch */
                    uint32_t x, y, step = pic.fmt == 3 ? 2 : 1;
                    pics++;
                    for (y = 0; y < pic.ht; y++) {
                        for (x = 0; x < pic.wd; x++) sum = sum * 31u + pic.y[y * pic.pitch + x];
                        if (yf) fwrite(pic.y + y * pic.pitch, 1, pic.wd, yf);
                    }
                    for (y = 0; y < pic.ht / 2; y++)
                        for (x = 0; x < pic.wd / 2; x++) { sum = sum * 31u + pic.u[y * pic.cpitch + x * step];
                            if (yf) fputc(pic.u[y * pic.cpitch + x * step], yf); }
                    for (y = 0; y < pic.ht / 2; y++)
                        for (x = 0; x < pic.wd / 2; x++) { sum = sum * 31u + pic.v[y * pic.cpitch + x * step];
                            if (yf) fputc(pic.v[y * pic.cpitch + x * step], yf); }
                }
            }
        }
        for (s = e; s + 3 < n && !(bs[s] == 0 && bs[s + 1] == 0 && bs[s + 2] == 1); s++) ;
    }
    printf("decode entries %u metadata skipped %u\n", aavc_st.entries, aavc_st.metadata);
    printf("external %u/%u errors %u\n", aavc_st.external_peak, AAVC_EXT_BYTES, aavc_st.errors);
    printf("raw %u\n", aavc_st.raw_nals); printf("== %u pictures %ux%u, checksum %08x, state %d err %x calls %u bad %u resets %u, arena peak %u B (%.2f MB)\n",
           pics, aavc_st.wd, aavc_st.ht, (unsigned)sum, (int)aavc_st.state, (unsigned)aavc_st.err, aavc_st.calls,
           aavc_st.bad_input, aavc_st.resets, aavc_st.arena_peak, aavc_st.arena_peak / 1048576.0);
    if (aavc_host_failed) {
        fprintf(stderr, "arena exhausted: first failed allocation ends at %u B, budget %u B\n",
                aavc_host_failed, aavc_host_budget());
        return 3;
    }
    return pics ? 0 : 1;
}
