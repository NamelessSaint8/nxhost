#pragma once
#include "dm.h"
#include <time.h>

// DM_MEDIA_TIMING=1 measures teardown on the same CLOCK_MONOTONIC timeline as the Android present trace.
// Read at use so a console command can arm it just before the movie ends. A single line records both boundaries.
static inline uint64_t media_clock_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
static inline uint64_t media_timing_begin(void) {
    const char *enabled = getenv("DM_MEDIA_TIMING");
    return enabled && atoi(enabled) ? media_clock_ns() : 0;
}
static inline void media_timing_end(uint64_t begin, const char *op, const void *object, int id) {
    if (!begin) return;
    uint64_t end = media_clock_ns(), tid = 0;
    pthread_threadid_np(pthread_self(), &tid);
    LOG("[media-timing] op=%s object=%p id=%d tid=%llu begin_ns=%llu end_ns=%llu", op, object, id,
        (unsigned long long)tid, (unsigned long long)begin, (unsigned long long)end);
}
