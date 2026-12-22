/* PC test only: one decoder tree, run by sh4emu.cs. */
#include <string.h>
#include "c64avc_internal.h"
int __builtin_clz(unsigned v) { int n = 0; while (!(v & 0x80000000u)) { v <<= 1; n++; } return n; }
int __builtin_ctz(unsigned v) { int n = 0; while (!(v & 1u)) { v >>= 1; n++; } return n; }
static c64avc_dec_t *dec; static c64avc_cfg_t cfg; static c64avc_frame_t fr; static unsigned char rows[64]; static int prev = -1; static unsigned rowsum; int mode;
extern unsigned sa_errs; unsigned sa_errs; void sa_bad(int n) { sa_errs++; }
static void row(void *u, uint32_t y0, uint32_t w, const uint8_t *yt, const uint8_t *ut, uint32_t nt, const uint8_t *yc, const uint8_t *uc, uint32_t nc, uint32_t st)
{ uint32_t i, x; for (i = 0; i < nc; i++) for (x = 0; x < w; x += 4) rowsum = (rowsum << 5 | rowsum >> 27) + *(const uint32_t *)(yc + i * st + x); rowsum += y0 + nt; }
static void yield(void *u, uint32_t y) { if (mode == 2 && (y & 1)) memset(dec->scr, 0x5a, sizeof *dec->scr); }
int h_init(void *l2, void *scr, void *sdram, int m)
{ mode = m; memset(&cfg, 0, sizeof cfg); cfg.l2_state = l2; cfg.l2_state_bytes = C64AVC_L2STATE_MIN; cfg.l2_scratch = scr; cfg.l2_scratch_bytes = C64AVC_L2SCR_MIN; cfg.sdram = sdram; cfg.sdram_bytes = C64AVC_SDRAM_MIN;
  cfg.row_cb = row; if (m) cfg.yield_cb = yield; prev = -1; rowsum = 0; dec = c64avc_init(&cfg); return dec != 0; }
/* r: valid, w, h, y, uv, ystride, rowsum, chg_full, changed rows hash, asm alignment errors */
int h_nal(const uint8_t *n, uint32_t len, uint32_t *r)
{ int rc, slot, i; unsigned h = 0; memset(&fr, 0, sizeof fr); c64avc_set_chg_rows(dec, rows, 64, prev); rc = c64avc_decode_nal(dec, n, len, 0, &fr); r[0] = fr.valid; r[1] = fr.width; r[2] = fr.height; r[3] = (uint32_t)fr.y; r[4] = (uint32_t)fr.uv; r[5] = fr.y_stride; r[6] = rowsum; r[7] = 0;
  if (fr.valid) { r[7] = c64avc_take_chg_full(dec, &slot); for (i = 0; i < 64; i++) h = h * 33 + rows[i]; memset(rows, 0, 64); prev = fr.dpb_slot; } r[8] = h; r[9] = sa_errs; return rc; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *a = d; const unsigned char *b = s;
    if (!(((unsigned)a | (unsigned)b) & 3)) while (n >= 4) { *(unsigned *)a = *(const unsigned *)b; a += 4; b += 4; n -= 4; } while (n--) *a++ = *b++; return d; }
void *memmove(void *d, const void *s, size_t n) { unsigned char *a = d; const unsigned char *b = s; if (a <= b) while (n--) *a++ = *b++; else while (n--) a[n] = b[n]; return d; }
void *memset(void *d, int v, size_t n) { unsigned char *a = d; unsigned w = (v & 255) * 0x01010101u; while (n && ((unsigned)a & 3)) { *a++ = v; n--; } while (n >= 4) { *(unsigned *)a = w; a += 4; n -= 4; } while (n--) *a++ = v; return d; }
int memcmp(const void *x, const void *y, size_t n) { const unsigned char *a = x, *b = y; while (n--) { if (*a != *b) return *a - *b; ++a; ++b; } return 0; }
