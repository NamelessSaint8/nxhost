#include "../ue_cheat_ranges.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    const uint64_t tag = UINT64_C(0xb400000000000000);
    enum { COUNT = 512 };
    ue_cheat_range entries[COUNT], *root = NULL;
    for (unsigned i = 0; i < COUNT; i++) {
        uint64_t address = 0x4000 + i * 0x100;
        entries[i] = (ue_cheat_range){.ptr = address | tag, .size = 0x80, .priority = ue_range_priority(address)};
        root = ue_range_insert(root, &entries[i]);
    }

    for (unsigned i = 0; i < COUNT; i++) {
        uint64_t ptr = entries[i].ptr, address = ue_address(ptr);
        assert(ue_range_contains(root, ptr + 0x78, 8));
        assert(ue_range_contains(root, address + 1, 1));
        assert(!ue_range_contains(root, ptr + 0x78, 9));
        assert(!ue_range_contains(root, ptr + 0x80, 1));
        assert(!ue_range_contains(root, ptr ^ (UINT64_C(1) << 56), 8));
        assert(!ue_range_contains(root, ptr, 0));
    }

    for (unsigned i = 0; i < COUNT; i += 2) {
        ue_cheat_range *old = NULL;
        root = ue_range_remove(root, ue_address(entries[i].ptr), &old);
        assert(old == &entries[i]);
        assert(!ue_range_contains(root, old->ptr, 8));
        assert(ue_range_contains(root, entries[i + 1].ptr, 8));
    }

    // A realloc can move the block or extend it in place.
    ue_cheat_range *old = NULL;
    root = ue_range_remove(root, ue_address(entries[1].ptr), &old);
    uint64_t moved = 0x80000;
    assert(old == &entries[1]);
    *old = (ue_cheat_range){.ptr = moved | tag, .size = 0x1000, .priority = ue_range_priority(moved)};
    root = ue_range_insert(root, old);
    assert(!ue_range_contains(root, 0x4100 | tag, 8));
    assert(ue_range_contains(root, (moved + 0xff8) | tag, 8));
    assert(!ue_range_contains(root, (moved + 0xff8) | tag, 9));
    assert(!ue_range_contains(root, (moved + 0xff8) | tag, UINT64_MAX));
    puts("Unreal cheat allocation bounds passed");
    return 0;
}
