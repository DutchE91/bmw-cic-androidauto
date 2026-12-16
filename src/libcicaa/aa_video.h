#ifndef AA_VIDEO_H
#define AA_VIDEO_H
#include <stddef.h>
#include <stdint.h>
#include "aa_core.h"
enum { AV_CONFIG=1, AV_FRAME=2 };
typedef struct { unsigned char *data; size_t size; uint64_t pts; int kind; uint64_t received_us; } av_packet;
int av_open(aa_log_fn log,unsigned width,unsigned height);
/* 0 ok; -2 this message dropped (bad/unwanted content or queue full; next picture must be
   an IDR), -3 harmless message dropped (SEI/AUD alone), -1 adapter closed or failed. av_reject_reason() says why. */
int av_push(int id,const unsigned char *data,size_t size);
const char *av_reject_reason(void);
int av_take(av_packet *packet,int wait);
void av_packet_free(av_packet *packet);
void av_close(void);
int av_failed(void);
void av_fail(const char *reason);
int av_native_start(aa_log_fn log,unsigned width,unsigned height);
int av_native_stop(void);
int av_native_want_idr(void);
int av_native_backlog(void);
#endif
