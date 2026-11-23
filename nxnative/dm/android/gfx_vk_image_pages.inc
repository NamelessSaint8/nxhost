// DM_VK_IMAGE_PAGES=0 (start-up, A/B): images up to IMG_SLOT_MAX take a slot of their size class, as before. By default they take a run of
// 4 KB pages in 16 MB blocks instead, so a 2.1 MB image no longer holds a 2.9 MB slot. From OoT's private benchmark host (OOT_IMAGE_HEAP_PAGES),
// whose runs kept closer to the 512 MiB free-memory guard. Larger images, or ones needing more than 4 KB alignment, keep memory of their own
// Each image uses a disjoint run of 4 KiB pages. These helpers also operate on
// shorter masks for sanitizer tests. Blocks contain a whole number of words.
static unsigned image_page_run(const uint64_t *free_bits, unsigned size, unsigned wanted) {
    unsigned available = 0;
    for (unsigned at = 0; at < size; at += 64) {
        uint64_t word = free_bits[at / 64];
        for (unsigned offset = 0; offset < 64;) {
            if (!(word & 1)) {
                available = 0;
                if (!word) break;
                unsigned skip = (unsigned)__builtin_ctzll(word);
                word >>= skip;
                offset += skip;
                continue;
            }
            unsigned length = word == UINT64_MAX ? 64 : (unsigned)__builtin_ctzll(~word);
            if (available + length >= wanted) return at + offset - available;
            available += length;
            offset += length;
            if (offset < 64) word >>= length;
        }
    }
    return size;
}

static void image_page_mark(uint64_t *free_bits, unsigned first, unsigned count, int release) {
    while (count) {
        unsigned index = first / 64;
        unsigned offset = first % 64;
        unsigned length = 64 - offset;
        if (length > count) length = count;
        uint64_t mask = (UINT64_MAX >> (64 - length)) << offset;
        if (release) free_bits[index] |= mask;
        else free_bits[index] &= ~mask;
        first += length;
        count -= length;
    }
}

enum { IMAGE_PAGE_BYTES = 4096, IMAGE_PAGES_PER_BLOCK = 4096 };
static imgblk *image_page_blocks;

static int image_pages_enabled(void) {
    static int enabled = -1;
    int mode = __atomic_load_n(&enabled, __ATOMIC_ACQUIRE);
    if (mode >= 0) return mode;
    const char *setting = getenv("DM_VK_IMAGE_PAGES");
    mode = !(setting && !atoi(setting));
    int unseen = -1;
    if (__atomic_compare_exchange_n(&enabled, &unseen, mode, 0,
                                    __ATOMIC_RELEASE, __ATOMIC_RELAXED))
        VKLOG("image heap contiguous pages=%d", mode);
    return mode;
}

static VkDeviceMemory image_page_memory(const VkMemoryRequirements *req, uint32_t type,
                                        VkDeviceSize *offset, void **sub) {
    const unsigned pages = (unsigned)((req->size + IMAGE_PAGE_BYTES - 1) / IMAGE_PAGE_BYTES);
    pthread_mutex_lock(&g_imgblk_mu);
    imgblk *selected = NULL;
    unsigned start = IMAGE_PAGES_PER_BLOCK;
    for (imgblk *block = image_page_blocks; block; block = block->next) {
        if (block->type != type || block->nfree < pages) continue;
        if (selected && block->nfree >= selected->nfree) continue;
        unsigned first = image_page_run(block->bits, block->nslot, pages);
        if (first == block->nslot) continue;
        selected = block;
        start = first;
    }

    if (!selected) {
        selected = calloc(1, sizeof *selected);
        if (!selected) {
            pthread_mutex_unlock(&g_imgblk_mu);
            return VK_NULL_HANDLE;
        }
        selected->type = type;
        selected->cls = IMG_CLASSES;
        selected->nslot = selected->nfree = IMAGE_PAGES_PER_BLOCK;
        VkMemoryAllocateInfo allocation = {
            VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL,
            (VkDeviceSize)IMAGE_PAGES_PER_BLOCK * IMAGE_PAGE_BYTES, type,
        };
        if (vk_memory_allocate(V.dev, &allocation, NULL, &selected->m)) {
            free(selected);
            pthread_mutex_unlock(&g_imgblk_mu);
            return VK_NULL_HANDLE;
        }
        memset(selected->bits, 0xff, sizeof selected->bits);
        selected->next = image_page_blocks;
        image_page_blocks = selected;
        start = 0;
    }

    imgsub *span = malloc(sizeof *span);
    if (!span) die("[RED] image memory span allocation failed");
    *span = (imgsub){.b = selected, .slot = start, .pages = pages};
    image_page_mark(selected->bits, start, pages, 0);
    selected->nfree -= pages;
    VkDeviceMemory memory = selected->m;
    pthread_mutex_unlock(&g_imgblk_mu);

    *offset = (VkDeviceSize)start * IMAGE_PAGE_BYTES;
    *sub = span;
    return memory;
}

static void image_page_free(imgsub *span) {
    pthread_mutex_lock(&g_imgblk_mu);
    imgblk *block = span->b;
    image_page_mark(block->bits, span->slot, span->pages, 1);
    block->nfree += span->pages;
    if (block->nfree == block->nslot) {
        imgblk **entry = &image_page_blocks;
        while (*entry != block) entry = &(*entry)->next;
        *entry = block->next;
        vk_memory_free(V.dev, block->m, NULL);
        free(block);
    }
    pthread_mutex_unlock(&g_imgblk_mu);
    free(span);
}
