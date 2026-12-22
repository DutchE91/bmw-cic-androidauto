#ifndef AA_VIDEO_H
#define AA_VIDEO_H
#include <stddef.h>
#include <stdint.h>
#include "aa_core.h"
enum { AV_CONFIG=1, AV_FRAME=2 };
typedef struct { unsigned char *data; size_t size; uint64_t pts; int kind; unsigned ack; } av_packet;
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
