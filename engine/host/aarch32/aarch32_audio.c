#include "aarch32_audio.h"

#include "aarch32_cpu.h"

#include <stdlib.h>
#include <string.h>

enum {
    AUDIO_OUT_SIZE = 0x148,
    AUDIO_BUFFER_SIZE = 0x28,
    AUDIO_OUT_LIMIT = 8,
    AUDIO_PENDING_LIMIT = 64,
    AUDIO_MAX_BLOCK = 1024 * 1024,
    AUDIO_MAX_TOTAL = 8 * 1024 * 1024,
    AUDIO_RATE = 48000,
    AUDIO_PCM16 = 2,
    AUDIO_STOPPED = 1,
    AUDIO_OPEN_FAILED = 0x2a2,
};

enum audio_call {
    AUDIO_UNSUPPORTED,
    AUDIO_OPEN,
    AUDIO_START,
    AUDIO_STOP,
    AUDIO_CLOSE,
    AUDIO_APPEND,
    AUDIO_RELEASE,
    AUDIO_STATE,
};

static const char *const symbols[] = {
    [AUDIO_OPEN] = "_ZN2nn5audio19OpenDefaultAudioOutEPNS0_8AudioOutERKNS0_17AudioOutParameterE",
    [AUDIO_START] = "_ZN2nn5audio13StartAudioOutEPNS0_8AudioOutE",
    [AUDIO_STOP] = "_ZN2nn5audio12StopAudioOutEPNS0_8AudioOutE",
    [AUDIO_CLOSE] = "_ZN2nn5audio13CloseAudioOutEPNS0_8AudioOutE",
    [AUDIO_APPEND] = "_ZN2nn5audio20AppendAudioOutBufferEPNS0_8AudioOutEPNS0_14AudioOutBufferE",
    [AUDIO_RELEASE] = "_ZN2nn5audio25GetReleasedAudioOutBufferEPNS0_8AudioOutE",
    [AUDIO_STATE] = "_ZN2nn5audio16GetAudioOutStateEPKNS0_8AudioOutE",
};

struct audio_block {
    struct dm_a32_audio_host_buffer host;
    uint32_t guest_descriptor;
    unsigned char samples[];
};

struct audio_output {
    uint32_t guest_address;
    unsigned channels;
    void *host;
    struct audio_block *blocks[AUDIO_PENDING_LIMIT];
};

struct dm_a32_audio {
    struct audio_output outputs[AUDIO_OUT_LIMIT];
    size_t copied_bytes;
};

static enum audio_call audio_lookup(const char *symbol)
{
    if (symbol)
        for (unsigned i = AUDIO_OPEN; i < sizeof symbols / sizeof symbols[0]; ++i)
            if (!strcmp(symbol, symbols[i])) return (enum audio_call)i;
    return AUDIO_UNSUPPORTED;
}

int dm_a32_audio_supports(const char *symbol)
{
    return audio_lookup(symbol) != AUDIO_UNSUPPORTED;
}

struct dm_a32_audio *dm_a32_audio_create(void)
{
    return calloc(1, sizeof(struct dm_a32_audio));
}

static void free_block(struct dm_a32_audio *audio, struct audio_block **slot)
{
    if (!*slot) return;
    audio->copied_bytes -= (size_t)(*slot)->host.size;
    free(*slot);
    *slot = NULL;
}

static void close_output(struct dm_a32_audio *audio, struct audio_output *output)
{
    dm_a32_audio_host_close(output->host);
    for (unsigned i = 0; i < AUDIO_PENDING_LIMIT; ++i)
        free_block(audio, &output->blocks[i]);
    memset(output, 0, sizeof *output);
}

void dm_a32_audio_destroy(struct dm_a32_audio *audio)
{
    if (!audio) return;
    for (unsigned i = 0; i < AUDIO_OUT_LIMIT; ++i)
        if (audio->outputs[i].host) close_output(audio, &audio->outputs[i]);
    free(audio);
}

static struct audio_output *find_output(struct dm_a32_audio *audio, uint32_t address)
{
    if (address)
        for (unsigned i = 0; i < AUDIO_OUT_LIMIT; ++i)
            if (audio->outputs[i].guest_address == address) return &audio->outputs[i];
    return NULL;
}

void *dm_a32_audio_output(struct dm_a32_audio *audio, uint32_t guest_address)
{
    return find_output(audio, guest_address);
}

int dm_a32_audio_poll_released(void *opaque)
{
    const struct audio_output *output = opaque;   // a closed output keeps its slot, with no host
    return output && output->host && dm_a32_audio_host_has_released(output->host);
}

static struct audio_output *adopt_output(struct dm_a32_audio *audio, struct dm_a32_cpu *cpu,
                                         uint32_t address)
{
    uint32_t header[4];
    if (!address || (address & 3) || dm_a32_cpu_read(cpu, address, header, sizeof header))
        return NULL;
    unsigned channels = header[1] & UINT16_MAX;
    if (!channels) channels = 2;
    if (channels > 8) return NULL;
    struct audio_output *output = NULL;
    for (unsigned i = 0; i < AUDIO_OUT_LIMIT; ++i) {
        if (!audio->outputs[i].host) {
            output = &audio->outputs[i];
            break;
        }
    }
    if (!output || !(output->host = dm_a32_audio_host_open(channels))) return NULL;
    output->guest_address = address;
    output->channels = channels;
    dm_a32_audio_host_start(output->host);
    return output;
}

static int open_output(struct dm_a32_audio *audio, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    uint32_t address = regs[0], parameters[2];
    if (!address || (address & 3) || !regs[1] || (regs[1] & 3) ||
        !dm_a32_cpu_writable_span(cpu, address, AUDIO_OUT_SIZE) ||
        dm_a32_cpu_read(cpu, regs[1], parameters, sizeof parameters)) return -1;

    regs[0] = AUDIO_OPEN_FAILED;
    unsigned channels = parameters[1] & UINT16_MAX;
    if (!channels) channels = 2;
    if ((parameters[0] && parameters[0] != AUDIO_RATE) || channels > 8 ||
        find_output(audio, address)) return 1;

    struct audio_output *output = NULL;
    for (unsigned i = 0; i < AUDIO_OUT_LIMIT; ++i) {
        if (!audio->outputs[i].host) {
            output = &audio->outputs[i];
            break;
        }
    }
    if (!output) return 1;
    void *host = dm_a32_audio_host_open(channels);
    if (!host) return 1;

    // The title's SDK can still read the format and name from its AudioOut.
    const struct {
        uint32_t rate, channels, format, state;
        char name[0x100];
    } header = {AUDIO_RATE, channels, AUDIO_PCM16, AUDIO_STOPPED, "DeviceOut"};
    const uint32_t reserved[2] = {0, 0};
    if (dm_a32_cpu_write(cpu, address, &header, sizeof header) ||
        dm_a32_cpu_write(cpu, address + 0x140, reserved, sizeof reserved)) {
        dm_a32_audio_host_close(host);
        return -1;
    }
    output->guest_address = address;
    output->channels = channels;
    output->host = host;
    regs[0] = 0;
    return 1;
}

static int append_block(struct dm_a32_audio *audio, struct audio_output *output,
                        struct dm_a32_cpu *cpu, uint32_t address)
{
    uint32_t words[AUDIO_BUFFER_SIZE / sizeof(uint32_t)];
    if (!address || (address & 3) || dm_a32_cpu_read(cpu, address, words, sizeof words))
        return -1;
    // Three pointer/size fields start at +8, +0x10 and +0x18. The
    // AArch32 SDK stores the low 32 bits and clears the adjacent words.
    uint32_t pcm = words[2], capacity = words[4], size = words[6];
    if (words[3] || words[5] || words[7] || size > capacity ||
        size % (2 * output->channels) || size > AUDIO_MAX_BLOCK ||
        size > AUDIO_MAX_TOTAL - audio->copied_bytes || (size && !pcm)) return 0;

    struct audio_block **slot = NULL;
    for (unsigned i = 0; i < AUDIO_PENDING_LIMIT; ++i) {
        struct audio_block **candidate = &output->blocks[i];
        if (*candidate && (*candidate)->guest_descriptor == address) return 0;
        if (!*candidate && !slot) slot = candidate;
    }
    if (!slot) return 0;

    struct audio_block *block = malloc(sizeof *block + size);
    if (!block) return 0;
    block->guest_descriptor = address;
    block->host = (struct dm_a32_audio_host_buffer){size ? block->samples : NULL, size, size};
    if ((size && dm_a32_cpu_read(cpu, pcm, block->samples, size)) ||
        !dm_a32_audio_host_append(output->host, &block->host)) {
        free(block);
        return 0;
    }
    *slot = block;
    audio->copied_bytes += size;
    return 1;
}

static int release_block(struct dm_a32_audio *audio, struct audio_output *output,
                         uint32_t *guest_descriptor)
{
    *guest_descriptor = 0;
    struct dm_a32_audio_host_buffer *released = dm_a32_audio_host_release(output->host);
    if (!released) return 1;
    for (unsigned i = 0; i < AUDIO_PENDING_LIMIT; ++i) {
        struct audio_block **slot = &output->blocks[i];
        if (*slot && &(*slot)->host == released) {
            *guest_descriptor = (*slot)->guest_descriptor;
            free_block(audio, slot);
            return 1;
        }
    }
    return -1;
}

int dm_a32_audio_dispatch(struct dm_a32_audio *audio, struct dm_a32_cpu *cpu,
                          const char *symbol, uint32_t regs[16])
{
    enum audio_call call = audio_lookup(symbol);
    if (call == AUDIO_UNSUPPORTED) return 0;
    if (!audio || !cpu || !regs) return -1;
    if (call == AUDIO_OPEN) return open_output(audio, cpu, regs);

    struct audio_output *output = find_output(audio, regs[0]);
    if (!output && call == AUDIO_APPEND) output = adopt_output(audio, cpu, regs[0]);
    if (!output) return -1;
    switch (call) {
    case AUDIO_START:
        regs[0] = dm_a32_audio_host_start(output->host);
        return 1;
    case AUDIO_STOP:
        dm_a32_audio_host_stop(output->host);
        return 1;
    case AUDIO_CLOSE: {
        const uint32_t state = AUDIO_STOPPED;
        uint32_t address = output->guest_address;
        close_output(audio, output);
        return dm_a32_cpu_write(cpu, address + 0xc, &state, sizeof state) ? -1 : 1;
    }
    case AUDIO_APPEND: {
        int result = append_block(audio, output, cpu, regs[1]);
        if (result < 0) return result;
        regs[0] = (uint32_t)result;
        return 1;
    }
    case AUDIO_RELEASE:
        return release_block(audio, output, &regs[0]);
    case AUDIO_STATE:
        regs[0] = dm_a32_audio_host_state(output->host);
        return 1;
    default:
        return -1;
    }
}
