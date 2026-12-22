/* V13: owned bounded AVC queue. Native writer pulls on its own thread. */
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#ifndef CICAA_HOST_TEST
int access(const char *,int); /* unistd.h clashes with static lock */
#define F_OK 0
#endif
#include "aa_video.h"
#define AV_SLOTS 8
#define AV_LIMIT 262144
#define AV_PARAM 4096
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready=PTHREAD_COND_INITIALIZER;
static av_packet queue[AV_SLOTS];
static unsigned head,count,width,height;
static int opened,error,need_idr,native_live;
/* V16: native DSP decode is opt-in. With it off, validated packets are
 * ACKed and dropped so the AA session stays up without touching the DSP. */
static int drop_mode;
static unsigned char sps[AV_PARAM],pps[AV_PARAM];
static size_t nsps,npps;
static aa_log_fn logger;
/* FULL11g: a few buffers kept, so a picture needs no malloc of 256 KB. Own mutex: the backend thread gives them back. */
static pthread_mutex_t buf_lock=PTHREAD_MUTEX_INITIALIZER;
static unsigned char *buf_free[3];
static unsigned buf_n;
unsigned char *av_buf_get(void)
{
 unsigned char *b=0;
 pthread_mutex_lock(&buf_lock);if(buf_n)b=buf_free[--buf_n];pthread_mutex_unlock(&buf_lock);
 return b?b:malloc(AV_BUF);
}
void av_buf_put(unsigned char *b)
{
 if(!b)return;
 pthread_mutex_lock(&buf_lock);if(buf_n<3) {buf_free[buf_n++]=b;b=0;}pthread_mutex_unlock(&buf_lock);
 free(b);
}
void av_buf_trim(void)
{
 for(;;) {
  unsigned char *b=0;
  pthread_mutex_lock(&buf_lock);if(buf_n)b=buf_free[--buf_n];pthread_mutex_unlock(&buf_lock);
  if(!b)return;
  free(b);
 }
}
void av_packet_free(av_packet *p) { if(p->base)av_buf_put(p->base);else free(p->data); memset(p,0,sizeof *p); }
/* ---- full2: video ACK ledger ----
 * One entry per accepted AA video message, in arrival order. The session thread sends the
 * ACKs (av_ack_take) strictly in that order:
 *   READY  at once (config-only message, frame dropped/refused, ring not observable)
 *   RING   once the reader (cicaalive -> DSP) has read past the frame's end in the ring
 *   QUEUED still in the V13 queue: waits for the backend
 * Safety: an entry older than AV_ACK_MAX_MS is acked anyway, so the phone never stalls.
 * Own mutex: the backend thread calls av_ack_done(). */
#include <time.h>
#define AV_ACK_SLOTS 64
#define AV_ACK_MAX_MS 500UL
enum { ACK_FREE=0, ACK_QUEUED, ACK_RING, ACK_READY };
static pthread_mutex_t ack_lock=PTHREAD_MUTEX_INITIALIZER;
static struct { unsigned id; int state; uint32_t end; unsigned long t_ms; } ack_q[AV_ACK_SLOTS];
static unsigned ack_head,ack_count,ack_next_id,ack_extra;
static av_ack_stats ack_st;
static unsigned long ack_now_ms(void)
{
 struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
 return (unsigned long)t.tv_sec*1000UL+(unsigned long)(t.tv_nsec/1000000L);
}
void av_ack_reset(void)
{
 pthread_mutex_lock(&ack_lock);
 memset(ack_q,0,sizeof ack_q);ack_head=ack_count=0;ack_next_id=0;ack_extra=0;memset(&ack_st,0,sizeof ack_st);
 pthread_mutex_unlock(&ack_lock);
}
/* new entry (caller holds `lock`, not ack_lock); returns its id (never 0) */
static unsigned ack_add(int state)
{
 unsigned id;
 pthread_mutex_lock(&ack_lock);
 if(++ack_next_id==0)ack_next_id=1;
 id=ack_next_id;
 if(ack_count<AV_ACK_SLOTS) {
  unsigned i=(ack_head+ack_count++)%AV_ACK_SLOTS;
  ack_q[i].id=id;ack_q[i].state=state;ack_q[i].end=0;ack_q[i].t_ms=ack_now_ms();
  if(ack_count>ack_st.max_pending)ack_st.max_pending=ack_count;
 } else {                        /* no slot (phone ignores max_unacked): ACK it right away */
  ack_extra++;id=0;
 }
 pthread_mutex_unlock(&ack_lock);
 return id;
}
void av_ack_done(unsigned id,int in_ring,uint32_t end_pos)
{
 unsigned k;
 if(!id)return;
 pthread_mutex_lock(&ack_lock);
 for(k=0;k<ack_count;k++) {
  unsigned i=(ack_head+k)%AV_ACK_SLOTS;
  if(ack_q[i].id==id && ack_q[i].state==ACK_QUEUED) {
   ack_q[i].state=in_ring?ACK_RING:ACK_READY;ack_q[i].end=end_pos;break;
  }
 }
 pthread_mutex_unlock(&ack_lock);
}
/* queued packets that will never reach the backend (stream stop / close) */
static void ack_release_queued(void)
{
 unsigned k;
 pthread_mutex_lock(&ack_lock);
 for(k=0;k<ack_count;k++) {
  unsigned i=(ack_head+k)%AV_ACK_SLOTS;
  if(ack_q[i].state==ACK_QUEUED)ack_q[i].state=ACK_READY;
 }
 pthread_mutex_unlock(&ack_lock);
}
/* 1 = the oldest entry may be acked now (it is removed). force_all: everything goes
 * (stream stop). *forced_age_ms = its age when the safety timeout released it, else 0. */
int av_ack_take(int force_all,unsigned long *forced_age_ms)
{
 int go=0;unsigned long now,age;
 *forced_age_ms=0;
 pthread_mutex_lock(&ack_lock);
 if(ack_extra) {ack_extra--;ack_st.acked++;go=1;}
 else if(ack_count) {
  unsigned i=ack_head;now=ack_now_ms();age=now-ack_q[i].t_ms;
  if(ack_q[i].state==ACK_READY)go=1;
#ifndef CICAA_HOST_TEST
  else if(ack_q[i].state==ACK_RING && av_ring_consumed(ack_q[i].end))go=1;
#else
  else if(ack_q[i].state==ACK_RING)go=1;
#endif
  else if(force_all) {go=1;ack_st.flushed++;}
  else if(age>AV_ACK_MAX_MS) {go=1;ack_st.forced++;*forced_age_ms=age;}
  if(go) {
   ack_st.acked++;ack_st.delay_sum_ms+=age;if(age>ack_st.delay_max_ms)ack_st.delay_max_ms=age;
   memset(&ack_q[i],0,sizeof ack_q[i]);ack_head=(ack_head+1)%AV_ACK_SLOTS;ack_count--;
  }
 }
 pthread_mutex_unlock(&ack_lock);
 return go;
}
void av_ack_get_stats(av_ack_stats *s)
{
 unsigned k;unsigned long unread=0;
 pthread_mutex_lock(&ack_lock);
 *s=ack_st;s->pending=ack_count;s->ring_unread_aus=0;
 for(k=0;k<ack_count;k++)if(ack_q[(ack_head+k)%AV_ACK_SLOTS].state==ACK_RING)s->ring_unread_aus++;
 ack_st.delay_sum_ms=0;ack_st.delay_max_ms=0;ack_st.max_pending=ack_count;   /* per report */
 pthread_mutex_unlock(&ack_lock);
#ifndef CICAA_HOST_TEST
 if(av_ring_unread(&unread))s->ring_unread_kb=unread/1024;
#endif
}
void av_fail(const char *why) {
 pthread_mutex_lock(&lock); error=1; pthread_cond_broadcast(&ready); pthread_mutex_unlock(&lock);
 if(logger) logger("V13 ADAPTER_ERROR %s",why);
}
static size_t startcode(const unsigned char *p,size_t n,size_t i,size_t *prefix) {
 for(;i+2<n;i++) if(p[i]==0 && p[i+1]==0) {
  if(p[i+2]==1) {*prefix=3;return i;}
  if(i+3<n && p[i+2]==0 && p[i+3]==1) {*prefix=4;return i;}
 }
 *prefix=0;return n;
}
int av_open(aa_log_fn log,unsigned w,unsigned h) {
 pthread_mutex_lock(&lock);
 if(opened || native_live || !w || !h || w>4096 || h>2160) {pthread_mutex_unlock(&lock);return -1;}
 logger=log; width=w; height=h; head=count=0; nsps=npps=0; error=0; need_idr=1; opened=1;
 pthread_mutex_unlock(&lock);
#ifndef CICAA_HOST_TEST
  if(av_native_start(log,width,height)) {av_fail("native start unavailable");av_close();return -1;}
  native_live=1;
#endif
 if(log)log("V13 adapter OPEN %ux%u: Annex-B -> avcC / length4, max queue=%u",w,h,AV_SLOTS);
 return 0;
}
int av_push(int id,const unsigned char *in,size_t n) { return av_push_own(id,0,in,n); }
int av_push_own(int id,unsigned char **own,const unsigned char *in,size_t n) {
 size_t first=0,last=0;int fits=own && *own; /* all NALs to keep have a 4-byte start code and follow each other */
 unsigned char tsps[AV_PARAM],tpps[AV_PARAM]; size_t sn,pn,off,prefix,pos,next,np,len,total=0;
 uint64_t pts=0; int changed=0,saw_params=0,vcl=0,idr=0,rc=-1; av_packet config={0},frame={0};
 if(!in || (id!=0 && id!=1) || n>AV_LIMIT) return -1;
 off=id==0?8:0;if(n<=off)return -1;
 if(id==0) {size_t j;for(j=0;j<8;j++)pts=(pts<<8)|in[j];}
 in+=off;n-=off;
 pthread_mutex_lock(&lock);
 if(!opened || error)goto done;
 sn=nsps;pn=npps;memcpy(tsps,sps,sn);memcpy(tpps,pps,pn);
 pos=startcode(in,n,0,&prefix);if(pos==n)goto done;
 {size_t j;for(j=0;j<pos;j++)if(in[j])goto done;}
 /* Validate whole message and stage parameter changes before touching queue. */
 while(pos<n) {
  size_t begin=pos+prefix;unsigned type;
  next=startcode(in,n,begin,&np);len=next-begin;
  while(len && in[begin+len-1]==0)len--;
  if(!len || (in[begin]&0x80))goto done;
  type=in[begin]&31;if(!type || type>23)goto done;
  if(type==7 || type==8) {
   saw_params=1;
   if(len>AV_PARAM || len<(type==7?4u:2u))goto done;
   if(type==7) {if(sn!=len || memcmp(tsps,in+begin,len))changed=1;memcpy(tsps,in+begin,len);sn=len;}
   else {if(pn!=len || memcmp(tpps,in+begin,len))changed=1;memcpy(tpps,in+begin,len);pn=len;}
  } else {
   if(len>AV_LIMIT-4 || total>AV_LIMIT-4-len)goto done;
   total+=4+len;
   if(prefix!=4 || (last && pos!=last))fits=0;
   if(!last)first=pos;
   last=begin+len;
   if(type>=1 && type<=5)vcl=1;
   if(type==5)idr=1;
  }
  pos=next;prefix=np;
 }
 if(!vcl && (total || !saw_params))goto done; /* never ACK and discard a standalone SEI/AUD */
 if(vcl && (!sn || !pn || ((need_idr || changed) && !idr)))goto done;
 if(id==1 && vcl)goto done; /* untimestamped media cannot acquire an invented PTS */
 if(changed && sn && pn) {
  config.size=11+sn+pn;config.data=malloc(config.size);if(!config.data)goto done;config.kind=AV_CONFIG;
  config.data[0]=1;memcpy(config.data+1,tsps+1,3);config.data[4]=0xff;config.data[5]=0xe1;
  config.data[6]=(unsigned char)(sn>>8);config.data[7]=(unsigned char)sn;memcpy(config.data+8,tsps,sn);
  config.data[8+sn]=1;config.data[9+sn]=(unsigned char)(pn>>8);config.data[10+sn]=(unsigned char)pn;
  memcpy(config.data+11+sn,tpps,pn);
 }
 if(vcl) {
  size_t used=0;frame.size=total;frame.kind=AV_FRAME;frame.pts=pts;
  if(fits && !drop_mode && last-first==total && ((uintptr_t)(in+first)&7)==0) {   /* the pictures stay where they are, only the start codes change */
   unsigned char *w=*own+(in-*own)+first,*e=w+total;
   if(count+(config.data?1:0)+1>AV_SLOTS)goto done;
   frame.data=w;frame.base=*own;*own=0;
   pos=first;prefix=4;
   while(w<e) {
    next=startcode(in,n,pos+4,&np);len=next-pos-4;while(len && in[pos+4+len-1]==0)len--;
    w[0]=(unsigned char)(len>>24);w[1]=(unsigned char)(len>>16);w[2]=(unsigned char)(len>>8);w[3]=(unsigned char)len;
    w+=4+len;pos=next;
   }
  } else {
  frame.data=malloc(total);if(!frame.data)goto done;
  pos=startcode(in,n,0,&prefix);
  while(pos<n) {
   size_t begin=pos+prefix;unsigned type=in[begin]&31;
   next=startcode(in,n,begin,&np);len=next-begin;while(len && in[begin+len-1]==0)len--;
   if(type!=7 && type!=8) {
    frame.data[used++]=(unsigned char)(len>>24);frame.data[used++]=(unsigned char)(len>>16);
    frame.data[used++]=(unsigned char)(len>>8);frame.data[used++]=(unsigned char)len;
    memcpy(frame.data+used,in+begin,len);used+=len;
   }
   pos=next;prefix=np;
  }
  }
 }
 if(drop_mode) {
  memcpy(sps,tsps,sn);nsps=sn;memcpy(pps,tpps,pn);npps=pn;
  if(frame.data)need_idr=0;
  ack_add(ACK_READY);
  rc=0;goto done; /* frees config/frame */
 }
 if(count+(config.data?1:0)+(frame.data?1:0)>AV_SLOTS)goto done;
 memcpy(sps,tsps,sn);nsps=sn;memcpy(pps,tpps,pn);npps=pn;
 if(changed)need_idr=1;
 if(config.data) {queue[(head+count++)%AV_SLOTS]=config;config.data=0;}
 if(frame.data) {frame.ack=ack_add(ACK_QUEUED);queue[(head+count++)%AV_SLOTS]=frame;frame.data=0;frame.base=0;need_idr=0;}
 else ack_add(ACK_READY);
 pthread_cond_broadcast(&ready);rc=0;
done:
 av_packet_free(&config);av_packet_free(&frame);
 pthread_mutex_unlock(&lock);return rc;
}
int av_take(av_packet *p,int wait) {
 memset(p,0,sizeof *p);pthread_mutex_lock(&lock);
 while(wait && opened && !error && !count)pthread_cond_wait(&ready,&lock);
 if(!opened || error || !count) {pthread_mutex_unlock(&lock);return 0;}
 *p=queue[head];memset(&queue[head],0,sizeof queue[head]);head=(head+1)%AV_SLOTS;count--;
 pthread_mutex_unlock(&lock);return 1;
}
int av_failed(void) {
 int failed;pthread_mutex_lock(&lock);failed=opened && error;pthread_mutex_unlock(&lock);return failed;
}
void av_close(void) {
 pthread_mutex_lock(&lock);opened=0;pthread_cond_broadcast(&ready);pthread_mutex_unlock(&lock);
#ifndef CICAA_HOST_TEST
 if(native_live) {if(av_native_stop()) {av_fail("native stop did not finish; resources retained");return;}native_live=0;}
#endif
 pthread_mutex_lock(&lock);
 while(count) {av_packet_free(&queue[head]);head=(head+1)%AV_SLOTS;count--;}
 nsps=npps=0;pthread_mutex_unlock(&lock);
 ack_release_queued();   /* full2: their ACKs go out now (never lost) */
}
