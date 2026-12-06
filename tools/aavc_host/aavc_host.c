/* aavc_host: libavc built exactly as for the DM642 (generic C kernels, one core, our
 * aavc_arch.c / aavc_ithread.c), run on the PC to measure what the DSP port needs.
 *
 *   aavc_host <stream.h264 (Annex B)> [frames] [out.yuv]
 *
 * Prints every allocation libavc makes (size, alignment), the total and peak, the picture
 * size, frames decoded and a checksum of the output planes; optional raw 4:2:0 output.
 * Build: python tools/aavc_host/build_host.py (needs gcc and the libavc source tree).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "ih264_typedefs.h"
#include "iv.h"
#include "ivd.h"
#include "ih264d.h"

static size_t g_total, g_peak, g_count;
static struct { void *p; size_t n; } g_blk[512];

static void *al_alloc(void *ctxt, WORD32 alignment, WORD32 size)
{
    void *p;
    (void)ctxt;
    p = _aligned_malloc((size_t)size, (size_t)alignment);
    if (p && g_count < 512) { g_blk[g_count].p = p; g_blk[g_count].n = (size_t)size; g_count++; }
    g_total += (size_t)size;
    if (g_total > g_peak) g_peak = g_total;
    printf("alloc #%zu %9d B align %3d  (total %8zu)\n", g_count, size, alignment, g_total);
    return p;
}

static void al_free(void *ctxt, void *p)
{
    size_t i;
    (void)ctxt;
    for (i = 0; i < g_count; i++) if (g_blk[i].p == p) { g_total -= g_blk[i].n; g_blk[i].p = 0; break; }
    _aligned_free(p);
}

static IV_API_CALL_STATUS_T api(iv_obj_t *h, void *ip, void *op) { return ih264d_api_function(h, ip, op); }

static int set_mode(iv_obj_t *h, IVD_VIDEO_DECODE_MODE_T mode)
{
    ih264d_ctl_set_config_ip_t ip;
    ih264d_ctl_set_config_op_t op;
    memset(&ip, 0, sizeof ip); memset(&op, 0, sizeof op);
    ip.s_ivd_ctl_set_config_ip_t.u4_size = sizeof ip;
    op.s_ivd_ctl_set_config_op_t.u4_size = sizeof op;
    ip.s_ivd_ctl_set_config_ip_t.e_cmd = IVD_CMD_VIDEO_CTL;
    ip.s_ivd_ctl_set_config_ip_t.e_sub_cmd = IVD_CMD_CTL_SETPARAMS;
    ip.s_ivd_ctl_set_config_ip_t.u4_disp_wd = 0;
    ip.s_ivd_ctl_set_config_ip_t.e_frm_skip_mode = IVD_SKIP_NONE;
    ip.s_ivd_ctl_set_config_ip_t.e_frm_out_mode = getenv("AAVC_DISPLAY_OUT") ? IVD_DISPLAY_FRAME_OUT : IVD_DECODE_FRAME_OUT;
    ip.s_ivd_ctl_set_config_ip_t.e_vid_dec_mode = mode;
    return api(h, &ip, &op) == IV_SUCCESS ? 0 : -1;
}

int main(int argc, char **argv)
{
    FILE *f, *yf = 0;
    unsigned char *bs;
    long n, pos = 0;
    int max_frames = argc > 2 ? atoi(argv[2]) : 100000, frames = 0, calls = 0;
    unsigned wd = 0, ht = 0;
    uint32_t sum = 0;
    unsigned char *yuv = 0;
    iv_obj_t *h;
    ih264d_create_ip_t cip; ih264d_create_op_t cop;

    if (argc < 2) { fprintf(stderr, "usage: aavc_host <stream.h264> [frames] [out.yuv]\n"); return 2; }
    f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 2; }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    bs = malloc((size_t)n);
    if (fread(bs, 1, (size_t)n, f) != (size_t)n) return 2;
    fclose(f);
    if (argc > 3) yf = fopen(argv[3], "wb");

    memset(&cip, 0, sizeof cip); memset(&cop, 0, sizeof cop);
    cip.s_ivd_create_ip_t.u4_size = sizeof cip;
    cop.s_ivd_create_op_t.u4_size = sizeof cop;
    cip.s_ivd_create_ip_t.e_cmd = IVD_CMD_CREATE;
    cip.s_ivd_create_ip_t.u4_share_disp_buf = 0;
    cip.s_ivd_create_ip_t.e_output_format = IV_YUV_420P;
    cip.s_ivd_create_ip_t.pf_aligned_alloc = al_alloc;
    cip.s_ivd_create_ip_t.pf_aligned_free = al_free;
    if (api(NULL, &cip, &cop) != IV_SUCCESS) { printf("create failed 0x%x\n", cop.s_ivd_create_op_t.u4_error_code); return 1; }
    h = (iv_obj_t *)cop.s_ivd_create_op_t.pv_handle;
    h->pv_fxns = (void *)ih264d_api_function;
    h->u4_size = sizeof(iv_obj_t);
    printf("== created, total %zu\n", g_total);

    /* header */
    set_mode(h, IVD_DECODE_HEADER);
    while (pos < n && !wd) {
        ih264d_video_decode_ip_t ip; ih264d_video_decode_op_t op;
        memset(&ip, 0, sizeof ip); memset(&op, 0, sizeof op);
        ip.s_ivd_video_decode_ip_t.u4_size = sizeof ip;
        op.s_ivd_video_decode_op_t.u4_size = sizeof op;
        ip.s_ivd_video_decode_ip_t.e_cmd = IVD_CMD_VIDEO_DECODE;
        ip.s_ivd_video_decode_ip_t.pv_stream_buffer = bs + pos;
        ip.s_ivd_video_decode_ip_t.u4_num_Bytes = (UWORD32)(n - pos);
        api(h, &ip, &op);
        pos += op.s_ivd_video_decode_op_t.u4_num_bytes_consumed ? op.s_ivd_video_decode_op_t.u4_num_bytes_consumed : 1;
        wd = op.s_ivd_video_decode_op_t.u4_pic_wd; ht = op.s_ivd_video_decode_op_t.u4_pic_ht;
    }
    printf("== header: %ux%u, total %zu\n", wd, ht, g_total);
    if (!wd) return 1;
    yuv = malloc(wd * ht * 3 / 2);
    set_mode(h, IVD_DECODE_FRAME);

    while (pos < n && frames < max_frames) {
        ih264d_video_decode_ip_t ip; ih264d_video_decode_op_t op;
        memset(&ip, 0, sizeof ip); memset(&op, 0, sizeof op);
        ip.s_ivd_video_decode_ip_t.u4_size = sizeof ip;
        op.s_ivd_video_decode_op_t.u4_size = sizeof op;
        ip.s_ivd_video_decode_ip_t.e_cmd = IVD_CMD_VIDEO_DECODE;
        ip.s_ivd_video_decode_ip_t.pv_stream_buffer = bs + pos;
        ip.s_ivd_video_decode_ip_t.u4_num_Bytes = (UWORD32)(n - pos);
        ip.s_ivd_video_decode_ip_t.s_out_buffer.u4_num_bufs = 3;
        ip.s_ivd_video_decode_ip_t.s_out_buffer.pu1_bufs[0] = yuv;
        ip.s_ivd_video_decode_ip_t.s_out_buffer.pu1_bufs[1] = yuv + wd * ht;
        ip.s_ivd_video_decode_ip_t.s_out_buffer.pu1_bufs[2] = yuv + wd * ht * 5 / 4;
        ip.s_ivd_video_decode_ip_t.s_out_buffer.u4_min_out_buf_size[0] = wd * ht;
        ip.s_ivd_video_decode_ip_t.s_out_buffer.u4_min_out_buf_size[1] = wd * ht / 4;
        ip.s_ivd_video_decode_ip_t.s_out_buffer.u4_min_out_buf_size[2] = wd * ht / 4;
        api(h, &ip, &op);
        calls++;
        if (!op.s_ivd_video_decode_op_t.u4_num_bytes_consumed) { pos++; continue; }
        pos += op.s_ivd_video_decode_op_t.u4_num_bytes_consumed;
        if (op.s_ivd_video_decode_op_t.u4_output_present) {
            unsigned i;
            frames++;
            for (i = 0; i < wd * ht * 3 / 2; i++) sum = sum * 31u + yuv[i];
            if (yf) fwrite(yuv, 1, wd * ht * 3 / 2, yf);
        }
    }
    printf("== %d frames in %d calls, %ux%u, checksum %08x\n", frames, calls, wd, ht, (unsigned)sum);
    printf("== libavc memory: total now %zu B, peak %zu B (%.2f MB), %zu allocations\n",
           g_total, g_peak, g_peak / 1048576.0, g_count);
    if (yf) fclose(yf);
    return 0;
}
