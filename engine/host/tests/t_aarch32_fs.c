#include "../aarch32/aarch32_boot_svc.h"
#include "../aarch32/aarch32_cpu.h"
#include "../aarch32/aarch32_fs.h"
#include "../aarch32/sdk_init_hooks.h"

#include <assert.h>
#include <string.h>

enum {
    BASE = 0x20000, REGION_SIZE = 0x1000, REGIONS = 3,
    PATH = BASE, STACK = BASE + 0x800, OUTPUT = BASE + 0x900,
    BUFFER = BASE + REGION_SIZE - 4, UID = BASE + 0x200, OPTION = BASE + 0x300,
    RESULT_FS_FAILURE = 0x2a2, RESULT_NOT_FOUND = 0x202,
    RESULT_OUT_OF_HANDLES = 0xd201, RESULT_INVALID_POINTER = 0xe601,
    RESULT_EXISTS = 0x402,
};

struct dm_a32_cpu {
    uint8_t bytes[REGIONS * REGION_SIZE];
    unsigned permissions[REGIONS];
    int fail_write;
};

static struct {
    uint64_t handles[DM_A32_FS_FILE_LIMIT * 2];
    unsigned opens, reads, sizes, closes, entry_types;
    uint64_t last_closed, last_read, offset[4];
    uint32_t read_result, size_result;
    size_t max_read;
    int64_t file_size;
    unsigned ensures, mounts, creates, renames, save_entries, writes, flushes, resizes, commits;
    int save_exists;
    uint32_t write_option;
    uint64_t save_handle;
    int64_t write_offset;
    size_t write_size;
    uint8_t write_data[16];
    unsigned directory_opens, directory_reads, directory_counts, directory_closes;
    uint64_t directory_handle;
    int directory_mode;
} backend;

static int accessible(const struct dm_a32_cpu *cpu, uint32_t address, size_t size, unsigned access)
{
    if (address < BASE || address >= BASE + sizeof cpu->bytes ||
        size > BASE + sizeof cpu->bytes - address)
        return 0;
    for (size_t i = address - BASE; i < address - BASE + size;
         i = (i / REGION_SIZE + 1) * REGION_SIZE) {
        if (!(cpu->permissions[i / REGION_SIZE] & access)) return 0;
    }
    return 1;
}

int dm_a32_cpu_query(void *opaque, uint32_t address, struct dm_a32_memory_info *out)
{
    const struct dm_a32_cpu *cpu = opaque;
    if (address < BASE || address >= BASE + sizeof cpu->bytes) return -1;
    const uint32_t index = (address - BASE) / REGION_SIZE;
    *out = (struct dm_a32_memory_info){ .base = BASE + index * REGION_SIZE,
        .size = REGION_SIZE, .permission = cpu->permissions[index] };
    return 0;
}

int dm_a32_cpu_read(void *opaque, uint32_t address, void *out, size_t size)
{
    const struct dm_a32_cpu *cpu = opaque;
    if (!accessible(cpu, address, size, 1)) return -1;
    memcpy(out, cpu->bytes + (address - BASE), size);
    return 0;
}

int dm_a32_cpu_write(void *opaque, uint32_t address, const void *in, size_t size)
{
    struct dm_a32_cpu *cpu = opaque;
    if (cpu->fail_write) {
        cpu->fail_write = 0;
        return -1;
    }
    if (!accessible(cpu, address, size, 2)) return -1;
    memcpy(cpu->bytes + (address - BASE), in, size);
    return 0;
}

void *dm_a32_cpu_writable_span(struct dm_a32_cpu *cpu, uint32_t address, size_t size)
{
    if (!accessible(cpu, address, size, 2)) return NULL;
    if (size > REGION_SIZE - (address - BASE) % REGION_SIZE) return NULL;
    return cpu->bytes + (address - BASE);
}

static unsigned live_slot(uint64_t handle)
{
    assert(handle > UINT32_MAX);
    for (unsigned i = 0; i < backend.opens; ++i)
        if (backend.handles[i] == handle) return i;
    assert(0 && "native callback must receive the complete live handle");
    return 0;
}

static uint32_t open_test_file(uint64_t *host_out)
{
    assert(backend.opens < sizeof backend.handles / sizeof backend.handles[0]);
    const uint64_t handle = UINT64_C(0x4000000000000120) + backend.opens * 16;
    backend.handles[backend.opens++] = handle;
    *host_out = handle;
    return 0;
}

uint32_t dm_a32_fs_open_file(uint64_t *host_out, const char *path, int32_t mode)
{
    assert(mode == 1);
    return strcmp(path, "rom:/filemap.txt") ? RESULT_NOT_FOUND : open_test_file(host_out);
}

uint32_t dm_a32_fs_ensure_save(void)
{
    ++backend.ensures;
    return 0;
}

uint32_t dm_a32_fs_mount_save(const char *name)
{
    assert(!strcmp(name, "SaveData"));
    ++backend.mounts;
    return 0;
}

uint32_t dm_a32_fs_open_save_file(uint64_t *host_out, const char *path, int32_t mode)
{
    assert(backend.mounts && !strcmp(path, "SaveData:/1.sav"));
    assert(mode == 1 || mode == 6);
    if (!backend.save_exists) return RESULT_NOT_FOUND;
    const uint32_t rc = open_test_file(host_out);
    if (mode == 6) backend.save_handle = *host_out;
    return rc;
}

uint32_t dm_a32_fs_save_entry_type(int32_t *out, const char *path)
{
    assert(backend.mounts && !strcmp(path, "SaveData:/1.sav"));
    ++backend.save_entries;
    if (!backend.save_exists) return RESULT_NOT_FOUND;
    *out = 1;
    return 0;
}

uint32_t dm_a32_fs_create_save_file(const char *path, int64_t size)
{
    assert(backend.mounts && !strcmp(path, "SaveData:/1.sav"));
    ++backend.creates;
    if (backend.save_exists) return RESULT_EXISTS;
    backend.save_exists = 1;
    backend.file_size = size;
    return 0;
}

uint32_t dm_a32_fs_delete_save_file(const char *path)
{
    assert(backend.mounts && !strcmp(path, "SaveData:/1.sav"));
    if (!backend.save_exists) return RESULT_NOT_FOUND;
    backend.save_exists = 0;
    return 0;
}

uint32_t dm_a32_fs_rename_save_file(const char *from, const char *to)
{
    assert(backend.mounts && !strcmp(from, "SaveData:/1.sav") && !strcmp(to, "SaveData:/2.sav"));
    ++backend.renames;
    return 0;
}

uint32_t dm_a32_fs_write_save(uint64_t handle, int64_t offset, const void *data, size_t size, uint32_t option)
{
    live_slot(handle);
    assert(handle == backend.save_handle && size <= sizeof backend.write_data);
    ++backend.writes;
    backend.write_option = option;
    backend.write_offset = offset;
    backend.write_size = size;
    if (size) memcpy(backend.write_data, data, size);
    return 0;
}

uint32_t dm_a32_fs_flush_save(uint64_t handle)
{
    live_slot(handle);
    assert(handle == backend.save_handle);
    ++backend.flushes;
    return 0;
}

uint32_t dm_a32_fs_set_save_size(uint64_t handle, int64_t size)
{
    live_slot(handle);
    assert(handle == backend.save_handle);
    ++backend.resizes;
    backend.file_size = size;
    return 0;
}

uint32_t dm_a32_fs_commit_save(const char *name)
{
    assert(backend.mounts && !strcmp(name, "SaveData"));
    ++backend.commits;
    return 0;
}

uint32_t dm_a32_fs_get_file_size(int64_t *host_out, uint64_t handle)
{
    live_slot(handle);
    ++backend.sizes;
    if (backend.size_result) return backend.size_result;
    *host_out = backend.file_size;
    return 0;
}

uint32_t dm_a32_fs_get_entry_type(int32_t *host_out, const char *path)
{
    backend.entry_types++;
    if (!strcmp(path, "rom:/filemap.txt")) {
        *host_out = 1;
        return 0;
    }
    if (!strcmp(path, "rom:/art/WwiseAudio/")) {
        *host_out = 0;
        return 0;
    }
    return RESULT_NOT_FOUND;
}

uint32_t dm_a32_fs_read_file(size_t *host_out, uint64_t handle,
                            int64_t off, void *buf, size_t size)
{
    live_slot(handle);
    assert(off >= 0 && size > 0);
    backend.last_read = handle;
    backend.offset[backend.reads++ % 4] = (uint64_t)off;
    if (backend.read_result) return backend.read_result;
    if (size > backend.max_read) size = backend.max_read;
    for (size_t i = 0; i < size; ++i) ((uint8_t *)buf)[i] = (uint8_t)((uint64_t)off + i);
    *host_out = size;
    return 0;
}

void dm_a32_fs_close_file(uint64_t handle)
{
    backend.handles[live_slot(handle)] = 0;
    backend.last_closed = handle;
    ++backend.closes;
}

uint32_t dm_a32_fs_open_directory(uint64_t *host_out, const char *path, int32_t mode)
{
    assert(!strcmp(path, "rom:/art/WwiseAudio/") && mode == 3);
    ++backend.directory_opens;
    backend.directory_mode = mode;
    backend.directory_handle = UINT64_C(0x5000000000000120);
    *host_out = backend.directory_handle;
    return 0;
}

uint32_t dm_a32_fs_read_directory(int64_t *host_count, void *host_entries,
                                  uint64_t handle, int64_t maximum)
{
    assert(handle == backend.directory_handle && maximum == 1);
    ++backend.directory_reads;
    memset(host_entries, 0, DM_A32_FS_DIRECTORY_ENTRY_SIZE);
    strcpy((char *)host_entries, "bank.bnk");
    ((uint8_t *)host_entries)[0x304] = 1;
    uint64_t size = 0x1234;
    memcpy((uint8_t *)host_entries + 0x308, &size, sizeof size);
    *host_count = 1;
    return 0;
}

uint32_t dm_a32_fs_directory_entry_count(int64_t *host_count, uint64_t handle)
{
    assert(handle == backend.directory_handle);
    ++backend.directory_counts;
    *host_count = 1;
    return 0;
}

void dm_a32_fs_close_directory(uint64_t handle)
{
    assert(handle == backend.directory_handle);
    ++backend.directory_closes;
    backend.directory_handle = 0;
}

static void prepare(struct dm_a32_cpu *cpu)
{
    memset(&backend, 0, sizeof backend);
    *cpu = (struct dm_a32_cpu){.permissions = {3, 3, 3}};
    memcpy(cpu->bytes + (PATH - BASE), "rom:/filemap.txt", sizeof "rom:/filemap.txt");
    backend.file_size = INT64_C(0x200ff1020);
    backend.max_read = SIZE_MAX;
}

static void put_u32(struct dm_a32_cpu *cpu, uint32_t address, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        cpu->bytes[address - BASE + i] = (uint8_t)(value >> (i * 8));
}

static uint64_t get_number(const struct dm_a32_cpu *cpu, uint32_t address, size_t size)
{
    uint64_t value = 0;
    for (size_t i = 0; i < size; ++i)
        value |= (uint64_t)cpu->bytes[address - BASE + i] << (i * 8);
    return value;
}

static uint32_t open_file(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu,
                          uint32_t output, uint32_t path, uint32_t mode)
{
    uint32_t regs[16] = {output, path, mode, 0x12345678};
    assert(dm_a32_fs_dispatch(fs, cpu, DM_A32_FS_OPEN, regs) == 0);
    assert(regs[1] == path && regs[2] == mode && regs[3] == 0x12345678);
    return regs[0];
}

static void close_file(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t token)
{
    uint32_t regs[16] = {token, 0x12345678};
    assert(dm_a32_fs_dispatch(fs, cpu, DM_A32_FS_CLOSE, regs) == 0);
    assert(regs[0] == token && regs[1] == 0x12345678);
}

static void test_open_lifetime(void)
{
    struct dm_a32_cpu cpu;
    struct dm_a32_fs fs = {0};
    prepare(&cpu);
    assert(open_file(&fs, &cpu, OUTPUT + 1, PATH, 1) == RESULT_INVALID_POINTER);
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 3) == RESULT_FS_FAILURE);
    assert(open_file(&fs, &cpu, OUTPUT, 0, 1) == RESULT_INVALID_POINTER);
    cpu.bytes[sizeof cpu.bytes - 1] = 'r';
    assert(open_file(&fs, &cpu, OUTPUT, BASE + (uint32_t)sizeof cpu.bytes - 1, 1) == RESULT_INVALID_POINTER);
    memset(cpu.bytes + REGION_SIZE, 'r', 1024);
    assert(open_file(&fs, &cpu, OUTPUT, BASE + REGION_SIZE, 1) == RESULT_INVALID_POINTER);
    assert(backend.opens == 0);

    put_u32(&cpu, OUTPUT, 0xdeadbeef);
    cpu.fail_write = 1;
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 1) == RESULT_INVALID_POINTER);
    assert(backend.opens == 1 && backend.closes == 1);
    assert(get_number(&cpu, OUTPUT, 4) == 0xdeadbeef);
    const uint32_t uncopied = fs.last_guest_handle;
    assert(uncopied && (uncopied & 3) == 0);
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 1) == 0);
    const uint32_t token = (uint32_t)get_number(&cpu, OUTPUT, 4);
    assert(token > uncopied && (token & 3) == 0);
    uint64_t full_handle = backend.handles[1];
    close_file(&fs, &cpu, token);
    close_file(&fs, &cpu, token);
    close_file(&fs, &cpu, uncopied);
    assert(backend.closes == 2 && backend.last_closed == full_handle);

    assert(open_file(&fs, &cpu, OUTPUT, PATH, 1) == 0);
    assert(get_number(&cpu, OUTPUT, 4) > token);
    dm_a32_fs_cleanup(&fs);
    dm_a32_fs_cleanup(&fs);
    assert(backend.closes == backend.opens);
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 1) == 0);
    assert(get_number(&cpu, OUTPUT, 4) > token);
    dm_a32_fs_cleanup(&fs);
}

static void test_size(void)
{
    struct dm_a32_cpu cpu;
    struct dm_a32_fs fs = {0};
    prepare(&cpu);
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 1) == 0);
    const uint32_t token = (uint32_t)get_number(&cpu, OUTPUT, 4);
    uint32_t regs[16] = {OUTPUT + 4, token};
    assert(dm_a32_fs_dispatch(&fs, &cpu, DM_A32_FS_GET_SIZE, regs) == 0);
    assert(regs[0] == RESULT_INVALID_POINTER && backend.sizes == 0);
    regs[0] = OUTPUT + 8;
    assert(dm_a32_fs_dispatch(&fs, &cpu, DM_A32_FS_GET_SIZE, regs) == 0);
    assert(regs[0] == 0 && regs[1] == token && backend.sizes == 1);
    assert(get_number(&cpu, OUTPUT + 8, 8) == (uint64_t)backend.file_size);
    backend.size_result = RESULT_NOT_FOUND;
    regs[0] = OUTPUT + 8;
    assert(dm_a32_fs_dispatch(&fs, &cpu, DM_A32_FS_GET_SIZE, regs) == 0);
    assert(regs[0] == RESULT_NOT_FOUND && backend.sizes == 2);
    assert(get_number(&cpu, OUTPUT + 8, 8) == (uint64_t)backend.file_size);
    close_file(&fs, &cpu, token);
    regs[0] = OUTPUT + 8;
    assert(dm_a32_fs_dispatch(&fs, &cpu, DM_A32_FS_GET_SIZE, regs) == 0);
    assert(regs[0] == RESULT_FS_FAILURE && backend.sizes == 2);
}

static uint32_t get_entry_type(struct dm_a32_cpu *cpu, uint32_t output, uint32_t path)
{
    struct dm_a32_fs fs = {0};
    uint32_t regs[16] = {output, path};
    assert(dm_a32_fs_dispatch(&fs, cpu, DM_A32_FS_ENTRY_TYPE, regs) == 0);
    assert(regs[1] == path);
    return regs[0];
}

static void test_entry_type(void)
{
    struct dm_a32_cpu cpu;
    prepare(&cpu);
    put_u32(&cpu, OUTPUT, 0xffffffff);
    assert(get_entry_type(&cpu, OUTPUT + 1, PATH) == RESULT_INVALID_POINTER);
    assert(get_entry_type(&cpu, OUTPUT, 0) == RESULT_INVALID_POINTER);
    assert(backend.entry_types == 0);
    assert(get_entry_type(&cpu, OUTPUT, PATH) == 0 && get_number(&cpu, OUTPUT, 4) == 1);
    const char dir[] = "rom:/art/WwiseAudio/";
    memcpy(cpu.bytes + (PATH - BASE), dir, sizeof dir);
    cpu.fail_write = 1;
    assert(get_entry_type(&cpu, OUTPUT, PATH) == RESULT_INVALID_POINTER);
    assert(get_number(&cpu, OUTPUT, 4) == 1);
    assert(get_entry_type(&cpu, OUTPUT, PATH) == 0 && get_number(&cpu, OUTPUT, 4) == 0);
    memcpy(cpu.bytes + (PATH - BASE), "rom:/missing", sizeof "rom:/missing");
    assert(get_entry_type(&cpu, OUTPUT, PATH) == RESULT_NOT_FOUND);
    assert(get_number(&cpu, OUTPUT, 4) == 0 && backend.entry_types == 4);
}

static uint32_t read_file(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t token,
                          uint64_t offset, uint32_t address, uint32_t size, int exact)
{
    put_u32(cpu, STACK, address);
    put_u32(cpu, STACK + 4, size);
    uint32_t regs[16] = {exact ? token : OUTPUT + 8, exact ? 0xdeadbeef : token,
                         (uint32_t)offset, (uint32_t)(offset >> 32)};
    regs[13] = STACK;
    assert(dm_a32_fs_dispatch(fs, cpu, exact ? DM_A32_FS_READ_EXACT : DM_A32_FS_READ, regs) == 0);
    assert(regs[1] == (exact ? 0xdeadbeef : token) && regs[13] == STACK);
    return regs[0];
}

static void test_reads(void)
{
    struct dm_a32_cpu cpu;
    struct dm_a32_fs fs = {0};
    prepare(&cpu);
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 1) == 0);
    const uint32_t token = (uint32_t)get_number(&cpu, OUTPUT, 4);

    const uint64_t offset = UINT64_C(0x10000000e);
    assert(read_file(&fs, &cpu, token, offset, BUFFER, 10, 0) == 0);
    assert(backend.reads == 2 && backend.last_read == backend.handles[0]);
    assert(backend.offset[0] == offset && backend.offset[1] == offset + 4);
    assert(get_number(&cpu, OUTPUT + 8, 4) == 10);
    assert(cpu.bytes[BUFFER - BASE] == 14 && cpu.bytes[BUFFER - BASE + 9] == 23);

    cpu.permissions[1] = 1;
    assert(read_file(&fs, &cpu, token, 0, BUFFER, 10, 0) == RESULT_INVALID_POINTER);
    assert(backend.reads == 2 && get_number(&cpu, OUTPUT + 8, 4) == 10);
    cpu.permissions[1] = 3;
    assert(read_file(&fs, &cpu, token, 0, UINT32_MAX - 3, 8, 0) == RESULT_INVALID_POINTER);
    assert(read_file(&fs, &cpu, token, UINT64_MAX, BUFFER, 1, 0) == RESULT_FS_FAILURE);
    assert(read_file(&fs, &cpu, token, INT64_MAX, BUFFER, 1, 0) == RESULT_FS_FAILURE);
    assert(backend.reads == 2);

    backend.max_read = 2;
    assert(read_file(&fs, &cpu, token, 0x40, BUFFER, 10, 0) == 0);
    assert(backend.reads == 3 && get_number(&cpu, OUTPUT + 8, 4) == 2);
    assert(read_file(&fs, &cpu, token, 0x50, BUFFER, 10, 1) == RESULT_FS_FAILURE);
    assert(backend.reads == 4 && get_number(&cpu, OUTPUT + 8, 4) == 2);
    assert(read_file(&fs, &cpu, token, 0x50, BUFFER, 2, 1) == 0);
    assert(backend.reads == 5 && backend.offset[0] == 0x50);
    assert(read_file(&fs, &cpu, token, 0, 0, 0, 0) == 0);
    assert(backend.reads == 5 && get_number(&cpu, OUTPUT + 8, 4) == 0);
    backend.read_result = RESULT_NOT_FOUND;
    put_u32(&cpu, OUTPUT + 8, 0xabcde);
    assert(read_file(&fs, &cpu, token, 0, BUFFER, 2, 0) == RESULT_NOT_FOUND);
    assert(get_number(&cpu, OUTPUT + 8, 4) == 0xabcde);
    dm_a32_fs_cleanup(&fs);
}

static void test_capacity(void)
{
    struct dm_a32_cpu cpu;
    struct dm_a32_fs fs = {0};
    prepare(&cpu);
    uint32_t first = 0;
    for (unsigned i = 0; i < DM_A32_FS_FILE_LIMIT; ++i) {
        assert(open_file(&fs, &cpu, OUTPUT, PATH, 1) == 0);
        if (i == 0) first = (uint32_t)get_number(&cpu, OUTPUT, 4);
    }
    assert(first && backend.opens == DM_A32_FS_FILE_LIMIT);
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 1) == RESULT_OUT_OF_HANDLES);
    assert(backend.opens == DM_A32_FS_FILE_LIMIT);
    const uint32_t last = fs.last_guest_handle;
    close_file(&fs, &cpu, first);
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 1) == 0);
    assert(get_number(&cpu, OUTPUT, 4) > last);
    dm_a32_fs_cleanup(&fs);
    assert(backend.opens == backend.closes);
    fs.last_guest_handle = UINT32_MAX - 3;
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 1) == RESULT_OUT_OF_HANDLES);
}

static void test_directories(void)
{
    struct dm_a32_cpu cpu;
    struct dm_a32_fs fs = {0};
    prepare(&cpu);
    memcpy(cpu.bytes + (PATH - BASE), "rom:/art/WwiseAudio/",
           sizeof "rom:/art/WwiseAudio/");
    uint32_t regs[16] = {OUTPUT, PATH, 3};
    assert(dm_a32_fs_dispatch(&fs, &cpu, DM_A32_FS_OPEN_DIRECTORY, regs) == 0);
    const uint32_t token = (uint32_t)get_number(&cpu, OUTPUT, 4);
    assert(regs[0] == 0 && token && backend.directory_opens == 1);

    put_u32(&cpu, STACK, 1);
    put_u32(&cpu, STACK + 4, 0);
    regs[0] = OUTPUT + 8; regs[1] = BASE + 0x1000; regs[2] = token;
    regs[3] = 0x12345678; regs[13] = STACK;
    assert(dm_a32_fs_dispatch(&fs, &cpu, DM_A32_FS_READ_DIRECTORY, regs) == 0);
    assert(regs[0] == 0 && get_number(&cpu, OUTPUT + 8, 8) == 1);
    assert(!strcmp((const char *)cpu.bytes + 0x1000, "bank.bnk") &&
           cpu.bytes[0x1000 + 0x304] == 1 &&
           get_number(&cpu, BASE + 0x1000 + 0x308, 8) == 0x1234);

    regs[0] = OUTPUT + 16; regs[1] = token;
    assert(dm_a32_fs_dispatch(&fs, &cpu, DM_A32_FS_COUNT_DIRECTORY, regs) == 0);
    assert(regs[0] == 0 && get_number(&cpu, OUTPUT + 16, 8) == 1);
    regs[0] = token;
    assert(dm_a32_fs_dispatch(&fs, &cpu, DM_A32_FS_CLOSE_DIRECTORY, regs) == 0);
    assert(backend.directory_reads == 1 && backend.directory_counts == 1 &&
           backend.directory_closes == 1);
    dm_a32_fs_cleanup(&fs);
}

static uint32_t save_call(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, enum dm_a32_fs_call call,
                          uint32_t r0, uint32_t r1, uint64_t value)
{
    uint32_t regs[16] = {r0, r1, (uint32_t)value, (uint32_t)(value >> 32)};
    regs[13] = STACK;
    assert(dm_a32_fs_dispatch(fs, cpu, call, regs) == 0);
    assert(regs[1] == r1 && regs[2] == (uint32_t)value && regs[3] == (uint32_t)(value >> 32));
    return regs[0];
}

static void test_save(void)
{
    struct dm_a32_cpu cpu;
    struct dm_a32_fs fs = {0};
    prepare(&cpu);
    assert(save_call(&fs, &cpu, DM_A32_FS_ENSURE_SAVE, 0, 0, 0) == RESULT_INVALID_POINTER);
    assert(save_call(&fs, &cpu, DM_A32_FS_ENSURE_SAVE, UID, 0, 0) == RESULT_FS_FAILURE);
    put_u32(&cpu, UID + 12, 0x11223344);
    assert(save_call(&fs, &cpu, DM_A32_FS_ENSURE_SAVE, UID, 0, 0) == 0 && backend.ensures == 1);
    assert(save_call(&fs, &cpu, DM_A32_FS_CREATE_FILE, PATH, 0, 10) == RESULT_NOT_FOUND);
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 6) == RESULT_FS_FAILURE);

    memcpy(cpu.bytes + (PATH - BASE), "SaveData", sizeof "SaveData");
    assert(save_call(&fs, &cpu, DM_A32_FS_MOUNT_SAVE, PATH, UID + 1, 0) == RESULT_INVALID_POINTER);
    assert(save_call(&fs, &cpu, DM_A32_FS_MOUNT_SAVE, PATH, UID, 0) == 0 && backend.mounts == 1);
    put_u32(&cpu, UID, 0x180);
    assert(save_call(&fs, &cpu, DM_A32_FS_MOUNT_SAVE, PATH, UID, 0) == RESULT_FS_FAILURE);
    assert(backend.mounts == 1);
    // Unmounting another name changes nothing; unmounting this one lets another user mount it.
    save_call(&fs, &cpu, DM_A32_FS_UNMOUNT, UID, 0, 0);
    assert(save_call(&fs, &cpu, DM_A32_FS_MOUNT_SAVE, PATH, UID, 0) == RESULT_FS_FAILURE);
    save_call(&fs, &cpu, DM_A32_FS_UNMOUNT, PATH, 0, 0);
    assert(save_call(&fs, &cpu, DM_A32_FS_MOUNT_SAVE, PATH, UID, 0) == 0 && backend.mounts == 2);

    memcpy(cpu.bytes + (PATH - BASE), "SaveData:/1.sav", sizeof "SaveData:/1.sav");
    put_u32(&cpu, OUTPUT, 0xdeadbeef);
    assert(save_call(&fs, &cpu, DM_A32_FS_ENTRY_TYPE, OUTPUT, PATH, 0) == RESULT_NOT_FOUND);
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 6) == RESULT_NOT_FOUND);
    assert(get_number(&cpu, OUTPUT, 4) == 0xdeadbeef && backend.save_entries == 1);
    assert(save_call(&fs, &cpu, DM_A32_FS_CREATE_FILE, PATH, 0, UINT64_MAX) == RESULT_FS_FAILURE);
    assert(save_call(&fs, &cpu, DM_A32_FS_CREATE_FILE, PATH, 0, UINT64_C(0x180000000)) == 0);
    assert(backend.file_size == INT64_C(0x180000000));
    assert(save_call(&fs, &cpu, DM_A32_FS_CREATE_FILE, PATH, 0, 10) == RESULT_EXISTS);
    assert(save_call(&fs, &cpu, DM_A32_FS_ENTRY_TYPE, OUTPUT, PATH, 0) == 0);
    assert(get_number(&cpu, OUTPUT, 4) == 1 && backend.creates == 2 && backend.save_entries == 2);
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 4) == RESULT_FS_FAILURE);
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 1) == 0);
    const uint32_t reader = (uint32_t)get_number(&cpu, OUTPUT, 4);
    assert(save_call(&fs, &cpu, DM_A32_FS_WRITE, reader, 0, 0) == RESULT_FS_FAILURE);
    close_file(&fs, &cpu, reader);
    assert(open_file(&fs, &cpu, OUTPUT, PATH, 6) == 0);
    const uint32_t writer = (uint32_t)get_number(&cpu, OUTPUT, 4);
    assert(reader != writer && read_file(&fs, &cpu, writer, 0, BUFFER, 8, 0) == RESULT_FS_FAILURE);

    const uint8_t data[] = {0x10, 0x21, 0x30, 0x43, 0x50, 0x65, 0x70, 0x87};
    memcpy(cpu.bytes + (BUFFER - BASE), data, sizeof data);
    put_u32(&cpu, STACK, BUFFER);
    put_u32(&cpu, STACK + 4, sizeof data);
    put_u32(&cpu, STACK + 8, OPTION);
    put_u32(&cpu, OPTION, 1);
    cpu.permissions[1] = 2;
    assert(save_call(&fs, &cpu, DM_A32_FS_WRITE, writer, 0, 123) == RESULT_INVALID_POINTER);
    cpu.permissions[1] = 1;
    assert(save_call(&fs, &cpu, DM_A32_FS_WRITE, writer, 0, INT64_MAX) == RESULT_FS_FAILURE);
    put_u32(&cpu, OPTION, 2);
    assert(save_call(&fs, &cpu, DM_A32_FS_WRITE, writer, 0, 0) == RESULT_FS_FAILURE);
    assert(!backend.writes);
    put_u32(&cpu, OPTION, 1);
    assert(save_call(&fs, &cpu, DM_A32_FS_WRITE, writer, 0, UINT64_C(0x100004040)) == 0);
    assert(backend.writes == 1 && backend.write_size == sizeof data && backend.write_option == 1);
    assert(backend.write_offset == INT64_C(0x100004040) && !memcmp(backend.write_data, data, sizeof data));

    assert(save_call(&fs, &cpu, DM_A32_FS_SET_SIZE, writer, 7, UINT64_C(0x100002000)) == 0);
    assert(backend.file_size == INT64_C(0x100002000) && backend.resizes == 1);
    assert(save_call(&fs, &cpu, DM_A32_FS_FLUSH, writer, 0, 0) == 0 && backend.flushes == 1);
    close_file(&fs, &cpu, writer);
    assert(save_call(&fs, &cpu, DM_A32_FS_FLUSH, writer, 0, 0) == RESULT_FS_FAILURE);
    const uint32_t other = BASE + 0x600;
    memcpy(cpu.bytes + (other - BASE), "rom:/2.sav", sizeof "rom:/2.sav");
    assert(save_call(&fs, &cpu, DM_A32_FS_RENAME_FILE, PATH, other, 0) == RESULT_NOT_FOUND && !backend.renames);
    assert(save_call(&fs, &cpu, DM_A32_FS_DELETE_FILE, other, 0, 0) == RESULT_NOT_FOUND && backend.save_exists);
    memcpy(cpu.bytes + (other - BASE), "SaveData:/2.sav", sizeof "SaveData:/2.sav");
    assert(save_call(&fs, &cpu, DM_A32_FS_RENAME_FILE, PATH, 0, 0) == RESULT_INVALID_POINTER);
    assert(save_call(&fs, &cpu, DM_A32_FS_RENAME_FILE, PATH, other, 0) == 0 && backend.renames == 1);
    assert(save_call(&fs, &cpu, DM_A32_FS_DELETE_FILE, PATH, 0, 0) == 0 && !backend.save_exists);
    assert(save_call(&fs, &cpu, DM_A32_FS_DELETE_FILE, PATH, 0, 0) == RESULT_NOT_FOUND);
    memcpy(cpu.bytes + (PATH - BASE), "rom", sizeof "rom");
    assert(save_call(&fs, &cpu, DM_A32_FS_COMMIT, PATH, 0, 0) == RESULT_NOT_FOUND && !backend.commits);
    memcpy(cpu.bytes + (PATH - BASE), "SaveData", sizeof "SaveData");
    assert(save_call(&fs, &cpu, DM_A32_FS_COMMIT, PATH, 0, 0) == 0 && backend.commits == 1);
    dm_a32_fs_cleanup(&fs);
    assert(backend.opens == backend.closes && backend.commits == 1);
}

int main(void)
{
    test_open_lifetime();
    test_size();
    test_entry_type();
    test_reads();
    test_directories();
    test_capacity();
    test_save();
}
