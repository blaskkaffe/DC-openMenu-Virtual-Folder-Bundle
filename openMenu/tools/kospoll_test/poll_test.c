/* KallistiOS's poll() on this computer, with threads that do what its network does: one receives (socket locked, then __poll_event_trigger()),
 * others poll (poll()'s own lock, then the socket's). KOS 2.2.2 as it is stops for ever; with docker/kos_patch/poll_deadlock.patch it goes on.
 * Built by run.sh. */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "kos_stub.h"
#include POLL_C

static pthread_mutex_t sock = PTHREAD_MUTEX_INITIALIZER;
static volatile int ready;
static volatile long polled, received, missed;

static short
sock_poll(void* h, short events) {
    (void)h;
    pthread_mutex_lock(&sock);
    short r = ready ? POLLRDNORM : 0;
    usleep(1);
    pthread_mutex_unlock(&sock);
    return r & events;
}
static vfs_handler_t handler = {sock_poll};
vfs_handler_t*
fs_get_handler(int fd) {
    return fd == 3 ? &handler : NULL;
}
void*
fs_get_handle(int fd) {
    return fd == 3 ? &sock : NULL;
}

static void*
receiver(void* a) {
    (void)a;
    for (;;) {
        pthread_mutex_lock(&sock);
        ready = 1;
        usleep(1);
        __poll_event_trigger(3, POLLRDNORM);
        received++;
        pthread_mutex_unlock(&sock);
        usleep(rand() % 60);
    }
    return a;
}
static void*
reader(void* a) {
    for (;;) {
        struct pollfd p = {3, POLLRDNORM, 0};
        const int r = poll(&p, 1, 200);
        if (r == 1 && p.revents == POLLRDNORM) {
            pthread_mutex_lock(&sock);
            ready = 0;
            pthread_mutex_unlock(&sock);
        } else {
            missed++; /* something comes all the time: 200 ms without it is a lost wake-up */
        }
        polled++;
    }
    return a;
}

int
main(void) {
    pthread_t t;
    struct pollfd bad = {9, POLLRDNORM, 0}, none = {3, POLLRDNORM, 0};
    if (poll(&bad, 1, 0) != 1 || bad.revents != POLLNVAL || poll(&none, 1, 0) != 0 || poll(&none, 1, 20) != 0 || none.revents) {
        puts("wrong answers");
        return 1;
    }
    pthread_create(&t, NULL, receiver, NULL);
    pthread_create(&t, NULL, reader, NULL);
    pthread_create(&t, NULL, reader, NULL);
    long last = -1;
    for (int s = 0; s < 8; s++) {
        sleep(1);
        if (polled == last) {
            printf("stopped for ever after %ld polls\n", last);
            return 1;
        }
        last = polled;
    }
    printf("%ld polls, %ld packets, %ld missed\n", polled, received, missed);
    return missed != 0;
}
