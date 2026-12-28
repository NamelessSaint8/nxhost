#include "aarch32_fs.h"

#include "aarch32_boot_svc.h"
#include "aarch32_cpu.h"
#include "sdk_init_hooks.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    PATH_CAPACITY = 1024,
    FILE_OPEN_READ = 1,
    FILE_OPEN_WRITE = 2,
    FILE_OPEN_APPEND = 4,
    FIRST_GUEST_FILE = 0x10000,
    RESULT_FS_FAILURE = 0x2a2,
    RESULT_PATH_NOT_FOUND = 0x202,
    RESULT_OUT_OF_HANDLES = 0xd201,
    RESULT_INVALID_POINTER = 0xe601,
    RESULT_OUT_OF_RANGE = 0xee01,
};

static int result(uint32_t regs[16], uint32_t value)
{
    regs[0] = value;
    return 0;
}

static struct dm_a32_fs_directory *lookup_directory(struct dm_a32_fs *fs, uint32_t token)
{
    if (!token) return NULL;
    for (unsigned i = 0; i < DM_A32_FS_DIRECTORY_LIMIT; ++i)
        if (fs->directories[i].guest_handle == token) return &fs->directories[i];
    return NULL;
}

static uint32_t load_u32(const uint8_t bytes[4])
{
    return bytes[0] | (uint32_t)bytes[1] << 8 |
        (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static int write_number(struct dm_a32_cpu *cpu, uint32_t address, uint64_t value, size_t size)
{
    uint8_t bytes[8];
    for (size_t i = 0; i < size; ++i) bytes[i] = (uint8_t)(value >> (i * 8));
    return dm_a32_cpu_write(cpu, address, bytes, size);
}

static int writable_output(struct dm_a32_cpu *cpu, uint32_t address, size_t size)
{
    return address && address % size == 0 && dm_a32_cpu_writable_span(cpu, address, size);
}

static int copy_string(struct dm_a32_cpu *cpu, uint32_t address, char *out, uint32_t capacity)
{
    if (!address) return -1;
    for (uint32_t i = 0; i < capacity && i <= UINT32_MAX - address; ++i) {
        if (dm_a32_cpu_read(cpu, address + i, out + i, 1)) return -1;
        if (!out[i]) return 0;
    }
    return -1;
}

static int copy_path(struct dm_a32_cpu *cpu, uint32_t address, char path[PATH_CAPACITY])
{
    return copy_string(cpu, address, path, PATH_CAPACITY);
}

static int on_save_mount(const struct dm_a32_fs *fs, const char *path)
{
    const char *colon = strchr(path, ':');
    const size_t length = strlen(fs->save_mount);
    return length && colon && (size_t)(colon - path) == length && !memcmp(fs->save_mount, path, length);
}

static int save_uid(struct dm_a32_cpu *cpu, uint32_t address, uint8_t uid[DM_A32_FS_UID_SIZE])
{
    if (!address || (address & 3) || dm_a32_cpu_read(cpu, address, uid, DM_A32_FS_UID_SIZE)) return -1;
    const uint8_t invalid[DM_A32_FS_UID_SIZE] = {0};
    return memcmp(uid, invalid, sizeof invalid) != 0;
}

static int ensure_save(struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    uint8_t uid[DM_A32_FS_UID_SIZE];
    const int valid = save_uid(cpu, regs[0], uid);
    if (valid < 0) return result(regs, RESULT_INVALID_POINTER);
    return result(regs, valid ? dm_a32_fs_ensure_save() : RESULT_FS_FAILURE);
}

static int mount_save(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    char name[DM_A32_FS_MOUNT_NAME_SIZE];
    uint8_t uid[DM_A32_FS_UID_SIZE];
    const int valid = save_uid(cpu, regs[1], uid);
    if (valid < 0 || copy_string(cpu, regs[0], name, sizeof name)) return result(regs, RESULT_INVALID_POINTER);
    if (!valid || !name[0] || strpbrk(name, ":/\\") ||
        (fs->save_mount[0] && (strcmp(fs->save_mount, name) || memcmp(fs->save_uid, uid, sizeof uid)))) {
        fprintf(stderr, "[RED] AArch32 save mount %s: refused (%s; mounted: %s)\n", name,
                valid ? "another name or user is mounted, or the name is bad" : "the user id is zero",
                fs->save_mount[0] ? fs->save_mount : "none");
        return result(regs, RESULT_FS_FAILURE);
    }

    const uint32_t rc = dm_a32_fs_mount_save(name);
    if (!rc) {
        memcpy(fs->save_mount, name, strlen(name) + 1);
        memcpy(fs->save_uid, uid, sizeof uid);
    }
    return result(regs, rc);
}

static struct dm_a32_fs_file *lookup(struct dm_a32_fs *fs, uint32_t token)
{
    if (!token) return NULL;
    for (unsigned i = 0; i < DM_A32_FS_FILE_LIMIT; ++i)
        if (fs->files[i].guest_handle == token) return &fs->files[i];
    return NULL;
}

static void close_file(struct dm_a32_fs_file *file)
{
    dm_a32_fs_close_file(file->host_handle);
    *file = (struct dm_a32_fs_file){0};
}

static void close_directory(struct dm_a32_fs_directory *directory)
{
    dm_a32_fs_close_directory(directory->host_handle);
    *directory = (struct dm_a32_fs_directory){0};
}

void dm_a32_fs_cleanup(struct dm_a32_fs *fs)
{
    for (unsigned i = 0; i < DM_A32_FS_FILE_LIMIT; ++i)
        if (fs->files[i].guest_handle) close_file(&fs->files[i]);
    for (unsigned i = 0; i < DM_A32_FS_DIRECTORY_LIMIT; ++i)
        if (fs->directories[i].guest_handle) close_directory(&fs->directories[i]);
}

// The host's own mount stays (its transaction keeps the pending writes); only the guest's claim
// on the name ends, so the next mount may use another name or user.
static int unmount(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    char name[DM_A32_FS_MOUNT_NAME_SIZE];
    if (!copy_string(cpu, regs[0], name, sizeof name) && !strcmp(fs->save_mount, name)) fs->save_mount[0] = 0;
    return 0; // Unmount returns void.
}

static int next_guest_handle(struct dm_a32_fs *fs, uint32_t *token)
{
    if (fs->last_guest_handle > UINT32_MAX - 4) return -1;
    *token = fs->last_guest_handle ? fs->last_guest_handle + 4 : FIRST_GUEST_FILE;
    fs->last_guest_handle = *token;
    return 0;
}

static int open_file(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    const uint32_t output = regs[0], mode = regs[2];
    if (!writable_output(cpu, output, 4)) return result(regs, RESULT_INVALID_POINTER);
    char path[PATH_CAPACITY];
    if (copy_path(cpu, regs[1], path)) return result(regs, RESULT_INVALID_POINTER);
    const int save = on_save_mount(fs, path);
    if (save ? (mode > (FILE_OPEN_READ | FILE_OPEN_WRITE | FILE_OPEN_APPEND) ||
                !(mode & (FILE_OPEN_READ | FILE_OPEN_WRITE)) ||
                ((mode & FILE_OPEN_APPEND) && !(mode & FILE_OPEN_WRITE))) : mode != FILE_OPEN_READ)
        return result(regs, RESULT_FS_FAILURE);
    struct dm_a32_fs_file *slot = NULL;
    for (unsigned i = 0; i < DM_A32_FS_FILE_LIMIT; ++i) {
        if (!fs->files[i].guest_handle) {
            slot = &fs->files[i];
            break;
        }
    }
    if (!slot) return result(regs, RESULT_OUT_OF_HANDLES);

    uint64_t handle = 0;
    const uint32_t rc = save ? dm_a32_fs_open_save_file(&handle, path, (int32_t)mode) :
                               dm_a32_fs_open_file(&handle, path, FILE_OPEN_READ);
    if (rc) return result(regs, rc);
    // Recycle table slots, never token values, including after a failed copy
    // to the guest output. Host handles may have significant high bits.
    uint32_t token;
    if (next_guest_handle(fs, &token)) {
        dm_a32_fs_close_file(handle);
        return result(regs, RESULT_OUT_OF_HANDLES);
    }
    if (write_number(cpu, output, token, 4)) {
        dm_a32_fs_close_file(handle);
        return result(regs, RESULT_INVALID_POINTER);
    }
    *slot = (struct dm_a32_fs_file){.host_handle = handle, .guest_handle = token,
                                   .mode = (uint8_t)mode, .save = (uint8_t)save};
    return result(regs, 0);
}

static int open_directory(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    const uint32_t output = regs[0], mode = regs[2];
    if (!writable_output(cpu, output, 4)) return result(regs, RESULT_INVALID_POINTER);
    char path[PATH_CAPACITY];
    if (copy_path(cpu, regs[1], path)) return result(regs, RESULT_INVALID_POINTER);
    struct dm_a32_fs_directory *slot = NULL;
    for (unsigned i = 0; i < DM_A32_FS_DIRECTORY_LIMIT; ++i) {
        if (!fs->directories[i].guest_handle) {
            slot = &fs->directories[i];
            break;
        }
    }
    if (!slot) return result(regs, RESULT_OUT_OF_HANDLES);
    uint32_t token;
    if (next_guest_handle(fs, &token)) return result(regs, RESULT_OUT_OF_HANDLES);
    uint64_t host = 0;
    uint32_t rc = dm_a32_fs_open_directory(&host, path, (int32_t)mode);
    if (rc) return result(regs, rc);
    if (write_number(cpu, output, token, 4)) {
        dm_a32_fs_close_directory(host);
        return result(regs, RESULT_INVALID_POINTER);
    }
    *slot = (struct dm_a32_fs_directory){.host_handle = host, .guest_handle = token};
    return result(regs, 0);
}

static int read_directory(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    const uint32_t count_output = regs[0], entries = regs[1], token = regs[2];
    uint8_t arguments[8];
    if (!regs[13] || dm_a32_cpu_read(cpu, regs[13], arguments, sizeof arguments))
        return result(regs, RESULT_INVALID_POINTER);
    const int64_t maximum64 = (int64_t)((uint64_t)load_u32(arguments + 4) << 32 |
                                        load_u32(arguments));
    if (maximum64 < 0 || maximum64 > INT32_MAX) return result(regs, RESULT_OUT_OF_RANGE);
    const int32_t maximum = (int32_t)maximum64;
    struct dm_a32_fs_directory *directory = lookup_directory(fs, token);
    if (!directory) return result(regs, RESULT_FS_FAILURE);
    if (!writable_output(cpu, count_output, 8) ||
        (maximum && (!entries || (uint64_t)entries +
                    (uint64_t)(uint32_t)maximum * DM_A32_FS_DIRECTORY_ENTRY_SIZE >
                    UINT64_C(1) << 32)))
        return result(regs, RESULT_INVALID_POINTER);
    const size_t capacity = (size_t)(uint32_t)maximum * DM_A32_FS_DIRECTORY_ENTRY_SIZE;
    uint8_t *buffer = capacity ? malloc(capacity) : NULL;
    if (capacity && !buffer) return result(regs, RESULT_FS_FAILURE);
    int64_t count = 0;
    uint32_t rc = dm_a32_fs_read_directory(&count, buffer, directory->host_handle, maximum);
    if (!rc && ((count < 0 || (uint64_t)count > (uint32_t)maximum) ||
                (count && dm_a32_cpu_write(cpu, entries, buffer,
                    (size_t)count * DM_A32_FS_DIRECTORY_ENTRY_SIZE))))
        rc = RESULT_INVALID_POINTER;
    if (!rc && write_number(cpu, count_output, (uint64_t)count, 8)) rc = RESULT_INVALID_POINTER;
    free(buffer);
    return result(regs, rc);
}

static int count_directory(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    const uint32_t output = regs[0];
    const struct dm_a32_fs_directory *directory = lookup_directory(fs, regs[1]);
    if (!directory) return result(regs, RESULT_FS_FAILURE);
    if (!writable_output(cpu, output, 8)) return result(regs, RESULT_INVALID_POINTER);
    int64_t count = 0;
    uint32_t rc = dm_a32_fs_directory_entry_count(&count, directory->host_handle);
    if (!rc && (count < 0 || count > INT32_MAX || write_number(cpu, output, (uint64_t)count, 8)))
        rc = RESULT_INVALID_POINTER;
    return result(regs, rc);
}

static int get_size(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    const uint32_t output = regs[0];
    if (!writable_output(cpu, output, 8)) return result(regs, RESULT_INVALID_POINTER);
    const struct dm_a32_fs_file *file = lookup(fs, regs[1]);
    if (!file) return result(regs, RESULT_FS_FAILURE);
    int64_t size = 0;
    const uint32_t rc = dm_a32_fs_get_file_size(&size, file->host_handle);
    if (rc) return result(regs, rc);
    if (size < 0) return -1;
    if (write_number(cpu, output, (uint64_t)size, 8)) return result(regs, RESULT_INVALID_POINTER);
    return result(regs, 0);
}

static int get_entry_type(const struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    const uint32_t output = regs[0];
    char path[PATH_CAPACITY];
    if (!writable_output(cpu, output, 4) || copy_path(cpu, regs[1], path))
        return result(regs, RESULT_INVALID_POINTER);
    int32_t type;
    const uint32_t rc = on_save_mount(fs, path) ? dm_a32_fs_save_entry_type(&type, path) :
                                                dm_a32_fs_get_entry_type(&type, path);
    if (rc) return result(regs, rc);
    if (write_number(cpu, output, (uint32_t)type, 4)) return result(regs, RESULT_INVALID_POINTER);
    return result(regs, 0);
}

static size_t accessible_chunk(struct dm_a32_cpu *cpu, uint32_t address, size_t size, unsigned permission)
{
    struct dm_a32_memory_info info;
    if (dm_a32_cpu_query(cpu, address, &info) || !(info.permission & permission) ||
        address < info.base || address - info.base >= info.size)
        return 0;
    const uint64_t available = info.size - (address - info.base);
    return available < size ? (size_t)available : size;
}

static int read_file(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16], int exact)
{
    const uint32_t output = exact ? 0 : regs[0];
    const struct dm_a32_fs_file *file = lookup(fs, exact ? regs[0] : regs[1]);
    if (!file || !(file->mode & FILE_OPEN_READ)) return result(regs, RESULT_FS_FAILURE);
    if (!exact && !writable_output(cpu, output, 4)) return result(regs, RESULT_INVALID_POINTER);

    // AAPCS32: the double-word offset starts at r2 in both overloads.
    // The buffer pointer and size occupy the first two stack words.
    uint8_t args[8];
    if (!regs[13] || dm_a32_cpu_read(cpu, regs[13], args, sizeof args))
        return result(regs, RESULT_INVALID_POINTER);
    const uint32_t address = load_u32(args), size = load_u32(args + 4);
    const uint64_t offset = (uint64_t)regs[3] << 32 | regs[2];
    if (offset > INT64_MAX || size > INT64_MAX - offset) return result(regs, RESULT_FS_FAILURE);
    if (size && (!address || (uint64_t)address + size > (UINT64_C(1) << 32)))
        return result(regs, RESULT_INVALID_POINTER);

    // A single mapped span can be passed directly to native pread. Validate
    // every region first when a buffer crosses independently backed regions,
    // then issue one read per region with the same short-read semantics.
    void *contiguous = size ? dm_a32_cpu_writable_span(cpu, address, size) : NULL;
    if (!contiguous) {
        for (size_t pos = 0; pos < size;) {
            const size_t chunk = accessible_chunk(cpu, address + (uint32_t)pos, size - pos, 2);
            if (!chunk) return result(regs, RESULT_INVALID_POINTER);
            pos += chunk;
        }
    }
    size_t read = 0;
    while (read < size) {
        const uint32_t at = address + (uint32_t)read;
        const size_t chunk = contiguous ? size : accessible_chunk(cpu, at, size - read, 2);
        void *host_buffer = contiguous ? contiguous : dm_a32_cpu_writable_span(cpu, at, chunk);
        if (!chunk || !host_buffer) return -1;
        size_t done = 0;
        const uint32_t rc = dm_a32_fs_read_file(&done, file->host_handle,
                                               (int64_t)(offset + read), host_buffer, chunk);
        if (rc) return result(regs, rc);
        if (done > chunk) return -1;
        read += done;
        if (done != chunk) break;
    }
    if (exact) return result(regs, read == size ? 0 : RESULT_FS_FAILURE);
    if (write_number(cpu, output, read, 4)) return result(regs, RESULT_INVALID_POINTER);
    return result(regs, 0);
}

static int create_save_file(const struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    char path[PATH_CAPACITY];
    const uint64_t size = (uint64_t)regs[3] << 32 | regs[2];
    if (copy_path(cpu, regs[0], path)) return result(regs, RESULT_INVALID_POINTER);
    if (!on_save_mount(fs, path)) return result(regs, RESULT_PATH_NOT_FOUND);
    if (size > INT64_MAX) return result(regs, RESULT_FS_FAILURE);
    return result(regs, dm_a32_fs_create_save_file(path, (int64_t)size));
}

static int delete_save_file(const struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    char path[PATH_CAPACITY];
    if (copy_path(cpu, regs[0], path)) return result(regs, RESULT_INVALID_POINTER);
    if (!on_save_mount(fs, path)) return result(regs, RESULT_PATH_NOT_FOUND);
    return result(regs, dm_a32_fs_delete_save_file(path));
}

static int rename_save_file(const struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    char from[PATH_CAPACITY], to[PATH_CAPACITY];
    if (copy_path(cpu, regs[0], from) || copy_path(cpu, regs[1], to)) return result(regs, RESULT_INVALID_POINTER);
    if (!on_save_mount(fs, from) || !on_save_mount(fs, to)) return result(regs, RESULT_PATH_NOT_FOUND);
    return result(regs, dm_a32_fs_rename_save_file(from, to));
}

static const struct dm_a32_fs_file *writable_save(struct dm_a32_fs *fs, uint32_t token)
{
    const struct dm_a32_fs_file *file = lookup(fs, token);
    return file && file->save && (file->mode & FILE_OPEN_WRITE) ? file : NULL;
}

static int write_save_file(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    const struct dm_a32_fs_file *file = writable_save(fs, regs[0]);
    if (!file) return result(regs, RESULT_FS_FAILURE);

    // AAPCS32 puts the signed file offset in r2:r3 and these three
    // words at sp: source address, byte count, and pointer to WriteOption.
    uint8_t args[12], option_bytes[4];
    const uint32_t stack = regs[13];
    if (!stack || (stack & 3) || dm_a32_cpu_read(cpu, stack, args, sizeof args))
        return result(regs, RESULT_INVALID_POINTER);
    const uint32_t address = load_u32(args), size = load_u32(args + 4), option_address = load_u32(args + 8);
    if (!option_address || (option_address & 3) ||
        dm_a32_cpu_read(cpu, option_address, option_bytes, sizeof option_bytes))
        return result(regs, RESULT_INVALID_POINTER);
    const uint32_t option = load_u32(option_bytes);
    const uint64_t offset = (uint64_t)regs[3] << 32 | regs[2];
    if (option > 1 || offset > INT64_MAX || size > INT64_MAX - offset)
        return result(regs, RESULT_FS_FAILURE);
    if (size && (!address || (uint64_t)address + size > (UINT64_C(1) << 32)))
        return result(regs, RESULT_INVALID_POINTER);

    const void *buffer = NULL;
    void *copy = NULL;
    if (size) {
        // Validate source pages before attempting any writes. Borrow readable,
        // contiguous guest backing only for this host call, or copy all of
        // the source into one native write, preserving transaction semantics.
        for (size_t pos = 0; pos < size;) {
            const size_t chunk = accessible_chunk(cpu, address + (uint32_t)pos, size - pos, 1);
            if (!chunk) return result(regs, RESULT_INVALID_POINTER);
            pos += chunk;
        }
        buffer = dm_a32_cpu_writable_span(cpu, address, size);
        if (!buffer) {
            copy = malloc(size);
            if (!copy) return result(regs, RESULT_FS_FAILURE);
            if (dm_a32_cpu_read(cpu, address, copy, size)) {
                free(copy);
                return result(regs, RESULT_INVALID_POINTER);
            }
            buffer = copy;
        }
    }
    const uint32_t rc = dm_a32_fs_write_save(file->host_handle, (int64_t)offset, buffer, size, option);
    free(copy);
    return result(regs, rc);
}

static int commit_save(const struct dm_a32_fs *fs, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    char mount[DM_A32_FS_MOUNT_NAME_SIZE];
    if (copy_string(cpu, regs[0], mount, sizeof mount)) return result(regs, RESULT_INVALID_POINTER);
    if (!fs->save_mount[0] || strcmp(fs->save_mount, mount)) return result(regs, RESULT_PATH_NOT_FOUND);
    return result(regs, dm_a32_fs_commit_save(mount));
}

static int dispatch(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu,
                    enum dm_a32_fs_call call, uint32_t regs[16])
{
    switch (call) {
    case DM_A32_FS_OPEN: return open_file(fs, cpu, regs);
    case DM_A32_FS_GET_SIZE: return get_size(fs, cpu, regs);
    case DM_A32_FS_READ: return read_file(fs, cpu, regs, 0);
    case DM_A32_FS_READ_EXACT: return read_file(fs, cpu, regs, 1);
    case DM_A32_FS_ENTRY_TYPE: return get_entry_type(fs, cpu, regs);
    case DM_A32_FS_ENSURE_SAVE: return ensure_save(cpu, regs);
    case DM_A32_FS_MOUNT_SAVE: return mount_save(fs, cpu, regs);
    case DM_A32_FS_UNMOUNT: return unmount(fs, cpu, regs);
    case DM_A32_FS_CREATE_FILE: return create_save_file(fs, cpu, regs);
    case DM_A32_FS_WRITE: return write_save_file(fs, cpu, regs);
    case DM_A32_FS_FLUSH: {
        const struct dm_a32_fs_file *file = writable_save(fs, regs[0]);
        return result(regs, file ? dm_a32_fs_flush_save(file->host_handle) : RESULT_FS_FAILURE);
    }
    case DM_A32_FS_SET_SIZE: {
        const struct dm_a32_fs_file *file = writable_save(fs, regs[0]);
        const uint64_t size = (uint64_t)regs[3] << 32 | regs[2];
        if (!file || size > INT64_MAX) return result(regs, RESULT_FS_FAILURE);
        return result(regs, dm_a32_fs_set_save_size(file->host_handle, (int64_t)size));
    }
    case DM_A32_FS_COMMIT: return commit_save(fs, cpu, regs);
    case DM_A32_FS_DELETE_FILE: return delete_save_file(fs, cpu, regs);
    case DM_A32_FS_RENAME_FILE: return rename_save_file(fs, cpu, regs);
    case DM_A32_FS_CLOSE: {
        struct dm_a32_fs_file *file = lookup(fs, regs[0]);
        if (file) close_file(file);
        return 0; // Close returns void. A null or stale token has no live host handle.
    }
    case DM_A32_FS_OPEN_DIRECTORY: return open_directory(fs, cpu, regs);
    case DM_A32_FS_READ_DIRECTORY: return read_directory(fs, cpu, regs);
    case DM_A32_FS_COUNT_DIRECTORY: return count_directory(fs, cpu, regs);
    case DM_A32_FS_CLOSE_DIRECTORY: {
        struct dm_a32_fs_directory *directory = lookup_directory(fs, regs[0]);
        if (directory) close_directory(directory);
        return 0;
    }
    }
    return -1;
}

// A game handles a refused file call silently (a save that never appears), so the log names it.
int dm_a32_fs_dispatch(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu,
                       enum dm_a32_fs_call call, uint32_t regs[16])
{
    static unsigned logged;
    const uint32_t r[4] = {regs[0], regs[1], regs[2], regs[3]};
    const int status = dispatch(fs, cpu, call, regs);
    // These three return nothing, so r0 is no result.
    if (call == DM_A32_FS_CLOSE || call == DM_A32_FS_CLOSE_DIRECTORY || call == DM_A32_FS_UNMOUNT || !regs[0] || logged >= 64) return status;
    ++logged;
    char path[PATH_CAPACITY];
    const int named = call == DM_A32_FS_OPEN || call == DM_A32_FS_OPEN_DIRECTORY || call == DM_A32_FS_ENTRY_TYPE ? 1 :
        call == DM_A32_FS_CREATE_FILE || call == DM_A32_FS_DELETE_FILE || call == DM_A32_FS_RENAME_FILE ||
        call == DM_A32_FS_COMMIT ? 0 : -1;
    fprintf(stderr, "[aarch32] file call %d (%#x %#x %#x %#x) %s: result %#x\n", call, r[0], r[1], r[2], r[3],
            named >= 0 && !copy_path(cpu, r[named], path) ? path : "", regs[0]);
    return status;
}
