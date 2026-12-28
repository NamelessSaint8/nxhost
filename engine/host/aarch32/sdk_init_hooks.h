#pragma once

#ifdef DM_AARCH32_BOOT

#include <stddef.h>
#include <stdint.h>

#include "../hle_haptics.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*dm_a32_sdk_init_fn)(void);

/* Lookup takes a host string and returns a host function pointer. */
dm_a32_sdk_init_fn dm_a32_sdk_init_lookup(const char *symbol);

/* The caller resolves guest memory before calling a host service. */
void dm_a32_fs_enable_cache(void *buffer, size_t size);
uint32_t dm_a32_fs_query_rom_cache(uint32_t *host_out);
uint32_t dm_a32_fs_mount_rom(const char *host_name);
uint32_t dm_a32_fs_open_file(uint64_t *host_out, const char *host_path, int32_t mode);
uint32_t dm_a32_fs_read_file(size_t *host_out, uint64_t handle, int64_t off, void *host_buffer, size_t size);
uint32_t dm_a32_fs_get_file_size(int64_t *host_out, uint64_t handle);
uint32_t dm_a32_fs_get_entry_type(int32_t *host_out, const char *host_path);
void dm_a32_fs_close_file(uint64_t handle);
void dm_a32_oe_set_focus_mode(int mode);
void dm_a32_oe_set_inactivity_extended(unsigned enabled);
void dm_a32_oe_set_mode_notifications(unsigned enabled);
void dm_a32_oe_set_performance_mode_notifications(unsigned enabled);
uint32_t dm_a32_oe_get_operation_mode(void);
uint32_t dm_a32_oe_get_performance_mode(void);
void dm_a32_oe_get_default_display_resolution(int *width, int *height);
uint64_t dm_a32_oe_get_desired_language(void);
int dm_a32_oe_try_pop_notification(uint32_t *host_out);
void dm_a32_oe_set_performance_configuration(int32_t mode, int32_t config);
uint32_t dm_a32_time_initialize(void);
uint32_t dm_a32_socket_initialize(const void *host_config);
uint32_t dm_a32_nifm_initialize(void);
uint32_t dm_a32_ssl_initialize(void);
uint32_t dm_a32_prepo_save_user(void);
typedef struct { uint64_t words[2]; } dm_a32_account_uid;
typedef struct { uint64_t words[3]; } dm_a32_account_user;
enum { DM_A32_ACCOUNT_NICKNAME_SIZE = 33, DM_A32_ACCOUNT_MAX_USERS = 8 };
void dm_a32_account_initialize(void);
unsigned dm_a32_account_try_open_preselected(dm_a32_account_user *host_out);
uint32_t dm_a32_account_get_last_opened(dm_a32_account_uid *host_out);
uint32_t dm_a32_account_open_user(dm_a32_account_user *host_out, const dm_a32_account_uid *uid);
uint32_t dm_a32_account_get_user_id(dm_a32_account_uid *host_out, const dm_a32_account_user *user);
uint32_t dm_a32_account_list_open(int32_t *host_count, dm_a32_account_uid *host_out);
uint32_t dm_a32_account_get_nickname(char *host_out, const dm_a32_account_uid *uid);
void dm_a32_account_close_user(const dm_a32_account_user *user);
enum { DM_A32_AUDIO_DEVICE_NAME_SIZE = 0x100 };
uint32_t dm_a32_audio_get_device_channel_count(void);
void dm_a32_audio_get_device_name(char *host_out);
void dm_a32_hid_initialize_npad(void);
void dm_a32_hid_initialize_touch(void);
void dm_a32_hid_set_npad_ids(const uint32_t *host_ids, uint32_t count);
void dm_a32_hid_set_npad_styles(uint32_t styles);
uint32_t dm_a32_hid_get_npad_styles(void);
uint32_t dm_a32_hid_get_npad_style(uint32_t id);
uint32_t dm_a32_hid_get_npad_style_revision(uint32_t id);
void dm_a32_hid_set_joy_hold(int32_t type);

enum dm_a32_hid_npad_style {
    DM_A32_HID_FULLKEY = 1,
    DM_A32_HID_HANDHELD = 2,
    DM_A32_HID_JOYDUAL = 4,
};
enum { DM_A32_HID_NPAD_STATE_SIZE = 0x28, DM_A32_HID_TOUCH_STATE_SIZE = 0x290 };
void dm_a32_hid_get_npad_state(void *host_out, uint32_t id, enum dm_a32_hid_npad_style style);
void dm_a32_hid_get_touch_state(void *host_out);
enum { DM_A32_HID_SIX_AXIS_STATE_SIZE = 0x60, DM_A32_HID_SIX_AXIS_HISTORY_CAPACITY = 17 };
int dm_a32_hid_get_six_axis_states(void *host_out, int count, uint32_t handle);
int dm_a32_hid_get_six_axis_handles(uint32_t *host_out, int count, uint32_t id, uint32_t style);
void dm_a32_hid_set_six_axis_sampling(uint32_t handle, int enabled);
void dm_a32_hid_set_gyro_drift_mode(uint32_t handle, int32_t mode);
void dm_a32_hid_enable_six_axis_fusion(uint32_t handle, unsigned enabled);
int dm_a32_hid_get_vibration_handles(uint32_t *host_out, int count, uint32_t id, uint32_t style);
void dm_a32_hid_initialize_vibration_device(uint32_t handle);
void dm_a32_hid_permit_vibration(unsigned enabled);
void dm_a32_hid_get_vibration_device_info(void *host_out, uint32_t handle);
enum { DM_A32_HID_VIBRATION_BATCH_CAPACITY = 12 };
uint32_t dm_a32_hid_send_vibration_values(const uint32_t *handles, const dm_vibration *values, int count);
uint32_t dm_a32_hid_show_controller_support(int32_t *host_info, const int8_t *host_players);

void dm_a32_nv_initialize_graphics(void *host_pool, size_t size);
void dm_a32_nv_init_check(void);
void dm_a32_nv_finalize_graphics(void);
int dm_a32_nvdrv_open(const char *path);
void dm_a32_nvdrv_close(int fd);
int dm_a32_nvdrv_error(void);
void dm_a32_vi_initialize(void);

/* The caller keeps these host objects separate from guest display handles. */
uint32_t dm_a32_vi_open_default_display(void **host_out);
uint32_t dm_a32_vi_create_layer(void **host_out, void *host_display);
uint32_t dm_a32_vi_get_native_window(void **host_out, void *host_layer);

#ifdef __cplusplus
}
#endif

#endif
