/* ithread for the DM642 build: the decoder runs single-threaded inside the BMW video task
 * (create with u4_num_cores = 1), so no thread is ever started. Mutexes and conditions are
 * no-ops; creating a thread fails. Our own file (libavc's ithread.c wraps pthreads). */
#include <stddef.h>
#include "ih264_typedefs.h"
#include "ithread.h"

UWORD32 ithread_get_handle_size(void) { return 4; }
UWORD32 ithread_get_mutex_lock_size(void) { return 4; }
WORD32 ithread_create(void *thread_handle, void *attribute, void *strt, void *argument)
{ (void)thread_handle; (void)attribute; (void)strt; (void)argument; return -1; }
WORD32 ithread_join(void *thread_handle, void **val_ptr) { (void)thread_handle; (void)val_ptr; return 0; }
WORD32 ithread_get_mutex_struct_size(void) { return 4; }
WORD32 ithread_mutex_init(void *mutex) { (void)mutex; return 0; }
WORD32 ithread_mutex_destroy(void *mutex) { (void)mutex; return 0; }
WORD32 ithread_mutex_lock(void *mutex) { (void)mutex; return 0; }
WORD32 ithread_mutex_unlock(void *mutex) { (void)mutex; return 0; }
void ithread_yield(void) { }
void ithread_sleep(UWORD32 u4_time) { (void)u4_time; }
void ithread_msleep(UWORD32 u4_time_ms) { (void)u4_time_ms; }
void ithread_usleep(UWORD32 u4_time_us) { (void)u4_time_us; }
UWORD32 ithread_get_sem_struct_size(void) { return 4; }
WORD32 ithread_sem_init(void *sem, WORD32 pshared, UWORD32 value) { (void)sem; (void)pshared; (void)value; return 0; }
WORD32 ithread_sem_post(void *sem) { (void)sem; return 0; }
WORD32 ithread_sem_wait(void *sem) { (void)sem; return 0; }
WORD32 ithread_sem_destroy(void *sem) { (void)sem; return 0; }
WORD32 ithread_get_cond_struct_size(void) { return 4; }
WORD32 ithread_set_affinity(WORD32 core_id) { (void)core_id; return 0; }
void ithread_set_name(CHAR *pc_thread_name) { (void)pc_thread_name; }
WORD32 ithread_cond_init(void *cond) { (void)cond; return 0; }
WORD32 ithread_cond_destroy(void *cond) { (void)cond; return 0; }
WORD32 ithread_cond_wait(void *cond, void *mutex) { (void)cond; (void)mutex; return 0; }
WORD32 ithread_cond_signal(void *cond) { (void)cond; return 0; }
