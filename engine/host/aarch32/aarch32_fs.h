#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct dm_a32_cpu;

enum dm_a32_fs_call {
    DM_A32_FS_OPEN,
    DM_A32_FS_GET_SIZE,
    DM_A32_FS_READ,
    DM_A32_FS_READ_EXACT,
    DM_A32_FS_CLOSE,
    DM_A32_FS_OPEN_DIRECTORY,
    DM_A32_FS_READ_DIRECTORY,
    DM_A32_FS_COUNT_DIRECTORY,
    DM_A32_FS_CLOSE_DIRECTORY,
    DM_A32_FS_ENTRY_TYPE,
    DM_A32_FS_ENSURE_SAVE,
    DM_A32_FS_MOUNT_SAVE,
    DM_A32_FS_UNMOUNT,
    DM_A32_FS_CREATE_FILE,
    DM_A32_FS_WRITE,
    DM_A32_FS_FLUSH,
    DM_A32_FS_SET_SIZE,
    DM_A32_FS_COMMIT,
    DM_A32_FS_DELETE_FILE,
    DM_A32_FS_RENAME_FILE,
};

enum {
    DM_A32_FS_FILE_LIMIT = 64,
    DM_A32_FS_DIRECTORY_LIMIT = 64,
    DM_A32_FS_DIRECTORY_ENTRY_SIZE = 0x310,
    DM_A32_FS_MOUNT_NAME_SIZE = 32,
    DM_A32_FS_UID_SIZE = 16,
};

struct dm_a32_fs_file {
    uint64_t host_handle;
    uint32_t guest_handle;
    uint8_t mode;
    uint8_t save;
};

struct dm_a32_fs_directory {
    uint64_t host_handle;
    uint32_t guest_handle;
};

// Initialize the file table to zero. Its handles belong to one guest process.
struct dm_a32_fs {
    struct dm_a32_fs_file files[DM_A32_FS_FILE_LIMIT];
    struct dm_a32_fs_directory directories[DM_A32_FS_DIRECTORY_LIMIT];
    uint32_t last_guest_handle;
    char save_mount[DM_A32_FS_MOUNT_NAME_SIZE];
    uint8_t save_uid[DM_A32_FS_UID_SIZE];
};

int dm_a32_fs_dispatch(struct dm_a32_fs *fs, struct dm_a32_cpu *cpu,
                       enum dm_a32_fs_call call, uint32_t regs[16]);
void dm_a32_fs_cleanup(struct dm_a32_fs *fs);

/* Host-side entry points accept only copied paths and native save handles. */
uint32_t dm_a32_fs_ensure_save(void);
uint32_t dm_a32_fs_mount_save(const char *name);
uint32_t dm_a32_fs_open_save_file(uint64_t *out, const char *path, int32_t mode);
uint32_t dm_a32_fs_save_entry_type(int32_t *out, const char *path);
uint32_t dm_a32_fs_create_save_file(const char *path, int64_t size);
uint32_t dm_a32_fs_delete_save_file(const char *path);
uint32_t dm_a32_fs_rename_save_file(const char *from, const char *to);
uint32_t dm_a32_fs_write_save(uint64_t handle, int64_t offset, const void *data, size_t size, uint32_t option);
uint32_t dm_a32_fs_flush_save(uint64_t handle);
uint32_t dm_a32_fs_set_save_size(uint64_t handle, int64_t size);
uint32_t dm_a32_fs_commit_save(const char *name);
uint32_t dm_a32_fs_open_file(uint64_t *host_out, const char *path, int32_t mode);
uint32_t dm_a32_fs_get_file_size(int64_t *host_out, uint64_t handle);
uint32_t dm_a32_fs_get_entry_type(int32_t *host_out, const char *path);
uint32_t dm_a32_fs_read_file(size_t *host_out, uint64_t handle, int64_t offset,
                              void *host_buffer, size_t size);
void dm_a32_fs_close_file(uint64_t handle);
uint32_t dm_a32_fs_open_directory(uint64_t *host_out, const char *path, int32_t mode);
uint32_t dm_a32_fs_read_directory(int64_t *host_count, void *host_entries, uint64_t handle, int64_t maximum);
uint32_t dm_a32_fs_directory_entry_count(int64_t *host_count, uint64_t handle);
void dm_a32_fs_close_directory(uint64_t handle);

#ifdef __cplusplus
}
#endif
