/* C1A external persistent memTab. The base belongs to the decoder instance. */
#ifndef AA_BANK_H
#define AA_BANK_H
#include "aavc_dsp.h"
typedef struct { uint32_t size, alignment, space, attrs, base; } aa_mem_t;
static int aa_bank_record(const aa_mem_t *r)
{
    return r->size && r->alignment == 128u && r->space == 17u && r->attrs == 1u;
}
static uint32_t aa_bank_address(const aa_mem_t *r)
{
    if (!aa_bank_record(r) || r->size <= AAVC_EXT_BYTES ||
        r->size > AAVC_EXT_BYTES + 65536u || ((r->size | r->base) & 127u) ||
        r->base < 0x80000000u || r->base > 0x81894300u - r->size) return 0;
    return r->base + r->size - AAVC_EXT_BYTES;
}
#endif
