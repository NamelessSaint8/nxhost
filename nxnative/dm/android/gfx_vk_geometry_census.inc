// DM_VK_GEOMETRY_CENSUS=<basename> records between the next two visible
// guest presents. It does not read back GPU data or change replay commands.
enum { GEOMETRY_CENSUS_LIMIT = 32000 };
static unsigned g_census_pass, g_census_rows, g_census_indexed;
static uint64_t g_census_draw_start;
static char g_census_buffer[512 * 1024];

void vk_geometry_census_frame(void) {
    if (g_geometry_census) {
        fprintf(g_geometry_census, "end\t%llu\t%u\t%u\t%u\n",
                (unsigned long long)(g_vkst.draws - g_census_draw_start), g_census_indexed,
                g_census_rows, g_census_rows > GEOMETRY_CENSUS_LIMIT);
        int error = ferror(g_geometry_census);
        if (fclose(g_geometry_census) || error) VKLOG("geometry census write failed");
        else VKLOG("geometry census complete: %u passes, %u direct indexed draws", g_census_pass, g_census_indexed);
        g_geometry_census = NULL;
    }
    const char *name = getenv("DM_VK_GEOMETRY_CENSUS");
    if (!name || !*name) return;
    const char *root = getenv("DM_ROOT");
    char path[1024];
    const char *allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
    size_t len = strspn(name, allowed);
    if (root && len && len <= 64 && !name[len] &&
        snprintf(path, sizeof path, "%s/captures/%s.tsv", root, name) < (int)sizeof path) {
        g_geometry_census = fopen(path, "wbx");
        if (g_geometry_census) {
            setvbuf(g_geometry_census, g_census_buffer, _IOFBF, sizeof g_census_buffer);
            fprintf(g_geometry_census, "geometry-census\t3\t%llu\n", (unsigned long long)g_tex_frame);
            fputs("# P\tpass\tsubmission\tlocal_pass\twidth\theight\tcolors\tdepth_format\tdepth_serial\tdepth_pool\tdepth_offset\tdepth_load\tdepth_store\tstencil_load\tdepth_mip:count:layer:count\tcolor_serial:load...\n"
                  "# C\tpass\taspect\tslot\tx\ty\tw\th\n"
                  "# D\tpass\tvs\tfs\tindex\tcount\tindex_bytes\tprim\trestart\tbase_vertex\tinstances\tbase_instance\tattr0_address\tattr0_vk_format\tattr0_offset\tattr0_stride\tattr0_divisor\tattr0_buffer_size\tdepth_test\tdepth_write\tdepth_func\tcolor_mask\tx\ty\tw\th\tvp_x\tvp_y\tvp_w\tvp_h\tc2_prefix_bytes:hash\tc2_model_bytes:hash\tc12_projection_bytes:hash\tc12_origin_bytes:hash\n"
                  "# S\tpass\tsubmission\tstage\tshader\tbinding\tdepth_pool\tdepth_offset\tdepth_mip:count:layer:count\n"
                  "# E\tlast_pass\tsubmission\top\tvalue\n"
                  "# end\treplay_draws\tdirect_indexed\trows\ttruncated\n", g_geometry_census);
            g_census_pass = g_census_rows = g_census_indexed = 0;
            g_census_draw_start = g_vkst.draws;
            VKLOG("geometry census armed: %s", path);
        } else VKLOG("cannot open geometry census: %s", path);
    } else VKLOG("invalid geometry census basename or missing DM_ROOT");
    unsetenv("DM_VK_GEOMETRY_CENSUS");
}

static void geometry_census_view(vkimg_t *image, VkImageView view) {
    VkImageViewCreateInfo desc;
    if (!image || !view || !vk_tex_view_description(image, view, &desc)) {
        fputs("\t-", g_geometry_census);
        return;
    }
    VkImageSubresourceRange r = desc.subresourceRange;
    fprintf(g_geometry_census, "\t%u:%u:%u:%u", r.baseMipLevel, r.levelCount, r.baseArrayLayer, r.layerCount);
}

static void geometry_census_pass(vkimg_t *depth) {
    g_census_pass++;
    if (++g_census_rows > GEOMETRY_CENSUS_LIMIT) return;
    fprintf(g_geometry_census, "P\t%u\t%llu\t%d\t%u\t%u\t%u\t%u\t%llu\t%llx\t%llx\t%d\t%d\t%d",
            g_census_pass, (unsigned long long)g_set_epoch, g_sub_pass - 1, S.pass_w, S.pass_h,
            P_ri.colorAttachmentCount, S.dfmt, (unsigned long long)(depth ? S.rt_dep.serial : 0),
            (unsigned long long)(depth ? depth->pool : 0), (unsigned long long)(depth ? depth->off : 0),
            depth ? (int)P_da.loadOp : -1, depth ? (int)P_da.storeOp : -1,
            P_sa.imageView ? (int)P_sa.loadOp : -1);
    geometry_census_view(depth, P_da.imageView);
    for (unsigned i = 0; i < P_ri.colorAttachmentCount; i++) {
        const vkimg_t *color = P_ca[i].imageView ? P_att[i].im : NULL;
        fprintf(g_geometry_census, "\t%llu:%d", (unsigned long long)(color ? S.rt_col[i].serial : 0),
                color ? (int)P_ca[i].loadOp : -1);
    }
    fputc('\n', g_geometry_census);
}

static void geometry_census_clear(VkImageAspectFlags aspect, unsigned slot, VkRect2D rect) {
    if (++g_census_rows > GEOMETRY_CENSUS_LIMIT) return;
    fprintf(g_geometry_census, "C\t%u\t%u\t%u\t%d\t%d\t%u\t%u\n",
            g_census_pass, aspect, slot, rect.offset.x, rect.offset.y, rect.extent.width, rect.extent.height);
}

// Capture readable prefixes of guest VS uniform slots, including deferred
// writes. An unavailable prefix is reported as empty. A matching prefix
// does not establish equivalent vertex programs or complete transforms.
static void geometry_census_uniform(const vkshader_t *vs, unsigned slot, size_t offset, size_t size) {
    uint8_t data[256];
    const p_bind_buf *binding = &S.ubo[0][slot];
    int used = 0;
    for (int i = 0; i < vs->nbind; i++)
        if (vs->b[i].kind == RK_CBUF && vs->b[i].reg == (int)slot) { used = 1; break; }
    if (!used || !binding->addr || binding->size < offset + size) {
        fputs("\t0:0", g_geometry_census);
        return;
    }
    uint64_t address = binding->addr + offset;
    const vkpool_t *pool = vk_pool_of(address, size);
    if (!pool || !vk_pool_cpu_exact(pool, address, size)) {
        fputs("\t0:0", g_geometry_census);
        return;
    }
    vk_ubd_read(address, size, data);
    fprintf(g_geometry_census, "\t%zu:%016llx", size,
            (unsigned long long)fnv(1469598103934665603ull, data, size));
}

static void geometry_census_draw(const p_draw_idx *d, unsigned instances, unsigned index_bytes) {
    g_census_indexed++;
    if (++g_census_rows > GEOMETRY_CENSUS_LIMIT) return;
    const vkshader_t *vs = S.sh[0];
    va_st attr;
    memcpy(&attr, &S.vattr[0], sizeof attr);
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint64_t address = 0, size = 0;
    unsigned stride = 0, divisor = 0;
    if (vs && (vs->local[0] & 1) && attr.fmt && attr.stream < 16) {
        format = vertex_format(attr.fmt, (vs->local[1] | vs->local[2]) & 1, vs->local[1] & 1);
        address = S.vbuf[attr.stream].address;
        size = S.vbuf[attr.stream].size;
        stride = S.vstream[attr.stream].stride;
        divisor = S.vstream[attr.stream].divisor;
    }
    VkRect2D sc = scissor_rect();
    fprintf(g_geometry_census, "D\t%u\t%016llx\t%016llx\t%llx\t%d\t%u\t%d\t%d\t%d\t%u\t%u"
            "\t%llx\t%u\t%u\t%u\t%u\t%llu\t%d\t%d\t%d\t%08x"
            "\t%d\t%d\t%u\t%u\t%g\t%g\t%g\t%g",
            g_census_pass, (unsigned long long)(vs ? vs->key : 0),
            (unsigned long long)(S.sh[1] ? S.sh[1]->key : 0), (unsigned long long)d->ibuf,
            d->count, index_bytes, d->prim, S.prim_restart, d->base_vertex, instances, (unsigned)d->base_instance,
            (unsigned long long)address, format, attr.offset, stride, divisor, (unsigned long long)size,
            S.ds.dt, S.ds.dw, S.ds.df, S.chmask.mask, sc.offset.x, sc.offset.y, sc.extent.width, sc.extent.height,
            S.vp[0][0], S.vp[0][1], S.vp[0][2], S.vp[0][3]);
    if (vs) {
        // These guest slots supply model and camera terms in Fallout 4's
        // dominant static depth, shadow and material vertex programs.
        geometry_census_uniform(vs, 2, 0, 256);
        geometry_census_uniform(vs, 2, 0, 64);
        geometry_census_uniform(vs, 12, 128, 64);
        geometry_census_uniform(vs, 12, 560, 16);
    }
    else fputs("\t0:0\t0:0\t0:0\t0:0", g_geometry_census);
    fputc('\n', g_geometry_census);
}

static void geometry_census_sample(vkimg_t *image, VkImageView view, int stage, unsigned binding) {
    if (!image || image->fmt != VK_FORMAT_D16_UNORM || image->w != 2048 || image->h != 2048) return;
    if (++g_census_rows > GEOMETRY_CENSUS_LIMIT) return;
    fprintf(g_geometry_census, "S\t%u\t%llu\t%d\t%016llx\t%u\t%llx\t%llx",
            g_census_pass, (unsigned long long)g_set_epoch, stage,
            (unsigned long long)(S.sh[stage] ? S.sh[stage]->key : 0), binding,
            (unsigned long long)image->pool, (unsigned long long)image->off);
    geometry_census_view(image, view);
    fputc('\n', g_geometry_census);
}

static void geometry_census_op(unsigned op, const uint8_t *payload) {
    const char *name;
    uint64_t value = 0;
    switch (op) {
    case OP_BARRIER: name = "barrier"; value = *(const uint32_t *)payload; break;
    case OP_DISPATCH: name = "dispatch"; value = S.sh[5] ? S.sh[5]->key : 0; break;
    case OP_CLEAR_TEX: name = "clear-texture"; break;
    case OP_COPY_T2T: name = "copy-t2t"; break;
    case OP_COPY_T2B: name = "copy-t2b"; break;
    case OP_COPY_B2T: name = "copy-b2t"; break;
    case OP_REPORT_COUNTER: name = "report"; memcpy(&value, payload, sizeof value); break;
    case OP_RESET_COUNTER: name = "reset"; memcpy(&value, payload, sizeof value); break;
    default: return;
    }
    if (++g_census_rows > GEOMETRY_CENSUS_LIMIT) return;
    fprintf(g_geometry_census, "E\t%u\t%llu\t%s\t%llx\n", g_census_pass,
            (unsigned long long)g_set_epoch, name, (unsigned long long)value);
}
