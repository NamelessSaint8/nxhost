// Hagi's Vulkan generator uses member ArrayStride and an implicit column
// order for explicitly strided matrices. Normalize those two annotations
// before handing a shader to a Vulkan implementation with standard layouts.
enum {
    SPV_NAME = 5, SPV_ENTRY_POINT = 15, SPV_EXECUTION_MODE = 16, SPV_VARIABLE = 59,
    SPV_TYPE_ARRAY = 28, SPV_TYPE_RUNTIME_ARRAY = 29, SPV_TYPE_STRUCT = 30,
    SPV_DECORATE = 71, SPV_MEMBER_DECORATE = 72,
    SPV_ROW_MAJOR = 4, SPV_COL_MAJOR = 5, SPV_ARRAY_STRIDE = 6, SPV_MATRIX_STRIDE = 7,
    SPV_BUILTIN = 11, SPV_LOCATION = 30, SPV_INDEX = 32, SPV_FRAGMENT = 4, SPV_OUTPUT = 3,
    SPV_DEPTH_REPLACING = 12, SPV_FRAG_DEPTH = 22,
};

typedef struct {
    size_t type;
    uint32_t stride;
    int has_stride;
} guest_spv_type;

static int guest_spv_has_major(const uint32_t *code, size_t end, uint32_t type, uint32_t member) {
    for (size_t i = 5; i < end; i += code[i] >> 16) {
        if ((code[i] & 0xffff) == SPV_MEMBER_DECORATE && (code[i] >> 16) >= 4 &&
            code[i + 1] == type && code[i + 2] == member &&
            (code[i + 3] == SPV_ROW_MAJOR || code[i + 3] == SPV_COL_MAJOR)) return 1;
    }
    return 0;
}

static uint32_t *guest_spv_layouts(const VkShaderModuleCreateInfo *info, size_t *output_size) {
    const uint32_t *code = info->pCode;
    size_t count = info->codeSize / sizeof(*code);
    if (info->codeSize % sizeof(*code) || count < 5 || code[0] != 0x07230203 || !code[3] || code[3] > count ||
        count > SIZE_MAX / (2 * sizeof(*code))) return NULL;
    uint32_t bound = code[3];
    guest_spv_type *types = calloc(bound, sizeof(*types));
    if (!types) return NULL;

    size_t annotation_end = 5;
    for (size_t i = 5; i < count;) {
        uint32_t length = code[i] >> 16, op = code[i] & 0xffff;
        if (!length || length > count - i) { free(types); return NULL; }
        if (length >= 2 && code[i + 1] < bound) {
            guest_spv_type *type = &types[code[i + 1]];
            if (op == SPV_TYPE_ARRAY || op == SPV_TYPE_RUNTIME_ARRAY || op == SPV_TYPE_STRUCT) type->type = i;
            if (op == SPV_DECORATE && length == 4 && code[i + 2] == SPV_ARRAY_STRIDE) {
                type->stride = code[i + 3];
                type->has_stride = 1;
            }
        }
        if (op == SPV_MEMBER_DECORATE) annotation_end = i + length;
        i += length;
    }

    uint32_t *output = NULL;
    size_t written = 0;
    for (size_t i = 5; i < annotation_end;) {
        uint32_t length = code[i] >> 16;
        const uint32_t *inst = code + i;
        uint32_t addition[4];
        int replace = 0, append = 0;
        if ((inst[0] & 0xffff) == SPV_MEMBER_DECORATE && length == 5 && inst[1] < bound) {
            size_t type_at = types[inst[1]].type;
            if (inst[3] == SPV_ARRAY_STRIDE && type_at && (code[type_at] & 0xffff) == SPV_TYPE_STRUCT &&
                inst[2] < (code[type_at] >> 16) - 2) {
                uint32_t array = code[type_at + 2 + inst[2]];
                if (array < bound && types[array].type) {
                    uint32_t op = code[types[array].type] & 0xffff;
                    guest_spv_type *type = &types[array];
                    if ((op == SPV_TYPE_ARRAY || op == SPV_TYPE_RUNTIME_ARRAY) &&
                        (!type->has_stride || type->stride == inst[4])) {
                        replace = 1;
                        if (!type->has_stride) {
                            append = 1;
                            addition[0] = (4u << 16) | SPV_DECORATE;
                            addition[1] = array;
                            addition[2] = SPV_ARRAY_STRIDE;
                            addition[3] = inst[4];
                            type->stride = inst[4];
                            type->has_stride = 1;
                        }
                    }
                }
            } else if (inst[3] == SPV_MATRIX_STRIDE &&
                       !guest_spv_has_major(code, annotation_end, inst[1], inst[2])) {
                append = 1;
                addition[0] = (4u << 16) | SPV_MEMBER_DECORATE;
                addition[1] = inst[1];
                addition[2] = inst[2];
                addition[3] = SPV_COL_MAJOR;
            }
        }
        if ((replace || append) && !output) {
            output = malloc(2 * info->codeSize);
            if (!output) break;
            memcpy(output, code, i * sizeof(*output));
            written = i;
        }
        if (output) {
            if (!replace) {
                memcpy(output + written, inst, length * sizeof(*output));
                written += length;
            }
            if (append) {
                memcpy(output + written, addition, sizeof addition);
                written += 4;
            }
        }
        i += length;
    }
    free(types);
    if (output) {
        memcpy(output + written, code + annotation_end, (count - annotation_end) * sizeof(*output));
        *output_size = (written + count - annotation_end) * sizeof(*output);
    }
    return output;
}

// Hagi declares FragDepth even in shaders which leave depth to the
// rasterizer. Drop the declaration when it has no entry-point interface or
// DepthReplacing mode. Some Adreno shaders otherwise emit depth zero.
static uint32_t *guest_spv_unused_depth(const VkShaderModuleCreateInfo *info, size_t *output_size) {
    const uint32_t *code = info->pCode;
    const size_t count = info->codeSize / sizeof(*code);
    if (info->codeSize % sizeof(*code) || count < 5 || code[0] != 0x07230203) return NULL;
    uint32_t depth = 0;
    int fragment = 0;
    for (size_t i = 5; i < count; i += code[i] >> 16) {
        uint32_t n = code[i] >> 16, op = code[i] & 0xffff;
        if (!n || n > count - i) return NULL;
        if (op == SPV_ENTRY_POINT && n >= 4) {
            if (code[i + 1] != SPV_FRAGMENT) return NULL;
            fragment = 1;
        }
        if (op == SPV_EXECUTION_MODE && n >= 3 && code[i + 2] == SPV_DEPTH_REPLACING) return NULL;
        if (op == SPV_DECORATE && n == 4 && code[i + 2] == SPV_BUILTIN && code[i + 3] == SPV_FRAG_DEPTH)
            depth = code[i + 1];
    }
    if (!fragment || !depth) return NULL;
    for (size_t i = 5; i < count; i += code[i] >> 16) {
        uint32_t n = code[i] >> 16;
        if ((code[i] & 0xffff) != SPV_ENTRY_POINT) continue;
        size_t j = i + 3;
        for (; j < i + n; j++) {
            uint32_t characters = code[j];
            if (!(characters & 0xff) || !(characters & 0xff00) ||
                !(characters & 0xff0000) || !(characters & 0xff000000)) { j++; break; }
        }
        for (; j < i + n; j++) if (code[j] == depth) return NULL;
    }

    uint32_t *output = malloc(info->codeSize);
    if (!output) return NULL;
    memcpy(output, code, 5 * sizeof(*output));
    size_t written = 5;
    for (size_t i = 5; i < count; i += code[i] >> 16) {
        uint32_t n = code[i] >> 16, op = code[i] & 0xffff;
        if (((op == SPV_NAME || op == SPV_DECORATE) && n >= 2 && code[i + 1] == depth) ||
            (op == SPV_VARIABLE && n >= 4 && code[i + 2] == depth && code[i + 3] == SPV_OUTPUT)) continue;
        memcpy(output + written, code + i, n * sizeof(*output));
        written += n;
    }
    *output_size = written * sizeof(*output);
    return output;
}

typedef struct guest_dual_shader {
    VkDevice device;
    VkShaderModule original, variant;
    uint32_t *code;
    size_t size;
    struct guest_dual_shader *next;
} guest_dual_shader;

static pthread_mutex_t dual_shader_lock = PTHREAD_MUTEX_INITIALIZER;
static guest_dual_shader *dual_shaders;

static int guest_legacy_spirv(void) {
    const char *value = getenv("DM_GUEST_VK_LEGACY_SPIRV");
    return value && atoi(value);
}

// Hagi writes the secondary source at location 1. For pipelines that use it
// as a blend factor, the Vulkan output is the second index of location 0.
static guest_dual_shader *guest_dual_candidate(const VkShaderModuleCreateInfo *info) {
    const uint32_t *code = info->pCode;
    size_t count = info->codeSize / sizeof(*code);
    if (count < 5 || code[0] != 0x07230203 || count > SIZE_MAX / sizeof(*code) - 4) return NULL;
    size_t location = 0;
    for (size_t i = 5; i < count; i += code[i] >> 16) {
        uint32_t n = code[i] >> 16, op = code[i] & 0xffff;
        if (!n || n > count - i || (op == SPV_ENTRY_POINT && n >= 2 && code[i + 1] != SPV_FRAGMENT)) return NULL;
        if (op == SPV_DECORATE && n == 4 && code[i + 2] == SPV_LOCATION && code[i + 3] == 1) {
            uint32_t id = code[i + 1];
            for (size_t j = 5; j < count;) {
                uint32_t m = code[j] >> 16, kind = code[j] & 0xffff;
                if (!m || m > count - j) return NULL;
                if (kind == SPV_DECORATE && m == 4 && code[j + 1] == id && code[j + 2] == SPV_INDEX)
                    return NULL;
                if (kind == SPV_VARIABLE && m >= 4 && code[j + 2] == id && code[j + 3] == SPV_OUTPUT)
                    location = i;
                j += m;
            }
        }
    }
    if (!location) return NULL;
    guest_dual_shader *entry = calloc(1, sizeof(*entry));
    if (!entry) return NULL;
    entry->size = (count + 4) * sizeof(*code);
    entry->code = malloc(entry->size);
    if (!entry->code) { free(entry); return NULL; }
    uint32_t *dual = entry->code;
    memcpy(dual, code, (location + 4) * sizeof(*dual));
    dual[location + 3] = 0;
    dual[location + 4] = (4u << 16) | SPV_DECORATE;
    dual[location + 5] = code[location + 1];
    dual[location + 6] = SPV_INDEX;
    dual[location + 7] = 1;
    memcpy(dual + location + 8, code + location + 4, (count - location - 4) * sizeof(*dual));
    return entry;
}

static VkResult guest_dual_module(VkDevice device, VkShaderModule *module) {
    VkResult result = VK_SUCCESS;
    pthread_mutex_lock(&dual_shader_lock);
    guest_dual_shader *entry = dual_shaders;
    while (entry && (entry->device != device || entry->original != *module)) entry = entry->next;
    if (entry && !entry->variant) {
        VkShaderModuleCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = entry->size, .pCode = entry->code,
        };
        result = host_vkCreateShaderModule(device, &info, NULL, &entry->variant);
        if (result == VK_SUCCESS) {
            static _Atomic int logged;
            if (!atomic_exchange(&logged, 1)) LOG("[guest-vk] using a legacy dual-source fragment shader variant");
            free(entry->code);
            entry->code = NULL;
        }
    }
    if (entry && result == VK_SUCCESS) *module = entry->variant;
    pthread_mutex_unlock(&dual_shader_lock);
    return result;
}

static void guest_dual_forget(VkDevice device, VkShaderModule module) {
    pthread_mutex_lock(&dual_shader_lock);
    guest_dual_shader **at = &dual_shaders;
    while (*at) {
        guest_dual_shader *entry = *at;
        if (entry->device != device || (module && entry->original != module)) { at = &entry->next; continue; }
        *at = entry->next;
        if (entry->variant) host_vkDestroyShaderModule(device, entry->variant, NULL);
        free(entry->code);
        free(entry);
    }
    pthread_mutex_unlock(&dual_shader_lock);
}

static int src1(VkBlendFactor factor) {
    return factor >= VK_BLEND_FACTOR_SRC1_COLOR && factor <= VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
}

static int legacy_dual_pipeline(const VkGraphicsPipelineCreateInfo *info) {
    const VkPipelineColorBlendStateCreateInfo *state = info->pColorBlendState;
    if (!state || state->attachmentCount != 1 || !state->pAttachments) return 0;
    const VkPipelineColorBlendAttachmentState *a = state->pAttachments;
    return a->blendEnable && (src1(a->srcColorBlendFactor) || src1(a->dstColorBlendFactor) ||
                              src1(a->srcAlphaBlendFactor) || src1(a->dstAlphaBlendFactor));
}
