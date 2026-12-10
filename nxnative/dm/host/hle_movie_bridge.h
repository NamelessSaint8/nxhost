#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef DM_AARCH32_BOOT
#define DM_MOVIE_BRIDGE_API
#else
#define DM_MOVIE_BRIDGE_API static
#endif

#define DM_MOVIE_INPUT_COUNT 4
#define DM_MOVIE_INPUT_CAPACITY (4u << 20)

struct dm_movie_bridge;
struct dm_movie_blob { const void *data; size_t size; };
struct dm_movie_config {
    int width, height, channels, rate;
    struct dm_movie_blob csd[2], avcc;
};

// A nonzero deadline uses the host monotonic clock. Event -1 cancels all
// outstanding notifications. The receiver must defer running guest code.
DM_MOVIE_BRIDGE_API struct dm_movie_bridge *dm_movie_bridge_create(int type, int format, int mode, void *inputs,
                                              void (*event)(void *, int, uint64_t), void *opaque);
DM_MOVIE_BRIDGE_API void dm_movie_bridge_destroy(struct dm_movie_bridge *movie);
DM_MOVIE_BRIDGE_API int dm_movie_bridge_configure(struct dm_movie_bridge *movie, const struct dm_movie_config *config);
DM_MOVIE_BRIDGE_API int dm_movie_bridge_start(struct dm_movie_bridge *movie);
DM_MOVIE_BRIDGE_API int dm_movie_bridge_stop(struct dm_movie_bridge *movie);
DM_MOVIE_BRIDGE_API int dm_movie_bridge_reset(struct dm_movie_bridge *movie);
DM_MOVIE_BRIDGE_API int dm_movie_bridge_flush(struct dm_movie_bridge *movie);
DM_MOVIE_BRIDGE_API int dm_movie_bridge_acquire_input(struct dm_movie_bridge *movie, int *index, int *remaining);
DM_MOVIE_BRIDGE_API int dm_movie_bridge_send_input(struct dm_movie_bridge *movie, int index, int offset, int size,
                               int64_t pts, uint32_t flags);
DM_MOVIE_BRIDGE_API int dm_movie_bridge_acquire_output(struct dm_movie_bridge *movie, int *index, int64_t *pts,
                                   uint32_t *flags, int *remaining);
DM_MOVIE_BRIDGE_API int dm_movie_bridge_output_size(struct dm_movie_bridge *movie, int *size, int *mode);
DM_MOVIE_BRIDGE_API int dm_movie_bridge_output(struct dm_movie_bridge *movie, int index, void *data, size_t capacity,
                           void *sync, size_t *written);
DM_MOVIE_BRIDGE_API int dm_movie_bridge_release_output(struct dm_movie_bridge *movie, int index);
DM_MOVIE_BRIDGE_API void dm_movie_bridge_format(struct dm_movie_bridge *movie, void *data,
                            void (*set_int)(void *, const char *, int),
                            void (*set_rect)(void *, const char *, int, int, int, int));
