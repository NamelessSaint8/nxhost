#include "../aarch32/aarch32_boot_ipc.h"
#include "../aarch32/aarch32_boot_svc.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { GUEST_BASE = 0x1000, TLS = 0x1100 };

struct guest {
    uint8_t bytes[0x200];
    int reject_write;
    uint32_t writable_end;
};

static int valid(uint32_t address, size_t size)
{
    return address >= GUEST_BASE && address <= GUEST_BASE + 0x200 &&
           size <= GUEST_BASE + 0x200 - address;
}

static int read_memory(void *opaque, uint32_t address, void *out, size_t size)
{
    struct guest *guest = opaque;
    if (!valid(address, size)) return -1;
    memcpy(out, guest->bytes + (address - GUEST_BASE), size);
    return 0;
}

static int write_memory(void *opaque, uint32_t address, const void *in, size_t size)
{
    struct guest *guest = opaque;
    if (guest->reject_write || !valid(address, size)) return -1;
    memcpy(guest->bytes + (address - GUEST_BASE), in, size);
    return 0;
}

static int query_memory(void *opaque, uint32_t address, struct dm_a32_memory_info *out)
{
    struct guest *guest = opaque;
    if (!valid(address, 1)) return -1;
    uint32_t limit = guest->writable_end ? guest->writable_end : GUEST_BASE + 0x200;
    if (address < limit)
        *out = (struct dm_a32_memory_info){ .base = GUEST_BASE, .size = limit - GUEST_BASE, .permission = 3 };
    else
        *out = (struct dm_a32_memory_info){ .base = limit, .size = GUEST_BASE + 0x200 - limit, .permission = 1 };
    return 0;
}

static void put_request(struct guest *guest, const uint32_t *words, size_t n)
{
    uint8_t *bytes = guest->bytes + (TLS - GUEST_BASE);
    memset(bytes, 0, 0x100);
    for (size_t i = 0; i < n; ++i)
        for (unsigned j = 0; j < 4; ++j)
            bytes[4 * i + j] = (uint8_t)(words[i] >> (8 * j));
}

static uint32_t reply_at(struct guest *guest, size_t i)
{
    const uint8_t *p = guest->bytes + (TLS - GUEST_BASE) + 4 * i;
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int send(struct dm_a32_boot_ipc *ipc, uint32_t handle)
{
    uint32_t regs[16] = {handle};
    int status = dm_a32_boot_ipc_handle(ipc, 0x21, regs);
    if (status == 0) assert(regs[0] == 0);
    return status;
}

#define REQUEST(guest, ...) do { \
    const uint32_t words[] = { __VA_ARGS__ }; \
    put_request(guest, words, sizeof words / sizeof words[0]); \
} while (0)

int main(void)
{
    const uint32_t sfci = 0x49434653, sfco = 0x4f434653;
    struct guest guest = {0};
    struct dm_a32_boot_ipc ipc = {
        .context = &guest,
        .read_memory = read_memory,
        .write_memory = write_memory,
        .query_memory = query_memory,
        .tls_address = TLS,
    };
    memcpy(guest.bytes, "sm:", 4);
    uint32_t connect_regs[16] = {0, GUEST_BASE};
    assert(dm_a32_boot_ipc_handle(&ipc, 0x1f, connect_regs) == 0);
    assert(connect_regs[0] == 0 && connect_regs[1] != 0);
    uint32_t sm = connect_regs[1];

    REQUEST(&guest, 16, 0x80000000, 1, 0, 0);
    guest.reject_write = 1;
    assert(send(&ipc, sm) == -1);
    assert(strstr(dm_a32_boot_ipc_error(&ipc), "cannot write"));
    guest.reject_write = 0;
    REQUEST(&guest, 17, 2, 0x6d6c, 0);
    assert(send(&ipc, sm) == -1);   /* The failed RegisterClient did not take effect. */
    REQUEST(&guest, 16, 0x80000000, 1, 0, 0);
    assert(send(&ipc, sm) == 0);
    assert(reply_at(&guest, 1) == 1 && reply_at(&guest, 2) == 0);

    REQUEST(&guest, 17, 2, 0x6d6c, 0);
    assert(send(&ipc, sm) == 0);
    assert(reply_at(&guest, 1) == 0x80000001 && reply_at(&guest, 2) == 0x20);
    uint32_t lm = reply_at(&guest, 3);
    assert(lm && lm != sm && reply_at(&guest, 4) == 0);

    /* Older SDKs register sm with CMIF command 0 and open services with command 1. */
    uint32_t legacy_connect[16] = {0, GUEST_BASE};
    assert(dm_a32_boot_ipc_handle(&ipc, 0x1f, legacy_connect) == 0);
    uint32_t legacy_sm = legacy_connect[1];
    REQUEST(&guest, 6, 0x8000000a, 1, 0, 0, 0, 0, 0, sfci, 1, 0, 0, 0, 0, 0);
    assert(send(&ipc, legacy_sm) == 0);
    assert(reply_at(&guest, 4) == sfco);
    REQUEST(&guest, 6, 10, 0, 0, sfci, 1, 1, 0, 0x6d6c, 0);
    assert(send(&ipc, legacy_sm) == 0);
    assert(reply_at(&guest, 4) == sfco && reply_at(&guest, 3) != 0);

    REQUEST(&guest, 7, 8, 0, 0, sfci, 1, 3, 0);
    assert(send(&ipc, lm) == 0);
    assert(reply_at(&guest, 4) == sfco && reply_at(&guest, 8) == 4096);
    REQUEST(&guest, 7, 8, 0, 0, sfci, 1, 0, 0);
    assert(send(&ipc, lm) == 0);
    assert(reply_at(&guest, 4) == sfco && reply_at(&guest, 8) == 1);

    /* OpenLogger (PID special header, 24-byte domain payload, object 1). */
    REQUEST(&guest, 6, 0x8000000e, 1, 0, 0, 0, 0, 0, 0x180001, 1, 0, 0, sfci, 1, 0, 0, 0, 0);
    assert(send(&ipc, lm) == 0);
    assert(reply_at(&guest, 4) == 1 && reply_at(&guest, 8) == sfco);
    uint32_t logger = reply_at(&guest, 12);
    assert(logger > 1);
    REQUEST(&guest, 6, 12, 0, 0, 0x140001, logger, 0, 0, sfci, 1, 1, 0, 0xffff);
    assert(send(&ipc, lm) == 0);
    assert(reply_at(&guest, 4) == 0 && reply_at(&guest, 8) == sfco && reply_at(&guest, 10) == 0);

    REQUEST(&guest, 17, 2, 0x6d7061, 0);
    assert(send(&ipc, sm) == 0);
    uint32_t apm = reply_at(&guest, 3);
    assert(apm && apm != sm && apm != lm);
    REQUEST(&guest, 4, 6, 0, 0, sfci, 0, 1, 0);
    assert(send(&ipc, apm) == 0);
    assert(reply_at(&guest, 4) == sfco && reply_at(&guest, 8) == 0);
    REQUEST(&guest, 4, 6, 0, 0, sfci, 0, 0, 0);
    assert(send(&ipc, apm) == 0);
    uint32_t apm_session = reply_at(&guest, 3);
    assert(apm_session && apm_session != apm);
    REQUEST(&guest, 4, 7, 0, 0, sfci, 0, 1, 0, 1);
    assert(send(&ipc, apm_session) == 0);
    assert(reply_at(&guest, 8) == 0x00010001);
    REQUEST(&guest, 4, 8, 0, 0, sfci, 0, 0, 0, 1, 0x00020003);
    assert(send(&ipc, apm_session) == 0);
    REQUEST(&guest, 4, 7, 0, 0, sfci, 0, 1, 0, 1);
    assert(send(&ipc, apm_session) == 0);
    assert(reply_at(&guest, 8) == 0x00020003);

    REQUEST(&guest, 17, 2, 0x6e727363, 0x67);  /* csrng */
    assert(send(&ipc, sm) == 0);
    uint32_t csrng = reply_at(&guest, 3);
    assert(csrng && csrng != sm && csrng != apm);
    /* Cmd 0, one B descriptor, eight raw words and an aligned CMIF header. */
    REQUEST(&guest, 0x01000006, 8, 64, GUEST_BASE + 0x80, 0, 0, 0, 0, sfci, 1, 0, 0);
    assert(send(&ipc, csrng) == 0);
    assert(reply_at(&guest, 4) == sfco && reply_at(&guest, 6) == 0);
    const uint8_t zeros[64] = {0};
    assert(memcmp(guest.bytes + 0x80, zeros, sizeof zeros));
    assert(guest.bytes[0x7f] == 0 && guest.bytes[0xc0] == 0);

    REQUEST(&guest, 0x01000006, 8, 32, 0xfffffff0, 0, 0, 0, 0, sfci, 1, 0, 0);
    assert(send(&ipc, csrng) == -1);
    assert(strstr(dm_a32_boot_ipc_error(&ipc), "address space"));
    guest.writable_end = GUEST_BASE + 0xe0;
    REQUEST(&guest, 0x01000006, 8, 32, GUEST_BASE + 0xd0, 0, 0, 0, 0, sfci, 1, 0, 0);
    assert(send(&ipc, csrng) == -1);
    assert(strstr(dm_a32_boot_ipc_error(&ipc), "writable guest memory"));
    assert(!memcmp(guest.bytes + 0xd0, zeros, 32));  /* No partial fill across a read-only range. */
    REQUEST(&guest, 0x01000006, 8, 4, GUEST_BASE + 0x90, 0x10000000, 0, 0, 0, sfci, 1, 0, 0);
    assert(send(&ipc, csrng) == -1);
    assert(strstr(dm_a32_boot_ipc_error(&ipc), "AArch32 MapAlias"));
    guest.writable_end = 0;

    REQUEST(&guest, 17, 2, 0x2d707366, 0x767273);
    assert(send(&ipc, sm) == 0);
    uint32_t fsp = reply_at(&guest, 3);
    assert(fsp && fsp != sm && fsp != csrng);
    REQUEST(&guest, 4, 6, 0, 0, sfci, 1, 1, 0);
    assert(send(&ipc, fsp) == 0);
    assert(reply_at(&guest, 4) == sfco);

    REQUEST(&guest, 17, 2, 0x6c707061, 0x454f7465);  /* appletOE */
    assert(send(&ipc, sm) == -1);
    assert(strstr(dm_a32_boot_ipc_error(&ipc), "appletOE"));
    REQUEST(&guest, 6, 0x3ff);
    assert(send(&ipc, lm) == -1);
    assert(strstr(dm_a32_boot_ipc_error(&ipc), "exceeds"));
    uint32_t close_regs[16] = {lm};
    assert(dm_a32_boot_ipc_handle(&ipc, 0x16, close_regs) == 0 && close_regs[0] == 0);
    assert(send(&ipc, lm) == -1);
    assert(strstr(dm_a32_boot_ipc_error(&ipc), "unrecognized"));

    puts("aarch32 bootstrap IPC ok");
    return 0;
}
