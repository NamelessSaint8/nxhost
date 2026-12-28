#ifndef NPUSR_NATIVE_INFER_H
#define NPUSR_NATIVE_INFER_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct NpuInfer NpuInfer;
enum { NPU_LAYOUT_NCHW = 0, NPU_LAYOUT_NHWC = 1 };
enum { NPU_TYPE_UINT8 = 1, NPU_TYPE_FLOAT32 = 2 };

// No CPU graph fallback. I/O memory is owned by the returned session and valid
// until npu_destroy. Set shared=1 for QNN FastRPC shared memory or 0 for the CPU
// memory control. The graph still executes on HTP in both modes.
NpuInfer *npu_init(const char *model, const char *library_dir, const char *performance_mode,
                   int shared, char *error, size_t error_capacity);
NpuInfer *npu_init_profile(const char *model, const char *library_dir, const char *performance_mode,
                           int shared, const char *profile_prefix, char *error, size_t error_capacity);
void *npu_input_data(NpuInfer *npu);
void *npu_output_data(NpuInfer *npu);
size_t npu_input_size(NpuInfer *npu);
size_t npu_output_size(NpuInfer *npu);
// Backing allocation byte count; can exceed logical tensor bytes when the
// positive NPU_SHARED_PAD_BYTES environment variable is set before npu_init.
size_t npu_input_allocation_size(NpuInfer *npu);
size_t npu_output_allocation_size(NpuInfer *npu);
int npu_input_width(NpuInfer *npu);
int npu_input_height(NpuInfer *npu);
int npu_output_width(NpuInfer *npu);
int npu_output_height(NpuInfer *npu);
int npu_input_type(NpuInfer *npu);
int npu_output_type(NpuInfer *npu);
int npu_input_layout(NpuInfer *npu);
int npu_output_layout(NpuInfer *npu);
const char *npu_allocator_name(NpuInfer *npu);
// Borrowed FastRPC fd if the allocator makes one discoverable. Do not close it.
int npu_input_fd(NpuInfer *npu);
int npu_output_fd(NpuInfer *npu);
// Synchronous run. Input and output are in the model's actual tensor layout.
// Returns 0 on success or -1 with error text.
int npu_run(NpuInfer *npu, char *error, size_t error_capacity);
void npu_destroy(NpuInfer *npu);
#ifdef __cplusplus
}
#endif
#endif
