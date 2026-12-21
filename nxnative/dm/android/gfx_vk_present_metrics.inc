// Opt-in presentation experiment. Only the Android swapchain changes size;
// guest targets, viewports and texture data keep their original dimensions.
// Android WSI scales a smaller swapchain to the same physical window.
static unsigned g_present_divisor = 1;   // 0 = fit: images just big enough to take the game's picture 1:1
static uint32_t g_source_size[4];   // presented texture and active crop
static uint32_t g_fit_for[2];       // the crop the current fit-sized swapchain was made for
// "fit" -> 0, "1".."4" -> the divisor, anything else -> -1.
static int present_divisor_parse(const char *s) {
    if (!strcmp(s, "fit")) return 0;
    char *end; long n = strtol(s, &end, 10);
    return end != s && !*end && n >= 1 && n <= 4 ? (int)n : -1;
}
// The window's aspect at the scale where the crop fits exactly (Ocarina of Time: 1920x1080 in 3040x1904 -> 1920x1203), so the
// present blit copies the picture without scaling and the display hardware does the one scaling step (tn18a: the stretch is
// 0.54 ms at 3040x1904). Never larger than the window; no crop yet -> the window.
static VkExtent2D present_fit_extent(VkExtent2D win, uint32_t cw, uint32_t ch) {
    if (!cw || !ch || !win.width || !win.height) return win;
    double s = fmax((double)cw / win.width, (double)ch / win.height);
    if (s >= 1) return win;
    return (VkExtent2D){(uint32_t)lround(win.width * s), (uint32_t)lround(win.height * s)};
}
static int present_size_poll(void) {
    static int initialized; static const char *control; static uint64_t next;
    unsigned divisor = g_present_divisor;
    if (!initialized) {
        initialized = 1; control = getenv("DM_VK_PRESENT_CONTROL");
        const char *e = getenv("DM_VK_PRESENT_DIVISOR");
        if (e) { int n = present_divisor_parse(e); if (n >= 0) divisor = (unsigned)n;
            else VKLOG("[RED] presentation divisor must be 1..4 or fit; keeping native size"); }
    }
    if (control && *control) {
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t now = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
        if (now >= next) {
            next = now + 1000000000ull;
            FILE *f = fopen(control, "r");
            if (f) { char w[8]; char extra; int fields = fscanf(f, "%7s %c", w, &extra); fclose(f);
                int n = fields == 1 ? present_divisor_parse(w) : -1; if (n >= 0) divisor = (unsigned)n; }
        }
    }
    // shortcut: a game that changes its crop every frame would remake the swapchain every frame; none seen yet (Ocarina sets it once)
    if (divisor == g_present_divisor) return !divisor && (g_fit_for[0] != g_source_size[2] || g_fit_for[1] != g_source_size[3]);
    g_present_divisor = divisor;
    if (divisor) VKLOG("presentation divisor %u: guest render targets unchanged", divisor);
    else VKLOG("presentation size fits the game's picture: guest render targets unchanged");
    return 1;
}

// These timestamps bracket the fully recorded presentation command buffer,
// excluding guest replay/recording and compositor work after queue present.
// Each result is read only after its existing present-slot fence completes.
static VkQueryPool g_present_queries;
static uint64_t g_present_tick_mask;
typedef struct { uint64_t ticket; double time; uint32_t size[6]; int pending; } present_sample;
static present_sample g_present_samples[8];
static FILE *g_present_times_file;
static void present_times_init(void) {
    static int initialized; if (initialized) return; initialized = 1;
    const char *e = getenv("DM_VK_PRESENT_TIMES"); if (!e || !atoi(e)) return;
    uint32_t n = 0; vkGetPhysicalDeviceQueueFamilyProperties(V.pd, &n, NULL);
    VkQueueFamilyProperties *q = calloc(n, sizeof *q); if (!q) return;
    vkGetPhysicalDeviceQueueFamilyProperties(V.pd, &n, q);
    uint32_t bits = V.qf < n ? q[V.qf].timestampValidBits : 0; free(q);
    if (!bits) { VKLOG("[RED] presentation timing unavailable on this queue"); return; }
    g_present_tick_mask = bits >= 64 ? UINT64_MAX : (1ull << bits) - 1;
    VkQueryPoolCreateInfo ci = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, NULL, 0, VK_QUERY_TYPE_TIMESTAMP, 16};
    if (vkCreateQueryPool(V.dev, &ci, NULL, &g_present_queries)) { g_present_queries = VK_NULL_HANDLE; return; }
    const char *path = getenv("DM_VK_PRESENT_TIMES_OUT");
    if (path && *path) {
        g_present_times_file = fopen(path, "w");
        if (g_present_times_file) {
            setvbuf(g_present_times_file, NULL, _IOLBF, 0);
            fprintf(g_present_times_file, "ticket\ttime_s\tsource_w\tsource_h\tcrop_w\tcrop_h\tpresent_w\tpresent_h\tgpu_ms\n");
        } else VKLOG("[RED] cannot write presentation timing file");
    }
}
static void present_times_collect(unsigned k) {
    present_sample *s = &g_present_samples[k];
    if (!g_present_queries || !s->pending) return;
    uint64_t ticks[2];
    VkResult r = vkGetQueryPoolResults(V.dev, g_present_queries, k * 2, 2, sizeof ticks, ticks, 8, VK_QUERY_RESULT_64_BIT);
    if (r == VK_SUCCESS) {
        double ms = ((ticks[1] - ticks[0]) & g_present_tick_mask) * (double)V.props.limits.timestampPeriod / 1e6;
        if (g_present_times_file) fprintf(g_present_times_file, "%llu\t%.6f\t%u\t%u\t%u\t%u\t%u\t%u\t%.6f\n",
            (unsigned long long)s->ticket, s->time, s->size[0], s->size[1], s->size[2], s->size[3], s->size[4], s->size[5], ms);
    } else VKLOG("[RED] completed presentation timestamps unavailable: %d", r);
    s->pending = 0;
}

// WSI decisions and their later driver feedback, in CLOCK_MONOTONIC nanoseconds.
// Batch feedback from the existing timing poll and write after releasing the Vulkan queue lock.
typedef struct {
    uint64_t decision_ns, refresh_ns, previous_refresh_ns, polled_refresh_ns, anchor_ns;
    uint64_t previous_target_ns, candidate_ns, target_ns, gpu_budget_ns, period_ns;
    vk_pace_gpu_sample gpu_sample;
    const char *reason;
    int focus;
    uint32_t feedback_count;
    struct { VkPastPresentationTimingGOOGLE timing; uint64_t ticket; } feedback[16];
} pace_trace;
static FILE *g_pace_trace;
static void pace_trace_init(void) {
    static int initialized;
    if (initialized) return;
    initialized = 1;
    const char *path = getenv("DM_VK_PACE_TRACE");
    if (!path || !*path || !V.has_dtiming) return;
    g_pace_trace = fopen(path, "w");
    if (!g_pace_trace) { VKLOG("[RED] cannot write pacing trace"); return; }
    static char buffer[65536];
    setvbuf(g_pace_trace, buffer, _IOFBF, sizeof buffer);
    fputs("event\tpresent_id\tticket\tdecision_ns\trefresh_ns\tprevious_refresh_ns\tpolled_refresh_ns\tanchor_ns\tprevious_target_ns\tcandidate_ns\ttarget_ns\tgpu_budget_ns\tdesired_ns\tactual_ns\tearliest_ns\tmargin_ns\tperiod_ns\tfocus\treason\tresult"
          "\traw_frame_plus_one\tselected_frame_plus_one\traw_gpu_ns\tselected_gpu_ns\traw_compile_overlap\tcompile_samples_skipped\n", g_pace_trace);
}
static void pace_trace_write(const pace_trace *p, VkPresentTimeGOOGLE sent, uint64_t ticket, VkResult result) {
    for (uint32_t i = 0; i < p->feedback_count; i++) {
        const VkPastPresentationTimingGOOGLE *t = &p->feedback[i].timing;
        fprintf(g_pace_trace, "feedback\t%u\t%llu\t0\t0\t0\t0\t0\t0\t0\t0\t0\t%llu\t%llu\t%llu\t%llu\t0\t0\t-\t0\t0\t0\t0\t0\t0\t0\n",
                t->presentID, (unsigned long long)p->feedback[i].ticket, (unsigned long long)t->desiredPresentTime,
                (unsigned long long)t->actualPresentTime, (unsigned long long)t->earliestPresentTime, (unsigned long long)t->presentMargin);
    }
    fprintf(g_pace_trace, "submit\t%u\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t0\t0\t0\t%llu\t%d\t%s\t%d\t%llu\t%llu\t%llu\t%llu\t%u\t%u\n",
            sent.presentID, (unsigned long long)ticket, (unsigned long long)p->decision_ns,
            (unsigned long long)p->refresh_ns, (unsigned long long)p->previous_refresh_ns,
            (unsigned long long)p->polled_refresh_ns, (unsigned long long)p->anchor_ns,
            (unsigned long long)p->previous_target_ns, (unsigned long long)p->candidate_ns, (unsigned long long)p->target_ns,
            (unsigned long long)p->gpu_budget_ns, (unsigned long long)sent.desiredPresentTime,
            (unsigned long long)p->period_ns, p->focus, p->reason, result,
            (unsigned long long)p->gpu_sample.raw_frame_plus_one, (unsigned long long)p->gpu_sample.selected_frame_plus_one,
            (unsigned long long)p->gpu_sample.raw_ns, (unsigned long long)p->gpu_sample.selected_ns,
            p->gpu_sample.raw_compile_overlap, p->gpu_sample.skipped);
}
