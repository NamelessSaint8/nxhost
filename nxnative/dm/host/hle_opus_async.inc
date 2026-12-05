// The queued Opus interface submits batches explicitly. Decode a batch on the
// calling guest thread so Nintendo's software decoder keeps its SDK TLS, then
// publish the completed requests and signal the manager's completion event.
#include <pthread.h>

typedef struct opus_request opus_request;
typedef struct opus_decoder opus_decoder;
typedef struct opus_manager opus_manager;

struct opus_request {
    opus_request *next;
    uint8_t *input;
    size_t input_size, input_capacity;
    int16_t *pcm;
    size_t pcm_capacity;
    int samples, result;
};

typedef struct {
    opus_request *first, *last;
    int count;
} opus_queue;

struct opus_decoder {
    opus_decoder *next;
    const void *guest;
    opus_manager *manager;
    int rate, channels;
    int64_t duration;
    void *work;
    _Alignas(16) uint8_t state[SOFT_OPUS_STATE];
    opus_queue waiting, completed;
};

struct opus_manager {
    opus_manager *next;
    const void *guest;
    uint64_t event_binding;
    int rate, channels, max_decoders, decoders, buffers, reported_pcm;
    int64_t duration;
    opus_decoder *first_decoder;
    opus_queue idle;
    opus_request requests[];
};

static pthread_mutex_t g_opus_async_lock = PTHREAD_MUTEX_INITIALIZER;
static opus_manager *g_opus_managers;

// OpusResult codes returned by the SDK's software and queued entry points.
enum { OPUS_BAD_INPUT = 6, OPUS_SMALL_OUTPUT = 7, OPUS_FAILED = 9, OPUS_NO_DECODER = 13, OPUS_NO_IO_BUFFER = 14 };

static void opus_queue_push(opus_queue *queue, opus_request *request) {
    request->next = NULL;
    if (queue->last) queue->last->next = request;
    else queue->first = request;
    queue->last = request;
    queue->count++;
}

static opus_request *opus_queue_pop(opus_queue *queue) {
    opus_request *request = queue->first;
    if (!request) return NULL;
    queue->first = request->next;
    if (!queue->first) queue->last = NULL;
    queue->count--;
    return request;
}

// Callers hold g_opus_async_lock through lookup and use of the object.
static opus_manager *opus_manager_get(const void *guest) {
    for (opus_manager *manager = g_opus_managers; manager; manager = manager->next)
        if (manager->guest == guest) return manager;
    return NULL;
}

static opus_decoder *opus_decoder_get(const void *guest) {
    for (opus_manager *manager = g_opus_managers; manager; manager = manager->next)
        for (opus_decoder *decoder = manager->first_decoder; decoder; decoder = decoder->next)
            if (decoder->guest == guest) return decoder;
    return NULL;
}

static void opus_decoder_flush(opus_decoder *decoder) {
    opus_request *request;
    while ((request = opus_queue_pop(&decoder->waiting))) opus_queue_push(&decoder->manager->idle, request);
    while ((request = opus_queue_pop(&decoder->completed))) opus_queue_push(&decoder->manager->idle, request);
}

static void opus_decoder_close(opus_decoder *decoder) {
    void (*finalize)(void *) = opus_fn("_ZN2nn5codec19FinalizeOpusDecoderEPNS0_15OpusDecoderTypeE");
    opus_decoder_flush(decoder);
    finalize(decoder->state);
    free(decoder->work);
    free(decoder);
}

static int opus_async_finalize(const void *guest) {
    pthread_mutex_lock(&g_opus_async_lock);
    opus_decoder *decoder = opus_decoder_get(guest);
    int found = decoder != NULL;
    if (decoder) {
        opus_manager *manager = decoder->manager;
        opus_decoder **slot = &manager->first_decoder;
        while (*slot != decoder) slot = &(*slot)->next;
        *slot = decoder->next;
        manager->decoders--;
        opus_decoder_close(decoder);
    }
    pthread_mutex_unlock(&g_opus_async_lock);
    return found;
}

static int opus_async_reset(const void *guest) {
    pthread_mutex_lock(&g_opus_async_lock);
    opus_decoder *decoder = opus_decoder_get(guest);
    if (decoder) {
        void (*reset)(void *) = opus_fn("_ZN2nn5codec16ResetOpusDecoderEPNS0_15OpusDecoderTypeE");
        opus_decoder_flush(decoder);
        reset(decoder->state);
    }
    pthread_mutex_unlock(&g_opus_async_lock);
    return decoder != NULL;
}

static int opus_async_decoder_value(const void *guest, int channels) {
    pthread_mutex_lock(&g_opus_async_lock);
    opus_decoder *decoder = opus_decoder_get(guest);
    int value = decoder ? (channels ? decoder->channels : decoder->rate) : 0;
    pthread_mutex_unlock(&g_opus_async_lock);
    return value;
}

static size_t opus_manager_work_size(int buffers) {
    return buffers > 0 ? sizeof(opus_manager) + (size_t)buffers * sizeof(opus_request) + _Alignof(opus_manager) - 1 : 0;
}

HLE_FORCE("_ZN2nn5codec43GetHardwareOpusDecoderManagerWorkBufferSizeEiiNS_8TimeSpanEii", "queued Opus work buffer for the software decoder manager",
          size_t, h_opus_manager_size, int rate, int channels, int64_t duration, int decoders, int buffers) {
    LOG("[opus] queued manager work: %d Hz, %d channels, %lld ns, %d decoders and %d I/O buffers", rate, channels, (long long)duration, decoders, buffers);
    return opus_manager_work_size(buffers);
}

HLE_FORCE("_ZN2nn5codec36InitializeHardwareOpusDecoderManagerEPNS0_30HardwareOpusDecoderManagerTypeEPNS_2os15SystemEventTypeEiiNS_8TimeSpanEiiPvm",
          "initialize a queued software Opus decoder manager", int, h_opus_manager_init, void *guest, void *event, int rate, int channels,
          int64_t duration, int decoders, int buffers, void *work, size_t size) {
    size_t need = opus_manager_work_size(buffers);
    if (!guest || !work || !need || size < need || decoders <= 0 || rate <= 0 || channels < 1 || channels > 2) return OPUS_FAILED;
    pthread_mutex_lock(&g_opus_async_lock);
    if (opus_manager_get(guest)) { pthread_mutex_unlock(&g_opus_async_lock); return OPUS_FAILED; }
    uintptr_t align = _Alignof(opus_manager);
    opus_manager *manager = (opus_manager *)(((uintptr_t)work + align - 1) & ~(align - 1));
    memset(manager, 0, need - align + 1);
    manager->next = g_opus_managers;
    manager->guest = guest;
    manager->rate = rate;
    manager->channels = channels;
    manager->duration = duration;
    manager->max_decoders = decoders;
    manager->buffers = buffers;
    for (int i = 0; i < buffers; i++) opus_queue_push(&manager->idle, &manager->requests[i]);
    if (event) {
        hle_bind_system_event(event, 1);
        manager->event_binding = hle_system_event_binding(event);
    }
    g_opus_managers = manager;
    pthread_mutex_unlock(&g_opus_async_lock);
    LOG("[opus] queued manager initialized with software decoding");
    return 0;
}

HLE_FORCE("_ZN2nn5codec34FinalizeHardwareOpusDecoderManagerEPNS0_30HardwareOpusDecoderManagerTypeE", "release queued Opus streams and request buffers",
          void, h_opus_manager_fini, void *guest) {
    pthread_mutex_lock(&g_opus_async_lock);
    opus_manager **slot = &g_opus_managers;
    while (*slot && (*slot)->guest != guest) slot = &(*slot)->next;
    opus_manager *manager = *slot;
    if (manager) {
        *slot = manager->next;
        while (manager->first_decoder) {
            opus_decoder *decoder = manager->first_decoder;
            manager->first_decoder = decoder->next;
            opus_decoder_close(decoder);
        }
        for (int i = 0; i < manager->buffers; i++) {
            free(manager->requests[i].input);
            free(manager->requests[i].pcm);
        }
    }
    pthread_mutex_unlock(&g_opus_async_lock);
}

HLE_FORCE("_ZN2nn5codec29InitializeHardwareOpusDecoderEPNS0_23HardwareOpusDecoderTypeEiiNS_8TimeSpanEPNS0_30HardwareOpusDecoderManagerTypeE",
          "open a software Opus stream in the queued manager", int, h_opus_async_init, void *guest, int rate, int channels, int64_t duration, const void *owner) {
    pthread_mutex_lock(&g_opus_async_lock);
    opus_manager *manager = opus_manager_get(owner);
    int result = OPUS_NO_DECODER;
    if (!guest || !manager || manager->decoders >= manager->max_decoders || opus_decoder_get(guest)) goto done;
    if (rate <= 0 || rate > manager->rate || channels < 1 || channels > manager->channels || duration <= 0 || duration > manager->duration) goto done;
    size_t (*work_size)(int, int) = opus_fn("_ZN2nn5codec28GetOpusDecoderWorkBufferSizeEii");
    int (*init)(void *, int, int, void *, size_t) = opus_fn("_ZN2nn5codec21InitializeOpusDecoderEPNS0_15OpusDecoderTypeEiiPvm");
    size_t bytes = work_size(rate, channels);
    opus_decoder *decoder = calloc(1, sizeof *decoder);
    if (!decoder) goto done;
    if (!bytes || posix_memalign(&decoder->work, 64, bytes)) { free(decoder); goto done; }
    result = init(decoder->state, rate, channels, decoder->work, bytes);
    if (result) { free(decoder->work); free(decoder); goto done; }
    decoder->manager = manager;
    decoder->guest = guest;
    decoder->rate = rate;
    decoder->channels = channels;
    decoder->duration = duration;
    decoder->next = manager->first_decoder;
    manager->first_decoder = decoder;
    manager->decoders++;
done:
    pthread_mutex_unlock(&g_opus_async_lock);
    return result;
}

HLE_FORCE("_ZN2nn5codec36EnqueueOpusDataToHardwareOpusDecoderEPNS0_23HardwareOpusDecoderTypeEPmPKvm", "queue one SDK-framed Opus packet",
          int, h_opus_enqueue, const void *guest, size_t *consumed, const uint8_t *input, size_t size) {
    if (consumed) *consumed = 0;
    if (!consumed || !input || size < 8) return OPUS_BAD_INPUT;
    size_t packet = ((uint32_t)input[0] << 24) | ((uint32_t)input[1] << 16) | ((uint32_t)input[2] << 8) | input[3];
    if (!packet || packet > size - 8) return OPUS_BAD_INPUT;
    packet += 8;
    pthread_mutex_lock(&g_opus_async_lock);
    opus_decoder *decoder = opus_decoder_get(guest);
    int result = OPUS_NO_IO_BUFFER;
    if (decoder && decoder->manager->idle.first) {
        opus_request *request = decoder->manager->idle.first;
        if (request->input_capacity < packet) {
            uint8_t *storage = realloc(request->input, packet);
            if (!storage) goto done;
            request->input = storage;
            request->input_capacity = packet;
        }
        opus_queue_pop(&decoder->manager->idle);
        memcpy(request->input, input, packet);
        request->input_size = packet;
        opus_queue_push(&decoder->waiting, request);
        *consumed = packet;
        result = 0;
    }
done:
    pthread_mutex_unlock(&g_opus_async_lock);
    return result;
}

HLE_FORCE("_ZN2nn5codec34ExecuteHardwareOpusDecoderDecodingEPNS0_30HardwareOpusDecoderManagerTypeE", "decode the queued Opus batch and signal completion",
          int, h_opus_execute, const void *guest) {
    pthread_mutex_lock(&g_opus_async_lock);
    opus_manager *manager = opus_manager_get(guest);
    if (!manager) { pthread_mutex_unlock(&g_opus_async_lock); return OPUS_FAILED; }
    int (*decode)(void *, size_t *, int *, int16_t *, size_t, const void *, size_t) = NULL;
    uint64_t signal = 0;
    for (opus_decoder *decoder = manager->first_decoder; decoder; decoder = decoder->next) {
        opus_request *request;
        while ((request = opus_queue_pop(&decoder->waiting))) {
            // An Opus packet can return at most 120 ms of interleaved PCM.
            size_t capacity = (size_t)decoder->rate * 120 / 1000 * decoder->channels * sizeof(int16_t);
            if (request->pcm_capacity < capacity) {
                int16_t *pcm = realloc(request->pcm, capacity);
                if (pcm) { request->pcm = pcm; request->pcm_capacity = capacity; }
            }
            request->samples = 0;
            request->result = OPUS_FAILED;
            if (request->pcm_capacity >= capacity) {
                if (!decode) decode = opus_fn("_ZN2nn5codec21DecodeOpusInterleavedEPNS0_15OpusDecoderTypeEPmPiPsmPKvm");
                size_t consumed = 0;
                request->result = decode(decoder->state, &consumed, &request->samples, request->pcm, capacity, request->input, request->input_size);
            }
            opus_queue_push(&decoder->completed, request);
            signal = manager->event_binding;
        }
    }
    pthread_mutex_unlock(&g_opus_async_lock);
    if (signal) hle_signal_system_event_binding(signal);
    return 0;
}

HLE_FORCE("_ZN2nn5codec48DequeuePcmInterleavedDataFromHardwareOpusDecoderEPNS0_23HardwareOpusDecoderTypeEPiPsm", "read the next completed Opus packet",
          int, h_opus_dequeue, const void *guest, int *samples, int16_t *output, size_t size) {
    if (!samples) return OPUS_SMALL_OUTPUT;
    *samples = 0;
    pthread_mutex_lock(&g_opus_async_lock);
    opus_decoder *decoder = opus_decoder_get(guest);
    opus_request *request = decoder ? decoder->completed.first : NULL;
    int result = OPUS_NO_IO_BUFFER;
    if (request) {
        result = request->result;
        size_t bytes = (size_t)request->samples * decoder->channels * sizeof(int16_t);
        if (!result && (!output || bytes > size)) { result = OPUS_SMALL_OUTPUT; goto done; }
        if (!result) {
            memcpy(output, request->pcm, bytes);
            *samples = request->samples;
            if (*samples && !decoder->manager->reported_pcm) {
                decoder->manager->reported_pcm = 1;
                LOG("[opus] queued decoder delivered %d samples per channel at %d Hz (%d channels)", *samples, decoder->rate, decoder->channels);
            }
        }
        opus_queue_pop(&decoder->completed);
        opus_queue_push(&decoder->manager->idle, request);
    }
done:
    pthread_mutex_unlock(&g_opus_async_lock);
    return result;
}

HLE_FORCE("_ZN2nn5codec46GetHardwareOpusDecoderManagerFreeIoBufferCountEPKNS0_30HardwareOpusDecoderManagerTypeE", "count free queued Opus I/O buffers",
          int, h_opus_free_io, const void *guest) {
    pthread_mutex_lock(&g_opus_async_lock);
    opus_manager *manager = opus_manager_get(guest);
    int count = manager ? manager->idle.count : 0;
    pthread_mutex_unlock(&g_opus_async_lock);
    return count;
}

static int opus_request_count(const void *guest, int completed) {
    pthread_mutex_lock(&g_opus_async_lock);
    opus_decoder *decoder = opus_decoder_get(guest);
    int count = decoder ? (completed ? decoder->completed.count : decoder->waiting.count) : 0;
    pthread_mutex_unlock(&g_opus_async_lock);
    return count;
}

HLE_FORCE("_ZN2nn5codec47GetHardwareOpusDecoderWaitingDecodeRequestCountEPKNS0_23HardwareOpusDecoderTypeE", "count queued Opus requests awaiting execution",
          int, h_opus_waiting, const void *guest) { return opus_request_count(guest, 0); }
HLE_FORCE("_ZN2nn5codec49GetHardwareOpusDecoderExecutingDecodeRequestCountEPKNS0_23HardwareOpusDecoderTypeE", "queued software Opus batches execute within the call",
          int, h_opus_executing, const void *guest) { (void)guest; return 0; }
HLE_FORCE("_ZN2nn5codec49GetHardwareOpusDecoderCompletedDecodeRequestCountEPKNS0_23HardwareOpusDecoderTypeE", "count completed queued Opus requests",
          int, h_opus_completed, const void *guest) { return opus_request_count(guest, 1); }
