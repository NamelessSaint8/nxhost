#include "../aarch32/aarch32_audio.h"
#include "../aarch32/aarch32_cpu.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { GUEST_BASE = 0x1000, OUT = 0x1034, PARAM = 0x1200, BUF = 0x1300, PCM = 0x4000 };

struct dm_a32_cpu {
    unsigned char memory[0x4000];
};

static unsigned char *span(struct dm_a32_cpu *cpu, uint32_t address, size_t size)
{
    if (address < GUEST_BASE) return NULL;
    size_t start = address - GUEST_BASE;
    if (start > sizeof cpu->memory || size > sizeof cpu->memory - start) return NULL;
    return cpu->memory + start;
}

int dm_a32_cpu_read(void *cpu, uint32_t address, void *out, size_t size)
{
    const void *src = span(cpu, address, size);
    if (!src) return -1;
    memcpy(out, src, size);
    return 0;
}

int dm_a32_cpu_write(void *cpu, uint32_t address, const void *in, size_t size)
{
    void *dst = span(cpu, address, size);
    if (!dst) return -1;
    memcpy(dst, in, size);
    return 0;
}

void *dm_a32_cpu_writable_span(struct dm_a32_cpu *cpu, uint32_t address, size_t size)
{
    return span(cpu, address, size);
}

static struct {
    unsigned channels;
    unsigned head, tail, played;
    int open, fail, refuse_append, closes;
    uint32_t state;
    struct dm_a32_audio_host_buffer *queue[64];
} host;

void *dm_a32_audio_host_open(unsigned channels)
{
    assert(!host.open);
    if (host.fail) return NULL;
    host.open = 1;
    host.channels = channels;
    host.state = 1;
    return &host;
}

uint32_t dm_a32_audio_host_start(void *output)
{
    assert(output == &host && host.open);
    host.state = 0;
    return 0;
}

void dm_a32_audio_host_stop(void *output)
{
    assert(output == &host && host.open);
    if (!host.state) host.played = host.tail;
    host.state = 1;
}

void dm_a32_audio_host_close(void *output)
{
    assert(output == &host && host.open);
    for (unsigned i = host.head; i < host.tail; ++i) {
        const struct dm_a32_audio_host_buffer *block = host.queue[i % 64];
        assert(block && block->size && ((const unsigned char *)block->ptr)[0] == 0x42);
    }
    host.open = 0;
    host.head = host.tail = host.played = 0;
    ++host.closes;
}

int dm_a32_audio_host_append(void *output, struct dm_a32_audio_host_buffer *buffer)
{
    assert(output == &host && host.open && host.tail - host.head < 64);
    if (host.refuse_append) return 0;
    host.queue[host.tail++ % 64] = buffer;
    return 1;
}

struct dm_a32_audio_host_buffer *dm_a32_audio_host_release(void *output)
{
    assert(output == &host && host.open);
    return host.played == host.head ? NULL : host.queue[host.head++ % 64];
}

uint32_t dm_a32_audio_host_state(void *output)
{
    assert(output == &host && host.open);
    return host.state;
}

int dm_a32_audio_host_has_released(void *output)
{
    assert(output == &host && host.open);
    return host.played != host.head;
}

static const char open_name[] = "_ZN2nn5audio19OpenDefaultAudioOutEPNS0_8AudioOutERKNS0_17AudioOutParameterE";
static const char start_name[] = "_ZN2nn5audio13StartAudioOutEPNS0_8AudioOutE";
static const char stop_name[] = "_ZN2nn5audio12StopAudioOutEPNS0_8AudioOutE";
static const char close_name[] = "_ZN2nn5audio13CloseAudioOutEPNS0_8AudioOutE";
static const char append_name[] = "_ZN2nn5audio20AppendAudioOutBufferEPNS0_8AudioOutEPNS0_14AudioOutBufferE";
static const char release_name[] = "_ZN2nn5audio25GetReleasedAudioOutBufferEPNS0_8AudioOutE";
static const char state_name[] = "_ZN2nn5audio16GetAudioOutStateEPKNS0_8AudioOutE";

static uint32_t dispatch(struct dm_a32_audio *audio, struct dm_a32_cpu *cpu,
                         const char *name, uint32_t output, uint32_t argument, int expected)
{
    uint32_t regs[16] = {output, argument};
    assert(dm_a32_audio_dispatch(audio, cpu, name, regs) == expected);
    return regs[0];
}

static void describe(struct dm_a32_cpu *cpu, uint32_t descriptor, uint32_t pcm,
                     uint32_t capacity, uint32_t size)
{
    const uint32_t words[10] = {0, 0, pcm, 0, capacity, 0, size};
    assert(!dm_a32_cpu_write(cpu, descriptor, words, sizeof words));
}

int main(void)
{
    struct dm_a32_cpu cpu = {0};
    struct dm_a32_audio *audio = dm_a32_audio_create();
    assert(audio);
    const uint32_t parameters[2] = {48000, 0xcafe0002};
    assert(!dm_a32_cpu_write(&cpu, PARAM, parameters, sizeof parameters));
    assert(dm_a32_audio_supports(open_name) && dm_a32_audio_supports(release_name));
    assert(!dm_a32_audio_supports("_ZN2nn5audio21SetAudioOutBufferInfoEPNS0_14AudioOutBufferEPvjj"));
    assert(!dm_a32_audio_supports(NULL));
    assert(dispatch(audio, &cpu, "other", OUT, 0, 0) == OUT);
    assert(dispatch(audio, &cpu, open_name, 0x4ffc, PARAM, -1) == 0x4ffc);

    host.fail = 1;
    assert(dispatch(audio, &cpu, open_name, OUT, PARAM, 1) && !host.open);
    host.fail = 0;
    assert(!dispatch(audio, &cpu, open_name, OUT, PARAM, 1));
    const uint32_t expected_header[] = {48000, 2, 2, 1};
    assert(!memcmp(span(&cpu, OUT, sizeof expected_header), expected_header, sizeof expected_header));
    assert(!strcmp((const char *)span(&cpu, OUT + 0x10, 0x100), "DeviceOut"));
    assert(host.channels == 2 && dispatch(audio, &cpu, state_name, OUT, 0, 1) == 1);
    assert(dispatch(audio, &cpu, open_name, OUT, PARAM, 1));
    assert(!dispatch(audio, &cpu, release_name, OUT, 0, 1));

    memset(span(&cpu, PCM, 8), 0x42, 8);
    describe(&cpu, BUF, PCM, 8, 12);
    assert(!dispatch(audio, &cpu, append_name, OUT, BUF, 1));
    describe(&cpu, BUF, UINT32_MAX - 3, 8, 8);
    assert(!dispatch(audio, &cpu, append_name, OUT, BUF, 1));
    describe(&cpu, BUF, PCM, 0x1000, 8);
    host.refuse_append = 1;
    assert(!dispatch(audio, &cpu, append_name, OUT, BUF, 1));
    host.refuse_append = 0;
    assert(dispatch(audio, &cpu, append_name, OUT, BUF, 1) == 1);
    memset(span(&cpu, PCM, 8), 0x21, 8);
    assert(host.queue[0]->ptr != span(&cpu, PCM, 8));
    assert(((const unsigned char *)host.queue[0]->ptr)[0] == 0x42);
    assert(!dispatch(audio, &cpu, append_name, OUT, BUF, 1));
    assert(!dispatch(audio, &cpu, start_name, OUT, 0, 1));
    assert(!dispatch(audio, &cpu, state_name, OUT, 0, 1));
    assert(dispatch(audio, &cpu, stop_name, OUT, 0, 1) == OUT);
    assert(dispatch(audio, &cpu, state_name, OUT, 0, 1) == 1);
    assert(dispatch(audio, &cpu, release_name, OUT, 0, 1) == BUF);
    assert(!dispatch(audio, &cpu, release_name, OUT, 0, 1));

    memset(span(&cpu, PCM, 8), 0x42, 8);
    for (unsigned i = 0; i < 64; ++i) {
        uint32_t descriptor = BUF + i * 0x28;
        describe(&cpu, descriptor, PCM, 8, 8);
        assert(dispatch(audio, &cpu, append_name, OUT, descriptor, 1) == 1);
    }
    describe(&cpu, BUF + 64 * 0x28, PCM, 8, 8);
    void *output = dm_a32_audio_output(audio, OUT);
    assert(output && !dm_a32_audio_output(audio, OUT + 4) && !dm_a32_audio_poll_released(output));
    host.played = host.tail;
    assert(dm_a32_audio_poll_released(output));
    assert(!dispatch(audio, &cpu, append_name, OUT, BUF + 64 * 0x28, 1));
    assert(dispatch(audio, &cpu, release_name, OUT, 0, 1) == BUF);
    assert(dispatch(audio, &cpu, append_name, OUT, BUF + 64 * 0x28, 1) == 1);
    assert(dispatch(audio, &cpu, close_name, OUT, 0, 1) == OUT);
    assert(!host.open && host.closes == 1 && !dm_a32_audio_poll_released(output));
    assert(dispatch(audio, &cpu, release_name, OUT, 0, -1) == OUT);

    assert(!dispatch(audio, &cpu, open_name, OUT, PARAM, 1));
    assert(dispatch(audio, &cpu, append_name, OUT, BUF, 1) == 1);
    dm_a32_audio_destroy(audio);
    assert(!host.open && host.closes == 2);
    puts("AArch32 AudioOut ABI, PCM copy and lifetime passed");
    return 0;
}
