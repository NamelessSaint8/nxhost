// The launch picture stays until the game shows something: many games present black for seconds before their first logo (Valkyria Chronicles' launch picture
// was gone after 0.3 s, and the player looked at a black screen with a gamepad on it). While the picture is up, a 64x36 copy of the game's picture is read
// back, one at a time, once its present's fence is signalled. Included by gfx_vk_present.c.
enum { LIT_W = 64, LIT_H = 36, LIT_LEVEL = 16, LIT_WAIT_S = 20 };   // a game that stays black longer may be waiting for the player
static struct { VkImage img; VkBuffer buf; const uint8_t *px; int slot, done; unsigned seen; double since; } g_lit = {.slot = -1};   // the present thread, under g_present_mu
static double lit_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static void lit_collect(void) {   // before any slot's fence is reset
    if (g_lit.slot < 0 || vkWaitForFences(V.dev, 1, &g_pfence[g_lit.slot], 1, 0)) return;
    g_lit.slot = -1;
    for (int i = 0; i < LIT_W * LIT_H * 4 && !g_lit.done; i++) if (i % 4 != 3 && g_lit.px[i] > LIT_LEVEL) g_lit.done = 1;
    if (g_lit.done) VKLOG("the game shows something, %.1f s and %u pictures after its first", lit_now() - g_lit.since, g_lit.seen);
}
static void lit_init(void) {
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {LIT_W, LIT_H, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkMemoryRequirements rq; VkDeviceMemory mem; void *p; VkMemoryAllocateInfo ma = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    VKCHK(vkCreateImage(V.dev, &ii, NULL, &g_lit.img)); vkGetImageMemoryRequirements(V.dev, g_lit.img, &rq);
    ma.allocationSize = rq.size; ma.memoryTypeIndex = vk_mem_type(rq.memoryTypeBits, 0, 0); VKCHK(vk_memory_allocate(V.dev, &ma, NULL, &mem)); VKCHK(vkBindImageMemory(V.dev, g_lit.img, mem, 0));
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, LIT_W * LIT_H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE};
    VKCHK(vkCreateBuffer(V.dev, &bi, NULL, &g_lit.buf)); vkGetBufferMemoryRequirements(V.dev, g_lit.buf, &rq);
    ma.allocationSize = rq.size; ma.memoryTypeIndex = vk_mem_type(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0);
    VKCHK(vk_memory_allocate(V.dev, &ma, NULL, &mem)); VKCHK(vkBindBufferMemory(V.dev, g_lit.buf, mem, 0)); VKCHK(vkMapMemory(V.dev, mem, 0, VK_WHOLE_SIZE, 0, &p)); g_lit.px = p;
}
// In the present's command buffer, behind its first full barrier
static void lit_record(VkCommandBuffer cb, uint32_t k, const vkimg_t *im) {
    if (!dm_launch_shown() || g_lit.done) return;
    if (!g_lit.since) g_lit.since = lit_now();
    g_lit.seen++;
    if (g_lit.slot >= 0) return;
    if (im->samples != 1 || !im->img) { g_lit.done = 1; return; }   // nothing a blit can read
    if (!g_lit.img) lit_init();
    barrier(cb, g_lit.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageBlit b = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int)im->w, (int)im->h, 1}}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {LIT_W, LIT_H, 1}}};
    vkCmdBlitImage(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, g_lit.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
    barrier(cb, g_lit.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy c = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {LIT_W, LIT_H, 1}};
    vkCmdCopyImageToBuffer(cb, g_lit.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_lit.buf, 1, &c);
    VkMemoryBarrier host = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
    g_lit.slot = (int)k;
}
static int lit_ready(void) {   // may the launch picture go
    if (g_lit.done || !dm_launch_shown()) return 1;
    if (lit_now() - g_lit.since < LIT_WAIT_S) return 0;
    VKLOG("the game's pictures stay black for %d s: the launch picture goes", LIT_WAIT_S); return g_lit.done = 1;
}
