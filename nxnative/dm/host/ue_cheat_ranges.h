// Live Unreal malloc blocks, ordered by their untagged addresses. A treap
// keeps interior-pointer lookup fast without including allocator metadata.
#ifndef DM_UE_CHEAT_RANGES_H
#define DM_UE_CHEAT_RANGES_H
#include <stdint.h>
#include <stddef.h>

#define UE_ADDR_MASK UINT64_C(0x00ffffffffffffff)

typedef struct ue_cheat_range {
    struct ue_cheat_range *left, *right;
    uint64_t ptr, size, priority;
} ue_cheat_range;

static inline uint64_t ue_address(uint64_t ptr) {
    return ptr & UE_ADDR_MASK;
}

static inline uint64_t ue_range_priority(uint64_t address) {
    // Mix the address so sequential mallocs do not produce a deep tree.
    address = (address ^ (address >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    address = (address ^ (address >> 27)) * UINT64_C(0x94d049bb133111eb);
    return address ^ (address >> 31);
}

static inline ue_cheat_range *ue_range_insert(ue_cheat_range *node, ue_cheat_range *entry) {
    if (!node) return entry;
    if (ue_address(entry->ptr) < ue_address(node->ptr)) {
        node->left = ue_range_insert(node->left, entry);
        if (node->left->priority < node->priority) {
            ue_cheat_range *pivot = node->left;
            node->left = pivot->right;
            pivot->right = node;
            return pivot;
        }
    } else {
        node->right = ue_range_insert(node->right, entry);
        if (node->right->priority < node->priority) {
            ue_cheat_range *pivot = node->right;
            node->right = pivot->left;
            pivot->left = node;
            return pivot;
        }
    }
    return node;
}

static inline ue_cheat_range *ue_range_join(ue_cheat_range *left, ue_cheat_range *right) {
    if (!left) return right;
    if (!right) return left;
    if (left->priority < right->priority) {
        left->right = ue_range_join(left->right, right);
        return left;
    }
    right->left = ue_range_join(left, right->left);
    return right;
}

static inline ue_cheat_range *ue_range_remove(ue_cheat_range *node, uint64_t address, ue_cheat_range **old) {
    if (!node) return NULL;
    uint64_t base = ue_address(node->ptr);
    if (address < base) node->left = ue_range_remove(node->left, address, old);
    else if (address > base) node->right = ue_range_remove(node->right, address, old);
    else {
        *old = node;
        return ue_range_join(node->left, node->right);
    }
    return node;
}

static inline int ue_range_contains(const ue_cheat_range *node, uint64_t ptr, uint64_t len) {
    if (!len) return 0;
    uint64_t address = ue_address(ptr), tag = ptr & ~UE_ADDR_MASK;
    while (node) {
        uint64_t base = ue_address(node->ptr);
        if (address < base) node = node->left;
        else if (address - base >= node->size) node = node->right;
        else return (!tag || tag == (node->ptr & ~UE_ADDR_MASK)) && len <= node->size - (address - base);
    }
    return 0;
}
#endif
