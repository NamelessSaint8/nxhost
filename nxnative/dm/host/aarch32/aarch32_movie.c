#include "aarch32_movie.h"
#include "aarch32_nvn.h"
#include "aarch32_threads.h"
#include "../dm.h"
#include "../hle_movie_bridge.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    INPUT_BASE = 0x41000000,
    INPUT_BYTES = DM_MOVIE_INPUT_COUNT * DM_MOVIE_INPUT_CAPACITY,
    DECODER_COUNT = 8,
    SCRATCH_SIZE = 0x2000,
    BUFFER_CAPACITY = 5, BUFFER_BASE = 8, BUFFER_WORDS = 9, BUFFER_SYNC = 10, // the sync word exists only in SDKs with mode 2
    BAD_ARGUMENT = 0x100b, UNAVAILABLE = 0x1000,
    CODE_STATE = 3, DATA_STATE = 4,
    CALLBACK_CAPACITY = 16,
};

enum movie_key {
    WIDTH, HEIGHT, CHANNELS, RATE, CSD_0, CSD_1, AVCC,
    CROP, STRIDE, SLICE_HEIGHT, Y_STRIDE, Y_OFFSET, UV_OFFSET, UV_STRIDE, NV12_WIDTH, NV12_HEIGHT,
};

static const char movie_keys[][16] = {
    "width", "height", "channel-count", "sample-rate", "csd-0", "csd-1", "avcc",
    "crop", "stride", "slice-height", "nv12-y-stride", "nv12-y-offset", "nv12-uv-offset",
    "nv12-uv-stride", "nv12-width", "nv12-height",
};

struct decoder {
    struct dm_movie_bridge *host;
    void *input_backing;
    uint32_t address, inputs, events;
    uint64_t due[4];
    int mode;
};

struct guest_call {
    uint32_t entry, args[6];
    unsigned argc;
};

struct callback {
    // SDK routines run on the original guest stack and TLS. They may issue
    // SVCs and let another guest thread run before they return to the veneer.
    struct dm_a32_cpu_context resume;
    struct decoder *configure;
    uint32_t scratch;
    unsigned next, count;
    struct guest_call calls[CALLBACK_CAPACITY];
};

struct dm_a32_movie {
    struct dm_a32_cpu *cpu;
    uint32_t symbols[DM_A32_MOVIE_SYMBOL_COUNT];
    struct decoder decoders[DECODER_COUNT];
    struct callback callbacks[DM_A32_THREAD_CAPACITY];
    uint32_t veneer, scratch, return_hook;
    int ready;
};

static const char *const symbol_names[] = {
#define A32_MOVIE_SYMBOL(id, name) [DM_A32_MOVIE_##id] = name,
#include "aarch32_movie_symbols.h"
#undef A32_MOVIE_SYMBOL
};

int dm_a32_movie_symbol(const char *name)
{
    for (int i = 0; i < DM_A32_MOVIE_SYMBOL_COUNT; ++i)
        if (!strcmp(symbol_names[i], name)) return i;
    return -1;
}

int dm_a32_movie_is_hook(int symbol)
{
    return symbol >= DM_A32_MOVIE_CONSTRUCT;
}

struct dm_a32_movie *dm_a32_movie_create(struct dm_a32_cpu *cpu, uint32_t veneer,
                                         uint32_t scratch, uint32_t return_hook)
{
    struct dm_a32_movie *movie = calloc(1, sizeof *movie);
    if (!movie) return NULL;
    movie->cpu = cpu;
    movie->veneer = veneer;
    movie->scratch = scratch;
    movie->return_hook = return_hook;
    return movie;
}

void dm_a32_movie_destroy(struct dm_a32_movie *movie)
{
    if (!movie) return;
    for (unsigned i = 0; i < DECODER_COUNT; ++i)
        dm_movie_bridge_destroy(movie->decoders[i].host);
    free(movie);
}

int dm_a32_movie_set_symbol(struct dm_a32_movie *movie, int symbol, uint32_t address, uint32_t expected)
{
    uint32_t word;
    if (movie->symbols[symbol] || address & 3 ||
        (symbol != DM_A32_MOVIE_VTABLE && !dm_a32_cpu_can_execute(movie->cpu, address)) ||
        dm_a32_cpu_read(movie->cpu, address, &word, sizeof word) || word != expected)
        return -1;
    movie->symbols[symbol] = address;
    return 0;
}

int dm_a32_movie_ready(const struct dm_a32_movie *movie)
{
    if (!movie) return 0;
    if (movie->ready) return 1;
    for (int i = 0; i < DM_A32_MOVIE_SYMBOL_COUNT; ++i)
        if (i != DM_A32_MOVIE_CONSTRUCT_BASE && i != DM_A32_MOVIE_DESTROY_BASE && !movie->symbols[i])
            return 0;
    return 1;
}

static int prepare_callbacks(struct dm_a32_movie *movie)
{
    if (movie->ready) return 0;
    uint32_t *veneer = dm_a32_cpu_map(movie->cpu, movie->veneer, 0x1000, 5, CODE_STATE);
    void *scratch = dm_a32_cpu_map(movie->cpu, movie->scratch, SCRATCH_SIZE, 3, DATA_STATE);
    if (!veneer || !scratch) return -1;
    *veneer = 0xe12fff1e; // bx lr, trapped by the translator on a guest callback's return
    if (dm_a32_cpu_add_hook(movie->cpu, movie->veneer, *veneer, movie->return_hook, 0))
        return -1;
    memcpy(scratch, movie_keys, sizeof movie_keys);
    movie->ready = 1;
    return 0;
}

// The earliest event of any decoder: dm_a32_movie_deliver runs before every guest slice.
static uint64_t next_due = UINT64_MAX;

static void notify(void *opaque, int event, uint64_t due)
{
    struct decoder *decoder = opaque;
    if (event < 0) {
        memset(decoder->due, 0, sizeof decoder->due);
    } else {
        if (!due) due = 1;
        if (due < next_due) next_due = due;
        if (!decoder->due[event] || due < decoder->due[event]) decoder->due[event] = due;
    }
}

static struct decoder *find_decoder(struct dm_a32_movie *movie, uint32_t address)
{
    if (address)
        for (unsigned i = 0; i < DECODER_COUNT; ++i)
            if (movie->decoders[i].address == address) return &movie->decoders[i];
    return NULL;
}

static void destroy_decoder(struct decoder *decoder)
{
    dm_movie_bridge_destroy(decoder->host);
    decoder->host = NULL;
    decoder->address = 0;
    decoder->events = 0;
}

static int construct(struct dm_a32_movie *movie, uint32_t regs[16])
{
    uint32_t priority;
    const uint32_t self = regs[0];
    const int type = (int32_t)regs[1], fmt = (int32_t)regs[2], mode = (int32_t)regs[3];
    if (!self || dm_a32_cpu_read(movie->cpu, regs[13], &priority, sizeof priority)) return -1;
    const uint32_t object[] = {movie->symbols[DM_A32_MOVIE_VTABLE] + 8, 0};
    if (dm_a32_cpu_write(movie->cpu, self, object, sizeof object)) return -1;
    struct decoder *prior = find_decoder(movie, self);
    if (prior) destroy_decoder(prior);
    for (unsigned i = 0; i < DECODER_COUNT; ++i) {
        struct decoder *decoder = &movie->decoders[i];
        if (decoder->address) continue;
        decoder->inputs = INPUT_BASE + i * INPUT_BYTES;
        if (!decoder->input_backing)
            decoder->input_backing = dm_a32_cpu_map(movie->cpu, decoder->inputs, INPUT_BYTES, 3, DATA_STATE);
        if (!decoder->input_backing) return -1;
        decoder->host = dm_movie_bridge_create(type, fmt, mode, decoder->input_backing, notify, decoder);
        if (!decoder->host) return 0;
        decoder->address = self;
        decoder->mode = mode;
        fprintf(stderr, "[aarch32] movie decoder %#x type %d format %d mode %d priority %d\n",
                self, type, fmt, mode, (int32_t)priority);
        return 0;
    }
    fprintf(stderr, "[RED] AArch32 has too many live movie decoders\n");
    return -1;
}

static struct callback *find_callback(struct dm_a32_movie *movie, uint32_t tls)
{
    for (unsigned i = 0; i < DM_A32_THREAD_CAPACITY; ++i)
        if (movie->callbacks[i].count && movie->callbacks[i].resume.tls_readonly == tls)
            return &movie->callbacks[i];
    return NULL;
}

static struct callback *new_callback(struct dm_a32_movie *movie)
{
    for (unsigned i = 0; i < DM_A32_THREAD_CAPACITY; ++i) {
        struct callback *batch = &movie->callbacks[i];
        if (batch->count) continue;
        *batch = (struct callback){.scratch = movie->scratch + 0x1000 + i * 32};
        return batch;
    }
    return NULL;
}

static void enqueue(struct dm_a32_movie *movie, struct callback *batch, int symbol,
                    unsigned argc, uint32_t a, uint32_t b, uint32_t c,
                    uint32_t d, uint32_t e, uint32_t f)
{
    if (batch->count == CALLBACK_CAPACITY) return;
    batch->calls[batch->count++] = (struct guest_call){
        .entry = movie->symbols[symbol], .argc = argc, .args = {a, b, c, d, e, f},
    };
}

static int run_callback(struct dm_a32_movie *movie, struct dm_a32_cpu_context *thread,
                        const struct callback *batch)
{
    const struct guest_call *call = &batch->calls[batch->next];
    const uint32_t stack = batch->resume.regs[13];
    memcpy(thread->regs, call->args, 4 * sizeof(uint32_t));
    thread->regs[13] = stack;
    if (call->argc > 4) {
        if (stack < 8 || dm_a32_cpu_write(movie->cpu, stack - 8, call->args + 4, 8)) return -1;
        thread->regs[13] -= 8;
    }
    thread->regs[14] = movie->veneer;
    thread->regs[15] = call->entry;
    // Enter ARM code with no active Thumb IT block.
    thread->cpsr &= ~UINT32_C(0x0600fc20);
    return 0;
}

static int start_callback(struct dm_a32_movie *movie, struct dm_a32_cpu_context *thread,
                          struct callback *batch)
{
    if (!batch->count) return 0;
    batch->resume = *thread;
    return run_callback(movie, thread, batch);
}

static uint32_t key_address(const struct dm_a32_movie *movie, unsigned key)
{
    return movie->scratch + key * sizeof movie_keys[0];
}

static int queue_configure(struct dm_a32_movie *movie, struct callback *batch,
                           struct decoder *decoder, uint32_t media_data)
{
    if (!media_data) return dm_movie_bridge_configure(decoder->host, &(struct dm_movie_config){0});
    const uint32_t values[7] = {0};
    if (dm_a32_cpu_write(movie->cpu, batch->scratch, values, sizeof values)) return BAD_ARGUMENT;
    batch->configure = decoder;
    for (unsigned i = WIDTH; i <= AVCC; ++i)
        enqueue(movie, batch, i <= RATE ? DM_A32_MOVIE_FIND_INT : DM_A32_MOVIE_FIND_BUFFER,
                3, media_data, key_address(movie, i), batch->scratch + i * 4, 0, 0, 0);
    return 0;
}

static int read_blob(struct dm_a32_cpu *cpu, uint32_t buffer, struct dm_movie_blob *blob)
{
    if (!buffer) return 0;
    uint32_t words[BUFFER_WORDS];
    if (dm_a32_cpu_read(cpu, buffer, words, sizeof words)) return -1;
    const uint32_t offset = words[0], size = words[1], cap = words[BUFFER_CAPACITY], base = words[BUFFER_BASE];
    if (!size) return 0;
    if (!base || offset > cap || size > cap - offset || size > 65536 ||
        (uint64_t)base + offset + size > UINT64_C(0x100000000)) return -1;
    void *data = malloc(size);
    if (!data) return -1;
    if (dm_a32_cpu_read(cpu, base + offset, data, size)) { free(data); return -1; }
    *blob = (struct dm_movie_blob){data, size};
    return 0;
}

static int finish_configure(struct dm_a32_movie *movie, const struct callback *batch)
{
    uint32_t v[7];
    if (dm_a32_cpu_read(movie->cpu, batch->scratch, v, sizeof v)) return BAD_ARGUMENT;
    struct dm_movie_config config = {
        .width = (int32_t)v[WIDTH], .height = (int32_t)v[HEIGHT],
        .channels = (int32_t)v[CHANNELS], .rate = (int32_t)v[RATE],
    };
    const int valid = !read_blob(movie->cpu, v[CSD_0], &config.csd[0]) &&
                      !read_blob(movie->cpu, v[CSD_1], &config.csd[1]) &&
                      !read_blob(movie->cpu, v[AVCC], &config.avcc);
    const int result = valid ? dm_movie_bridge_configure(batch->configure->host, &config) : BAD_ARGUMENT;
    free((void *)config.csd[0].data);
    free((void *)config.csd[1].data);
    free((void *)config.avcc.data);
    return result;
}

int dm_a32_movie_return(struct dm_a32_movie *movie, struct dm_a32_cpu_context *thread)
{
    struct callback *batch = find_callback(movie, thread->tls_readonly);
    if (!batch) return -1;
    if (++batch->next < batch->count) return run_callback(movie, thread, batch);
    *thread = batch->resume;
    if (batch->configure) thread->regs[0] = finish_configure(movie, batch);
    batch->count = 0;
    return 0;
}

struct format_writer {
    struct dm_a32_movie *movie;
    struct callback *batch;
    uint32_t data;
};

static void set_format_int(void *opaque, const char *key, int value)
{
    struct format_writer *writer = opaque;
    for (unsigned i = 0; i < sizeof movie_keys / sizeof *movie_keys; ++i)
        if (!strcmp(movie_keys[i], key)) {
            enqueue(writer->movie, writer->batch, DM_A32_MOVIE_SET_INT, 3,
                    writer->data, key_address(writer->movie, i), value, 0, 0, 0);
            return;
        }
}

static void set_format_rect(void *opaque, const char *key, int left, int top, int right, int bottom)
{
    struct format_writer *writer = opaque;
    if (!strcmp(key, movie_keys[CROP]))
        enqueue(writer->movie, writer->batch, DM_A32_MOVIE_SET_RECT, 6,
                writer->data, key_address(writer->movie, CROP), left, top, right, bottom);
}

static int acquire_index(struct dm_a32_movie *movie, struct decoder *decoder,
                         const uint32_t regs[16], int output)
{
    uint32_t left_address = regs[2], flags = 0;
    int index = -1, left = 0;
    int64_t pts;
    if (output && dm_a32_cpu_read(movie->cpu, regs[13], &left_address, 4)) return BAD_ARGUMENT;
    if (!regs[1] || !dm_a32_cpu_writable_span(movie->cpu, regs[1], 4) ||
        !left_address || !dm_a32_cpu_writable_span(movie->cpu, left_address, 4) ||
        (output && (!regs[2] || !regs[3] || !dm_a32_cpu_writable_span(movie->cpu, regs[2], 8) ||
                    !dm_a32_cpu_writable_span(movie->cpu, regs[3], 4))))
        return BAD_ARGUMENT;
    const int result = output ? dm_movie_bridge_acquire_output(decoder->host, &index, &pts, &flags, &left)
                              : dm_movie_bridge_acquire_input(decoder->host, &index, &left);
    if (dm_a32_cpu_write(movie->cpu, regs[1], &index, 4) ||
        dm_a32_cpu_write(movie->cpu, left_address, &left, 4) ||
        (output && !result && (dm_a32_cpu_write(movie->cpu, regs[2], &pts, 8) ||
                              dm_a32_cpu_write(movie->cpu, regs[3], &flags, 4))))
        return BAD_ARGUMENT;
    return result;
}

static int output_buffer(struct dm_a32_movie *movie, struct dm_a32_nvn *nvn, struct decoder *decoder,
                         struct callback *batch, uint32_t index, uint32_t buffer)
{
    uint32_t words[BUFFER_WORDS];
    if (!buffer || dm_a32_cpu_read(movie->cpu, buffer, words, sizeof words)) return BAD_ARGUMENT;
    const uint32_t base = words[BUFFER_BASE], capacity = words[BUFFER_CAPACITY];
    size_t written;
    if (decoder->mode == 2) {
        uint32_t guest_sync;
        if ((uint64_t)base + words[0] > UINT32_MAX ||
            dm_a32_cpu_read(movie->cpu, buffer + BUFFER_SYNC * 4, &guest_sync, sizeof guest_sync)) return BAD_ARGUMENT;
        void *texture = dm_a32_nvn_movie_texture(nvn, base + words[0]);
        void *sync = dm_a32_nvn_movie_sync(nvn, guest_sync);
        return dm_movie_bridge_output(decoder->host, (int32_t)index, texture, capacity, sync, &written);
    }
    if (!base || !dm_a32_cpu_writable_span(movie->cpu, buffer, 8)) return BAD_ARGUMENT;
    void *data = dm_a32_cpu_writable_span(movie->cpu, base, capacity);
    if (!data) return BAD_ARGUMENT;
    dm_guest_write_prepare(data, capacity);
    const int result = dm_movie_bridge_output(decoder->host, (int32_t)index, data, capacity, NULL, &written);
    enqueue(movie, batch, DM_A32_MOVIE_SET_RANGE, 3, buffer, 0, (uint32_t)written, 0, 0, 0);
    return result;
}

static int dispatch_decoder(struct dm_a32_movie *movie, struct dm_a32_nvn *nvn, struct decoder *decoder,
                            struct callback *batch, const uint32_t r[16], int symbol)
{
    switch (symbol) {
    case DM_A32_MOVIE_CONFIGURE: return queue_configure(movie, batch, decoder, r[1]);
    case DM_A32_MOVIE_REGISTER_EVENTS: decoder->events = r[1]; return 0;
    case DM_A32_MOVIE_START: return dm_movie_bridge_start(decoder->host);
    case DM_A32_MOVIE_STOP: return dm_movie_bridge_stop(decoder->host);
    case DM_A32_MOVIE_RESET: return dm_movie_bridge_reset(decoder->host);
    case DM_A32_MOVIE_FLUSH: return dm_movie_bridge_flush(decoder->host);
    case DM_A32_MOVIE_ACQUIRE_INPUT: return acquire_index(movie, decoder, r, 0);
    case DM_A32_MOVIE_ACQUIRE_OUTPUT: return acquire_index(movie, decoder, r, 1);
    case DM_A32_MOVIE_GET_INPUT:
        if (r[1] >= DM_MOVIE_INPUT_COUNT || !r[2]) return BAD_ARGUMENT;
        enqueue(movie, batch, DM_A32_MOVIE_SET_DATA, 3, r[2],
                decoder->inputs + r[1] * DM_MOVIE_INPUT_CAPACITY, DM_MOVIE_INPUT_CAPACITY, 0, 0, 0);
        enqueue(movie, batch, DM_A32_MOVIE_SET_RANGE, 3, r[2], 0, DM_MOVIE_INPUT_CAPACITY, 0, 0, 0);
        return 0;
    case DM_A32_MOVIE_SEND_INPUT: {
        // AAPCS32 aligns the 64-bit timestamp to an even argument slot,
        // so it and the following flags are both on the stack.
        uint32_t args[3];
        if (dm_a32_cpu_read(movie->cpu, r[13], args, sizeof args)) return BAD_ARGUMENT;
        const int64_t pts = (int64_t)((uint64_t)args[1] << 32 | args[0]);
        return dm_movie_bridge_send_input(decoder->host, (int32_t)r[1], (int32_t)r[2],
                                          (int32_t)r[3], pts, args[2]);
    }
    case DM_A32_MOVIE_GET_OUTPUT:
        return output_buffer(movie, nvn, decoder, batch, r[1], r[2]);
    case DM_A32_MOVIE_GET_OUTPUT_WITH_FORMAT:
    case DM_A32_MOVIE_GET_FORMAT:
    case DM_A32_MOVIE_GET_BUFFER_FORMAT: {
        struct format_writer writer = {movie, batch, r[symbol == DM_A32_MOVIE_GET_FORMAT ? 1 :
                                                      symbol == DM_A32_MOVIE_GET_BUFFER_FORMAT ? 2 : 3]};
        if (writer.data) dm_movie_bridge_format(decoder->host, &writer, set_format_int, set_format_rect);
        return symbol == DM_A32_MOVIE_GET_OUTPUT_WITH_FORMAT ?
            output_buffer(movie, nvn, decoder, batch, r[1], r[2]) : writer.data ? 0 : BAD_ARGUMENT;
    }
    case DM_A32_MOVIE_OUTPUT_SIZE: {
        int size, mode;
        const int result = dm_movie_bridge_output_size(decoder->host, &size, &mode);
        if (result) return result;
        return !r[1] || !r[2] || dm_a32_cpu_write(movie->cpu, r[1], &size, 4) ||
            dm_a32_cpu_write(movie->cpu, r[2], &mode, 4) ? BAD_ARGUMENT : 0;
    }
    case DM_A32_MOVIE_RELEASE_OUTPUT: return dm_movie_bridge_release_output(decoder->host, (int32_t)r[1]);
    case DM_A32_MOVIE_LAST_ERROR: return 0;
    default: return UNAVAILABLE;
    }
}

int dm_a32_movie_dispatch(struct dm_a32_movie *movie, struct dm_a32_nvn *nvn,
                          struct dm_a32_cpu_context *thread, int symbol)
{
    uint32_t *r = thread->regs;
    if (prepare_callbacks(movie)) return -1;
    if (symbol == DM_A32_MOVIE_CONSTRUCT || symbol == DM_A32_MOVIE_CONSTRUCT_BASE)
        return construct(movie, r);
    struct decoder *decoder = find_decoder(movie, r[0]);
    struct callback *batch = new_callback(movie);
    if (!batch || find_callback(movie, thread->tls_readonly)) return -1;
    if (symbol == DM_A32_MOVIE_DESTROY || symbol == DM_A32_MOVIE_DESTROY_BASE ||
        symbol == DM_A32_MOVIE_DESTROY_DELETE) {
        if (decoder) destroy_decoder(decoder);
        if (symbol == DM_A32_MOVIE_DESTROY_DELETE)
            enqueue(movie, batch, DM_A32_MOVIE_DELETE, 1, r[0], 0, 0, 0, 0, 0);
    } else {
        if (!decoder && symbol == DM_A32_MOVIE_START) { r[0] = 0x2002; return 0; }
        if (!decoder && symbol == DM_A32_MOVIE_STOP) { r[0] = 0x2003; return 0; }
        r[0] = decoder ? dispatch_decoder(movie, nvn, decoder, batch, r, symbol) : UNAVAILABLE;
    }
    return start_callback(movie, thread, batch);
}

int dm_a32_movie_deliver(struct dm_a32_movie *movie, struct dm_a32_cpu_context *thread, uint64_t now)
{
    if (now < next_due || !movie || !movie->ready || find_callback(movie, thread->tls_readonly)) return 0;
    struct callback *batch = NULL;
    uint64_t later = UINT64_MAX;
    for (unsigned i = 0; i < DECODER_COUNT; ++i) {
        struct decoder *decoder = &movie->decoders[i];
        for (unsigned e = 0; e < 4; ++e) {
            if (!decoder->due[e]) continue;
            if (decoder->due[e] > now) {
                if (decoder->due[e] < later) later = decoder->due[e];
                continue;
            }
            uint32_t event;
            if (decoder->events && decoder->events <= UINT32_MAX - 12 &&
                !dm_a32_cpu_read(movie->cpu, decoder->events + e * 4, &event, sizeof event) &&
                event && !(event & 3) && dm_a32_cpu_writable_span(movie->cpu, event, 4)) {
                if (!batch) batch = new_callback(movie);
                if (!batch) return -1;
                if (batch->count == CALLBACK_CAPACITY) return start_callback(movie, thread, batch);
                enqueue(movie, batch, DM_A32_MOVIE_SIGNAL, 1, event, 0, 0, 0, 0, 0);
            }
            decoder->due[e] = 0;
        }
    }
    next_due = later;
    return batch ? start_callback(movie, thread, batch) : 0;
}
