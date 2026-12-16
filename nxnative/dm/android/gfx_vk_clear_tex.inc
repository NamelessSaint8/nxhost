#include "clear_color_vert.spv.h"
#include "clear_color_frag.spv.h"
#include "clear_color_uint_frag.spv.h"
#include "clear_color_sint_frag.spv.h"

static VkClearColorValue texture_clear_color(const p_clear_tex *c, VkFormat format) {
    VkClearColorValue value;
    int num = vk_color_num(format);
    for (unsigned i = 0; i < 4; i++) {
        float x = c->is_uint ? (float)c->c.u[i] : c->c.f[i];
        if (!num) value.float32[i] = x;
        else if (c->is_uint) value.uint32[i] = c->c.u[i];
        else if (num == 1) value.uint32[i] = !(x > 0) ? 0 : x >= 0x1p32f ? UINT32_MAX : (uint32_t)x;
        else value.int32[i] = isnan(x) ? 0 : x >= 0x1p31f ? INT32_MAX : x <= -0x1p31f ? INT32_MIN : (int32_t)x;
    }
    return value;
}

typedef struct { VkFormat format; VkSampleCountFlagBits samples; VkColorComponentFlags mask; int render_pass; } texture_clear_key;
static nvn_hmap texture_clear_pipelines = {.klen = sizeof(texture_clear_key)};
static VkPipelineLayout texture_clear_layout;

static VkPipeline texture_clear_pipeline(const texture_clear_key *key, VkRenderPass rp) {
    VkPipeline pipeline = nvn_hm_get(&texture_clear_pipelines, key);
    if (pipeline) return pipeline;
    if (!texture_clear_layout) {
        VkPushConstantRange range = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(VkClearColorValue)};
        VkPipelineLayoutCreateInfo layout = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 0, NULL, 1, &range};
        VKCHK(vkCreatePipelineLayout(V.dev, &layout, NULL, &texture_clear_layout));
    }
    static const struct { const uint32_t *code; size_t size; } fragments[] = {
        {clear_color_frag_spv, sizeof clear_color_frag_spv},
        {clear_color_uint_frag_spv, sizeof clear_color_uint_frag_spv},
        {clear_color_sint_frag_spv, sizeof clear_color_sint_frag_spv},
    };
    int num = vk_color_num(key->format);
    VkShaderModuleCreateInfo module = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof clear_color_vert_spv, clear_color_vert_spv};
    VkPipelineShaderStageCreateInfo stages[] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, VK_NULL_HANDLE, "main", NULL},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, VK_NULL_HANDLE, "main", NULL},
    };
    VKCHK(vkCreateShaderModule(V.dev, &module, NULL, &stages[0].module));
    module.codeSize = fragments[num].size;
    module.pCode = fragments[num].code;
    VKCHK(vkCreateShaderModule(V.dev, &module, NULL, &stages[1].module));
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE};
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = key->samples};
    VkPipelineColorBlendAttachmentState color = {.colorWriteMask = key->mask};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &color};
    const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, states};
    VkPipelineRenderingCreateInfo rendering = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 1, .pColorAttachmentFormats = &key->format};
    VkGraphicsPipelineCreateInfo info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = rp ? NULL : &rendering,
        .stageCount = 2, .pStages = stages, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .pDynamicState = &dyn,
        .layout = texture_clear_layout, .renderPass = rp};
    VKCHK(vkCreateGraphicsPipelines(V.dev, VK_NULL_HANDLE, 1, &info, NULL, &pipeline));
    vkDestroyShaderModule(V.dev, stages[0].module, NULL);
    vkDestroyShaderModule(V.dev, stages[1].module, NULL);
    nvn_hm_put(&texture_clear_pipelines, key, pipeline);
    return pipeline;
}

// A transfer clear writes every channel of the entire mip. Render through the
// requested view for a rectangle or reinterpretation, and use a colour-write
// mask when some channels must survive (the casino clears only alpha on an RGBA8 target).
static void clear_color_texture(const p_clear_tex *c, vkimg_t *im, VkCommandBuffer cb, unsigned mask) {
    view_t view = c->has_view ? c->view : (view_t){0};
    unsigned level = view.set_levels ? view.base_level : 0;
    if (level >= im->levels || c->r.width <= 0 || c->r.height <= 0 || c->r.zoffset < 0 || c->r.depth < 0) return;
    uint32_t w = im->w >> level, h = im->h >> level;
    if (!w) w = 1;
    if (!h) h = 1;
    int is_volume = im->vtype == VK_IMAGE_VIEW_TYPE_3D;
    unsigned layers = is_volume ? im->d >> level : im->layers;
    if (!layers) layers = 1;
    unsigned base = view.set_layers ? view.min_layer : 0;
    unsigned first = base + (unsigned)c->r.zoffset;
    unsigned count = c->r.depth ? (unsigned)c->r.depth : 1;
    if (first >= layers || count > layers - first) return;
    if (view.set_layers && view.nlayers && (unsigned)c->r.zoffset + count > view.nlayers) return;
    int64_t x0 = c->r.xoffset > 0 ? c->r.xoffset : 0, y0 = c->r.yoffset > 0 ? c->r.yoffset : 0;
    int64_t x1 = (int64_t)c->r.xoffset + c->r.width, y1 = (int64_t)c->r.yoffset + c->r.height;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    if (x1 <= x0 || y1 <= y0) return;
    VkRect2D rect = {{(int32_t)x0, (int32_t)y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};

    vk_tex_prepare(cb, im);
    vk_img_barrier_all(cb);
    int transfer_clear = mask == 0xf && !x0 && !y0 && x1 == w && y1 == h &&
        (!is_volume || (!first && count == layers)) && (!view.set_format || view.format == c->tex->d.format);
    if (transfer_clear) {
        VkClearColorValue value = texture_clear_color(c, im->fmt);
        VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, is_volume ? 0 : first, is_volume ? 1 : count};
        vkCmdClearColorImage(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, &value, 1, &range);
    } else {
        g_cmd_gen++;   // the clear draw replaces graphics state cached by replay
        view.set_levels = view.set_layers = 1;
        view.base_level = (uint8_t)level;
        view.nlevels = view.nlayers = 1;
        for (unsigned i = 0; i < count; i++) {
            view.min_layer = (uint16_t)(first + i);
            VkImageView attachment = vk_tex_view(c->tex, &view, 0xff, 0, 1, NULL);
            if (!attachment) { VKRED_ONCE(146, "texture clear needs an attachment view (serial %llu, mask %#x)", (unsigned long long)c->tex->serial, mask); return; }
            VkFormat format = vk_view_fmt;
            VkClearValue value = {.color = texture_clear_color(c, format)};
            VkRenderPass rp = rp_on() ? rp_compat(1, (const uint32_t[]){format}, 0, im->samples) : VK_NULL_HANDLE;
            fbkey fk = {.rp = rp, .w = w, .h = h, .layers = 1, .n = 1};
            fk.a[0] = (typeof(fk.a[0])){VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, im->cflags, w, h, 1,
                im->fmt2 ? im->fmt : format, im->fmt2};
            VkFramebuffer fb = rp ? fb_get(&fk) : VK_NULL_HANDLE;
            if (!fb && !V.has_dynrender) return;
            if (!fb) rp = VK_NULL_HANDLE;
            VkRect2D full = {{0, 0}, {w, h}};
            if (rp) {
                VkRenderPassAttachmentBeginInfo begin = {VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO, NULL, 1, &attachment};
                VkRenderPassBeginInfo rbi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, &begin, rp, fb, full, 0, NULL};
                vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
            } else {
                VkRenderingAttachmentInfo color = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, NULL, attachment, VK_IMAGE_LAYOUT_GENERAL,
                    0, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE};
                VkRenderingInfo rendering = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = full, .layerCount = 1,
                    .colorAttachmentCount = 1, .pColorAttachments = &color};
                vkCmdBeginRendering(cb, &rendering);
            }
            if (mask == 0xf) {
                VkClearAttachment clear = {VK_IMAGE_ASPECT_COLOR_BIT, 0, value};
                VkClearRect region = {rect, 0, 1};
                vkCmdClearAttachments(cb, 1, &clear, 1, &region);
            } else {
                texture_clear_key key = {format, im->samples, mask, rp != VK_NULL_HANDLE};
                VkPipeline pipeline = texture_clear_pipeline(&key, rp);
                VkViewport viewport = {0, 0, w, h, 0, 1};
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                vkCmdSetViewport(cb, 0, 1, &viewport);
                vkCmdSetScissor(cb, 0, 1, &rect);
                vkCmdPushConstants(cb, texture_clear_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(value.color), &value.color);
                vkCmdDraw(cb, 3, 1, 0, 0);
            }
            if (rp) vkCmdEndRenderPass(cb); else vkCmdEndRendering(cb);
            vk_img_barrier_all(cb);
        }
        static int logged;
        if (!logged && mask != 0xf) {
            logged = 1;
            VKLOG("masked colour texture clear: serial %llu, %ux%u, format %d, mask %#x",
                (unsigned long long)c->tex->serial, rect.extent.width, rect.extent.height, im->fmt, mask);
        }
    }
    vk_tex_mark_gpu_write(im);
    vk_tex_wrote(im, c->tex, 5, NULL);
    vk_img_barrier_all(cb);
    if (c->tex->d.flags & NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET)
        vk_tex_writeback_linear(im, c->tex, transfer_clear);
}
