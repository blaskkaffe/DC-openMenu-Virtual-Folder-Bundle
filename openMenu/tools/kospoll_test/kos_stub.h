/* What KallistiOS's poll.c needs, on pthreads. */
#pragma once
#include <sys/queue.h>
#define POLLRDNORM 1
#define POLLWRNORM 4
#define POLLNVAL 0x20
#define POLLERR 0x40
#define POLLHUP 0x80
typedef unsigned nfds_t;
struct pollfd {
    int fd;
    short events, revents;
};
typedef pthread_mutex_t mutex_t;
typedef pthread_cond_t condvar_t;
typedef struct {
    short (*poll)(void*, short);
} vfs_handler_t;
#define MUTEX_INITIALIZER PTHREAD_MUTEX_INITIALIZER
#define COND_INITIALIZER PTHREAD_COND_INITIALIZER
#define mutex_lock_irqsafe pthread_mutex_lock
#define mutex_unlock pthread_mutex_unlock
#define cond_signal pthread_cond_signal
#define irq_inside_int() 0
vfs_handler_t* fs_get_handler(int fd);
void* fs_get_handle(int fd);
static int
cond_wait_timed(condvar_t* c, mutex_t* m, int ms) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += ms % 1000 * 1000000L;
    t.tv_sec += ms / 1000 + t.tv_nsec / 1000000000L;
    t.tv_nsec %= 1000000000L;
    return pthread_cond_timedwait(c, m, &t);
}
