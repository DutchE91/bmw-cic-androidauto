/* libavc architecture hooks for the DM642 build: generic C kernels, then our C64x ones
 * (src/aavc/c64x) in their place when AAVC_C64X is set (DSP build; PC test build).
 * Our own file: libavc keeps one function selector per architecture. */
#include <stddef.h>
#include "ih264_typedefs.h"
#include "iv.h"
#include "ivd.h"
#include "ih264_defs.h"
#include "ih264_macros.h"
#include "ih264_platform_macros.h"
#include "ih264d_defs.h"
#include "ih264d_structs.h"
#include "ih264d_function_selector.h"

#ifdef AAVC_C64X
void aavc_c64x_inter_pred_luma_copy(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32, WORD32, UWORD8 *, WORD32);
void aavc_c64x_inter_pred_chroma(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32, WORD32, WORD32, WORD32);
#endif

void ih264d_init_function_ptr(dec_struct_t *ps_codec)
{
    ih264d_init_function_ptr_generic(ps_codec);
#ifdef AAVC_C64X
    ps_codec->apf_inter_pred_luma[0] = aavc_c64x_inter_pred_luma_copy;
    ps_codec->pf_inter_pred_chroma = aavc_c64x_inter_pred_chroma;
#endif
}

void ih264d_init_arch(dec_struct_t *ps_codec)
{
    ps_codec->e_processor_arch = ARCH_NA;
}
