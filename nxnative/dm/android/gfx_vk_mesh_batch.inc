// Bounded argument preparation along replay's actual call/return path. Memory
// writers, target changes and ordering operations still end every run.
enum { MESH_BATCH_DRAWS = 32, MESH_BATCH_OPS = 512, MESH_BATCH_BYTES = 65536, MESH_BATCH_DEPTH = 32 };
typedef struct {
    const uint8_t *op;
    uint64_t args, mesh, task;
    uint32_t limit;
    VkBuffer source, converted;
    VkDeviceSize from, to;
    uint64_t snapshot;
    int used;
} mesh_batch_entry;
static struct {
    mesh_batch_entry entries[MESH_BATCH_DRAWS];
    unsigned count;
    uint64_t epoch;
    uint64_t runs, draws, reused;
    uint64_t stops[64];
} g_mesh_batch;
// Live replay ancestry lets a scan starting inside a child resume its caller.
// Deeper live stacks retain ordinary one-record conversion instead of guessing.
static const uint8_t *g_mesh_returns[MESH_BATCH_DEPTH];
static unsigned g_mesh_depth;
static void mesh_batch_stream_begin(void) { g_mesh_depth = 0; g_mesh_batch.count = 0; }
static void mesh_batch_call_begin(const uint8_t *resume) {
    if (g_mesh_depth < MESH_BATCH_DEPTH) g_mesh_returns[g_mesh_depth] = resume;
    g_mesh_depth++;
}
static void mesh_batch_call_end(void) { g_mesh_depth--; }

static void mesh_batch_stop(uint32_t op, vkshader_t *const shaders[8], int writer) {
    if (!mesh_indirect_metrics()) return;
    if (op < 64) g_mesh_batch.stops[op]++;
    // Bounded examples explain whether a boundary is an operation or shader
    // side effect, without tracing every draw on a diagnostic route.
    static struct { uint64_t mesh, task, pixel; uint32_t op; int writer; } seen[24];
    static unsigned count;
    uint64_t mesh = shaders[7] ? shaders[7]->key : 0, task = shaders[6] ? shaders[6]->key : 0;
    uint64_t pixel = shaders[1] ? shaders[1]->key : 0;
    for (unsigned i = 0; i < count; i++) if (seen[i].mesh == mesh && seen[i].task == task &&
        seen[i].pixel == pixel && seen[i].op == op && seen[i].writer == writer) return;
    if (count == 24) return;
    seen[count].mesh=mesh;seen[count].task=task;seen[count].pixel=pixel;seen[count].op=op;seen[count++].writer=writer;
    VKLOG("mesh batch boundary: op=%u writer=%d mesh=%016llx task=%016llx pixel=%016llx",op,writer,
        (unsigned long long)mesh,(unsigned long long)task,(unsigned long long)pixel);
    if (writer) for (unsigned st = 0; st < 8; st++) {
        const vkshader_t *s = shaders[st]; if (!s) continue;
        if (s->xfb || s->raw_writer) VKLOG("  stage=%u key=%016llx xfb=%d raw_writer=%d",st,(unsigned long long)s->key,s->xfb,s->raw_writer);
        for (int b = 0; b < s->nbind; b++) if (s->b[b].desc == RD_STORAGE || s->b[b].desc == RD_STORAGE_TBUF ||
            s->b[b].kind == RK_GMEM_LOG || (s->b[b].flags & 4))
            VKLOG("  stage=%u key=%016llx binding=%d kind=%u desc=%u flags=%u",st,(unsigned long long)s->key,b,s->b[b].kind,s->b[b].desc,s->b[b].flags);
    }
}

static int mesh_batch_on(void) {
    const char *value = getenv("DM_VK_MESH_INDIRECT_BATCH");
    // Candidate remains opt-in until a quiet, matched game comparison.
    return value && atoi(value) != 0;
}
static int mesh_batch_state(uint32_t op) {
    switch (op) {
    case OP_BEGIN: case OP_VIEWPORTS: case OP_SCISSOR: case OP_DEPTH_RANGE:
    case OP_BIND_PROGRAM: case OP_BIND_STATE: case OP_BIND_VATTR:
    case OP_BIND_VSTREAM: case OP_BIND_VBUF: case OP_BIND_VBUF1:
    case OP_BIND_UBO: case OP_BIND_UBO_SMALL: case OP_BIND_SSBO:
    case OP_BIND_TEX: case OP_BIND_TEX1: case OP_BIND_SAMP: case OP_BIND_IMG:
    case OP_SET_TEX_POOL: case OP_SET_SAMP_POOL: case OP_STENCIL:
    case OP_POLY_OFFSET: case OP_BLEND_COLOR: case OP_DEPTH_CLAMP:
    case OP_RAST_DISCARD: case OP_VP_SWIZZLE: case OP_PRIM_RESTART:
    case OP_ALPHA_REF: case OP_PUSH_CONST: case OP_RENDER_COND:
        return 1;
    // Reports publish to guest memory only after this entire submission
    // completes (completion_main). No draw of it can observe that write.
    // Query timestamps themselves do not write any argument buffer.
    case OP_REPORT_COUNTER:
    // Reset changes counter state, not guest buffers. Only rasterized samples
    // contribute to samples-passed; argument-conversion dispatches do not.
    case OP_RESET_COUNTER:
        return 1;
    default: return 0;
    }
}
static int mesh_batch_readonly(vkshader_t *const shaders[8], int mesh) {
    const unsigned stages[3] = {mesh ? 7u : 0u, 1, mesh ? 6u : 2u};
    if (!shaders[stages[0]]) return 0;
    for (unsigned i = 0; i < 3; i++) {
        const vkshader_t *shader = shaders[stages[i]];
        if (!shader) continue;
        if (shader->xfb || shader->raw_writer) return 0;
        for (int b = 0; b < shader->nbind; b++) {
            const dmsv_bind *binding = &shader->b[b];
            if (binding->desc == RD_STORAGE || binding->desc == RD_STORAGE_TBUF ||
                binding->kind == RK_GMEM_LOG ||
                (binding->flags & 4)) return 0;
        }
    }
    return 1;
}
void vk_mesh_batch_counts(uint64_t *runs, uint64_t *draws, uint64_t *reused) {
    *runs = g_mesh_batch.runs; *draws = g_mesh_batch.draws; *reused = g_mesh_batch.reused;
}
void vk_mesh_batch_report(void) {
    VKLOG("mesh indirect batches: runs=%llu prepared=%llu reused=%llu",
        (unsigned long long)g_mesh_batch.runs, (unsigned long long)g_mesh_batch.draws,
        (unsigned long long)g_mesh_batch.reused);
    g_mesh_batch.runs = g_mesh_batch.draws = g_mesh_batch.reused = 0;
    for (unsigned op = 0; op < 64; op++) if (g_mesh_batch.stops[op]) {
        VKLOG("mesh batch boundaries: op=%u count=%llu",op,(unsigned long long)g_mesh_batch.stops[op]);
        g_mesh_batch.stops[op] = 0;
    }
}
// Resolve only shader identities/reflection; never mutate live binding state.
// Unknown declarations stop lookahead, including an unavailable pixel shader.
static int mesh_batch_program(const p_bind_program *binding, vkshader_t *shaders[8]) {
    unsigned mask = (unsigned)binding->stages & 255u;
    if (!mask) return 1;
    for (unsigned st = 0; st < 8; st++) if (mask >> st & 1) shaders[st] = NULL;
    if (!binding->prog) return 1;
    int vk_shader_stage(uint64_t key);
    for (unsigned i = 0; i < 6; i++) {
        uint8_t bytes[8];
        if (!prog_key(binding->prog, i, bytes)) break;
        uint64_t key = key64(bytes);
        int stage = key ? vk_shader_stage(key) : -1;
        if (stage < 0) stage = prog_stage(binding->prog, i);
        if (stage < 0 || stage > 7) return 0;
        if (!(mask >> stage & 1)) continue;
        shaders[stage] = vk_shader(key, stage);
        if (!shaders[stage]) return 0;
    }
    return 1;
}
static uint32_t mesh_batch_limit(vkshader_t *task) {
    uint32_t axis = task ? V.mesh.maxTaskWorkGroupCount[0] : V.mesh.maxMeshWorkGroupCount[0];
    uint32_t total = task ? V.mesh.maxTaskWorkGroupTotalCount : V.mesh.maxMeshWorkGroupTotalCount;
    return axis < total ? axis : total;
}
static void mesh_batch_step(uint32_t op) {
    if (!g_mesh_batch.count) return;
    if (g_mesh_batch.epoch != g_set_epoch) { g_mesh_batch.count = 0; return; }
    if (op == OP_CALL || op == OP_JUMP || (op == OP_END && g_mesh_depth)) return;
    int mesh = op == OP_DRAW_MESH || op == OP_DRAW_MESH_INDIRECT;
    if (mesh_batch_state(op)) return;
    if ((mesh || op == OP_DRAW || op == OP_DRAW_IDX) && mesh_batch_readonly(S.sh, mesh)) return;
    g_mesh_batch.count = 0;
}
static unsigned mesh_batch_plan(const uint8_t *op, uint64_t args) {
    g_mesh_batch.count = 0;
    vkshader_t *shaders[8]; memcpy(shaders, S.sh, sizeof shaders);
    const uint8_t *cursor = op;
    const uint8_t *returns[MESH_BATCH_DEPTH];
    unsigned depth = g_mesh_depth;
    if (depth <= MESH_BATCH_DEPTH) memcpy(returns,g_mesh_returns,depth*sizeof *returns);
    size_t walked = 0;
    for (unsigned n = 0; depth <= MESH_BATCH_DEPTH && cursor && n < MESH_BATCH_OPS && g_mesh_batch.count < MESH_BATCH_DRAWS; n++) {
        op_hdr header; memcpy(&header, cursor, sizeof header);
        if (header.size < 8 || (header.size & 7) || header.size > MESH_BATCH_BYTES - walked) break;
        const uint8_t *payload = cursor + 8;
        if (header.op == OP_END) {
            if (!depth) { mesh_batch_stop(header.op,shaders,0); break; }
            walked += header.size; cursor = returns[--depth]; continue;
        }
        if (header.op == OP_CALL || header.op == OP_JUMP) {
            if (header.size < 16 || (header.op == OP_CALL && depth == MESH_BATCH_DEPTH)) {
                mesh_batch_stop(header.op,shaders,0); break;
            }
            const uint8_t *target;memcpy(&target,payload,sizeof target);
            if (!target || ((uintptr_t)target & 7)) { mesh_batch_stop(header.op,shaders,0); break; }
            if (header.op == OP_CALL) returns[depth++] = cursor + header.size;
            walked += header.size;cursor = target;continue;
        }
        int mesh = header.op == OP_DRAW_MESH || header.op == OP_DRAW_MESH_INDIRECT;
        if (header.op == OP_BIND_PROGRAM) {
            if (header.size < 8 + sizeof(p_bind_program) || !mesh_batch_program((const p_bind_program *)payload, shaders)) {
                mesh_batch_stop(header.op,shaders,0); break;
            }
        } else if (header.op == OP_DRAW_MESH_INDIRECT) {
            if (header.size < 8 + sizeof(p_draw_mesh_indirect) || !shaders[7]) break;
            if (shaders[7]->mesh.task_input != (shaders[6] != NULL) ||
                (shaders[6] && (!V.has_task || shaders[6]->mesh.payload_bytes != shaders[7]->mesh.payload_bytes))) break;
            uint64_t address; memcpy(&address, payload, sizeof address);
            mesh_batch_entry entry = {.op = cursor, .args = address, .mesh = shaders[7]->key,
                .task = shaders[6] ? shaders[6]->key : 0, .limit = mesh_batch_limit(shaders[6])};
            if ((address & 3) || !vk_buf_at(address, 8, &entry.source, &entry.from)) break;
            g_mesh_batch.entries[g_mesh_batch.count++] = entry;
            // The first draw still gets its own conversion when it writes.
            if (!mesh_batch_readonly(shaders, 1)) { mesh_batch_stop(header.op,shaders,1); break; }
        } else if (mesh || header.op == OP_DRAW || header.op == OP_DRAW_IDX) {
            if (!mesh_batch_readonly(shaders, mesh)) { mesh_batch_stop(header.op,shaders,1); break; }
        } else if (!mesh_batch_state(header.op)) { mesh_batch_stop(header.op,shaders,0); break; }
        walked += header.size;
        cursor += header.size;
        if (!mesh_batch_on()) break;
    }
    // Without a stream (or with a refused header), keep ordinary conversion.
    if (!g_mesh_batch.count) {
        mesh_batch_entry entry = {.op = op, .args = args, .mesh = S.sh[7]->key,
            .task = S.sh[6] ? S.sh[6]->key : 0, .limit = mesh_batch_limit(S.sh[6])};
        if (vk_buf_at(args, 8, &entry.source, &entry.from)) g_mesh_batch.entries[g_mesh_batch.count++] = entry;
    }
    return g_mesh_batch.count;
}
