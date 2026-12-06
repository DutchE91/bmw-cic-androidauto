/* Platform macros for building libavc (Apache-2.0, external/libavc) on the TI C64x
 * (DM642) with TI cgt 7.4 (--gcc). Our own file: libavc keeps one per architecture. */
#ifndef _IH264_PLATFORM_MACROS_H_
#define _IH264_PLATFORM_MACROS_H_

#include <stdint.h>
#include <c6x.h>

#define CLIP_U8(x)  CLIP3(0, 255, (x))
#define CLIP_S8(x)  CLIP3(-128, 127, (x))
#define CLIP_U10(x) CLIP3(0, 1023, (x))
#define CLIP_S10(x) CLIP3(-512, 511, (x))
#define CLIP_U11(x) CLIP3(0, 2047, (x))
#define CLIP_S11(x) CLIP3(-1024, 1023, (x))
#define CLIP_U12(x) CLIP3(0, 4095, (x))
#define CLIP_S12(x) CLIP3(-2048, 2047, (x))
#define CLIP_U16(x) CLIP3(0, 65535, (x))
#define CLIP_S16(x) CLIP3(-32768, 32767, (x))
#define CLIP_U32(x) CLIP3(0, 0xffffffffu, (x))
#define CLIP_S32(x) CLIP3(INT32_MIN, INT32_MAX, (x))

#define SHL(x, y) (((y) < 32) ? ((x) << (y)) : 0)
#define SHR(x, y) (((y) < 32) ? ((x) >> (y)) : 0)
#define SHR_NEG(val, shift) ((shift > 0) ? (val >> shift) : (val << (-shift)))
#define SHL_NEG(val, shift) ((shift < 0) ? (val >> (-shift)) : (val << shift))

/* byte swap of a 32-bit word: SWAP4 swaps bytes in halves, ROTL 16 swaps the halves */
#define ITT_BIG_ENDIAN(x) _rotl(_swap4((x)), 16)

#define NOP(nop_cnt)
#define PLD(a)
#define DATA_SYNC()

/* As libavc's other ports: 31 for 0 (used as a shift count) */
static inline UWORD32 CLZ(UWORD32 u4_word) { return u4_word ? _lmbd(1, u4_word) : 31; }
static inline UWORD32 CTZ(UWORD32 u4_word)
{
    if (u4_word == 0) return 31;
    return 31 - _lmbd(1, u4_word & (0u - u4_word));
}

#define INLINE inline
#define MEM_ALIGN8  __attribute__((aligned(8)))
#define MEM_ALIGN16 __attribute__((aligned(16)))
#define MEM_ALIGN32 __attribute__((aligned(32)))

#endif /* _IH264_PLATFORM_MACROS_H_ */
