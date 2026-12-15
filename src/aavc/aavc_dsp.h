/* aavc_dsp: libavc on the DM642 (see aavc_dsp.c) */
#ifndef AAVC_DSP_H
#define AAVC_DSP_H
#include <stdint.h>

typedef struct {
    int32_t state;            /* 0 not started, 1 created, 2 SPS/PPS taken, < 0 error */
    uint32_t err;             /* last libavc error code */
    uint32_t wd, ht;          /* coded picture size */
    uint32_t calls, pictures, bad_input, resets;
    uint32_t last_ticks, max_ticks, mean_us; /* includes L2, input staging and PCI yields */
    uint32_t l2_us, metadata, entries;
    uint32_t arena_peak, external_peak, errors;
    uint32_t raw_nals;        /* inputs taken as one bare NAL unit */
} aavc_stats_t;

/* decoded picture, read in place: luma pitch, chroma pitch; fmt 3 = 4:2:0 semi-planar
 * (u = interleaved Cb,Cr; v = u + 1), fmt 1 = 4:2:0 planar */
typedef struct { const uint8_t *y, *u, *v; uint32_t wd, ht, pitch, cpitch, fmt, ref; } aavc_pic_t;   /* ref: nal_ref_idc != 0 */

extern aavc_stats_t aavc_st;
#define AAVC_EXT_BYTES (3584u * 1024u)
int aavc_pending_slices(void);
void aavc_begin_au(uint32_t slices);
void aavc_external(uint8_t *base);
void aavc_boot(void);                                     /* once, before anything else */
void aavc_set_sps_pps(const uint8_t *annexb, uint32_t n); /* from the host's SEI */
int32_t aavc_decode(uint8_t *avc, uint32_t n, aavc_pic_t *pic);  /* 1 = picture; avc rewritten */
uint32_t aavc_ticks(void);
extern uint32_t aavc_l2_on;
#define AAVC_TILE_WORDS (3u * 60u * 40u)
uint32_t *aavc_tile_cache(void);
#define AAVC_PP_BUF (64u * 1024u)
uint8_t *aavc_pp_buf(uint32_t i);   /* i = 0, 1: aargb's PCI ping-pong buffers (arena top) */
extern void (*aavc_yield_fn)(void); /* libavc calls it once per MB row (patch yield-hook) */   /* kernels in internal L2 (set before the first decode) */
#endif
