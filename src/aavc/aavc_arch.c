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
void aavc_c64x_inter_pred_luma_horz(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32, WORD32, UWORD8 *, WORD32);
void aavc_c64x_inter_pred_luma_vert(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32, WORD32, UWORD8 *, WORD32);
void aavc_c64x_inter_pred_luma_horz_qpel(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32, WORD32, UWORD8 *, WORD32);
void aavc_c64x_inter_pred_luma_vert_qpel(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32, WORD32, UWORD8 *, WORD32);
void aavc_c64x_inter_pred_luma_horz_qpel_vert_qpel(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32, WORD32, UWORD8 *, WORD32);
void aavc_c64x_inter_pred_luma_horz_hpel_vert_hpel(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32, WORD32, UWORD8 *, WORD32);
void aavc_c64x_inter_pred_luma_horz_qpel_vert_hpel(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32, WORD32, UWORD8 *, WORD32);
void aavc_c64x_inter_pred_luma_horz_hpel_vert_qpel(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32, WORD32, UWORD8 *, WORD32);
void aavc_c64x_deblk_luma_horz_bs4(UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_deblk_luma_vert_bs4(UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_deblk_luma_horz_bslt4(UWORD8 *, WORD32, WORD32, WORD32, UWORD32, const UWORD8 *);
void aavc_c64x_deblk_luma_vert_bslt4(UWORD8 *, WORD32, WORD32, WORD32, UWORD32, const UWORD8 *);
void aavc_c64x_deblk_chroma_horz_bs4(UWORD8 *, WORD32, WORD32, WORD32, WORD32, WORD32);
void aavc_c64x_deblk_chroma_vert_bs4(UWORD8 *, WORD32, WORD32, WORD32, WORD32, WORD32);
void aavc_c64x_deblk_chroma_horz_bslt4(UWORD8 *, WORD32, WORD32, WORD32, WORD32, WORD32, UWORD32,
                                       const UWORD8 *, const UWORD8 *);
void aavc_c64x_deblk_chroma_vert_bslt4(UWORD8 *, WORD32, WORD32, WORD32, WORD32, WORD32, UWORD32,
                                       const UWORD8 *, const UWORD8 *);
void aavc_c64x_iquant_itrans_recon_4x4(WORD16 *, UWORD8 *, UWORD8 *, WORD32, WORD32, const UWORD16 *,
                                       const UWORD16 *, UWORD32, WORD16 *, WORD32, WORD16 *);
void aavc_c64x_iquant_itrans_recon_4x4_dc(WORD16 *, UWORD8 *, UWORD8 *, WORD32, WORD32, const UWORD16 *,
                                          const UWORD16 *, UWORD32, WORD16 *, WORD32, WORD16 *);
void aavc_c64x_iquant_itrans_recon_chroma_4x4(WORD16 *, UWORD8 *, UWORD8 *, WORD32, WORD32, const UWORD16 *,
                                              const UWORD16 *, UWORD32, WORD16 *, WORD16 *);
void aavc_c64x_iquant_itrans_recon_chroma_4x4_dc(WORD16 *, UWORD8 *, UWORD8 *, WORD32, WORD32,
                                                 const UWORD16 *, const UWORD16 *, UWORD32, WORD16 *,
                                                 WORD16 *);
void aavc_c64x_intra_pred_luma_16x16_mode_vert(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_intra_pred_luma_16x16_mode_horz(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_intra_pred_luma_16x16_mode_dc(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_intra_pred_luma_16x16_mode_plane(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_intra_pred_luma_4x4_mode_vert(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_intra_pred_luma_4x4_mode_horz(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_intra_pred_luma_4x4_mode_dc(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_intra_pred_chroma_8x8_mode_vert(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_intra_pred_chroma_8x8_mode_horz(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_intra_pred_chroma_8x8_mode_plane(UWORD8 *, UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_pad_top(UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_pad_bottom(UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_pad_left_luma(UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_pad_right_luma(UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_pad_left_chroma(UWORD8 *, WORD32, WORD32, WORD32);
void aavc_c64x_pad_right_chroma(UWORD8 *, WORD32, WORD32, WORD32);
#endif

void ih264d_init_function_ptr(dec_struct_t *ps_codec)
{
    ih264d_init_function_ptr_generic(ps_codec);
#ifdef AAVC_C64X
    ps_codec->apf_inter_pred_luma[0] = aavc_c64x_inter_pred_luma_copy;
    ps_codec->pf_inter_pred_chroma = aavc_c64x_inter_pred_chroma;
    ps_codec->apf_inter_pred_luma[1] = aavc_c64x_inter_pred_luma_horz_qpel;
    ps_codec->apf_inter_pred_luma[2] = aavc_c64x_inter_pred_luma_horz;
    ps_codec->apf_inter_pred_luma[3] = aavc_c64x_inter_pred_luma_horz_qpel;
    ps_codec->apf_inter_pred_luma[4] = aavc_c64x_inter_pred_luma_vert_qpel;
    ps_codec->apf_inter_pred_luma[5] = aavc_c64x_inter_pred_luma_horz_qpel_vert_qpel;
    ps_codec->apf_inter_pred_luma[6] = aavc_c64x_inter_pred_luma_horz_hpel_vert_qpel;
    ps_codec->apf_inter_pred_luma[7] = aavc_c64x_inter_pred_luma_horz_qpel_vert_qpel;
    ps_codec->apf_inter_pred_luma[8] = aavc_c64x_inter_pred_luma_vert;
    ps_codec->apf_inter_pred_luma[9] = aavc_c64x_inter_pred_luma_horz_qpel_vert_hpel;
    ps_codec->apf_inter_pred_luma[10] = aavc_c64x_inter_pred_luma_horz_hpel_vert_hpel;
    ps_codec->apf_inter_pred_luma[11] = aavc_c64x_inter_pred_luma_horz_qpel_vert_hpel;
    ps_codec->apf_inter_pred_luma[12] = aavc_c64x_inter_pred_luma_vert_qpel;
    ps_codec->apf_inter_pred_luma[13] = aavc_c64x_inter_pred_luma_horz_qpel_vert_qpel;
    ps_codec->apf_inter_pred_luma[14] = aavc_c64x_inter_pred_luma_horz_hpel_vert_qpel;
    ps_codec->apf_inter_pred_luma[15] = aavc_c64x_inter_pred_luma_horz_qpel_vert_qpel;
    ps_codec->pf_deblk_luma_horz_bs4 = aavc_c64x_deblk_luma_horz_bs4;
    ps_codec->pf_deblk_luma_vert_bs4 = aavc_c64x_deblk_luma_vert_bs4;
    ps_codec->pf_deblk_luma_horz_bslt4 = aavc_c64x_deblk_luma_horz_bslt4;
    ps_codec->pf_deblk_luma_vert_bslt4 = aavc_c64x_deblk_luma_vert_bslt4;
    ps_codec->pf_deblk_chroma_horz_bs4 = aavc_c64x_deblk_chroma_horz_bs4;
    ps_codec->pf_deblk_chroma_vert_bs4 = aavc_c64x_deblk_chroma_vert_bs4;
    ps_codec->pf_deblk_chroma_horz_bslt4 = aavc_c64x_deblk_chroma_horz_bslt4;
    ps_codec->pf_deblk_chroma_vert_bslt4 = aavc_c64x_deblk_chroma_vert_bslt4;
    ps_codec->pf_iquant_itrans_recon_luma_4x4 = aavc_c64x_iquant_itrans_recon_4x4;
    ps_codec->pf_iquant_itrans_recon_luma_4x4_dc = aavc_c64x_iquant_itrans_recon_4x4_dc;
    ps_codec->pf_iquant_itrans_recon_chroma_4x4 = aavc_c64x_iquant_itrans_recon_chroma_4x4;
    ps_codec->pf_iquant_itrans_recon_chroma_4x4_dc = aavc_c64x_iquant_itrans_recon_chroma_4x4_dc;
    ps_codec->apf_intra_pred_luma_16x16[0] = aavc_c64x_intra_pred_luma_16x16_mode_vert;
    ps_codec->apf_intra_pred_luma_16x16[1] = aavc_c64x_intra_pred_luma_16x16_mode_horz;
    ps_codec->apf_intra_pred_luma_16x16[2] = aavc_c64x_intra_pred_luma_16x16_mode_dc;
    ps_codec->apf_intra_pred_luma_16x16[3] = aavc_c64x_intra_pred_luma_16x16_mode_plane;
    ps_codec->apf_intra_pred_luma_4x4[0] = aavc_c64x_intra_pred_luma_4x4_mode_vert;
    ps_codec->apf_intra_pred_luma_4x4[1] = aavc_c64x_intra_pred_luma_4x4_mode_horz;
    ps_codec->apf_intra_pred_luma_4x4[2] = aavc_c64x_intra_pred_luma_4x4_mode_dc;
    ps_codec->apf_intra_pred_chroma[0] = aavc_c64x_intra_pred_chroma_8x8_mode_vert;
    ps_codec->apf_intra_pred_chroma[1] = aavc_c64x_intra_pred_chroma_8x8_mode_horz;
    ps_codec->apf_intra_pred_chroma[3] = aavc_c64x_intra_pred_chroma_8x8_mode_plane;
    ps_codec->pf_pad_top = aavc_c64x_pad_top;
    ps_codec->pf_pad_bottom = aavc_c64x_pad_bottom;
    ps_codec->pf_pad_left_luma = aavc_c64x_pad_left_luma;
    ps_codec->pf_pad_right_luma = aavc_c64x_pad_right_luma;
    ps_codec->pf_pad_left_chroma = aavc_c64x_pad_left_chroma;
    ps_codec->pf_pad_right_chroma = aavc_c64x_pad_right_chroma;
#endif
}

void ih264d_init_arch(dec_struct_t *ps_codec)
{
    ps_codec->e_processor_arch = ARCH_NA;
}
