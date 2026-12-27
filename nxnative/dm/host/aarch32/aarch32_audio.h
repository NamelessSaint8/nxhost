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

// The open output at a guest address, and an event poll on it: 1 while a played buffer waits for the game.
void *dm_a32_audio_output(struct dm_a32_audio *audio, uint32_t guest_address);
int dm_a32_audio_poll_released(void *output);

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
int dm_a32_audio_host_has_released(void *output);

#ifdef __cplusplus
}
#endif
