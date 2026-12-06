/* C64x intrinsics used by our libavc kernels (src/aavc/c64x/aavc_c64x_*.c).
 * On the DSP (TI cgt) they are the compiler's own; on the PC (gcc, tools/aavc_host) plain C
 * with the same results, so each kernel can be checked byte-exact against libavc's generic C.
 * Only the subset the kernels use; semantics as in the C64x instruction set:
 *   _mem4/_mem8: unaligned 32/64-bit load/store; _amem4/_amem8: aligned.
 *   _mpyu4ll(a,b): four u8*u8 -> four u16 (byte i of a,b -> halfword i of result).
 *   _add2/_sub2: two 16-bit lanes, wrap. _shr2: arithmetic shift of both lanes.
 *   _spacku4(a,b): four s16 -> four u8 saturated; a's halves -> bytes 3,2; b's -> 1,0.
 *   _packl4(a,b): low bytes of halves; _packh4: high bytes. _loll/_hill/_itoll: 64-bit words.
 *   _avgu4: four (a+b+1)>>1 of u8. _dotpu4(a,b): sum of four u8*u8.
 */
#ifndef AAVC_C64X_INTRIN_H
#define AAVC_C64X_INTRIN_H

#include <stdint.h>

#ifdef __TI_COMPILER_VERSION__
#include <c6x.h>
#define AAVC_RESTRICT restrict
#else
#include <string.h>
#define AAVC_RESTRICT __restrict
typedef unsigned long long aavc_u64;

static inline uint32_t aavc_ld4(const void *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline void aavc_st4(void *p, uint32_t v) { memcpy(p, &v, 4); }
static inline aavc_u64 aavc_ld8(const void *p) { aavc_u64 v; memcpy(&v, p, 8); return v; }
static inline void aavc_st8(void *p, aavc_u64 v) { memcpy(p, &v, 8); }

static inline uint32_t _loll(aavc_u64 x) { return (uint32_t)x; }
static inline uint32_t _hill(aavc_u64 x) { return (uint32_t)(x >> 32); }
static inline aavc_u64 _itoll(uint32_t hi, uint32_t lo) { return ((aavc_u64)hi << 32) | lo; }

static inline aavc_u64 _mpyu4ll(uint32_t a, uint32_t b)
{
    aavc_u64 r = 0;
    int i;
    for (i = 0; i < 4; i++)
        r |= (aavc_u64)(((a >> (8 * i)) & 0xff) * ((b >> (8 * i)) & 0xff)) << (16 * i);
    return r;
}
static inline uint32_t _add2(uint32_t a, uint32_t b)
{
    return ((a + b) & 0xffff) | (((a >> 16) + (b >> 16)) << 16);
}
static inline uint32_t _sub2(uint32_t a, uint32_t b)
{
    return ((a - b) & 0xffff) | (((a >> 16) - (b >> 16)) << 16);
}
static inline uint32_t _shr2(uint32_t a, uint32_t s)
{
    int16_t lo = (int16_t)(a & 0xffff), hi = (int16_t)(a >> 16);
    s &= 15;
    return (uint16_t)(lo >> s) | ((uint32_t)(uint16_t)(hi >> s) << 16);
}
static inline uint32_t aavc_sat_u8(int v) { return v < 0 ? 0 : v > 255 ? 255 : (uint32_t)v; }
static inline uint32_t _spacku4(uint32_t a, uint32_t b)
{
    return aavc_sat_u8((int16_t)(b & 0xffff)) | aavc_sat_u8((int16_t)(b >> 16)) << 8 |
           aavc_sat_u8((int16_t)(a & 0xffff)) << 16 | aavc_sat_u8((int16_t)(a >> 16)) << 24;
}
static inline uint32_t _packl4(uint32_t a, uint32_t b)
{
    return (b & 0xff) | ((b >> 8) & 0xff00) | ((a & 0xff) << 16) | ((a >> 16 & 0xff) << 24);
}
static inline uint32_t _packh4(uint32_t a, uint32_t b)
{
    return (b >> 8 & 0xff) | ((b >> 16) & 0xff00) | ((a >> 8 & 0xff) << 16) | (a & 0xff000000u);
}
static inline uint32_t _avgu4(uint32_t a, uint32_t b)
{
    uint32_t r = 0;
    int i;
    for (i = 0; i < 4; i++)
        r |= ((((a >> (8 * i)) & 0xff) + ((b >> (8 * i)) & 0xff) + 1) >> 1) << (8 * i);
    return r;
}
static inline uint32_t _dotpu4(uint32_t a, uint32_t b)
{
    uint32_t r = 0;
    int i;
    for (i = 0; i < 4; i++) r += ((a >> (8 * i)) & 0xff) * ((b >> (8 * i)) & 0xff);
    return r;
}
/* _dotpsu4: signed bytes of a times unsigned bytes of b, summed */
static inline int32_t _dotpsu4(uint32_t a, uint32_t b)
{
    int32_t r = 0;
    int i;
    for (i = 0; i < 4; i++) r += (int8_t)(a >> (8 * i)) * (int32_t)((b >> (8 * i)) & 0xff);
    return r;
}
/* _dotp2: two signed 16x16 products, summed */
static inline int32_t _dotp2(uint32_t a, uint32_t b)
{
    return (int16_t)a * (int32_t)(int16_t)b + (int16_t)(a >> 16) * (int32_t)(int16_t)(b >> 16);
}
/* _mpy2ll: two signed 16x16 products; low lane -> low word, high lane -> high word */
static inline aavc_u64 _mpy2ll(uint32_t a, uint32_t b)
{
    uint32_t lo = (uint32_t)((int16_t)a * (int32_t)(int16_t)b);
    uint32_t hi = (uint32_t)((int16_t)(a >> 16) * (int32_t)(int16_t)(b >> 16));
    return ((aavc_u64)hi << 32) | lo;
}
/* _pack2(a,b): low half of a -> high half, low half of b -> low half */
static inline uint32_t _pack2(uint32_t a, uint32_t b) { return (a << 16) | (b & 0xffff); }
/* _unpklu4/_unpkhu4: bytes 0,1 (resp. 2,3) zero-extended into the two halves */
static inline uint32_t _unpklu4(uint32_t a) { return (a & 0xff) | ((a & 0xff00) << 8); }
static inline uint32_t _unpkhu4(uint32_t a) { return (a >> 16 & 0xff) | ((a >> 8) & 0xff0000); }
static inline uint32_t _packh2(uint32_t a, uint32_t b) { return (a & 0xffff0000u) | (b >> 16); }
static inline uint32_t _shru2(uint32_t a, uint32_t s)
{
    s &= 15;
    return ((a & 0xffff) >> s) | (((a >> 16) >> s) << 16);
}
static inline uint32_t aavc_l2(uint32_t a, int hi) { return hi ? a >> 16 : a & 0xffff; }
static inline uint32_t _min2(uint32_t a, uint32_t b)
{
    int16_t l = (int16_t)a < (int16_t)b ? (int16_t)a : (int16_t)b;
    int16_t h = (int16_t)(a >> 16) < (int16_t)(b >> 16) ? (int16_t)(a >> 16) : (int16_t)(b >> 16);
    return (uint16_t)l | ((uint32_t)(uint16_t)h << 16);
}
static inline uint32_t _max2(uint32_t a, uint32_t b)
{
    int16_t l = (int16_t)a > (int16_t)b ? (int16_t)a : (int16_t)b;
    int16_t h = (int16_t)(a >> 16) > (int16_t)(b >> 16) ? (int16_t)(a >> 16) : (int16_t)(b >> 16);
    return (uint16_t)l | ((uint32_t)(uint16_t)h << 16);
}
/* _subabs4: four |a-b| of u8; _cmpgtu4: bit i set when byte i of a > byte i of b;
 * _xpnd4: bits 0..3 -> bytes 0x00/0xff */
static inline uint32_t _subabs4(uint32_t a, uint32_t b)
{
    uint32_t r = 0;
    int i;
    for (i = 0; i < 4; i++) {
        int x = (int)((a >> (8 * i)) & 0xff) - (int)((b >> (8 * i)) & 0xff);
        r |= (uint32_t)(x < 0 ? -x : x) << (8 * i);
    }
    return r;
}
static inline uint32_t _cmpgtu4(uint32_t a, uint32_t b)
{
    uint32_t r = 0;
    int i;
    for (i = 0; i < 4; i++) r |= (((a >> (8 * i)) & 0xff) > ((b >> (8 * i)) & 0xff)) << i;
    return r;
}
static inline uint32_t _xpnd4(uint32_t a)
{
    return (a & 1 ? 0xffu : 0) | (a & 2 ? 0xff00u : 0) | (a & 4 ? 0xff0000u : 0) | (a & 8 ? 0xff000000u : 0);
}
#define _mem4_const(p)     aavc_ld4(p)
#define _mem8_const(p)     aavc_ld8(p)
#endif

/* loads/stores written the same way on both sides */
#ifdef __TI_COMPILER_VERSION__
#define AAVC_LD4(p)    _mem4_const(p)
#define AAVC_ST4(p, v) (_mem4(p) = (v))
#define AAVC_LD8(p)    _mem8_const(p)
#define AAVC_ST8(p, v) (_mem8(p) = (v))
typedef long long aavc_ll;
#else
#define AAVC_LD4(p)    aavc_ld4(p)
#define AAVC_ST4(p, v) aavc_st4((p), (v))
#define AAVC_LD8(p)    aavc_ld8(p)
#define AAVC_ST8(p, v) aavc_st8((p), (v))
typedef aavc_u64 aavc_ll;
#endif

#endif /* AAVC_C64X_INTRIN_H */
