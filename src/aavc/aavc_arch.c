/* libavc architecture hooks for the DM642 build: plain C kernels only (generic).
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

void ih264d_init_function_ptr(dec_struct_t *ps_codec)
{
    ih264d_init_function_ptr_generic(ps_codec);
}

void ih264d_init_arch(dec_struct_t *ps_codec)
{
    ps_codec->e_processor_arch = ARCH_NA;
}
