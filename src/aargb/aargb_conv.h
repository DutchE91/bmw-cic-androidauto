/* aargb picture helpers (aargb_conv.c) */
#ifndef AARGB_CONV_H
#define AARGB_CONV_H
#include <stdint.h>

/* one row, w pixels (even), planar 4:2:x -> UYVY words (w/2 words) */
void conv_row(uint32_t *d, const uint8_t *yl, const uint8_t *ul, const uint8_t *vl, uint32_t w);

/* the same from semi-planar chroma (Cb,Cr interleaved, uvl at the row's first Cb) */
void conv_row_sp(uint32_t *d, const uint8_t *yl, const uint8_t *uvl, uint32_t w);

/* hash of rows yy0..yy0+rows-1, columns x0..x0+w-1 (chroma at half the columns; 4:2:0 when
 * fmt == 1, 4:2:2 when 2, 4:2:0 semi-planar when 3: U = interleaved Cb,Cr, V unused) */
uint32_t strip_hash(const uint8_t *Y, const uint8_t *U, const uint8_t *V, uint32_t pitch,
                    uint32_t cpitch, uint32_t fmt, uint32_t x0, uint32_t yy0, uint32_t rows, uint32_t w);
#endif
