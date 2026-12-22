#ifndef AA_VIDEO_H
#define AA_VIDEO_H
#include <stddef.h>
#include <stdint.h>
#include "aa_core.h"
enum { AV_CONFIG=1, AV_FRAME=2 };
/* base (FULL11g): data lies in this buffer of av_buf_get() */
typedef struct { unsigned char *data; size_t size; uint64_t pts; int kind; unsigned ack; unsigned char *base; } av_packet;
/* full2: video ACK ledger (backpressure). av_push() adds one entry per accepted AA video
 * message; the frame's entry is acked once the DSP side has read it from the ring. */
typedef struct { unsigned long acked, forced, flushed, ring_unread_aus, ring_unread_kb;
                 unsigned pending, max_pending; unsigned long delay_sum_ms, delay_max_ms; } av_ack_stats;
void av_ack_reset(void);
void av_ack_done(unsigned id, int in_ring, uint32_t end_pos);   /* backend: frame handled */
int  av_ack_take(int force_all, unsigned long *forced_age_ms);   /* 1 = send one ACK now */
void av_ack_get_stats(av_ack_stats *s);
int  av_ring_consumed(uint32_t end_pos);   /* backend: 1 = the reader passed end_pos */
int  av_ring_unread(unsigned long *bytes); /* backend: 1 = ring mapped, *bytes unread */
int av_open(aa_log_fn log,unsigned width,unsigned height);
int av_push(int id,const unsigned char *data,size_t size);
/* FULL11g: message buffers (AV_BUF bytes) that can go into the queue as they are. av_push_own: data lies in *own. When the
 * start codes can become lengths where they stand, the queue takes the buffer and *own = 0; else as av_push. */
#define AV_BUF 262160
#define AV_BUF_HEAD 6   /* message at +6: id 2 + time 8, so the picture starts 8-aligned, as malloc gave libcicplay before */
unsigned char *av_buf_get(void);
void av_buf_put(unsigned char *b);
void av_buf_trim(void);
int av_push_own(int id,unsigned char **own,const unsigned char *data,size_t size);
int av_take(av_packet *packet,int wait);
void av_packet_free(av_packet *packet);
void av_close(void);
int av_failed(void);
void av_fail(const char *reason);
int av_native_start(aa_log_fn log,unsigned width,unsigned height);
int av_native_stop(void);
void av_native_release(void);
int av_native_want_idr(void);
#endif
