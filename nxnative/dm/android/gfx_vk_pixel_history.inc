// One-frame pixel history with original shaders. Each sample ends the pass and
// waits for a colour/depth copy, so this diagnoses ownership, not performance.
static struct {
    int enabled, active;
    unsigned width, height, x, y, rows, grid;
    unsigned points, xs[64], ys[64];
    unsigned key_count;
    uint64_t keys[32];
    uint64_t after, frame;
    FILE *file;
} g_pixel_history;

void vk_pixel_history_finish(void) {
    if (!g_pixel_history.active) return;
    if (g_pixel_history.file) fclose(g_pixel_history.file);
    g_pixel_history.file = NULL;
    g_pixel_history.active = 0;
    g_pixel_history.enabled = 0;
    VKLOG("pixel history: present %llu, %u events; pass boundaries and waits perturbed",
          (unsigned long long)g_pixel_history.frame, g_pixel_history.rows);
}

// Arm through ctl.txt at the affected view, or provide an absolute present
// threshold at startup. Consume each request so the same view can be sampled again.
static void pixel_history_read(void) {
    const char *option = getenv("DM_VK_PIXEL_HISTORY");
    if (!option || !*option) return;
    vk_pixel_history_finish();
    memset(&g_pixel_history, 0, sizeof g_pixel_history);
    unsigned long long after = 0;
    int length = 0;
    int fields = sscanf(option, "%ux%u:%u,%u%n", &g_pixel_history.width,
                        &g_pixel_history.height, &g_pixel_history.x, &g_pixel_history.y, &length);
    int valid = fields == 4 && !option[length];
    if (fields == 4 && option[length] == '#') {
        int threshold_length = 0;
        const char *threshold = option + length + 1;
        valid = *threshold >= '0' && *threshold <= '9' &&
                sscanf(threshold, "%llu%n", &after, &threshold_length) == 1 && !threshold[threshold_length];
    }
    setenv("DM_VK_PIXEL_HISTORY", "", 1);
    if (!valid || g_pixel_history.x >= g_pixel_history.width || g_pixel_history.y >= g_pixel_history.height) {
        VKLOG("[RED] invalid DM_VK_PIXEL_HISTORY; history disabled");
        return;
    }
    g_pixel_history.after = after;
    const char *grid = getenv("DM_VK_PIXEL_HISTORY_GRID");
    unsigned side = grid ? (unsigned)strtoul(grid, NULL, 10) : 1;
    g_pixel_history.grid = side >= 1 && side <= 8 ? side : 1;
    for (const char *p = getenv("DM_VK_PIXEL_HISTORY_KEYS"); p && *p;) {
        char *end;
        uint64_t key = strtoull(p, &end, 16);
        if (g_pixel_history.key_count == 32 || !key || end == p || (*end && *end != ',') ||
            (*end == ',' && !end[1])) {
            VKLOG("[RED] invalid DM_VK_PIXEL_HISTORY_KEYS; history disabled");
            return;
        }
        g_pixel_history.keys[g_pixel_history.key_count++] = key;
        p = *end ? end + 1 : end;
    }
    const char *list = getenv("DM_VK_PIXEL_HISTORY_POINTS");
    for (const char *p = list; p && *p;) {
        unsigned x, y; int used = 0;
        if (g_pixel_history.points == 64 || sscanf(p, "%u,%u%n", &x, &y, &used) != 2 ||
            !used || x >= g_pixel_history.width || y >= g_pixel_history.height ||
            (p[used] && (p[used] != ';' || !p[used + 1]))) {
            VKLOG("[RED] invalid DM_VK_PIXEL_HISTORY_POINTS; history disabled");
            return;
        }
        unsigned i = g_pixel_history.points++;
        g_pixel_history.xs[i] = x; g_pixel_history.ys[i] = y;
        p += used; if (*p) p++;
    }
    g_pixel_history.enabled = 1;
}

static void pixel_history(int mesh, const char *operation, uint32_t count) {
    if (!g_pixel_history.enabled) return;
    if (g_pixel_history.active && g_tex_frame != g_pixel_history.frame) { vk_pixel_history_finish(); return; }
    if (g_tex_frame < g_pixel_history.after || !S.rt_has_col[0]) return;
    unsigned stages[3] = {mesh ? 7u : 0u, 1, mesh ? 6u : 2u};
    if (g_pixel_history.key_count) {
        int match = 0;
        for (unsigned i = 0; i < g_pixel_history.key_count; i++)
            for (unsigned j = 0; j < 3; j++)
                if (S.declared_sh[stages[j]] == g_pixel_history.keys[i]) match = 1;
        if (!match) return;
    }
    unsigned level = S.rt_has_cview[0] && S.rt_cview[0].set_levels ? S.rt_cview[0].base_level : 0;
    unsigned width = S.rt_col[0].d.width >> level, height = S.rt_col[0].d.height >> level;
    if (width != g_pixel_history.width || height != g_pixel_history.height) return;
    if (!g_pixel_history.active) {
        const char *root = getenv("DM_ROOT"); if (!root) return;
        char path[1100]; snprintf(path, sizeof path, "%s/pixel-history.tsv", root);
        g_pixel_history.file = fopen(path, "w"); if (!g_pixel_history.file) return;
        g_pixel_history.active = 1; g_pixel_history.frame = g_tex_frame;
        fprintf(g_pixel_history.file, "# present %llu size %ux%u pixel %u,%u grid %u; valid bit0 colour, bit1 depth; raw little-endian words\n",
                (unsigned long long)g_tex_frame, width, height, g_pixel_history.x, g_pixel_history.y, g_pixel_history.grid);
        fprintf(g_pixel_history.file, "event\top\tcount\tmesh\tfirst\tpixel\tthird\tfailed\tcolour_serial\tdepth_serial\tcolour_format\tvalid\tcolour\tdepth\tdt\tdw\tdf\twrite_mask\tx\ty\tdepth_format\n");
    }
    unsigned side = g_pixel_history.grid, points = g_pixel_history.points ? g_pixel_history.points : side * side, valid = 0;
    uint32_t values[128] = {0}; unsigned xs[64], ys[64];
    for (unsigned i = 0; i < points; i++) {
        xs[i] = g_pixel_history.points ? g_pixel_history.xs[i] : side == 1 ? g_pixel_history.x : width * (2 * (i % side) + 1) / (2 * side);
        ys[i] = g_pixel_history.points ? g_pixel_history.ys[i] : side == 1 ? g_pixel_history.y : height * (2 * (i / side) + 1) / (2 * side);
    }
    uint32_t format = S.cfmt[0];
    vkimg_t *colour = S.pass_open == 1 ? P_att[0].im : NULL;
    vkimg_t *depth = S.pass_open == 1 ? P_att[8].im : NULL;
    const vkfmt_t *f = vk_fmt(S.rt_col[0].d.format);
    if (colour && colour->samples == 1 && (colour->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
        f && !f->compressed && !f->depth && !f->stencil && f->bpb == 4) valid |= 1;
    unsigned depth_format = depth ? depth->fmt : 0;
    if (depth && depth->samples == 1 &&
        (depth_format == VK_FORMAT_D32_SFLOAT || depth_format == VK_FORMAT_D24_UNORM_S8_UINT ||
         depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT) &&
        (depth->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) valid |= 2;
    if (valid) {
        vk_end_pass_land(); VkBuffer buffer; VkDeviceSize offset;
        unsigned depth_start = (points * 4 + 15) & ~15u, bytes = depth_start + points * 4;
        uint8_t *mapped = vk_scratch(bytes, 16, &buffer, &offset); memset(mapped, 0, bytes);
        VkCommandBuffer cb = vk_cmd(); vk_img_barrier_all(cb);
        VkBufferImageCopy copy[64];
        for (unsigned i = 0; i < points; i++) {
            copy[i] = (VkBufferImageCopy){.bufferOffset = offset + i * 4, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1},
                .imageOffset = {(int32_t)xs[i], (int32_t)ys[i], 0}, .imageExtent = {1, 1, 1}};
            if (S.rt_has_cview[0] && S.rt_cview[0].set_layers) copy[i].imageSubresource.baseArrayLayer = S.rt_cview[0].min_layer;
        }
        if (valid & 1) vkCmdCopyImageToBuffer(cb, colour->img, VK_IMAGE_LAYOUT_GENERAL, buffer, points, copy);
        if (valid & 2) {
            for (unsigned i = 0; i < points; i++) {
                copy[i].bufferOffset = offset + depth_start + i * 4; copy[i].imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
                copy[i].imageSubresource.mipLevel = S.rt_has_dview && S.rt_dview.set_levels ? S.rt_dview.base_level : 0;
                copy[i].imageSubresource.baseArrayLayer = S.rt_has_dview && S.rt_dview.set_layers ? S.rt_dview.min_layer : 0;
            }
            vkCmdCopyImageToBuffer(cb, depth->img, VK_IMAGE_LAYOUT_GENERAL, buffer, points, copy);
        }
        vk_img_barrier_all(cb); vk_cmd_sync_host();
        for (unsigned i = 0; i < points; i++) { memcpy(values + i * 2, mapped + i * 4, 4); memcpy(values + i * 2 + 1, mapped + depth_start + i * 4, 4); }
    }
    for (unsigned i = 0; i < points; i++) fprintf(g_pixel_history.file, "%u\t%s\t%u\t%d\t%016llx\t%016llx\t%016llx\t%x\t%llu\t%llu\t%u\t%u\t%08x\t%08x\t%u\t%u\t%u\t%x\t%u\t%u\t%u\n",
        g_pixel_history.rows, operation, count, mesh, (unsigned long long)S.declared_sh[stages[0]],
        (unsigned long long)S.declared_sh[1], (unsigned long long)S.declared_sh[stages[2]], S.failed_sh,
        (unsigned long long)S.rt_col[0].serial, (unsigned long long)(S.rt_has_dep ? S.rt_dep.serial : 0),
        format, valid, values[i * 2], values[i * 2 + 1], S.ds.dt, S.ds.dw, S.ds.df, S.chmask.mask, xs[i], ys[i], depth_format);
    g_pixel_history.rows++;
    fflush(g_pixel_history.file);
    if (g_pixel_history.rows == 1024) vk_pixel_history_finish();
}
