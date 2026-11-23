// Dedicated primary command buffers for isolated draws (DM_VK_ISOLATE_MESH, gfx_vk_isolate_draw.inc). An isolated draw ends the
// current part, records into a primary of its own, and the next draws continue in a new part, all in submission order (s->ordered).
// Each dedicated primary is used at most once per in-flight submission; every part shares the slot's timeline signal and retires with it.
static void isolate_begin_part(vksub_t *s, int isolated) {
    int ordinal = isolated ? s->niso_used++ : s->nregular_used++;
    int *allocated = isolated ? &s->niso_alloc : &s->nmain_alloc;
    VkCommandBuffer *handles = isolated ? s->isos : s->mains;
    if (ordinal == *allocated) {
        VkCommandBufferAllocateInfo ai = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool=s->pool,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
        VKCHK(vkAllocateCommandBuffers(V.dev,&ai,&handles[ordinal]));
        ++*allocated;
    }
    s->main = s->ordered[s->nmain_used++] = handles[ordinal];
    VkCommandBufferBeginInfo bi = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VKCHK(vkBeginCommandBuffer(s->main,&bi));
    ++g_cmd_gen;
}

int isolate_primary_open(void) {
    vksub_t *s=cur();
    if (s->cb_err || s->nmain_used > MAIN_CBS-2) return 0;
    if (s->in_iso) die("[RED] nested isolated primary");
    VKCHK(vkEndCommandBuffer(s->main));
    isolate_begin_part(s,1);
    s->in_iso=1;
    return 1;
}

void isolate_primary_close(void) {
    vksub_t *s=cur();
    if (!s->in_iso || s->ordered[s->nmain_used-1]!=s->main ||
        s->isos[s->niso_used-1]!=s->main || s->nmain_used>=MAIN_CBS)
        die("[RED] isolated primary recording lost its slot");
    VKCHK(vkEndCommandBuffer(s->main));
    s->in_iso=0;
    isolate_begin_part(s,0);
}

void isolate_primary_issued(uint64_t frame,int trace) {
    vksub_t *s=cur();
    int i=s->niso_used-1;
    if (!s->in_iso || i<0 || s->isos[i]!=s->main)
        die("[RED] isolated draw is outside its dedicated primary");
    if (s->iso_uses[i] && (!s->iso_last_fence[i] || s->iso_retired<s->iso_last_fence[i]))
        die("[RED] isolated primary reused before its slot retired");
    if (!s->iso_uses[i]) s->iso_first_frame[i]=frame;
    s->iso_uses[i]++;
    if (trace || s->iso_uses[i]<=2 || s->iso_uses[i]%120==0) {
        VKLOG("isolated primary use: frame=%llu slot=%d ordinal=%d handle=%p uses=%llu first=%llu previous=%llu previous_fence=%llu retired=%llu",
            (unsigned long long)frame,g_cur,i,(void *)s->main,
            (unsigned long long)s->iso_uses[i],(unsigned long long)s->iso_first_frame[i],
            (unsigned long long)s->iso_last_frame[i],(unsigned long long)s->iso_last_fence[i],
            (unsigned long long)s->iso_retired);
    }
    s->iso_last_frame[i]=frame;
}
