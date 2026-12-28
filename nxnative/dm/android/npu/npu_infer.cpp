#include "npu_infer.h"
#include <onnxruntime_cxx_api.h>
#include <dlfcn.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
struct Tensor {
    std::string name;
    std::vector<int64_t> shape;
    ONNXTensorElementDataType onnx_type;
    int type, width, height, layout;
    size_t bytes;
    Tensor(Ort::Session &session, bool input) {
        Ort::AllocatorWithDefaultOptions allocator;
        name = input ? session.GetInputNameAllocated(0, allocator).get() : session.GetOutputNameAllocated(0, allocator).get();
        Ort::TypeInfo type_info = input ? session.GetInputTypeInfo(0) : session.GetOutputTypeInfo(0);
        auto tensor = type_info.GetTensorTypeAndShapeInfo();
        shape = tensor.GetShape();
        onnx_type = tensor.GetElementType();
        if (shape.size() != 4 || shape[0] != 1 || shape[1] < 1 || shape[2] < 1 || shape[3] < 1) {
            throw std::runtime_error("Expected fixed one-batch four-dimensional tensor");
        }
        if (shape[1] == 3 && shape[3] != 3) {
            layout = NPU_LAYOUT_NCHW;
            height = static_cast<int>(shape[2]);
            width = static_cast<int>(shape[3]);
        } else if (shape[3] == 3 && shape[1] != 3) {
            layout = NPU_LAYOUT_NHWC;
            height = static_cast<int>(shape[1]);
            width = static_cast<int>(shape[2]);
        } else throw std::runtime_error("Cannot identify RGB tensor layout");
        size_t elementSize;
        if (onnx_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8) {
            type = NPU_TYPE_UINT8;
            elementSize = 1;
        } else if (onnx_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
            type = NPU_TYPE_FLOAT32;
            elementSize = sizeof(float);
        } else throw std::runtime_error("Expected uint8 or float32 external model tensor");
        const size_t elements = tensor.GetElementCount();
        if (elements > std::numeric_limits<size_t>::max() / elementSize) throw std::runtime_error("Tensor too large");
        bytes = elements * elementSize;
    }
};

Ort::SessionOptions session_options(const std::string &directory, const char *perf, bool shared, const char *profile) {
    std::string search = directory + ";/vendor/lib/rfsa/adsp;/vendor/lib/rfsa/cdsp;/system/lib/rfsa/adsp;/dsp";
    setenv("ADSP_LIBRARY_PATH", search.c_str(), 1);
    Ort::SessionOptions options;
    options.SetIntraOpNumThreads(1).SetInterOpNumThreads(1);
    options.SetLogSeverityLevel(ORT_LOGGING_LEVEL_INFO);
    options.AddConfigEntry("session.disable_cpu_ep_fallback", "1");
    std::unordered_map<std::string, std::string> config = {
        {"backend_path", directory + "/libQnnHtp.so"},
        {"htp_performance_mode", perf},
        {"htp_graph_finalization_optimization_mode", "3"},
        {"offload_graph_io_quantization", "0"},
        {"enable_htp_fp16_precision", "1"},
        {"enable_htp_shared_memory_allocator", shared ? "1" : "0"}
    };
    if (profile && *profile) {
        config["profiling_level"] = "basic";
        config["profiling_file_path"] = std::string(profile) + ".qnn.csv";
        options.EnableProfiling((std::string(profile) + ".ort").c_str());
    }
    options.AppendExecutionProvider("QNN", config);
    return options;
}

Ort::Session open_session(Ort::Env &env, Ort::SessionOptions &options, const char *model) {
    Ort::Session session(env, model, options);
    if (session.GetInputCount() != 1 || session.GetOutputCount() != 1) throw std::runtime_error("Expected one input and output");
    return session;
}

Ort::MemoryInfo memory_info(bool shared) {
    if (shared) return Ort::MemoryInfo("QnnHtpShared", OrtDeviceAllocator, 0, OrtMemTypeDefault);
    return Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
}

// RPCMEM allocates logical tensor bytes by default. A Vulkan storage buffer can
// require extra backing bytes for its stride or alignment even at offset zero.
size_t allocation_bytes(size_t logical_bytes, bool shared) {
    if (!shared) return logical_bytes;
    const char *setting = std::getenv("NPU_SHARED_PAD_BYTES");
    if (!setting || !*setting) return logical_bytes;
    errno = 0;
    char *end = nullptr;
    unsigned long long padding = std::strtoull(setting, &end, 10);
    if (setting[0] < '0' || setting[0] > '9' || *end || errno == ERANGE ||
        padding > std::numeric_limits<size_t>::max() - logical_bytes) {
        throw std::runtime_error("Invalid NPU_SHARED_PAD_BYTES value");
    }
    return logical_bytes + static_cast<size_t>(padding);
}

void format_error(char *error, size_t capacity, const char *message) {
    if (error && capacity) std::snprintf(error, capacity, "%s", message);
}

int rpcmem_fd(void *data) {
    void *rpc = dlopen("libcdsprpc.so", RTLD_NOW | RTLD_LOCAL);
    if (!rpc) return -1;
    using ToFd = int (*)(void *);
    auto to_fd = reinterpret_cast<ToFd>(dlsym(rpc, "rpcmem_to_fd"));
    int fd = to_fd ? to_fd(data) : -1;
    dlclose(rpc);
    return fd;
}
}  // namespace

struct NpuInfer {
    Ort::Env env;
    Ort::SessionOptions options;
    Ort::Session session;
    Tensor input, output;
    Ort::MemoryInfo memory;
    Ort::Allocator allocator;
    std::string allocator_name;
    Ort::MemoryAllocation in_data, out_data;
    Ort::Value in_tensor, out_tensor;
    Ort::IoBinding binding;
    Ort::RunOptions run_options;
    bool shared, profiling;

    NpuInfer(const char *model, const char *library_dir, const char *perf, bool use_shared, const char *profile)
        : env(ORT_LOGGING_LEVEL_INFO, "NpuSRNative"), options(session_options(library_dir, perf, use_shared, profile)),
          session(open_session(env, options, model)), input(session, true), output(session, false), memory(memory_info(use_shared)),
          allocator(session, memory), allocator_name(allocator.GetInfo().GetAllocatorName()), in_data(allocator.GetAllocation(allocation_bytes(input.bytes, use_shared))),
          out_data(allocator.GetAllocation(allocation_bytes(output.bytes, use_shared))), in_tensor(Ort::Value::CreateTensor(memory, in_data.get(), input.bytes, input.shape.data(), input.shape.size(), input.onnx_type)),
          out_tensor(Ort::Value::CreateTensor(memory, out_data.get(), output.bytes, output.shape.data(), output.shape.size(), output.onnx_type)),
          binding(session), shared(use_shared), profiling(profile && *profile) {
        if (shared && allocator_name != "QnnHtpShared") throw std::runtime_error("QNN shared allocator unavailable");
        binding.BindInput(input.name.c_str(), in_tensor);
        binding.BindOutput(output.name.c_str(), out_tensor);
    }
    ~NpuInfer() {
        try {
            binding.ClearBoundInputs();
            binding.ClearBoundOutputs();
            if (profiling) {
                Ort::AllocatorWithDefaultOptions allocator;
                (void)session.EndProfilingAllocated(allocator);
            }
        } catch (...) { }
    }
};

extern "C" {
NpuInfer *npu_init_profile(const char *model, const char *directory, const char *perf, int shared, const char *profile,
                           char *error, size_t capacity) {
    try {
        return new NpuInfer(model, directory, perf, shared != 0, profile);
    } catch (const std::exception &e) {
        format_error(error, capacity, e.what());
        return nullptr;
    }
}
NpuInfer *npu_init(const char *model, const char *directory, const char *perf, int shared, char *error, size_t capacity) {
    return npu_init_profile(model, directory, perf, shared, nullptr, error, capacity);
}
void *npu_input_data(NpuInfer *npu) { return npu->in_data.get(); }
void *npu_output_data(NpuInfer *npu) { return npu->out_data.get(); }
size_t npu_input_size(NpuInfer *npu) { return npu->input.bytes; }
size_t npu_output_size(NpuInfer *npu) { return npu->output.bytes; }
size_t npu_input_allocation_size(NpuInfer *npu) { return npu->in_data.size(); }
size_t npu_output_allocation_size(NpuInfer *npu) { return npu->out_data.size(); }
int npu_input_width(NpuInfer *npu) { return npu->input.width; }
int npu_input_height(NpuInfer *npu) { return npu->input.height; }
int npu_output_width(NpuInfer *npu) { return npu->output.width; }
int npu_output_height(NpuInfer *npu) { return npu->output.height; }
int npu_input_type(NpuInfer *npu) { return npu->input.type; }
int npu_output_type(NpuInfer *npu) { return npu->output.type; }
int npu_input_layout(NpuInfer *npu) { return npu->input.layout; }
int npu_output_layout(NpuInfer *npu) { return npu->output.layout; }
const char *npu_allocator_name(NpuInfer *npu) { return npu->allocator_name.c_str(); }
int npu_input_fd(NpuInfer *npu) { return npu->shared ? rpcmem_fd(npu->in_data.get()) : -1; }
int npu_output_fd(NpuInfer *npu) { return npu->shared ? rpcmem_fd(npu->out_data.get()) : -1; }
int npu_run(NpuInfer *npu, char *error, size_t capacity) {
    try {
        npu->session.Run(npu->run_options, npu->binding);
        return 0;
    } catch (const std::exception &e) {
        format_error(error, capacity, e.what());
        return -1;
    }
}
void npu_destroy(NpuInfer *npu) { delete npu; }
}
