#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct dm_a32_audio;
struct dm_a32_cpu;

struct dm_a32_audio *dm_a32_audio_create(void);
void dm_a32_audio_destroy(struct dm_a32_audio *audio);
int dm_a32_audio_supports(const char *symbol);
// Returns 1 when handled, 0 for another SDK function, or -1 for invalid guest state.
int dm_a32_audio_dispatch(struct dm_a32_audio *audio, struct dm_a32_cpu *cpu,
                          const char *symbol, uint32_t regs[16]);

// Native output consumes this stable host descriptor asynchronously until release or close.
struct dm_a32_audio_host_buffer {
    void *ptr;
    uint64_t cap, size;
};

void *dm_a32_audio_host_open(unsigned channels);
uint32_t dm_a32_audio_host_start(void *output);
void dm_a32_audio_host_stop(void *output);
void dm_a32_audio_host_close(void *output);
int dm_a32_audio_host_append(void *output, struct dm_a32_audio_host_buffer *buffer);
struct dm_a32_audio_host_buffer *dm_a32_audio_host_release(void *output);
uint32_t dm_a32_audio_host_state(void *output);

#ifdef __cplusplus
}
#endif
