// Waiting on a condition with a time limit: wut's condition variables have been seen to lose a wake-up (the stream's
// "more data" while the decoder waited: the song never started, now and then). Every wait in the app is in a loop that
// checks its condition again, so waking every so often costs nothing and recovers from a lost one.
#ifndef SYNC_H
#define SYNC_H
#include <pthread.h>
#include <sys/time.h>
#include <time.h>

static inline void cond_wait_ms(pthread_cond_t *cond, pthread_mutex_t *lock, int ms)
{
    struct timeval now;
    gettimeofday(&now, NULL);
    struct timespec until;
    long ns = now.tv_usec * 1000L + (long)ms * 1000000L;
    until.tv_sec = now.tv_sec + ns / 1000000000L;
    until.tv_nsec = ns % 1000000000L;
    pthread_cond_timedwait(cond, lock, &until);
}

#endif
