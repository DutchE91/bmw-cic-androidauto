/* aargb picture helpers (aargb_conv.c) */
#ifndef AARGB_CONV_H
#define AARGB_CONV_H
#include <stdint.h>

/* one row, w pixels (even), planar 4:2:x -> UYVY words (w/2 words) */
void conv_row(uint32_t *d, const uint8_t *yl, const uint8_t *ul, const uint8_t *vl, uint32_t w);

/* the same from semi-planar chroma (Cb,Cr interleaved, uvl at the row's first Cb) */
void conv_row_sp(uint32_t *d, const uint8_t *yl, const uint8_t *uvl, uint32_t w);

/* one row, w pixels (even) -> ARGB8888 words (0xAARRGGBB, alpha 0xff), BT.709 limited range
 * (AA's colour space). Chroma sample i of the row at ul[i * cstep] / vl[i * cstep]: planar
 * cstep 1, semi-planar (Cb,Cr interleaved) ul = uvl, vl = uvl + 1, cstep 2. */
void conv_row_argb(uint32_t *d, const uint8_t *yl, const uint8_t *ul, const uint8_t *vl,
                   uint32_t cstep, uint32_t w);

/* One aligned 32x8 region including its four chroma rows. */
uint32_t tile_hash_nv12(const uint8_t *y, const uint8_t *uv, uint32_t pitch, uint32_t cpitch);

/* hash of rows yy0..yy0+rows-1, columns x0..x0+w-1 (chroma at half the columns; 4:2:0 when
 * fmt == 1, 4:2:2 when 2, 4:2:0 semi-planar when 3: U = interleaved Cb,Cr, V unused) */
uint32_t strip_hash(const uint8_t *Y, const uint8_t *U, const uint8_t *V, uint32_t pitch,
                    uint32_t cpitch, uint32_t fmt, uint32_t x0, uint32_t yy0, uint32_t rows, uint32_t w);
#endif
