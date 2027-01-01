#include "aarch32_nvn.h"

#include "aarch32_cpu.h"
#include "aarch32_nvn_shader.h"
#include "nvn_obj.h"
#include "nvn_protos.h"

#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

__attribute__((weak)) void dm_a32_presented(void) {}   // aarch32_boot.c: the pause menu holds the game here

enum nvn_entry {
    GET_PROC_ADDRESS, DEVICE_GET_INTEGER, DEVICE_BUILDER_DEFAULTS, DEVICE_BUILDER_FLAGS,
    DEVICE_INITIALIZE, DEVICE_SET_DEBUG_LABEL, DEVICE_SET_WINDOW_ORIGIN, DEVICE_SET_DEPTH_MODE,
    DEVICE_FAST_CLEAR_COLOR, DEVICE_FAST_CLEAR_DEPTH, DEVICE_GET_TIMESTAMP,
    QUEUE_BUILDER_DEVICE, QUEUE_BUILDER_DEFAULTS,
    QUEUE_BUILDER_FLAGS, QUEUE_BUILDER_COMMAND_SIZE, QUEUE_BUILDER_COMPUTE_SIZE,
    QUEUE_BUILDER_CONTROL_SIZE, QUEUE_BUILDER_MEMORY_SIZE, QUEUE_BUILDER_MEMORY, QUEUE_INITIALIZE,
    SYNC_INITIALIZE, QUEUE_FENCE_SYNC, QUEUE_FLUSH, COMMAND_BUFFER_INITIALIZE,
    MEMORY_POOL_BUILDER_DEFAULTS, MEMORY_POOL_BUILDER_DEVICE, MEMORY_POOL_BUILDER_FLAGS,
    MEMORY_POOL_BUILDER_STORAGE, MEMORY_POOL_INITIALIZE, MEMORY_POOL_DEBUG_LABEL,
    MEMORY_POOL_GET_BUFFER_ADDRESS, MEMORY_POOL_FINALIZE,
    TEXTURE_POOL_INITIALIZE, TEXTURE_POOL_FINALIZE, TEXTURE_POOL_REGISTER,
    SAMPLER_POOL_INITIALIZE, SAMPLER_POOL_FINALIZE,
    TEXTURE_BUILDER_DEVICE, TEXTURE_BUILDER_DEFAULTS, TEXTURE_BUILDER_TARGET,
    TEXTURE_BUILDER_WIDTH, TEXTURE_BUILDER_HEIGHT, TEXTURE_BUILDER_DEPTH, TEXTURE_BUILDER_SIZE_1D,
    TEXTURE_BUILDER_SIZE_2D, TEXTURE_BUILDER_SIZE_3D,
    TEXTURE_BUILDER_LEVELS, TEXTURE_BUILDER_FORMAT, TEXTURE_BUILDER_SAMPLES, TEXTURE_BUILDER_FLAGS,
    TEXTURE_BUILDER_STORAGE_ALIGNMENT, TEXTURE_BUILDER_STORAGE_SIZE, TEXTURE_BUILDER_STORAGE,
    TEXTURE_BUILDER_SWIZZLE, TEXTURE_BUILDER_DEPTH_STENCIL,
    TEXTURE_BUILDER_STRIDE, TEXTURE_BUILDER_PACKAGED_DATA, TEXTURE_BUILDER_PACKAGED_LAYOUT,
    TEXTURE_BUILDER_GL_TEXTURE_NAME,
    TEXTURE_INITIALIZE, TEXTURE_DEBUG_LABEL, TEXTURE_FINALIZE,
    TEXTURE_GET_LEVELS, TEXTURE_GET_FORMAT, TEXTURE_GET_WIDTH, TEXTURE_GET_HEIGHT, TEXTURE_GET_DEPTH,
    TEXTURE_VIEW_DEFAULTS, TEXTURE_VIEW_LEVELS, TEXTURE_VIEW_FORMAT, TEXTURE_VIEW_TARGET,
    TEXTURE_VIEW_DEPTH_STENCIL,
    WINDOW_BUILDER_DEVICE, WINDOW_BUILDER_DEFAULTS, WINDOW_BUILDER_NATIVE_WINDOW, WINDOW_BUILDER_TEXTURES,
    WINDOW_BUILDER_PRESENT_INTERVAL, WINDOW_INITIALIZE, WINDOW_FINALIZE, WINDOW_CROP,
    WINDOW_PRESENT_INTERVAL, MEMORY_POOL_MAP,
    POLYGON_DEFAULTS, POLYGON_FRONT_FACE, POLYGON_CULL_FACE, POLYGON_MODE, POLYGON_OFFSET,
    COLOR_DEFAULTS, COLOR_ALPHA_TEST, COLOR_BLEND_ENABLE, COLOR_LOGIC_OP, CHANNEL_MASK_DEFAULTS, CHANNEL_MASK_SET,
    DEPTH_STENCIL_DEFAULTS, DEPTH_FUNC, DEPTH_WRITE_ENABLE, DEPTH_TEST_ENABLE,
    STENCIL_OP, STENCIL_FUNC, STENCIL_TEST_ENABLE,
    BLEND_DEFAULTS, BLEND_TARGET, BLEND_FUNC, BLEND_EQUATION,
    BLEND_ADVANCED_MODE, BLEND_ADVANCED_OVERLAP, BLEND_ADVANCED_PREMULTIPLIED,
    BLEND_ADVANCED_NORMALIZED,
    SAMPLER_BUILDER_DEVICE, SAMPLER_BUILDER_DEFAULTS, SAMPLER_BUILDER_WRAP, SAMPLER_BUILDER_ANISOTROPY,
    SAMPLER_BUILDER_LOD_BIAS, SAMPLER_BUILDER_LOD_CLAMP, SAMPLER_BUILDER_FILTER, SAMPLER_BUILDER_COMPARE,
    SAMPLER_BUILDER_BORDER_COLOR, SAMPLER_BUILDER_BORDER_COLOR_I, SAMPLER_BUILDER_BORDER_COLOR_UI,
    SAMPLER_BUILDER_REDUCTION,
    SAMPLER_INITIALIZE, SAMPLER_FINALIZE, SAMPLER_POOL_REGISTER,
    VERTEX_STREAM_DEFAULTS, VERTEX_STREAM_STRIDE, VERTEX_STREAM_DIVISOR,
    VERTEX_STREAM_GET_STRIDE, VERTEX_STREAM_GET_DIVISOR,
    VERTEX_ATTRIB_DEFAULTS, VERTEX_ATTRIB_FORMAT, VERTEX_ATTRIB_STREAM,
    MEMORY_POOL_FLUSH,     PROGRAM_INITIALIZE, PROGRAM_SET_SHADERS, PROGRAM_SET_SHADERS_EXT, PROGRAM_FINALIZE, PROGRAM_DEBUG_LABEL,
    BUFFER_BUILDER_DEFAULTS, BUFFER_BUILDER_DEVICE, BUFFER_BUILDER_STORAGE, BUFFER_INITIALIZE,
    BUFFER_MAP, BUFFER_GET_ADDRESS, BUFFER_GET_MEMORY_OFFSET, BUFFER_GET_SIZE, BUFFER_FINALIZE,
    COMMAND_ADD_MEMORY, COMMAND_ADD_CONTROL, COMMAND_BEGIN, COMMAND_END,
    COMMAND_FINALIZE, COMMAND_HANDLE_FINALIZE, COMMAND_MEMORY_CALLBACK, COMMAND_MEMORY_CALLBACK_DATA,
    COMMAND_MEMORY_CALLBACK_ENABLED, QUEUE_SUBMIT, QUEUE_FINISH,
    WINDOW_ACQUIRE, QUEUE_ACQUIRE, QUEUE_PRESENT, SYNC_WAIT,
    COMMAND_SET_SAMPLER_POOL, COMMAND_SET_TEXTURE_POOL, COMMAND_BARRIER,
    COMMAND_COPY_ROW_STRIDE, COMMAND_COPY_IMAGE_STRIDE, COMMAND_COPY_BUFFER_TO_TEXTURE,
    COMMAND_COPY_TEXTURE_TO_TEXTURE,
    QUEUE_WAIT_SYNC, COMMAND_WAIT_SYNC,
    COMMAND_PUSH_DEBUG_GROUP, COMMAND_POP_DEBUG_GROUP,
    COMMAND_SET_SCISSOR, COMMAND_SET_VIEWPORT, COMMAND_SET_DEPTH_RANGE,
    COMMAND_PRIMITIVE_RESTART, COMMAND_SET_DEPTH_BOUNDS,
    COMMAND_SET_RENDER_TARGETS,
    COMMAND_CLEAR_COLOR, COMMAND_CLEAR_DEPTH_STENCIL,
    DEVICE_GET_TEXTURE_HANDLE, COMMAND_BIND_TEXTURE, COMMAND_BIND_TEXTURES,
    COMMAND_DRAW_ARRAYS, COMMAND_DRAW_ELEMENTS,
    COMMAND_BIND_UNIFORM_BUFFER,
    COMMAND_BIND_VERTEX_STREAM, COMMAND_BIND_VERTEX_ATTRIB, COMMAND_BIND_VERTEX_BUFFER,
    COMMAND_BIND_PROGRAM, COMMAND_BIND_POLYGON, COMMAND_BIND_COLOR, COMMAND_BIND_CHANNEL_MASK,
    COMMAND_BIND_DEPTH_STENCIL, COMMAND_BIND_BLEND,
    COMMAND_ALPHA_REF, COMMAND_POLYGON_OFFSET_CLAMP, COMMAND_DEPTH_CLAMP,
    COMMAND_BLEND_COLOR, COMMAND_LINE_WIDTH,
    COMMAND_STENCIL_MASK, COMMAND_STENCIL_REF, COMMAND_STENCIL_VALUE_MASK,
    TEXTURE_GET_TARGET, TEXTURE_VIEW_LAYERS, TEXTURE_VIEW_SWIZZLE,
    TEXTURE_VIEW_GET_LAYERS, TEXTURE_VIEW_GET_LEVELS, TEXTURE_VIEW_GET_TARGET,
    WINDOW_GET_PRESENT_INTERVAL, MEMORY_POOL_GET_FLAGS, BUFFER_FLUSH,
    MULTISAMPLE_DEFAULTS, MULTISAMPLE_ENABLE, MULTISAMPLE_SAMPLES, MULTISAMPLE_ALPHA_TO_COVERAGE,
    COMMAND_BIND_MULTISAMPLE, COMMAND_CLEAR_TEXTURE, COMMAND_DRAW_ELEMENTS_BASE_VERTEX,
    COMMAND_CONSERVATIVE_RASTER, COMMAND_RASTERIZER_DISCARD, COMMAND_SAMPLE_MASK,
    COMMAND_SET_SCISSORS, COMMAND_SET_VIEWPORTS, COMMAND_SET_DEPTH_RANGES,
    ENTRY_COUNT,
};

static const char *const entry_names[ENTRY_COUNT] = {
    [GET_PROC_ADDRESS] = "nvnDeviceGetProcAddress",
    [DEVICE_GET_INTEGER] = "nvnDeviceGetInteger",
    [DEVICE_BUILDER_DEFAULTS] = "nvnDeviceBuilderSetDefaults",
    [DEVICE_BUILDER_FLAGS] = "nvnDeviceBuilderSetFlags",
    [DEVICE_INITIALIZE] = "nvnDeviceInitialize",
    [DEVICE_SET_DEBUG_LABEL] = "nvnDeviceSetDebugLabel",
    [DEVICE_SET_WINDOW_ORIGIN] = "nvnDeviceSetWindowOriginMode",
    [DEVICE_SET_DEPTH_MODE] = "nvnDeviceSetDepthMode",
    [DEVICE_FAST_CLEAR_COLOR] = "nvnDeviceRegisterFastClearColor",
    [DEVICE_FAST_CLEAR_DEPTH] = "nvnDeviceRegisterFastClearDepth",
    [DEVICE_GET_TIMESTAMP] = "nvnDeviceGetTimestampInNanoseconds",
    [QUEUE_BUILDER_DEVICE] = "nvnQueueBuilderSetDevice",
    [QUEUE_BUILDER_DEFAULTS] = "nvnQueueBuilderSetDefaults",
    [QUEUE_BUILDER_FLAGS] = "nvnQueueBuilderSetFlags",
    [QUEUE_BUILDER_COMMAND_SIZE] = "nvnQueueBuilderSetCommandMemorySize",
    [QUEUE_BUILDER_COMPUTE_SIZE] = "nvnQueueBuilderSetComputeMemorySize",
    [QUEUE_BUILDER_CONTROL_SIZE] = "nvnQueueBuilderSetControlMemorySize",
    [QUEUE_BUILDER_MEMORY_SIZE] = "nvnQueueBuilderGetQueueMemorySize",
    [QUEUE_BUILDER_MEMORY] = "nvnQueueBuilderSetQueueMemory",
    [QUEUE_INITIALIZE] = "nvnQueueInitialize",
    [SYNC_INITIALIZE] = "nvnSyncInitialize",
    [QUEUE_FENCE_SYNC] = "nvnQueueFenceSync",
    [QUEUE_FLUSH] = "nvnQueueFlush",
    [COMMAND_BUFFER_INITIALIZE] = "nvnCommandBufferInitialize",
    [MEMORY_POOL_BUILDER_DEFAULTS] = "nvnMemoryPoolBuilderSetDefaults",
    [MEMORY_POOL_BUILDER_DEVICE] = "nvnMemoryPoolBuilderSetDevice",
    [MEMORY_POOL_BUILDER_FLAGS] = "nvnMemoryPoolBuilderSetFlags",
    [MEMORY_POOL_BUILDER_STORAGE] = "nvnMemoryPoolBuilderSetStorage",
    [MEMORY_POOL_INITIALIZE] = "nvnMemoryPoolInitialize",
    [MEMORY_POOL_DEBUG_LABEL] = "nvnMemoryPoolSetDebugLabel",
    [MEMORY_POOL_GET_BUFFER_ADDRESS] = "nvnMemoryPoolGetBufferAddress",
    [MEMORY_POOL_FINALIZE] = "nvnMemoryPoolFinalize",
    [TEXTURE_POOL_INITIALIZE] = "nvnTexturePoolInitialize",
    [TEXTURE_POOL_FINALIZE] = "nvnTexturePoolFinalize",
    [TEXTURE_POOL_REGISTER] = "nvnTexturePoolRegisterTexture",
    [SAMPLER_POOL_INITIALIZE] = "nvnSamplerPoolInitialize",
    [SAMPLER_POOL_FINALIZE] = "nvnSamplerPoolFinalize",
    [TEXTURE_BUILDER_DEVICE] = "nvnTextureBuilderSetDevice",
    [TEXTURE_BUILDER_DEFAULTS] = "nvnTextureBuilderSetDefaults",
    [TEXTURE_BUILDER_TARGET] = "nvnTextureBuilderSetTarget",
    [TEXTURE_BUILDER_WIDTH] = "nvnTextureBuilderSetWidth",
    [TEXTURE_BUILDER_HEIGHT] = "nvnTextureBuilderSetHeight",
    [TEXTURE_BUILDER_DEPTH] = "nvnTextureBuilderSetDepth",
    [TEXTURE_BUILDER_SIZE_1D] = "nvnTextureBuilderSetSize1D",
    [TEXTURE_BUILDER_SIZE_2D] = "nvnTextureBuilderSetSize2D",
    [TEXTURE_BUILDER_SIZE_3D] = "nvnTextureBuilderSetSize3D",
    [TEXTURE_BUILDER_LEVELS] = "nvnTextureBuilderSetLevels",
    [TEXTURE_BUILDER_FORMAT] = "nvnTextureBuilderSetFormat",
    [TEXTURE_BUILDER_SAMPLES] = "nvnTextureBuilderSetSamples",
    [TEXTURE_BUILDER_FLAGS] = "nvnTextureBuilderSetFlags",
    [TEXTURE_BUILDER_STORAGE_ALIGNMENT] = "nvnTextureBuilderGetStorageAlignment",
    [TEXTURE_BUILDER_STORAGE_SIZE] = "nvnTextureBuilderGetStorageSize",
    [TEXTURE_BUILDER_STORAGE] = "nvnTextureBuilderSetStorage",
    [TEXTURE_BUILDER_SWIZZLE] = "nvnTextureBuilderSetSwizzle",
    [TEXTURE_BUILDER_DEPTH_STENCIL] = "nvnTextureBuilderSetDepthStencilMode",
    [TEXTURE_BUILDER_STRIDE] = "nvnTextureBuilderSetStride",
    [TEXTURE_BUILDER_PACKAGED_DATA] = "nvnTextureBuilderSetPackagedTextureData",
    [TEXTURE_BUILDER_PACKAGED_LAYOUT] = "nvnTextureBuilderSetPackagedTextureLayout",
    [TEXTURE_BUILDER_GL_TEXTURE_NAME] = "nvnTextureBuilderSetGLTextureName",
    [TEXTURE_INITIALIZE] = "nvnTextureInitialize",
    [TEXTURE_DEBUG_LABEL] = "nvnTextureSetDebugLabel",
    [TEXTURE_FINALIZE] = "nvnTextureFinalize",
    [TEXTURE_GET_LEVELS] = "nvnTextureGetLevels",
    [TEXTURE_GET_FORMAT] = "nvnTextureGetFormat",
    [TEXTURE_GET_WIDTH] = "nvnTextureGetWidth",
    [TEXTURE_GET_HEIGHT] = "nvnTextureGetHeight",
    [TEXTURE_GET_DEPTH] = "nvnTextureGetDepth",
    [TEXTURE_VIEW_DEFAULTS] = "nvnTextureViewSetDefaults",
    [TEXTURE_VIEW_LEVELS] = "nvnTextureViewSetLevels",
    [TEXTURE_VIEW_FORMAT] = "nvnTextureViewSetFormat",
    [TEXTURE_VIEW_TARGET] = "nvnTextureViewSetTarget",
    [TEXTURE_VIEW_DEPTH_STENCIL] = "nvnTextureViewSetDepthStencilMode",
    [WINDOW_BUILDER_DEVICE] = "nvnWindowBuilderSetDevice",
    [WINDOW_BUILDER_DEFAULTS] = "nvnWindowBuilderSetDefaults",
    [WINDOW_BUILDER_NATIVE_WINDOW] = "nvnWindowBuilderSetNativeWindow",
    [WINDOW_BUILDER_TEXTURES] = "nvnWindowBuilderSetTextures",
    [WINDOW_BUILDER_PRESENT_INTERVAL] = "nvnWindowBuilderSetPresentInterval",
    [WINDOW_INITIALIZE] = "nvnWindowInitialize",
    [WINDOW_FINALIZE] = "nvnWindowFinalize",
    [WINDOW_CROP] = "nvnWindowSetCrop",
    [WINDOW_PRESENT_INTERVAL] = "nvnWindowSetPresentInterval",
    [MEMORY_POOL_MAP] = "nvnMemoryPoolMap",
    [POLYGON_DEFAULTS] = "nvnPolygonStateSetDefaults",
    [POLYGON_FRONT_FACE] = "nvnPolygonStateSetFrontFace",
    [POLYGON_CULL_FACE] = "nvnPolygonStateSetCullFace",
    [POLYGON_MODE] = "nvnPolygonStateSetPolygonMode",
    [POLYGON_OFFSET] = "nvnPolygonStateSetPolygonOffsetEnables",
    [COLOR_DEFAULTS] = "nvnColorStateSetDefaults",
    [COLOR_ALPHA_TEST] = "nvnColorStateSetAlphaTest",
    [COLOR_BLEND_ENABLE] = "nvnColorStateSetBlendEnable",
    [COLOR_LOGIC_OP] = "nvnColorStateSetLogicOp",
    [CHANNEL_MASK_DEFAULTS] = "nvnChannelMaskStateSetDefaults",
    [CHANNEL_MASK_SET] = "nvnChannelMaskStateSetChannelMask",
    [DEPTH_STENCIL_DEFAULTS] = "nvnDepthStencilStateSetDefaults",
    [DEPTH_FUNC] = "nvnDepthStencilStateSetDepthFunc",
    [DEPTH_WRITE_ENABLE] = "nvnDepthStencilStateSetDepthWriteEnable",
    [DEPTH_TEST_ENABLE] = "nvnDepthStencilStateSetDepthTestEnable",
    [STENCIL_OP] = "nvnDepthStencilStateSetStencilOp",
    [STENCIL_FUNC] = "nvnDepthStencilStateSetStencilFunc",
    [STENCIL_TEST_ENABLE] = "nvnDepthStencilStateSetStencilTestEnable",
    [BLEND_DEFAULTS] = "nvnBlendStateSetDefaults",
    [BLEND_TARGET] = "nvnBlendStateSetBlendTarget",
    [BLEND_FUNC] = "nvnBlendStateSetBlendFunc",
    [BLEND_EQUATION] = "nvnBlendStateSetBlendEquation",
    [BLEND_ADVANCED_MODE] = "nvnBlendStateSetAdvancedMode",
    [BLEND_ADVANCED_OVERLAP] = "nvnBlendStateSetAdvancedOverlap",
    [BLEND_ADVANCED_PREMULTIPLIED] = "nvnBlendStateSetAdvancedPremultipliedSrc",
    [BLEND_ADVANCED_NORMALIZED] = "nvnBlendStateSetAdvancedNormalizedDst",
    [SAMPLER_BUILDER_DEVICE] = "nvnSamplerBuilderSetDevice",
    [SAMPLER_BUILDER_DEFAULTS] = "nvnSamplerBuilderSetDefaults",
    [SAMPLER_BUILDER_WRAP] = "nvnSamplerBuilderSetWrapMode",
    [SAMPLER_BUILDER_ANISOTROPY] = "nvnSamplerBuilderSetMaxAnisotropy",
    [SAMPLER_BUILDER_LOD_BIAS] = "nvnSamplerBuilderSetLodBias",
    [SAMPLER_BUILDER_LOD_CLAMP] = "nvnSamplerBuilderSetLodClamp",
    [SAMPLER_BUILDER_FILTER] = "nvnSamplerBuilderSetMinMagFilter",
    [SAMPLER_BUILDER_COMPARE] = "nvnSamplerBuilderSetCompare",
    [SAMPLER_BUILDER_BORDER_COLOR] = "nvnSamplerBuilderSetBorderColor",
    [SAMPLER_BUILDER_BORDER_COLOR_I] = "nvnSamplerBuilderSetBorderColori",
    [SAMPLER_BUILDER_BORDER_COLOR_UI] = "nvnSamplerBuilderSetBorderColorui",
    [SAMPLER_BUILDER_REDUCTION] = "nvnSamplerBuilderSetReductionFilter",
    [SAMPLER_INITIALIZE] = "nvnSamplerInitialize",
    [SAMPLER_FINALIZE] = "nvnSamplerFinalize",
    [SAMPLER_POOL_REGISTER] = "nvnSamplerPoolRegisterSampler",
    [VERTEX_STREAM_DEFAULTS] = "nvnVertexStreamStateSetDefaults",
    [VERTEX_STREAM_STRIDE] = "nvnVertexStreamStateSetStride",
    [VERTEX_STREAM_DIVISOR] = "nvnVertexStreamStateSetDivisor",
    [VERTEX_STREAM_GET_STRIDE] = "nvnVertexStreamStateGetStride",
    [VERTEX_STREAM_GET_DIVISOR] = "nvnVertexStreamStateGetDivisor",
    [VERTEX_ATTRIB_DEFAULTS] = "nvnVertexAttribStateSetDefaults",
    [VERTEX_ATTRIB_FORMAT] = "nvnVertexAttribStateSetFormat",
    [VERTEX_ATTRIB_STREAM] = "nvnVertexAttribStateSetStreamIndex",
    [MEMORY_POOL_FLUSH] = "nvnMemoryPoolFlushMappedRange",
    [PROGRAM_INITIALIZE] = "nvnProgramInitialize",
    [PROGRAM_SET_SHADERS] = "nvnProgramSetShaders",
    [PROGRAM_SET_SHADERS_EXT] = "nvnProgramSetShadersExt",
    [PROGRAM_FINALIZE] = "nvnProgramFinalize",
    [PROGRAM_DEBUG_LABEL] = "nvnProgramSetDebugLabel",
    [BUFFER_BUILDER_DEFAULTS] = "nvnBufferBuilderSetDefaults",
    [BUFFER_BUILDER_DEVICE] = "nvnBufferBuilderSetDevice",
    [BUFFER_BUILDER_STORAGE] = "nvnBufferBuilderSetStorage",
    [BUFFER_INITIALIZE] = "nvnBufferInitialize",
    [BUFFER_MAP] = "nvnBufferMap",
    [BUFFER_GET_ADDRESS] = "nvnBufferGetAddress",
    [BUFFER_GET_MEMORY_OFFSET] = "nvnBufferGetMemoryOffset",
    [BUFFER_GET_SIZE] = "nvnBufferGetSize",
    [BUFFER_FINALIZE] = "nvnBufferFinalize",
    [COMMAND_ADD_MEMORY] = "nvnCommandBufferAddCommandMemory",
    [COMMAND_ADD_CONTROL] = "nvnCommandBufferAddControlMemory",
    [COMMAND_BEGIN] = "nvnCommandBufferBeginRecording",
    [COMMAND_END] = "nvnCommandBufferEndRecording",
    [COMMAND_FINALIZE] = "nvnCommandBufferFinalize",
    [COMMAND_HANDLE_FINALIZE] = "nvnDeviceFinalizeCommandHandle",
    [COMMAND_MEMORY_CALLBACK] = "nvnCommandBufferSetMemoryCallback",
    [COMMAND_MEMORY_CALLBACK_DATA] = "nvnCommandBufferSetMemoryCallbackData",
    [COMMAND_MEMORY_CALLBACK_ENABLED] = "nvnCommandBufferSetCommandMemoryCallbackEnabled",
    [QUEUE_SUBMIT] = "nvnQueueSubmitCommands",
    [QUEUE_FINISH] = "nvnQueueFinish",
    [WINDOW_ACQUIRE] = "nvnWindowAcquireTexture",
    [QUEUE_ACQUIRE] = "nvnQueueAcquireTexture",
    [QUEUE_PRESENT] = "nvnQueuePresentTexture",
    [SYNC_WAIT] = "nvnSyncWait",
    [COMMAND_SET_SAMPLER_POOL] = "nvnCommandBufferSetSamplerPool",
    [COMMAND_SET_TEXTURE_POOL] = "nvnCommandBufferSetTexturePool",
    [COMMAND_BARRIER] = "nvnCommandBufferBarrier",
    [COMMAND_COPY_ROW_STRIDE] = "nvnCommandBufferSetCopyRowStride",
    [COMMAND_COPY_IMAGE_STRIDE] = "nvnCommandBufferSetCopyImageStride",
    [COMMAND_COPY_BUFFER_TO_TEXTURE] = "nvnCommandBufferCopyBufferToTexture",
    [COMMAND_COPY_TEXTURE_TO_TEXTURE] = "nvnCommandBufferCopyTextureToTexture",
    [QUEUE_WAIT_SYNC] = "nvnQueueWaitSync",
    [COMMAND_WAIT_SYNC] = "nvnCommandBufferWaitSync",
    [COMMAND_PUSH_DEBUG_GROUP] = "nvnCommandBufferPushDebugGroupDynamic",
    [COMMAND_POP_DEBUG_GROUP] = "nvnCommandBufferPopDebugGroup",
    [COMMAND_SET_SCISSOR] = "nvnCommandBufferSetScissor",
    [COMMAND_SET_VIEWPORT] = "nvnCommandBufferSetViewport",
    [COMMAND_SET_DEPTH_RANGE] = "nvnCommandBufferSetDepthRange",
    [COMMAND_PRIMITIVE_RESTART] = "nvnCommandBufferSetPrimitiveRestart",
    [COMMAND_SET_DEPTH_BOUNDS] = "nvnCommandBufferSetDepthBounds",
    [COMMAND_SET_RENDER_TARGETS] = "nvnCommandBufferSetRenderTargets",
    [COMMAND_CLEAR_COLOR] = "nvnCommandBufferClearColor",
    [COMMAND_CLEAR_DEPTH_STENCIL] = "nvnCommandBufferClearDepthStencil",
    [DEVICE_GET_TEXTURE_HANDLE] = "nvnDeviceGetTextureHandle",
    [COMMAND_BIND_TEXTURE] = "nvnCommandBufferBindTexture",
    [COMMAND_BIND_TEXTURES] = "nvnCommandBufferBindTextures",
    [COMMAND_DRAW_ARRAYS] = "nvnCommandBufferDrawArrays",
    [COMMAND_DRAW_ELEMENTS] = "nvnCommandBufferDrawElements",
    [COMMAND_BIND_UNIFORM_BUFFER] = "nvnCommandBufferBindUniformBuffer",
    [COMMAND_BIND_VERTEX_STREAM] = "nvnCommandBufferBindVertexStreamState",
    [COMMAND_BIND_VERTEX_ATTRIB] = "nvnCommandBufferBindVertexAttribState",
    [COMMAND_BIND_VERTEX_BUFFER] = "nvnCommandBufferBindVertexBuffer",
    [COMMAND_BIND_PROGRAM] = "nvnCommandBufferBindProgram",
    [COMMAND_BIND_POLYGON] = "nvnCommandBufferBindPolygonState",
    [COMMAND_BIND_COLOR] = "nvnCommandBufferBindColorState",
    [COMMAND_BIND_CHANNEL_MASK] = "nvnCommandBufferBindChannelMaskState",
    [COMMAND_BIND_DEPTH_STENCIL] = "nvnCommandBufferBindDepthStencilState",
    [COMMAND_BIND_BLEND] = "nvnCommandBufferBindBlendState",
    [COMMAND_ALPHA_REF] = "nvnCommandBufferSetAlphaRef",
    [COMMAND_POLYGON_OFFSET_CLAMP] = "nvnCommandBufferSetPolygonOffsetClamp",
    [COMMAND_DEPTH_CLAMP] = "nvnCommandBufferSetDepthClamp",
    [COMMAND_BLEND_COLOR] = "nvnCommandBufferSetBlendColor",
    [COMMAND_LINE_WIDTH] = "nvnCommandBufferSetLineWidth",
    [COMMAND_STENCIL_MASK] = "nvnCommandBufferSetStencilMask",
    [COMMAND_STENCIL_REF] = "nvnCommandBufferSetStencilRef",
    [COMMAND_STENCIL_VALUE_MASK] = "nvnCommandBufferSetStencilValueMask",
    [TEXTURE_GET_TARGET] = "nvnTextureGetTarget",
    [TEXTURE_VIEW_LAYERS] = "nvnTextureViewSetLayers",
    [TEXTURE_VIEW_SWIZZLE] = "nvnTextureViewSetSwizzle",
    [TEXTURE_VIEW_GET_LAYERS] = "nvnTextureViewGetLayers",
    [TEXTURE_VIEW_GET_LEVELS] = "nvnTextureViewGetLevels",
    [TEXTURE_VIEW_GET_TARGET] = "nvnTextureViewGetTarget",
    [WINDOW_GET_PRESENT_INTERVAL] = "nvnWindowGetPresentInterval",
    [MEMORY_POOL_GET_FLAGS] = "nvnMemoryPoolGetFlags",
    [BUFFER_FLUSH] = "nvnBufferFlushMappedRange",
    [MULTISAMPLE_DEFAULTS] = "nvnMultisampleStateSetDefaults",
    [MULTISAMPLE_ENABLE] = "nvnMultisampleStateSetMultisampleEnable",
    [MULTISAMPLE_SAMPLES] = "nvnMultisampleStateSetSamples",
    [MULTISAMPLE_ALPHA_TO_COVERAGE] = "nvnMultisampleStateSetAlphaToCoverageEnable",
    [COMMAND_BIND_MULTISAMPLE] = "nvnCommandBufferBindMultisampleState",
    [COMMAND_CLEAR_TEXTURE] = "nvnCommandBufferClearTexture",
    [COMMAND_DRAW_ELEMENTS_BASE_VERTEX] = "nvnCommandBufferDrawElementsBaseVertex",
    [COMMAND_CONSERVATIVE_RASTER] = "nvnCommandBufferSetConservativeRasterEnable",
    [COMMAND_RASTERIZER_DISCARD] = "nvnCommandBufferSetRasterizerDiscard",
    [COMMAND_SAMPLE_MASK] = "nvnCommandBufferSetSampleMask",
    [COMMAND_SET_SCISSORS] = "nvnCommandBufferSetScissors",
    [COMMAND_SET_VIEWPORTS] = "nvnCommandBufferSetViewports",
    [COMMAND_SET_DEPTH_RANGES] = "nvnCommandBufferSetDepthRanges",
};

// Teardown walks this list in reverse dependency order.
enum object_kind {
    DEVICE_BUILDER, DEVICE, QUEUE_BUILDER, QUEUE, SYNC,
    MEMORY_POOL_BUILDER, MEMORY_POOL, TEXTURE_POOL, SAMPLER_POOL,
    TEXTURE_BUILDER, TEXTURE, SAMPLER_BUILDER, SAMPLER, WINDOW_BUILDER, WINDOW,
    BUFFER_BUILDER, BUFFER, PROGRAM, COMMAND_BUFFER, OBJECT_KIND_COUNT,
};

static const size_t object_sizes[OBJECT_KIND_COUNT] = {
    [DEVICE_BUILDER] = sizeof(NVNdeviceBuilder),
    [DEVICE] = sizeof(NVNdevice),
    [QUEUE_BUILDER] = sizeof(NVNqueueBuilder),
    [QUEUE] = sizeof(NVNqueue),
    [SYNC] = sizeof(NVNsync),
    [MEMORY_POOL_BUILDER] = sizeof(NVNmemoryPoolBuilder),
    [MEMORY_POOL] = sizeof(NVNmemoryPool),
    [TEXTURE_POOL] = sizeof(NVNtexturePool),
    [SAMPLER_POOL] = sizeof(NVNsamplerPool),
    [TEXTURE_BUILDER] = sizeof(NVNtextureBuilder),
    [TEXTURE] = sizeof(NVNtexture),
    [SAMPLER_BUILDER] = sizeof(NVNsamplerBuilder),
    [SAMPLER] = sizeof(NVNsampler),
    [WINDOW_BUILDER] = sizeof(NVNwindowBuilder),
    [WINDOW] = sizeof(NVNwindow),
    [BUFFER_BUILDER] = sizeof(NVNbufferBuilder),
    [BUFFER] = sizeof(NVNbuffer),
    [PROGRAM] = sizeof(NVNprogram),
    [COMMAND_BUFFER] = sizeof(NVNcommandBuffer),
};

struct pool_storage {
    uint32_t address, size, flags;
    // The pinned mapping belongs to the initialized pool, never the builder.
    struct dm_a32_cpu *cpu;
    void *backing;
};

enum {
    MAX_WINDOW_TEXTURES = 4,
    MAX_MISSING_ENTRIES = 512,
    TEXTURE_VIEW_SIZE = 16,
    OBJECT_HASH_BITS = 11,
    OBJECT_BUCKETS = 1 << OBJECT_HASH_BITS,
    BUFFER_POOL_CACHE_SIZE = 128,
};

struct swapchain_references {
    struct nvn_object *texture[MAX_WINDOW_TEXTURES];
    uint64_t generation[MAX_WINDOW_TEXTURES];
    unsigned count;
};

struct command_grant {
    struct nvn_object *command;
    struct nvn_object *pool;
    uint8_t *backing;
    size_t size;
    uint64_t command_generation, pool_generation;
    uint32_t offset;
    unsigned users;
};

struct command_resource {
    struct command_resource *next;
    struct nvn_object *object;
};

struct command_record {
    struct command_record *next;
    struct command_grant *grant;
    struct command_resource *resources;
    uint64_t token;
    NVNcommandHandle native;
    uint64_t last_submit;
};

// Implemented beside the native record allocator. The translated grant
// keeps its command bytes and embedded native pointers off the guest heap.
void dm_a32_nvn_grant_command_memory(NVNcommandBuffer *command, void *memory, size_t size);
void dm_a32_nvn_release_command_memory(void *memory, size_t size);

struct nvn_object {
    struct nvn_object *next;
    struct nvn_object *hash_next;
    void *host;
    uint32_t guest_address;
    enum object_kind kind;
    int live;
    struct pool_storage storage;
    struct nvn_object *memory_pool;
    uint64_t storage_generation;
    uint32_t storage_offset;
    uint32_t storage_length;
    uint64_t texture_generation;
    unsigned users;
    uint32_t descriptor_count;
    struct nvn_object **texture_storage;
    struct swapchain_references swapchain;
    uint32_t native_window_handle;
    struct dm_a32_nvn_shader_data *shaders;
    struct command_grant *grant;
    struct command_resource *resources;
    uint64_t command_generation;
    uint64_t fence_submit;
    int recording;
    int submitted;
};

struct dm_a32_nvn {
    struct nvn_object *objects[OBJECT_KIND_COUNT];
    struct nvn_object *object_buckets[OBJECT_BUCKETS];
    struct nvn_object *buffer_pool_cache[BUFFER_POOL_CACHE_SIZE];
    struct command_record *records;
    uint64_t next_command_token;
    uint64_t last_submit, completed_submit;
    uint32_t veneer_base;
    struct dm_a32_cpu *cpu;
    uint32_t *code;
    char missing_names[MAX_MISSING_ENTRIES][128];
    unsigned missing_count;
    int trace;
    uint32_t window_handle;
    NVNnativeWindow window;
    void *native[ENTRY_COUNT];
    NVNT_nvnDeviceFinalize finalize_device;
    NVNT_nvnQueueFinalize finalize_queue;
    NVNT_nvnSyncFinalize finalize_sync;
};

unsigned dm_a32_nvn_entry_count(void)
{
    return ENTRY_COUNT;
}

void dm_a32_nvn_set_window(struct dm_a32_nvn *nvn, uint32_t guest_handle, void *host_window)
{
    nvn->window_handle = guest_handle;
    nvn->window = host_window;
}

uint32_t dm_a32_nvn_lookup(struct dm_a32_nvn *nvn, const char *name)
{
    for (unsigned i = 0; i < ENTRY_COUNT; ++i)
        if (!strcmp(name, entry_names[i])) return nvn->veneer_base + 4 * i;
    if (!nvn->trace) return 0;
    for (unsigned i = 0; i < nvn->missing_count; ++i)
        if (!strcmp(name, nvn->missing_names[i]))
            return nvn->veneer_base + 4 * (ENTRY_COUNT + i);
    const size_t length = strlen(name);
    if (nvn->missing_count == MAX_MISSING_ENTRIES || length >= sizeof nvn->missing_names[0])
        return 0;
    const unsigned index = nvn->missing_count++;
    memcpy(nvn->missing_names[index], name, length + 1);
    const unsigned entry = ENTRY_COUNT + index;
    nvn->code[entry] = UINT32_C(0xe7f000f0);
    if (dm_a32_cpu_add_hook(nvn->cpu, nvn->veneer_base + 4 * entry,
                            nvn->code[entry], 0x200 + entry, 1)) {
        --nvn->missing_count;
        nvn->missing_names[index][0] = 0;
        return 0;
    }
    return nvn->veneer_base + 4 * entry;
}

unsigned dm_a32_nvn_hook_count(const struct dm_a32_nvn *nvn)
{
    return ENTRY_COUNT + nvn->missing_count;
}

struct dm_a32_nvn *dm_a32_nvn_create(uint32_t veneer_base, struct dm_a32_cpu *cpu, uint32_t *code)
{
    if (!cpu || !code || !veneer_base || (veneer_base & 3) ||
        veneer_base > UINT32_MAX - 4 * (ENTRY_COUNT + MAX_MISSING_ENTRIES - 1))
        return NULL;
    struct dm_a32_nvn *nvn = calloc(1, sizeof *nvn);
    if (!nvn) return NULL;
    nvn->veneer_base = veneer_base;
    nvn->cpu = cpu;
    nvn->code = code;
    nvn->trace = getenv("DM_A32_TRACE_SVC") != NULL;
    for (unsigned i = 0; i < ENTRY_COUNT; ++i) {
        if (i == PROGRAM_SET_SHADERS_EXT) {
            nvn->native[i] = nvn->native[PROGRAM_SET_SHADERS];
            continue;
        }
        if (i == GET_PROC_ADDRESS || i == DEVICE_SET_DEBUG_LABEL ||
            i == COMMAND_ADD_MEMORY || i == COMMAND_WAIT_SYNC ||
            i == COMMAND_MEMORY_CALLBACK || i == COMMAND_MEMORY_CALLBACK_DATA ||
            i == COMMAND_MEMORY_CALLBACK_ENABLED || i == COMMAND_SET_DEPTH_BOUNDS ||
            i == COMMAND_PUSH_DEBUG_GROUP || i == COMMAND_POP_DEBUG_GROUP) continue;
        nvn->native[i] = dm_a32_nvn_native_proc(entry_names[i]);
        if (!nvn->native[i]) {
            fprintf(stderr, "[RED] AArch32 NVN has no native implementation for %s\n", entry_names[i]);
            free(nvn);
            return NULL;
        }
    }
    nvn->finalize_device = (NVNT_nvnDeviceFinalize)dm_a32_nvn_native_proc("nvnDeviceFinalize");
    nvn->finalize_queue = (NVNT_nvnQueueFinalize)dm_a32_nvn_native_proc("nvnQueueFinalize");
    nvn->finalize_sync = (NVNT_nvnSyncFinalize)dm_a32_nvn_native_proc("nvnSyncFinalize");
    if (!nvn->finalize_device || !nvn->finalize_queue || !nvn->finalize_sync) {
        fprintf(stderr, "[RED] AArch32 NVN lacks native object finalizers\n");
        free(nvn);
        return NULL;
    }
    return nvn;
}

static void finalize_pool(struct dm_a32_nvn *nvn, struct nvn_object *pool)
{
    ((NVNT_nvnMemoryPoolFinalize)nvn->native[MEMORY_POOL_FINALIZE])(pool->host);
    dm_a32_cpu_unpin_span(pool->storage.cpu, pool->storage.address, pool->storage.size);
    pool->storage = (struct pool_storage){0};
    pool->live = 0;
}

// Empties the slots whose texture lies in pool, or every slot when pool is NULL.
static void clear_texture_descriptors(struct dm_a32_nvn *nvn, struct nvn_object *descriptors, const struct nvn_object *pool)
{
    if (!descriptors->texture_storage) return;
    for (uint32_t i = 0; i < descriptors->descriptor_count; ++i) {
        struct nvn_object *storage = descriptors->texture_storage[i];
        if (!storage || (pool && storage != pool)) continue;
        ((NVNT_nvnTexturePoolRegisterTexture)nvn->native[TEXTURE_POOL_REGISTER])(descriptors->host, (int)i, NULL, NULL);
        descriptors->texture_storage[i] = NULL;
        --storage->users;
    }
}

static void finalize_descriptor_pool(struct dm_a32_nvn *nvn, struct nvn_object *descriptors)
{
    if (descriptors->kind == TEXTURE_POOL) {
        clear_texture_descriptors(nvn, descriptors, NULL);
        free(descriptors->texture_storage);
        descriptors->texture_storage = NULL;
        ((NVNT_nvnTexturePoolFinalize)nvn->native[TEXTURE_POOL_FINALIZE])(descriptors->host);
    } else {
        ((NVNT_nvnSamplerPoolFinalize)nvn->native[SAMPLER_POOL_FINALIZE])(descriptors->host);
    }
    --descriptors->memory_pool->users;
    if (descriptors->memory_pool->guest_address == 0xf02f4260)
        fprintf(stderr, "[aarch32] pool users - descriptor %u\n", descriptors->memory_pool->users);
    descriptors->memory_pool = NULL;
    descriptors->descriptor_count = 0;
    descriptors->live = 0;
}

static void finalize_texture(struct dm_a32_nvn *nvn, struct nvn_object *texture)
{
    ((NVNT_nvnTextureFinalize)nvn->native[TEXTURE_FINALIZE])(texture->host);
    --texture->memory_pool->users;
    if (texture->memory_pool->guest_address == 0xf02f4260)
        fprintf(stderr, "[aarch32] pool users - texture %u guest=%#" PRIx32 "\n",
                texture->memory_pool->users, texture->guest_address);
    texture->memory_pool = NULL;
    texture->live = 0;
}

static void finalize_buffer(struct dm_a32_nvn *nvn, struct nvn_object *buffer)
{
    ((NVNT_nvnBufferFinalize)nvn->native[BUFFER_FINALIZE])(buffer->host);
    --buffer->memory_pool->users;
    if (buffer->memory_pool->guest_address == 0xf02f4260)
        fprintf(stderr, "[aarch32] pool users - buffer %u\n", buffer->memory_pool->users);
    buffer->memory_pool = NULL;
    buffer->live = 0;
}

static void finalize_window(struct dm_a32_nvn *nvn, struct nvn_object *window)
{
    ((NVNT_nvnWindowFinalize)nvn->native[WINDOW_FINALIZE])(window->host);
    for (unsigned i = 0; i < window->swapchain.count; ++i)
        --window->swapchain.texture[i]->users;
    window->swapchain = (struct swapchain_references){0};
    window->live = 0;
}

static void release_shader_data(struct nvn_object *program)
{
    struct dm_a32_nvn_shader_data *shaders = program->shaders;
    if (!shaders) return;
    for (unsigned i = 0; i < sizeof shaders->owners / sizeof shaders->owners[0]; ++i) {
        struct nvn_object *pool = shaders->owners[i];
        if (pool) {
            --pool->users;
            if (pool->guest_address == 0xf02f4260)
                fprintf(stderr, "[aarch32] pool users - shader %u\n", pool->users);
        }
        free(shaders->code_copies[i]);
    }
    free(shaders);
    program->shaders = NULL;
}

static int snapshot_shader_pool(struct dm_a32_nvn *nvn, struct nvn_object *pool)
{
    (void)nvn;
    for (struct nvn_object *program = nvn->objects[PROGRAM]; program; program = program->next) {
        struct dm_a32_nvn_shader_data *shaders = program->shaders;
        if (!program->live || !shaders) continue;
        prog_t *host = program->host;
        for (unsigned i = 0; i < 6; ++i) {
            if (shaders->owners[i] != pool) continue;
            uint32_t control_size, code_size;
            nvn_ctl_lens(shaders->stages[i].control, &control_size, &code_size);
            (void)control_size;
            if (!code_size || code_size >= (1u << 24)) return -1;
            uint8_t *copy = malloc(code_size);
            if (!copy) return -1;
            memcpy(copy, (const void *)(uintptr_t)shaders->stages[i].data, code_size);
            free(shaders->code_copies[i]);
            shaders->code_copies[i] = copy;
            shaders->stages[i].data = (uintptr_t)copy;
            host->sd[i].data = (uintptr_t)copy;
            shaders->owners[i] = NULL;
            --pool->users;
            fprintf(stderr, "[aarch32] pool users - shader snapshot %u\n", pool->users);
        }
    }
    return 0;
}

static void describe_pool_users(const struct dm_a32_nvn *nvn, const struct nvn_object *pool)
{
    for (unsigned kind = 0; kind < OBJECT_KIND_COUNT; ++kind)
        for (const struct nvn_object *object = nvn->objects[kind]; object; object = object->next)
            if (object->memory_pool == pool)
                fprintf(stderr, "[aarch32] NVN pool owner kind=%u guest=%#" PRIx32 " live=%d users=%u\n",
                        kind, object->guest_address, object->live, object->users);
    for (const struct nvn_object *command = nvn->objects[COMMAND_BUFFER]; command; command = command->next)
        if (command->live && command->grant && command->grant->pool == pool)
            fprintf(stderr, "[aarch32] NVN pool command grant guest=%#" PRIx32 "\n", command->guest_address);
    for (const struct command_record *record = nvn->records; record; record = record->next)
        if (record->grant->pool == pool)
            fprintf(stderr, "[aarch32] NVN pool completed/queued record submit=%" PRIu64 "\n",
                    record->last_submit);
    for (const struct nvn_object *program = nvn->objects[PROGRAM]; program; program = program->next)
        if (program->shaders)
            for (unsigned i = 0; i < 6; ++i)
                if (program->shaders->owners[i] == pool)
                    fprintf(stderr, "[aarch32] NVN pool shader owner guest=%#" PRIx32
                            " live=%d stage=%u\n", program->guest_address, program->live, i);
}

static int command_uses_pool(const struct command_resource *resources, const struct nvn_object *pool)
{
    for (const struct command_resource *resource = resources; resource; resource = resource->next)
        if (resource->object == pool) return 1;
    return 0;
}

static int has_tracked_pool_users(const struct dm_a32_nvn *nvn, const struct nvn_object *pool)
{
    for (const struct nvn_object *object = nvn->objects[TEXTURE_POOL]; object; object = object->next)
        if (object->live && object->memory_pool == pool) return 1;
    for (const struct nvn_object *object = nvn->objects[SAMPLER_POOL]; object; object = object->next)
        if (object->live && object->memory_pool == pool) return 1;
    for (const struct nvn_object *object = nvn->objects[TEXTURE]; object; object = object->next)
        if (object->live && object->memory_pool == pool) return 1;
    for (const struct nvn_object *object = nvn->objects[BUFFER]; object; object = object->next)
        if (object->live && object->memory_pool == pool) return 1;
    for (const struct nvn_object *program = nvn->objects[PROGRAM]; program; program = program->next)
        if (program->shaders)
            for (unsigned i = 0; i < 6; ++i)
                if (program->shaders->owners[i] == pool) return 1;
    for (const struct nvn_object *command = nvn->objects[COMMAND_BUFFER]; command; command = command->next)
        if (command->live && ((command->grant && command->grant->pool == pool) ||
                              command_uses_pool(command->resources, pool))) return 1;
    for (const struct command_record *record = nvn->records; record; record = record->next)
        if (record->grant->pool == pool || command_uses_pool(record->resources, pool)) return 1;
    return 0;
}

static void finalize_program(struct dm_a32_nvn *nvn, struct nvn_object *program)
{
    ((NVNT_nvnProgramFinalize)nvn->native[PROGRAM_FINALIZE])(program->host);
    release_shader_data(program);
    program->live = 0;
}

static void release_command_grant(struct command_grant *grant)
{
    if (!grant || --grant->users) return;
    dm_a32_nvn_release_command_memory(grant->backing, grant->size);
    --grant->pool->users;
    if (grant->pool->guest_address == 0xf02f4260)
        fprintf(stderr, "[aarch32] pool users - command %u\n", grant->pool->users);
    free(grant->backing);
    free(grant);
}

static void release_command_resources(struct command_resource *resources)
{
    while (resources) {
        struct command_resource *current = resources;
        resources = current->next;
        --current->object->users;
        free(current);
    }
}

static void retire_command_record(struct command_record **where)
{
    struct command_record *record = *where;
    *where = record->next;
    release_command_resources(record->resources);
    release_command_grant(record->grant);
    free(record);
}

static void retire_completed_records(struct dm_a32_nvn *nvn)
{
    struct command_record **where = &nvn->records;
    while (*where) {
        if ((*where)->last_submit && (*where)->last_submit <= nvn->completed_submit)
            retire_command_record(where);
        else
            where = &(*where)->next;
    }
}

static void finalize_command_buffer(struct dm_a32_nvn *nvn, struct nvn_object *command)
{
    ((NVNT_nvnCommandBufferFinalize)nvn->native[COMMAND_FINALIZE])(command->host);
    release_command_resources(command->resources);
    command->resources = NULL;
    release_command_grant(command->grant);
    command->grant = NULL;
    command->recording = 0;
    command->live = 0;
}

void dm_a32_nvn_destroy(struct dm_a32_nvn *nvn)
{
    if (!nvn) return;
    for (struct nvn_object *object = nvn->objects[QUEUE]; object; object = object->next)
        if (object->live && object->submitted)
            ((NVNT_nvnQueueFinish)nvn->native[QUEUE_FINISH])(object->host);
    while (nvn->records) retire_command_record(&nvn->records);
    // The native objects that refer to a device are finalized before it.
    for (int kind = COMMAND_BUFFER; kind >= DEVICE; --kind) {
        for (struct nvn_object *object = nvn->objects[kind]; object; object = object->next) {
            if (!object->live) continue;
            switch (object->kind) {
            case COMMAND_BUFFER: finalize_command_buffer(nvn, object); break;
            case PROGRAM: finalize_program(nvn, object); break;
            case BUFFER: finalize_buffer(nvn, object); break;
            case WINDOW: finalize_window(nvn, object); break;
            case SAMPLER: ((NVNT_nvnSamplerFinalize)nvn->native[SAMPLER_FINALIZE])(object->host); break;
            case TEXTURE: finalize_texture(nvn, object); break;
            case TEXTURE_POOL:
            case SAMPLER_POOL: finalize_descriptor_pool(nvn, object); break;
            case MEMORY_POOL: finalize_pool(nvn, object); break;
            case SYNC: nvn->finalize_sync(object->host); break;
            case QUEUE: nvn->finalize_queue(object->host); break;
            case DEVICE: nvn->finalize_device(object->host); break;
            default: break;
            }
        }
    }
    for (unsigned kind = 0; kind < OBJECT_KIND_COUNT; ++kind)
        while (nvn->objects[kind]) {
            struct nvn_object *object = nvn->objects[kind];
            nvn->objects[kind] = object->next;
            free(object->host);
            free(object);
        }
    free(nvn);
}

static unsigned object_bucket(uint32_t address, enum object_kind kind)
{
    const uint32_t key = (address >> 2) ^ ((uint32_t)kind * UINT32_C(0x9e3779b9));
    return (key * UINT32_C(0x9e3779b1)) >> (32 - OBJECT_HASH_BITS);
}

static struct nvn_object *find_object(struct dm_a32_nvn *nvn, uint32_t address,
                                      enum object_kind kind)
{
    for (struct nvn_object *object = nvn->object_buckets[object_bucket(address, kind)];
         object; object = object->hash_next)
        if (object->guest_address == address && object->kind == kind) return object;
    return NULL;
}

static struct nvn_object *ensure_object(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu,
                                        uint32_t address, enum object_kind kind)
{
    // Only the identity comes from the guest. Native objects have wider
    // pointer fields and are kept separately even for guest stack builders.
    if (!address || (address & 3) || !dm_a32_cpu_writable_span(cpu, address, 4)) return NULL;
    struct nvn_object *object = find_object(nvn, address, kind);
    if (object) return object;
    object = calloc(1, sizeof *object);
    if (!object) return NULL;
    object->host = calloc(1, object_sizes[kind]);
    if (!object->host) {
        free(object);
        return NULL;
    }
    object->guest_address = address;
    object->kind = kind;
    object->next = nvn->objects[kind];
    nvn->objects[kind] = object;
    const unsigned bucket = object_bucket(address, kind);
    object->hash_next = nvn->object_buckets[bucket];
    nvn->object_buckets[bucket] = object;
    return object;
}

static void *live_object(struct dm_a32_nvn *nvn, uint32_t address, enum object_kind kind)
{
    struct nvn_object *object = find_object(nvn, address, kind);
    return object && object->live ? object->host : NULL;
}

void *dm_a32_nvn_movie_texture(struct dm_a32_nvn *nvn, uint32_t address)
{
    return nvn ? live_object(nvn, address, TEXTURE) : NULL;
}

void *dm_a32_nvn_movie_sync(struct dm_a32_nvn *nvn, uint32_t address)
{
    return nvn ? live_object(nvn, address, SYNC) : NULL;
}

static int physical_pool_flags(uint32_t flags)
{
    const uint32_t cpu_modes = NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS | NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED |
                               NVN_MEMORY_POOL_FLAGS_CPU_CACHED;
    const uint32_t gpu_modes = NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS | NVN_MEMORY_POOL_FLAGS_GPU_UNCACHED |
                               NVN_MEMORY_POOL_FLAGS_GPU_CACHED;
    const uint32_t compressible = NVN_MEMORY_POOL_FLAGS_COMPRESSIBLE;
    const uint32_t shader_code = NVN_MEMORY_POOL_FLAGS_SHADER_CODE;
    const uint32_t cpu = flags & cpu_modes, gpu = flags & gpu_modes;
    if (flags & ~(cpu_modes | gpu_modes | compressible | shader_code) || !cpu || (cpu & (cpu - 1)) || !gpu || (gpu & (gpu - 1)))
        return 0;
    // CPU_NO_ACCESS too: Valkyria Chronicles writes its code before it makes the pool (flags 0x61).
    if (flags & shader_code) return !(flags & compressible) && gpu != NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS;
    // Presentable textures use a physical compressible pool with no CPU access.
    if (flags & compressible)
        return cpu == NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS && gpu == NVN_MEMORY_POOL_FLAGS_GPU_CACHED;
    return cpu != NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS || gpu != NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS;
}

static int initialize_pool(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    struct nvn_object *builder = find_object(nvn, regs[1], MEMORY_POOL_BUILDER);
    if (!builder || !builder->live || !physical_pool_flags(builder->storage.flags) || !builder->storage.size) return -1;
    struct nvn_object *pool = ensure_object(nvn, cpu, regs[0], MEMORY_POOL);
    if (!pool || pool->live) return -1;

    struct pool_storage storage = builder->storage;
    storage.cpu = cpu;
    storage.backing = dm_a32_cpu_pin_writable_span(cpu, storage.address, storage.size);
    if (!storage.backing) return -1;
    NVNT_nvnMemoryPoolBuilderSetStorage set_storage =
        (NVNT_nvnMemoryPoolBuilderSetStorage)nvn->native[MEMORY_POOL_BUILDER_STORAGE];
    set_storage(builder->host, storage.backing, storage.size);
    regs[0] = ((NVNT_nvnMemoryPoolInitialize)nvn->native[MEMORY_POOL_INITIALIZE])(pool->host, builder->host);
    set_storage(builder->host, NULL, 0);
    if (!regs[0]) {
        dm_a32_cpu_unpin_span(cpu, storage.address, storage.size);
        return 0;
    }
    pool->storage = storage;
    ++pool->storage_generation;
    pool->live = 1;
    return 0;
}

static int read_name(struct dm_a32_cpu *cpu, uint32_t address, char *name, uint32_t capacity)
{
    if (!address) return -1;
    for (uint32_t i = 0; i < capacity && i <= UINT32_MAX - address; ++i) {
        if (dm_a32_cpu_read(cpu, address + i, name + i, 1)) return -1;
        if (!name[i]) return 0;
    }
    return -1;
}

static int write_word(struct dm_a32_cpu *cpu, uint32_t address, uint32_t word)
{
    const uint8_t bytes[4] = {
        (uint8_t)word, (uint8_t)(word >> 8), (uint8_t)(word >> 16), (uint8_t)(word >> 24),
    };
    return dm_a32_cpu_write(cpu, address, bytes, sizeof bytes);
}

static int device_get_integer(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    const void *device = live_object(nvn, regs[0], DEVICE);
    const uint32_t output = regs[2];
    if ((regs[0] && !device) || !output || (output & 3) ||
        !dm_a32_cpu_writable_span(cpu, output, 4)) return -1;
    int value = 0;
    ((NVNT_nvnDeviceGetInteger)nvn->native[DEVICE_GET_INTEGER])(device, (NVNdeviceInfo)regs[1], &value);
    return write_word(cpu, output, (uint32_t)value);
}

static int device_property(struct dm_a32_nvn *nvn, NVNdeviceInfo property)
{
    int value = 0;
    ((NVNT_nvnDeviceGetInteger)nvn->native[DEVICE_GET_INTEGER])(NULL, property, &value);
    return value;
}

static int initialize_descriptor_pool(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu,
                                      enum nvn_entry entry, uint32_t regs[16])
{
    struct nvn_object *pool = find_object(nvn, regs[1], MEMORY_POOL);
    const int32_t offset = (int32_t)regs[2], count = (int32_t)regs[3];
    if (!pool || !pool->live || !pool->storage.backing || offset < 0 || count <= 0) return -1;

    const int texture = entry == TEXTURE_POOL_INITIALIZE;
    const int stride = device_property(nvn, texture ? NVN_DEVICE_INFO_TEXTURE_DESCRIPTOR_SIZE : NVN_DEVICE_INFO_SAMPLER_DESCRIPTOR_SIZE);
    const int limit = device_property(nvn, texture ? NVN_DEVICE_INFO_MAX_TEXTURE_POOL_SIZE : NVN_DEVICE_INFO_MAX_SAMPLER_POOL_SIZE);
    if (stride <= 0 || count > limit || (uint64_t)offset + (uint64_t)count * (uint32_t)stride > pool->storage.size)
        return -1;

    struct nvn_object *descriptors = ensure_object(nvn, cpu, regs[0], texture ? TEXTURE_POOL : SAMPLER_POOL);
    if (!descriptors || descriptors->live) return -1;
    if (texture) {
        regs[0] = ((NVNT_nvnTexturePoolInitialize)nvn->native[entry])(descriptors->host, pool->host, offset, count);
    } else {
        regs[0] = ((NVNT_nvnSamplerPoolInitialize)nvn->native[entry])(descriptors->host, pool->host, offset, count);
    }
    if (regs[0]) {
        descriptors->memory_pool = pool;
        descriptors->descriptor_count = (uint32_t)count;
        descriptors->live = 1;
        ++pool->users;
        if (pool->guest_address == 0xf02f4260)
            fprintf(stderr, "[aarch32] pool users + descriptor %u\n", pool->users);
    }
    return 0;
}

static int initialize_texture(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    struct nvn_object *builder = find_object(nvn, regs[1], TEXTURE_BUILDER);
    if (!builder || !builder->live) return -1;
    struct nvn_object *pool = builder->memory_pool;
    if (!pool || !pool->live || !pool->storage.backing || builder->storage_generation != pool->storage_generation)
        return -1;

    const uint32_t offset = builder->storage_offset;
    const size_t size = ((NVNT_nvnTextureBuilderGetStorageSize)nvn->native[TEXTURE_BUILDER_STORAGE_SIZE])(builder->host);
    const size_t alignment = ((NVNT_nvnTextureBuilderGetStorageAlignment)nvn->native[TEXTURE_BUILDER_STORAGE_ALIGNMENT])(builder->host);
    if (!size || offset >= pool->storage.size || size > pool->storage.size - offset || !alignment ||
        ((uint64_t)pool->storage.address + offset) % alignment)
        return -1;
    struct nvn_object *texture = ensure_object(nvn, cpu, regs[0], TEXTURE);
    if (!texture || texture->users) return -1;

    // A builder has no destructor and can live in a reused guest stack slot.
    // Only the initialized texture holds a native reference to the pinned pool.
    NVNT_nvnTextureBuilderSetStorage set_storage = (NVNT_nvnTextureBuilderSetStorage)nvn->native[TEXTURE_BUILDER_STORAGE];
    set_storage(builder->host, pool->host, (ptrdiff_t)offset);
    regs[0] = ((NVNT_nvnTextureInitialize)nvn->native[TEXTURE_INITIALIZE])(texture->host, builder->host);
    set_storage(builder->host, NULL, 0);
    if (regs[0]) {
        if (texture->live) --texture->memory_pool->users;
        texture->memory_pool = pool;
        texture->storage_generation = pool->storage_generation;
        texture->live = 1;
        ++texture->texture_generation;
        ++pool->users;
        if (pool->guest_address == 0xf02f4260)
            fprintf(stderr, "[aarch32] pool users + texture %u guest=%#" PRIx32 "\n",
                    pool->users, texture->guest_address);
    }
    return 0;
}

static int set_buffer_storage(struct dm_a32_nvn *nvn, const uint32_t regs[16])
{
    struct nvn_object *builder = find_object(nvn, regs[0], BUFFER_BUILDER);
    struct nvn_object *pool = find_object(nvn, regs[1], MEMORY_POOL);
    const int32_t offset = (int32_t)regs[2];
    const uint32_t length = regs[3];
    if (!builder || !builder->live || !pool || !pool->live || !pool->storage.backing || offset < 0 ||
        (uint32_t)offset > pool->storage.size || length > pool->storage.size - (uint32_t)offset)
        return -1;
    builder->memory_pool = pool;
    builder->storage_generation = pool->storage_generation;
    builder->storage_offset = (uint32_t)offset;
    builder->storage_length = length;
    return 0;
}

static int initialize_buffer(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    struct nvn_object *builder = find_object(nvn, regs[1], BUFFER_BUILDER);
    if (!builder || !builder->live) return -1;
    struct nvn_object *pool = builder->memory_pool;
    if (!pool || !pool->live || !pool->storage.backing || builder->storage_generation != pool->storage_generation)
        return -1;
    struct nvn_object *buffer = ensure_object(nvn, cpu, regs[0], BUFFER);
    if (!buffer || buffer->users) return -1;

    NVNT_nvnBufferBuilderSetStorage set_storage = (NVNT_nvnBufferBuilderSetStorage)nvn->native[BUFFER_BUILDER_STORAGE];
    set_storage(builder->host, pool->host, (ptrdiff_t)builder->storage_offset, builder->storage_length);
    regs[0] = ((NVNT_nvnBufferInitialize)nvn->native[BUFFER_INITIALIZE])(buffer->host, builder->host);
    set_storage(builder->host, NULL, 0, 0);
    if (regs[0]) {
        if (buffer->live) --buffer->memory_pool->users;
        buffer->memory_pool = pool;
        buffer->storage_generation = pool->storage_generation;
        buffer->storage_offset = builder->storage_offset;
        buffer->storage_length = builder->storage_length;
        buffer->live = 1;
        ++pool->users;
        if (pool->guest_address == 0xf02f4260)
            fprintf(stderr, "[aarch32] pool users + buffer %u\n", pool->users);
    }
    return 0;
}

static int texture_builder_call(struct dm_a32_nvn *nvn, enum nvn_entry entry, uint32_t regs[16])
{
    struct nvn_object *object = find_object(nvn, regs[0], TEXTURE_BUILDER);
    if (!object || !object->live) return -1;
    NVNtextureBuilder *builder = object->host;
    void *native = nvn->native[entry];
    const int32_t value = (int32_t)regs[1];
    switch (entry) {
    case TEXTURE_BUILDER_TARGET:
        if (regs[1] > NVN_TEXTURE_TARGET_BUFFER) return -1;
        ((NVNT_nvnTextureBuilderSetTarget)native)(builder, (NVNtextureTarget)value);
        return 0;
    case TEXTURE_BUILDER_WIDTH:
    case TEXTURE_BUILDER_HEIGHT:
    case TEXTURE_BUILDER_DEPTH:
    case TEXTURE_BUILDER_SIZE_1D: {
        const int limit = device_property(nvn, NVN_DEVICE_INFO_MAX_TEXTURE_SIZE);
        if (value <= 0 || value > limit) return -1;
        if (entry == TEXTURE_BUILDER_WIDTH) ((NVNT_nvnTextureBuilderSetWidth)native)(builder, value);
        else if (entry == TEXTURE_BUILDER_HEIGHT) ((NVNT_nvnTextureBuilderSetHeight)native)(builder, value);
        else if (entry == TEXTURE_BUILDER_DEPTH) ((NVNT_nvnTextureBuilderSetDepth)native)(builder, value);
        else ((NVNT_nvnTextureBuilderSetSize1D)native)(builder, value);
        return 0;
    }
    case TEXTURE_BUILDER_SIZE_2D: {
        const int32_t height = (int32_t)regs[2];
        const int limit = device_property(nvn, NVN_DEVICE_INFO_MAX_TEXTURE_SIZE);
        if (value <= 0 || height <= 0 || value > limit || height > limit) return -1;
        ((NVNT_nvnTextureBuilderSetSize2D)native)(builder, value, height);
        return 0;
    }
    case TEXTURE_BUILDER_SIZE_3D: {
        const int32_t height = (int32_t)regs[2], depth = (int32_t)regs[3];
        const int limit = device_property(nvn, NVN_DEVICE_INFO_MAX_TEXTURE_SIZE);
        if (value <= 0 || height <= 0 || depth <= 0 || value > limit || height > limit || depth > limit)
            return -1;
        ((NVNT_nvnTextureBuilderSetSize3D)native)(builder, value, height, depth);
        return 0;
    }
    case TEXTURE_BUILDER_LEVELS:
        if (value < 0 || value > device_property(nvn, NVN_DEVICE_INFO_MAX_TEXTURE_LEVELS)) return -1;
        ((NVNT_nvnTextureBuilderSetLevels)native)(builder, value);
        return 0;
    case TEXTURE_BUILDER_FORMAT:
        ((NVNT_nvnTextureBuilderSetFormat)native)(builder, (NVNformat)value);
        return 0;
    case TEXTURE_BUILDER_SAMPLES:
        if (value <= 0 || value > 8 || value & (value - 1)) return -1;
        ((NVNT_nvnTextureBuilderSetSamples)native)(builder, value);
        return 0;
    case TEXTURE_BUILDER_DEPTH_STENCIL:
        if (regs[1] > NVN_TEXTURE_DEPTH_STENCIL_MODE_STENCIL) return -1;
        ((NVNT_nvnTextureBuilderSetDepthStencilMode)native)(builder, (NVNtextureDepthStencilMode)regs[1]);
        return 0;
    case TEXTURE_BUILDER_STRIDE:
        if (value <= 0) return -1;
        ((NVNT_nvnTextureBuilderSetStride)native)(builder, value);
        return 0;
    case TEXTURE_BUILDER_PACKAGED_DATA: {
        const size_t size = ((NVNT_nvnTextureBuilderGetStorageSize)
            nvn->native[TEXTURE_BUILDER_STORAGE_SIZE])(builder);
        void *data = regs[1] && size ? dm_a32_cpu_writable_span(nvn->cpu, regs[1], size) : NULL;
        if (!data) return -1;
        ((NVNT_nvnTextureBuilderSetPackagedTextureData)native)(builder, data);
        return 0;
    }
    case TEXTURE_BUILDER_PACKAGED_LAYOUT: {
        NVNpackagedTextureLayout layout;
        if (regs[1] && !dm_a32_cpu_read(nvn->cpu, regs[1], &layout, sizeof layout))
            ((NVNT_nvnTextureBuilderSetPackagedTextureLayout)native)(builder, &layout);
        else
            ((NVNT_nvnTextureBuilderSetPackagedTextureLayout)native)(builder, NULL);
        return 0;
    }
    case TEXTURE_BUILDER_GL_TEXTURE_NAME:
        ((NVNT_nvnTextureBuilderSetGLTextureName)native)(builder, regs[1]);
        return 0;
    case TEXTURE_BUILDER_FLAGS:
        ((NVNT_nvnTextureBuilderSetFlags)native)(builder, value);
        return 0;
    case TEXTURE_BUILDER_STORAGE_ALIGNMENT:
    case TEXTURE_BUILDER_STORAGE_SIZE: {
        const size_t result = entry == TEXTURE_BUILDER_STORAGE_ALIGNMENT
            ? ((NVNT_nvnTextureBuilderGetStorageAlignment)native)(builder)
            : ((NVNT_nvnTextureBuilderGetStorageSize)native)(builder);
        if (result > UINT32_MAX) return -1;
        regs[0] = (uint32_t)result;
        return 0;
    }
    case TEXTURE_BUILDER_STORAGE: {
        struct nvn_object *pool = find_object(nvn, regs[1], MEMORY_POOL);
        const int32_t offset = (int32_t)regs[2];
        if (!pool || !pool->live || !pool->storage.backing || offset < 0 || (uint32_t)offset >= pool->storage.size)
            return -1;
        object->memory_pool = pool;
        object->storage_generation = pool->storage_generation;
        object->storage_offset = (uint32_t)offset;
        return 0;
    }
    default: return -1;
    }
}

static uint32_t load_word(const uint8_t bytes[4])
{
    return bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static void retire_reused_command_slot(struct dm_a32_nvn *nvn, const struct command_grant *grant)
{
    // Reissuing a whole slot after its fence ends the life of its old contents.
    // The host record lengths do not describe partial overlaps in guest memory.
    struct command_record **where = &nvn->records;
    while (*where) {
        const struct command_record *record = *where;
        const struct command_grant *previous = record->grant;
        if (record->last_submit && record->last_submit <= nvn->completed_submit &&
            previous->command == grant->command && previous->command_generation == grant->command_generation &&
            previous->pool == grant->pool && previous->pool_generation == grant->pool_generation &&
            previous->offset == grant->offset && previous->size == grant->size) {
            retire_command_record(where);
        } else {
            where = &(*where)->next;
        }
    }
}

static int add_command_memory(struct dm_a32_nvn *nvn, const uint32_t regs[16])
{
    struct nvn_object *command = find_object(nvn, regs[0], COMMAND_BUFFER);
    struct nvn_object *pool = find_object(nvn, regs[1], MEMORY_POOL);
    const int32_t offset = (int32_t)regs[2];
    const uint32_t size = regs[3];
    // The native recorder handles smaller grants with an internal fallback.
    // This path tracks grants large enough to have a stable caller-owned span.
    if (!command || !command->live || command->recording || !pool || !pool->live || !pool->storage.backing ||
        offset < 0 || (uint32_t)offset > pool->storage.size || size < 64 || size > pool->storage.size - (uint32_t)offset)
        return -1;
    struct command_grant *grant = calloc(1, sizeof *grant);
    if (!grant) return -1;
    grant->backing = calloc(1, size);
    if (!grant->backing) {
        free(grant);
        return -1;
    }
    grant->size = size;
    grant->command = command;
    grant->command_generation = command->command_generation;
    grant->pool = pool;
    grant->pool_generation = pool->storage_generation;
    grant->offset = (uint32_t)offset;
    grant->users = 1;
    ++pool->users;
    if (pool->guest_address == 0xf02f4260)
        fprintf(stderr, "[aarch32] pool users + command %u\n", pool->users);
    dm_a32_nvn_grant_command_memory(command->host, grant->backing, size);
    retire_reused_command_slot(nvn, grant);
    release_command_grant(command->grant);
    command->grant = grant;
    return 0;
}

static struct command_record **find_command_record(struct dm_a32_nvn *nvn, uint64_t token)
{
    struct command_record **where = &nvn->records;
    while (*where && (*where)->token != token) where = &(*where)->next;
    return where;
}

static int retain_command_resource(struct nvn_object *command, struct nvn_object *object)
{
    for (const struct command_resource *resource = command->resources; resource; resource = resource->next)
        if (resource->object == object) return 0;
    if (object->users == UINT_MAX) return -1;
    struct command_resource *resource = malloc(sizeof *resource);
    if (!resource) return -1;
    *resource = (struct command_resource){command->resources, object};
    command->resources = resource;
    ++object->users;
    return 0;
}

static int retain_command_resources(struct nvn_object *command, struct nvn_object *const *objects, size_t count)
{
    struct command_resource *previous = command->resources;
    for (size_t i = 0; i < count; ++i) {
        if (!objects[i] || !retain_command_resource(command, objects[i])) continue;
        while (command->resources != previous) {
            struct command_resource *added = command->resources;
            command->resources = added->next;
            added->next = NULL;
            release_command_resources(added);
        }
        return -1;
    }
    return 0;
}

static struct nvn_object *live_texture_storage(const struct nvn_object *texture)
{
    if (!texture || !texture->live) return NULL;
    struct nvn_object *pool = texture->memory_pool;
    if (!pool || !pool->live || !pool->storage.backing ||
        pool->storage_generation != texture->storage_generation) return NULL;
    return pool;
}

static int gpu_buffer_range(const struct nvn_object *pool, uint32_t address, uint32_t size)
{
    const struct pool_storage *storage = &pool->storage;
    if (!pool->live || !storage->backing || (storage->flags & NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS) ||
        address < storage->address) return 0;
    const uint32_t offset = address - storage->address;
    return offset < storage->size && size <= storage->size - offset;
}

static struct nvn_object *resolve_buffer_address(struct dm_a32_nvn *nvn, uint32_t address, uint32_t size)
{
    const uint32_t page = address >> 12;
    const unsigned bucket = (page ^ (page / BUFFER_POOL_CACHE_SIZE)) & (BUFFER_POOL_CACHE_SIZE - 1);
    struct nvn_object *cached = nvn->buffer_pool_cache[bucket];
    // Pool wrappers outlive the cache. The CPU pin rejects overlapping live
    // spans, so testing the current range also handles a reused wrapper.
    if (cached && gpu_buffer_range(cached, address, size)) return cached;
    for (struct nvn_object *pool = nvn->objects[MEMORY_POOL]; pool; pool = pool->next) {
        if (!gpu_buffer_range(pool, address, size)) continue;
        nvn->buffer_pool_cache[bucket] = pool;
        return pool;
    }
    return NULL;
}

static int command_buffer_address(struct dm_a32_nvn *nvn, struct nvn_object *command,
                                  uint32_t address, uint32_t size, NVNbufferAddress *out)
{
    *out = 0;
    if (!size) return 0;
    struct nvn_object *pool = resolve_buffer_address(nvn, address, size);
    if (!pool || retain_command_resource(command, pool)) return -1;
    const uint8_t *backing = pool->storage.backing;
    *out = (NVNbufferAddress)(uintptr_t)(backing + (address - pool->storage.address));
    return 0;
}

static uint32_t mip_dimension(uint32_t dimension, unsigned level)
{
    dimension >>= level;
    return dimension ? dimension : 1;
}

static uint32_t texture_copy_size(const tex_t *texture, const view_t *view, const NVNcopyRegion *region)
{
    const unsigned level = view->set_levels ? view->base_level : 0;
    if (level >= 32 || level >= texture->d.levels ||
        (view->set_levels && (!view->nlevels || view->nlevels > texture->d.levels - level)) ||
        view->set_swizzle || view->set_dsmode || texture->d.samples > 1 || texture->d.target == NVN_TEXTURE_TARGET_BUFFER ||
        region->xoffset < 0 || region->yoffset < 0 || region->zoffset < 0 ||
        region->width <= 0 || region->height <= 0 || region->depth <= 0) return 0;

    const uint32_t x = (uint32_t)region->xoffset, y = (uint32_t)region->yoffset, z = (uint32_t)region->zoffset;
    const uint32_t width = (uint32_t)region->width, height = (uint32_t)region->height, depth = (uint32_t)region->depth;
    const uint32_t mip_width = mip_dimension(texture->d.width, level);
    const uint32_t mip_height = mip_dimension(texture->d.height, level);
    const uint32_t mip_depth = texture->d.target == NVN_TEXTURE_TARGET_3D
        ? mip_dimension(texture->d.depth, level) : view->set_layers ? view->nlayers : texture->L.layers;
    if (view->set_layers && (view->min_layer >= texture->L.layers ||
                             view->nlayers > texture->L.layers - view->min_layer)) return 0;
    if (x >= mip_width || width > mip_width - x || y >= mip_height || height > mip_height - y ||
        z >= mip_depth || depth > mip_depth - z) return 0;

    int block_width, block_height;
    const int block_bytes = nvn_fmt_bpb(texture->d.format, &block_width, &block_height);
    if (block_bytes <= 0 || block_width <= 0 || block_height <= 0) return 0;
    int view_width, view_height;   // a view may rename the format, never the size of a texel block
    if (view->set_format && (nvn_fmt_bpb(view->format, &view_width, &view_height) != block_bytes ||
                             view_width != block_width || view_height != block_height)) return 0;
    const uint32_t bw = (uint32_t)block_width, bh = (uint32_t)block_height;
    if (x % bw || y % bh || (width % bw && width != mip_width - x) ||
        (height % bh && height != mip_height - y)) return 0;
    const uint64_t row = (1 + (width - 1) / bw) * (uint64_t)block_bytes;
    const uint32_t rows = 1 + (height - 1) / bh;
    if (row > UINT32_MAX / rows) return 0;
    const uint32_t image = (uint32_t)row * rows;
    return depth <= UINT32_MAX / image ? image * depth : 0;
}

static uint32_t read_texture_copy(struct dm_a32_cpu *cpu, const tex_t *texture,
                                  uint32_t view_address, uint32_t region_address,
                                  NVNtextureView *native_view, NVNcopyRegion *region)
{
    uint8_t words[6][4];
    if (!region_address || (region_address & 3) || dm_a32_cpu_read(cpu, region_address, words, sizeof words) ||
        (view_address && ((view_address & 3) || dm_a32_cpu_read(cpu, view_address, native_view, TEXTURE_VIEW_SIZE))))
        return 0;

    view_t view;
    memcpy(&view, native_view, sizeof view);
    *region = (NVNcopyRegion){
        (int32_t)load_word(words[0]), (int32_t)load_word(words[1]), (int32_t)load_word(words[2]),
        (int32_t)load_word(words[3]), (int32_t)load_word(words[4]), (int32_t)load_word(words[5]),
    };
    return texture_copy_size(texture, &view, region);
}

static int copy_buffer_to_texture(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, const uint32_t regs[16])
{
    struct nvn_object *command = find_object(nvn, regs[0], COMMAND_BUFFER);
    const uint32_t stack = regs[13];
    uint8_t args[4][4];
    if (!command || !command->live || !command->recording || regs[3] ||
        !stack || (stack & 3) || dm_a32_cpu_read(cpu, stack, args, sizeof args)) return -1;

    struct nvn_object *texture = find_object(nvn, load_word(args[0]), TEXTURE);
    const uint32_t view_address = load_word(args[1]), region_address = load_word(args[2]);
    const uint32_t flags = load_word(args[3]);
    struct nvn_object *destination = live_texture_storage(texture);
    if (!destination || flags != NVN_COPY_FLAGS_NONE) return -1;

    _Alignas(uint64_t) NVNtextureView native_view = {0};
    NVNcopyRegion region;
    const uint32_t size = read_texture_copy(cpu, texture->host, view_address, region_address, &native_view, &region);
    struct nvn_object *source = size ? resolve_buffer_address(nvn, regs[2], size) : NULL;
    if (!source) return -1;

    // Native recording snapshots the texture, region and view. Retain both
    // physical pools until the copied texture and source address are retired.
    struct nvn_object *const resources[] = {source, destination};
    if (retain_command_resources(command, resources, 2)) return -1;
    const uint32_t source_offset = regs[2] - source->storage.address;
    const uint8_t *backing = source->storage.backing;
    ((NVNT_nvnCommandBufferCopyBufferToTexture)nvn->native[COMMAND_COPY_BUFFER_TO_TEXTURE])(
        command->host, (NVNbufferAddress)(uintptr_t)(backing + source_offset), texture->host,
        view_address ? &native_view : NULL, &region, (int)flags);
    return 0;
}

static int copy_texture_to_texture(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, const uint32_t regs[16])
{
    struct nvn_object *command = find_object(nvn, regs[0], COMMAND_BUFFER);
    const uint32_t stack = regs[13];
    uint8_t args[4][4];
    if (!command || !command->live || !command->recording ||
        !stack || (stack & 3) || dm_a32_cpu_read(cpu, stack, args, sizeof args)) return -1;

    struct nvn_object *source = find_object(nvn, regs[1], TEXTURE);
    struct nvn_object *destination = find_object(nvn, load_word(args[0]), TEXTURE);
    struct nvn_object *const pools[] = {live_texture_storage(source), live_texture_storage(destination)};
    const uint32_t destination_view = load_word(args[1]);
    const uint32_t flags = load_word(args[3]);
    const uint32_t supported_flags = NVN_COPY_FLAGS_LINEAR_FILTER_BIT | NVN_COPY_FLAGS_ENGINE_2D_BIT;
    if (!pools[0] || !pools[1] || (flags & ~supported_flags)) return -1;

    _Alignas(uint64_t) NVNtextureView views[2] = {0};
    NVNcopyRegion regions[2];
    if (!read_texture_copy(cpu, source->host, regs[2], regs[3], &views[0], &regions[0]) ||
        !read_texture_copy(cpu, destination->host, destination_view, load_word(args[2]), &views[1], &regions[1]) ||
        regions[0].depth != regions[1].depth || retain_command_resources(command, pools, 2)) return -1;

    // The native recorder snapshots both textures with their physical backing addresses.
    ((NVNT_nvnCommandBufferCopyTextureToTexture)nvn->native[COMMAND_COPY_TEXTURE_TO_TEXTURE])(
        command->host, source->host, regs[2] ? &views[0] : NULL, &regions[0],
        destination->host, destination_view ? &views[1] : NULL, &regions[1], (int)flags);
    return 0;
}

static int clear_texture(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, const uint32_t regs[16])
{
    struct nvn_object *command = find_object(nvn, regs[0], COMMAND_BUFFER);
    struct nvn_object *texture = find_object(nvn, regs[1], TEXTURE);
    struct nvn_object *storage = live_texture_storage(texture);
    const uint32_t stack = regs[13];
    uint8_t args[2][4];
    float rgba[4];
    if (!command || !command->live || !command->recording || !storage ||
        !stack || (stack & 3) || dm_a32_cpu_read(cpu, stack, args, sizeof args)) return -1;
    const uint32_t color = load_word(args[0]), mask = load_word(args[1]);
    if (!color || (color & 3) || mask > 0xf || dm_a32_cpu_read(cpu, color, rgba, sizeof rgba)) return -1;

    _Alignas(uint64_t) NVNtextureView view = {0};
    NVNcopyRegion region;
    if (!read_texture_copy(cpu, texture->host, regs[2], regs[3], &view, &region) ||
        retain_command_resource(command, storage)) return -1;
    ((NVNT_nvnCommandBufferClearTexture)nvn->native[COMMAND_CLEAR_TEXTURE])(
        command->host, texture->host, regs[2] ? &view : NULL, &region, rgba, (int)mask);
    return 0;
}

// SetViewports, SetScissors and SetDepthRanges: (first, count, array of 4, 4 or 2 words each).
static int set_command_ranges(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, enum nvn_entry entry,
                              const uint32_t regs[16])
{
    enum { RANGE_LIMIT = 16 };
    const struct nvn_object *command = find_object(nvn, regs[0], COMMAND_BUFFER);
    const uint32_t first = regs[1], count = regs[2], width = entry == COMMAND_SET_DEPTH_RANGES ? 2 : 4;
    union { float f[RANGE_LIMIT * 4]; int i[RANGE_LIMIT * 4]; } values;
    if (!command || !command->live || !command->recording || count > RANGE_LIMIT || first > RANGE_LIMIT - count) return -1;
    if (!count) return 0;
    if (!regs[3] || (regs[3] & 3) || dm_a32_cpu_read(cpu, regs[3], &values, count * width * 4)) return -1;
    void *native = nvn->native[entry];
    if (entry == COMMAND_SET_SCISSORS) {
        ((NVNT_nvnCommandBufferSetScissors)native)(command->host, (int)first, (int)count, values.i);
        return 0;
    }
    for (uint32_t i = 0; i < count * width; ++i) if (!isfinite(values.f[i])) return -1;
    // The two calls share one signature.
    ((NVNT_nvnCommandBufferSetViewports)native)(command->host, (int)first, (int)count, values.f);
    return 0;
}

static int set_render_targets(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, const uint32_t regs[16])
{
    enum { COLOR_LIMIT = 8, DEPTH_SLOT = COLOR_LIMIT };
    struct nvn_object *command = find_object(nvn, regs[0], COMMAND_BUFFER);
    const uint32_t count = regs[1], stack = regs[13];
    uint8_t texture_addresses[COLOR_LIMIT + 1][4] = {{0}};
    uint8_t view_addresses[COLOR_LIMIT + 1][4] = {{0}};
    uint8_t depth[2][4];
    if (!command || !command->live || !command->recording || count > COLOR_LIMIT ||
        !stack || (stack & 3) || dm_a32_cpu_read(cpu, stack, depth, sizeof depth)) return -1;
    if (count && ((regs[2] && ((regs[2] & 3) || dm_a32_cpu_read(cpu, regs[2], texture_addresses, count * 4))) ||
                  (regs[3] && ((regs[3] & 3) || dm_a32_cpu_read(cpu, regs[3], view_addresses, count * 4))))) return -1;
    memcpy(texture_addresses[DEPTH_SLOT], depth[0], 4);
    memcpy(view_addresses[DEPTH_SLOT], depth[1], 4);

    const NVNtexture *textures[COLOR_LIMIT + 1] = {0};
    const NVNtextureView *views[COLOR_LIMIT + 1] = {0};
    _Alignas(uint64_t) NVNtextureView native_views[COLOR_LIMIT + 1] = {0};
    struct nvn_object *resources[COLOR_LIMIT + 1] = {0};
    for (unsigned i = 0; i <= COLOR_LIMIT; ++i) {
        const uint32_t texture_address = load_word(texture_addresses[i]);
        const uint32_t view_address = load_word(view_addresses[i]);
        if (!texture_address) {
            if (view_address) return -1;
            continue;
        }
        struct nvn_object *texture = find_object(nvn, texture_address, TEXTURE);
        resources[i] = live_texture_storage(texture);
        if (!resources[i]) return -1;
        textures[i] = texture->host;
        if (!view_address) continue;
        if ((view_address & 3) || dm_a32_cpu_read(cpu, view_address, &native_views[i], TEXTURE_VIEW_SIZE))
            return -1;
        view_t view;
        memcpy(&view, &native_views[i], sizeof view);
        const tex_t *native = texture->host;
        if (view.set_levels && (view.base_level >= native->d.levels || !view.nlevels ||
                                view.nlevels > native->d.levels - view.base_level)) return -1;
        if (view.set_layers && (view.min_layer >= native->L.layers || !view.nlayers ||
                                view.nlayers > native->L.layers - view.min_layer)) return -1;
        views[i] = &native_views[i];
    }
    if (retain_command_resources(command, resources, COLOR_LIMIT + 1)) return -1;
    ((NVNT_nvnCommandBufferSetRenderTargets)nvn->native[COMMAND_SET_RENDER_TARGETS])(
        command->host, (int)count, count ? textures : NULL, count && regs[3] ? views : NULL,
        textures[DEPTH_SLOT], views[DEPTH_SLOT]);
    return 0;
}

static int end_command_recording(struct dm_a32_nvn *nvn, uint32_t regs[16])
{
    struct nvn_object *command = find_object(nvn, regs[0], COMMAND_BUFFER);
    if (!command || !command->live || !command->recording || !command->grant || nvn->next_command_token == UINT64_MAX)
        return -1;
    struct command_record *record = malloc(sizeof *record);
    if (!record) return -1;
    struct command_grant *grant = command->grant;
    const NVNcommandHandle native = ((NVNT_nvnCommandBufferEndRecording)nvn->native[COMMAND_END])(command->host);
    command->recording = 0;
    const uintptr_t base = (uintptr_t)grant->backing;
    if (native < base || native - base > grant->size - sizeof(uint64_t) || (native & 7)) {
        release_command_resources(command->resources);
        command->resources = NULL;
        free(record);
        return -1;
    }
    const uint64_t token = ++nvn->next_command_token;
    *record = (struct command_record){
        .next = nvn->records,
        .grant = grant,
        .resources = command->resources,
        .token = token,
        .native = native,
    };
    command->resources = NULL;
    ++grant->users;
    nvn->records = record;
    regs[0] = (uint32_t)token;
    regs[1] = (uint32_t)(token >> 32);
    return 0;
}

static int submit_command_records(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, const uint32_t regs[16])
{
    struct nvn_object *queue = find_object(nvn, regs[0], QUEUE);
    const int32_t count = (int32_t)regs[1];
    const uint32_t array = regs[2];
    if (!queue || !queue->live || count < 0 || (count && (nvn->last_submit == UINT64_MAX ||
        !array || (array & 7) ||
        (uint64_t)count * sizeof(uint64_t) > (UINT64_C(1) << 32) - array)))
        return -1;

    NVNcommandHandle no_commands = 0;
    NVNcommandHandle *native = count ? calloc((size_t)count, sizeof *native) : &no_commands;
    struct command_record **submitted = count ? calloc((size_t)count, sizeof *submitted) : NULL;
    if (count && (!native || !submitted)) {
        free(native);
        free(submitted);
        return -1;
    }
    for (int32_t i = 0; i < count; ++i) {
        uint8_t token[8];
        struct command_record **record = NULL;
        if (!dm_a32_cpu_read(cpu, array + (uint32_t)i * 8, token, sizeof token)) {
            const uint64_t value = load_word(token) | (uint64_t)load_word(token + 4) << 32;
            record = find_command_record(nvn, value);
        }
        if (!record || !*record) {
            free(native);
            free(submitted);
            return -1;
        }
        submitted[i] = *record;
        native[i] = (*record)->native;
    }
    ((NVNT_nvnQueueSubmitCommands)nvn->native[QUEUE_SUBMIT])(queue->host, count, native);
    if (count) {
        const uint64_t serial = ++nvn->last_submit;
        for (int32_t i = 0; i < count; ++i) submitted[i]->last_submit = serial;
        free(native);
        free(submitted);
    }
    queue->submitted = 1;
    return 0;
}

static int set_texture_view(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu,
                             enum nvn_entry entry, const uint32_t regs[16])
{
    // The title's upload helper keeps this value at sp + 0x30 in a 0x44-byte
    // frame. Native view_t is pointer-free and checked against 16 bytes.
    _Alignas(uint64_t) NVNtextureView view = {0};
    _Static_assert(sizeof view >= TEXTURE_VIEW_SIZE, "native view needs room for its packed state");
    const uint32_t address = regs[0];
    if (!address || (address & 3) || !dm_a32_cpu_writable_span(cpu, address, TEXTURE_VIEW_SIZE)) return -1;
    if (entry == TEXTURE_VIEW_DEFAULTS) {
        ((NVNT_nvnTextureViewSetDefaults)nvn->native[entry])(&view);
    } else if (entry == TEXTURE_VIEW_LEVELS) {
        const int32_t base = (int32_t)regs[1], count = (int32_t)regs[2];
        if (base < 0 || count <= 0 || base > UINT8_MAX || count > UINT8_MAX ||
            dm_a32_cpu_read(cpu, address, &view, TEXTURE_VIEW_SIZE)) return -1;
        ((NVNT_nvnTextureViewSetLevels)nvn->native[entry])(&view, base, count);
    } else {
        if (dm_a32_cpu_read(cpu, address, &view, TEXTURE_VIEW_SIZE)) return -1;
        if (entry == TEXTURE_VIEW_FORMAT)
            ((NVNT_nvnTextureViewSetFormat)nvn->native[entry])(&view, (NVNformat)regs[1]);
        else if (entry == TEXTURE_VIEW_LAYERS) {
            if (regs[1] > UINT16_MAX || regs[2] > UINT16_MAX) return -1;
            ((NVNT_nvnTextureViewSetLayers)nvn->native[entry])(&view, (int)regs[1], (int)regs[2]);
        } else if (entry == TEXTURE_VIEW_SWIZZLE) {
            uint8_t alpha[4];
            if (!regs[13] || (regs[13] & 3) || dm_a32_cpu_read(cpu, regs[13], alpha, sizeof alpha) ||
                (regs[1] | regs[2] | regs[3] | load_word(alpha)) > 7) return -1;
            ((NVNT_nvnTextureViewSetSwizzle)nvn->native[entry])(
                &view, (NVNtextureSwizzle)regs[1], (NVNtextureSwizzle)regs[2], (NVNtextureSwizzle)regs[3],
                (NVNtextureSwizzle)load_word(alpha));
        } else {
            if (regs[1] > NVN_TEXTURE_TARGET_BUFFER) return -1;
            if (entry == TEXTURE_VIEW_TARGET)
                ((NVNT_nvnTextureViewSetTarget)nvn->native[entry])(&view, (NVNtextureTarget)regs[1]);
            else
                ((NVNT_nvnTextureViewSetDepthStencilMode)nvn->native[entry])(
                    &view, (NVNtextureDepthStencilMode)regs[1]);
        }
    }
    return dm_a32_cpu_write(cpu, address, &view, TEXTURE_VIEW_SIZE);
}

static int get_texture_view(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu,
                            enum nvn_entry entry, uint32_t regs[16])
{
    _Alignas(uint64_t) NVNtextureView view = {0};
    int32_t first = 0, second = 0;
    NVNtextureTarget target = 0;
    if (!regs[0] || (regs[0] & 3) || dm_a32_cpu_read(cpu, regs[0], &view, TEXTURE_VIEW_SIZE)) return -1;
    const uint32_t outputs[2] = {regs[1], regs[2]};
    if (entry == TEXTURE_VIEW_GET_TARGET) {
        regs[0] = ((NVNT_nvnTextureViewGetTarget)nvn->native[entry])(&view, &target) != 0;
        first = (int32_t)target;
    } else {   // GetLayers and GetLevels share one signature.
        regs[0] = ((NVNT_nvnTextureViewGetLayers)nvn->native[entry])(&view, &first, &second) != 0;
        if (!outputs[1] || (outputs[1] & 3) || dm_a32_cpu_write(cpu, outputs[1], &second, 4)) return -1;
    }
    return !outputs[0] || (outputs[0] & 3) || dm_a32_cpu_write(cpu, outputs[0], &first, 4) ? -1 : 0;
}

static int register_texture_descriptor(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, const uint32_t regs[16])
{
    struct nvn_object *descriptors = find_object(nvn, regs[0], TEXTURE_POOL);
    const uint32_t index = regs[1], view_address = regs[3];
    if (!descriptors || !descriptors->live || index >= descriptors->descriptor_count) return -1;

    const NVNtexture *native_texture = NULL;
    struct nvn_object *storage = NULL;
    if (regs[2]) {
        const struct nvn_object *texture = find_object(nvn, regs[2], TEXTURE);
        if (!texture || !texture->live) return -1;
        storage = texture->memory_pool;
        if (!storage || !storage->live || !storage->storage.backing) return -1;
        native_texture = texture->host;
    }

    _Alignas(uint64_t) NVNtextureView view = {0};
    if (view_address && (!native_texture || (view_address & 3) ||
                         dm_a32_cpu_read(cpu, view_address, &view, TEXTURE_VIEW_SIZE))) return -1;
    if (storage && !descriptors->texture_storage) {
        descriptors->texture_storage = calloc(descriptors->descriptor_count, sizeof *descriptors->texture_storage);
        if (!descriptors->texture_storage) return -1;
    }

    // Vulkan copies the texture and view, including the texture's backing
    // address. Only the backing pool is retained here. A queued job keeps its own
    // version of the slot, and finalizing a pool first drains the queue.
    ((NVNT_nvnTexturePoolRegisterTexture)nvn->native[TEXTURE_POOL_REGISTER])(
        descriptors->host, (int)index, native_texture, view_address ? &view : NULL);
    if (descriptors->texture_storage) {
        struct nvn_object *previous = descriptors->texture_storage[index];
        if (storage) ++storage->users;
        descriptors->texture_storage[index] = storage;
        if (previous) --previous->users;
    }
    return 0;
}

static void *resolve_shader_code(void *opaque, uint32_t address, uint32_t size, void **owner)
{
    struct dm_a32_nvn *nvn = opaque;
    for (struct nvn_object *pool = nvn->objects[MEMORY_POOL]; pool; pool = pool->next) {
        const struct pool_storage *storage = &pool->storage;
        if (!pool->live || !storage->backing || !(storage->flags & NVN_MEMORY_POOL_FLAGS_SHADER_CODE) ||
            address < storage->address)
            continue;
        const uint32_t offset = address - storage->address;
        if (offset >= storage->size || size > storage->size - offset) continue;
        *owner = pool;
        return (uint8_t *)storage->backing + offset;
    }
    return NULL;
}

static int set_program_shaders(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, uint32_t regs[16], int extended)
{
    struct nvn_object *program = find_object(nvn, regs[0], PROGRAM);
    const unsigned count = regs[1];
    if (!program || !program->live || program->users || count > 6) return -1;
    fprintf(stderr, "[aarch32] NVN shader set extended=%d count=%u\n", extended, count);
    struct dm_a32_nvn_shader_data *shaders = malloc(sizeof *shaders);
    if (!shaders) return -1;
    const int read = extended ?
        dm_a32_nvn_read_shader_data_ext(cpu, regs[2], count, resolve_shader_code, nvn, shaders) :
        dm_a32_nvn_read_shader_data(cpu, regs[2], count, resolve_shader_code, nvn, shaders);
    if (read) {
        free(shaders);
        return -1;
    }

    regs[0] = ((NVNT_nvnProgramSetShaders)nvn->native[PROGRAM_SET_SHADERS])(program->host, (int)count, shaders->stages);
    if (!regs[0]) {
        free(shaders);
        return 0;
    }
    extern void (*g_nvn_on_shader)(const uint8_t key[8], const void *control, uint64_t data, uint32_t ncode);
    if (g_nvn_on_shader) {
        for (unsigned i = 0; i < count; ++i) {
            uint8_t key[8];
            uint32_t control_size, code_size;
            if (!prog_key(program->host, i, key)) {
                if (extended) fprintf(stderr, "[aarch32] NVN extended shader %u/%u has no key\n", i, count);
                continue;
            }
            nvn_ctl_lens(shaders->stages[i].control, &control_size, &code_size);
            (void)control_size;
            fprintf(stderr, "[aarch32] NVN shader %u/%u ext=%d stage=%d key=%02x%02x%02x%02x%02x%02x%02x%02x\n",
                    i, count, extended, prog_stage(program->host, i),
                    key[0], key[1], key[2], key[3], key[4], key[5], key[6], key[7]);
            g_nvn_on_shader(key, shaders->stages[i].control, shaders->stages[i].data, code_size);
        }
    }
    // The native program can reread the bytes for diagnostics and fallback
    // hashing. Keep controls and the pinned code owners until replacement.
    release_shader_data(program);
    for (unsigned i = 0; i < count; ++i) {
        struct nvn_object *pool = shaders->owners[i];
        ++pool->users;
        if (pool->guest_address == 0xf02f4260)
            fprintf(stderr, "[aarch32] pool users + shader %u\n", pool->users);
    }
    if (count) program->shaders = shaders;
    else free(shaders);
    return 0;
}

// The title embeds these packed, pointer-free values at four-byte alignment.
// Reads into the union give native bitfields their required alignment.
union render_state {
    uint64_t alignment;
    NVNpolygonState polygon;
    NVNcolorState color;
    NVNchannelMaskState channels;
    NVNdepthStencilState depth_stencil;
    NVNblendState blend;
    NVNvertexAttribState attrib;
    NVNvertexStreamState stream;
    NVNmultisampleState multisample;
};
_Static_assert(sizeof(NVNpolygonState) == sizeof(poly_st) && sizeof(NVNcolorState) == sizeof(color_st) &&
               sizeof(NVNchannelMaskState) == sizeof(chmask_st) &&
               sizeof(NVNdepthStencilState) == sizeof(ds_st) && sizeof(NVNblendState) == sizeof(blend_st) &&
               sizeof(NVNvertexAttribState) == sizeof(va_st) && sizeof(NVNvertexStreamState) == sizeof(vs_st),
               "packed native state must fit the observed A32 objects");

static int set_render_state(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu,
                            enum nvn_entry entry, const uint32_t regs[16], size_t size)
{
    union render_state state;
    const uint32_t address = regs[0];
    if (!address || (address & 3) || !dm_a32_cpu_writable_span(cpu, address, size) ||
        dm_a32_cpu_read(cpu, address, &state, size)) return -1;

    void *native = nvn->native[entry];
    switch (entry) {
    case POLYGON_DEFAULTS:
        ((NVNT_nvnPolygonStateSetDefaults)native)(&state.polygon);
        break;
    case POLYGON_FRONT_FACE:
        ((NVNT_nvnPolygonStateSetFrontFace)native)(&state.polygon, (NVNfrontFace)regs[1]);
        break;
    case POLYGON_CULL_FACE:
        ((NVNT_nvnPolygonStateSetCullFace)native)(&state.polygon, (NVNface)regs[1]);
        break;
    case POLYGON_MODE:
        ((NVNT_nvnPolygonStateSetPolygonMode)native)(&state.polygon, (NVNpolygonMode)regs[1]);
        break;
    case POLYGON_OFFSET:
        if (regs[1] & ~(NVN_POLYGON_OFFSET_ENABLE_POINT | NVN_POLYGON_OFFSET_ENABLE_LINE |
                        NVN_POLYGON_OFFSET_ENABLE_FILL)) return -1;
        ((NVNT_nvnPolygonStateSetPolygonOffsetEnables)native)(&state.polygon, (int)regs[1]);
        break;
    case COLOR_DEFAULTS:
        ((NVNT_nvnColorStateSetDefaults)native)(&state.color);
        break;
    case COLOR_ALPHA_TEST:
        ((NVNT_nvnColorStateSetAlphaTest)native)(&state.color, (NVNalphaFunc)regs[1]);
        break;
    case COLOR_BLEND_ENABLE:
        ((NVNT_nvnColorStateSetBlendEnable)native)(&state.color, (int32_t)regs[1], regs[2]);
        break;
    case CHANNEL_MASK_DEFAULTS:
        ((NVNT_nvnChannelMaskStateSetDefaults)native)(&state.channels);
        break;
    case CHANNEL_MASK_SET: {
        uint8_t stack_args[2][4];
        const uint32_t stack = regs[13];
        if (!stack || (stack & 3) || dm_a32_cpu_read(cpu, stack, stack_args, sizeof stack_args)) return -1;
        ((NVNT_nvnChannelMaskStateSetChannelMask)native)(&state.channels, (int32_t)regs[1], regs[2], regs[3],
                                                          load_word(stack_args[0]), load_word(stack_args[1]));
        break;
    }
    case COLOR_LOGIC_OP:
        ((NVNT_nvnColorStateSetLogicOp)native)(&state.color, (NVNlogicOp)regs[1]);
        break;
    case DEPTH_STENCIL_DEFAULTS:
        ((NVNT_nvnDepthStencilStateSetDefaults)native)(&state.depth_stencil);
        break;
    case DEPTH_FUNC:
        ((NVNT_nvnDepthStencilStateSetDepthFunc)native)(&state.depth_stencil, (NVNdepthFunc)regs[1]);
        break;
    case DEPTH_WRITE_ENABLE:
        ((NVNT_nvnDepthStencilStateSetDepthWriteEnable)native)(&state.depth_stencil, regs[1]);
        break;
    case DEPTH_TEST_ENABLE:
        ((NVNT_nvnDepthStencilStateSetDepthTestEnable)native)(&state.depth_stencil, regs[1]);
        break;
    case STENCIL_OP: {
        uint8_t zpass[4];
        const uint32_t stack = regs[13];
        if (!stack || (stack & 3) || dm_a32_cpu_read(cpu, stack, zpass, sizeof zpass)) return -1;
        ((NVNT_nvnDepthStencilStateSetStencilOp)native)(&state.depth_stencil, (NVNface)regs[1],
                                                       (NVNstencilOp)regs[2], (NVNstencilOp)regs[3],
                                                       (NVNstencilOp)load_word(zpass));
        break;
    }
    case STENCIL_FUNC:
        ((NVNT_nvnDepthStencilStateSetStencilFunc)native)(&state.depth_stencil, (NVNface)regs[1], (NVNstencilFunc)regs[2]);
        break;
    case STENCIL_TEST_ENABLE:
        ((NVNT_nvnDepthStencilStateSetStencilTestEnable)native)(&state.depth_stencil, regs[1]);
        break;
    case BLEND_DEFAULTS:
        ((NVNT_nvnBlendStateSetDefaults)native)(&state.blend);
        break;
    case BLEND_TARGET:
        ((NVNT_nvnBlendStateSetBlendTarget)native)(&state.blend, (int32_t)regs[1]);
        break;
    case BLEND_FUNC: {
        uint8_t destination_alpha[4];
        const uint32_t stack = regs[13];
        if (!stack || (stack & 3) || dm_a32_cpu_read(cpu, stack, destination_alpha, sizeof destination_alpha)) return -1;
        ((NVNT_nvnBlendStateSetBlendFunc)native)(&state.blend, (NVNblendFunc)regs[1], (NVNblendFunc)regs[2],
                                                (NVNblendFunc)regs[3], (NVNblendFunc)load_word(destination_alpha));
        break;
    }
    case BLEND_EQUATION:
        ((NVNT_nvnBlendStateSetBlendEquation)native)(&state.blend, (NVNblendEquation)regs[1],
                                                     (NVNblendEquation)regs[2]);
        break;
    case BLEND_ADVANCED_MODE:
        ((NVNT_nvnBlendStateSetAdvancedMode)native)(&state.blend, (NVNblendAdvancedMode)regs[1]);
        break;
    case BLEND_ADVANCED_OVERLAP:
        ((NVNT_nvnBlendStateSetAdvancedOverlap)native)(&state.blend, (NVNblendAdvancedOverlap)regs[1]);
        break;
    case BLEND_ADVANCED_PREMULTIPLIED:
        ((NVNT_nvnBlendStateSetAdvancedPremultipliedSrc)native)(&state.blend, regs[1]);
        break;
    case BLEND_ADVANCED_NORMALIZED:
        ((NVNT_nvnBlendStateSetAdvancedNormalizedDst)native)(&state.blend, regs[1]);
        break;
    case VERTEX_STREAM_DEFAULTS:
        ((NVNT_nvnVertexStreamStateSetDefaults)native)(&state.stream);
        break;
    case VERTEX_STREAM_STRIDE:
        ((NVNT_nvnVertexStreamStateSetStride)native)(&state.stream, (int32_t)regs[1]);
        break;
    case VERTEX_STREAM_DIVISOR:
        ((NVNT_nvnVertexStreamStateSetDivisor)native)(&state.stream, (int32_t)regs[1]);
        break;
    case VERTEX_ATTRIB_DEFAULTS:
        ((NVNT_nvnVertexAttribStateSetDefaults)native)(&state.attrib);
        break;
    case VERTEX_ATTRIB_FORMAT:
        ((NVNT_nvnVertexAttribStateSetFormat)native)(&state.attrib, (NVNformat)regs[1], (int32_t)regs[2]);
        break;
    case MULTISAMPLE_DEFAULTS:
        ((NVNT_nvnMultisampleStateSetDefaults)native)(&state.multisample);
        break;
    case MULTISAMPLE_ENABLE:
        ((NVNT_nvnMultisampleStateSetMultisampleEnable)native)(&state.multisample, regs[1]);
        break;
    case MULTISAMPLE_SAMPLES:
        if (regs[1] > 16) return -1;
        ((NVNT_nvnMultisampleStateSetSamples)native)(&state.multisample, (int)regs[1]);
        break;
    case MULTISAMPLE_ALPHA_TO_COVERAGE:
        ((NVNT_nvnMultisampleStateSetAlphaToCoverageEnable)native)(&state.multisample, regs[1]);
        break;
    case VERTEX_ATTRIB_STREAM:
        ((NVNT_nvnVertexAttribStateSetStreamIndex)native)(&state.attrib, (int32_t)regs[1]);
        break;
    default: return -1;
    }
    return dm_a32_cpu_write(cpu, address, &state, size);
}

static int bind_render_state(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu,
                             enum nvn_entry entry, const uint32_t regs[16], size_t size)
{
    const struct nvn_object *command = find_object(nvn, regs[0], COMMAND_BUFFER);
    const uint32_t address = regs[1];
    union render_state state;
    if (!command || !command->live || !command->recording || !address || (address & 3) ||
        dm_a32_cpu_read(cpu, address, &state, size)) return -1;

    void *native = nvn->native[entry];
    switch (entry) {
    case COMMAND_BIND_POLYGON: ((NVNT_nvnCommandBufferBindPolygonState)native)(command->host, &state.polygon); break;
    case COMMAND_BIND_COLOR: ((NVNT_nvnCommandBufferBindColorState)native)(command->host, &state.color); break;
    case COMMAND_BIND_CHANNEL_MASK: ((NVNT_nvnCommandBufferBindChannelMaskState)native)(command->host, &state.channels); break;
    case COMMAND_BIND_DEPTH_STENCIL: ((NVNT_nvnCommandBufferBindDepthStencilState)native)(command->host, &state.depth_stencil); break;
    case COMMAND_BIND_BLEND: ((NVNT_nvnCommandBufferBindBlendState)native)(command->host, &state.blend); break;
    case COMMAND_BIND_MULTISAMPLE: ((NVNT_nvnCommandBufferBindMultisampleState)native)(command->host, &state.multisample); break;
    default: return -1;
    }
    return 0;
}

static int set_window_textures(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, const uint32_t regs[16])
{
    struct nvn_object *builder = find_object(nvn, regs[0], WINDOW_BUILDER);
    const unsigned count = regs[1];
    const uint32_t address = regs[2];
    uint8_t addrs[MAX_WINDOW_TEXTURES][4];
    if (!builder || !builder->live || !count || count > MAX_WINDOW_TEXTURES || !address || (address & 3) ||
        dm_a32_cpu_read(cpu, address, addrs, count * sizeof addrs[0]))
        return -1;

    struct swapchain_references swapchain = {.count = count};
    for (unsigned i = 0; i < count; ++i) {
        struct nvn_object *texture = find_object(nvn, load_word(addrs[i]), TEXTURE);
        if (!texture || !texture->live) return -1;
        swapchain.texture[i] = texture;
        swapchain.generation[i] = texture->texture_generation;
    }
    builder->swapchain = swapchain;
    return 0;
}

static int initialize_window(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, uint32_t regs[16])
{
    struct nvn_object *builder = find_object(nvn, regs[1], WINDOW_BUILDER);
    if (!builder || !builder->live || !builder->swapchain.count || !builder->native_window_handle ||
        builder->native_window_handle != nvn->window_handle || !nvn->window)
        return -1;
    NVNtexture *textures[MAX_WINDOW_TEXTURES] = {0};
    for (unsigned i = 0; i < builder->swapchain.count; ++i) {
        struct nvn_object *texture = builder->swapchain.texture[i];
        if (!texture->live || texture->texture_generation != builder->swapchain.generation[i]) return -1;
        textures[i] = texture->host;
    }
    struct nvn_object *window = ensure_object(nvn, cpu, regs[0], WINDOW);
    if (!window || window->live) return -1;

    // The native builder copies the textures. Clear those narrow-lived
    // references as soon as the initialized window owns its own copy.
    NVNT_nvnWindowBuilderSetNativeWindow set_window =
        (NVNT_nvnWindowBuilderSetNativeWindow)nvn->native[WINDOW_BUILDER_NATIVE_WINDOW];
    NVNT_nvnWindowBuilderSetTextures set_textures = (NVNT_nvnWindowBuilderSetTextures)nvn->native[WINDOW_BUILDER_TEXTURES];
    set_window(builder->host, nvn->window);
    set_textures(builder->host, (int)builder->swapchain.count, textures);
    regs[0] = ((NVNT_nvnWindowInitialize)nvn->native[WINDOW_INITIALIZE])(window->host, builder->host);
    NVNtexture *empty[MAX_WINDOW_TEXTURES] = {0};
    set_textures(builder->host, MAX_WINDOW_TEXTURES, empty);
    set_textures(builder->host, 0, NULL);
    set_window(builder->host, NULL);
    if (regs[0]) {
        window->swapchain = builder->swapchain;
        window->live = 1;
        for (unsigned i = 0; i < window->swapchain.count; ++i)
            ++window->swapchain.texture[i]->users;
    }
    return 0;
}

static int acquire_window_texture(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu,
                                  enum nvn_entry entry, uint32_t regs[16])
{
    const int queued = entry == QUEUE_ACQUIRE;
    struct nvn_object *window = find_object(nvn, regs[queued ? 1 : 0], WINDOW);
    const uint32_t output = regs[2];
    if (!window || !window->live || !output || (output & 3) ||
        !dm_a32_cpu_writable_span(cpu, output, sizeof(uint32_t))) return -1;

    int index = -1;
    uint32_t result;
    if (queued) {
        NVNqueue *queue = live_object(nvn, regs[0], QUEUE);
        if (!queue) return -1;
        result = (uint32_t)((NVNT_nvnQueueAcquireTexture)nvn->native[entry])(queue, window->host, &index);
    } else {
        struct nvn_object *sync = find_object(nvn, regs[1], SYNC);
        if (regs[1] && (!sync || !sync->live)) return -1;
        result = (uint32_t)((NVNT_nvnWindowAcquireTexture)nvn->native[entry])(
            window->host, sync ? sync->host : NULL, &index);
        // An acquire puts its own fence in this sync, replacing its last queue fence.
        if (!result && sync) sync->fence_submit = 0;
    }
    if (!result &&
        (index < 0 || (unsigned)index >= window->swapchain.count ||
         write_word(cpu, output, (uint32_t)index))) return -1;
    regs[0] = result;
    return 0;
}

static float a32_float(uint32_t bits)
{
    float value;
    _Static_assert(sizeof value == sizeof bits, "guest VFP registers contain binary32 words");
    memcpy(&value, &bits, sizeof value);
    return value;
}

static int sampler_builder_call(struct dm_a32_nvn *nvn, enum nvn_entry entry,
                                const uint32_t regs[16], const uint32_t fp_regs[64])
{
    NVNsamplerBuilder *builder = live_object(nvn, regs[0], SAMPLER_BUILDER);
    if (!builder) return -1;
    void *native = nvn->native[entry];
    switch (entry) {
    case SAMPLER_BUILDER_WRAP:
        ((NVNT_nvnSamplerBuilderSetWrapMode)native)(builder, (NVNwrapMode)regs[1], (NVNwrapMode)regs[2], (NVNwrapMode)regs[3]);
        return 0;
    case SAMPLER_BUILDER_FILTER:
        ((NVNT_nvnSamplerBuilderSetMinMagFilter)native)(builder, (NVNminFilter)regs[1], (NVNmagFilter)regs[2]);
        return 0;
    case SAMPLER_BUILDER_COMPARE:
        ((NVNT_nvnSamplerBuilderSetCompare)native)(builder, (NVNcompareMode)regs[1], (NVNcompareFunc)regs[2]);
        return 0;
    case SAMPLER_BUILDER_BORDER_COLOR:
    case SAMPLER_BUILDER_BORDER_COLOR_I:
    case SAMPLER_BUILDER_BORDER_COLOR_UI: {
        uint32_t color[4];
        if (!regs[1] || (regs[1] & 3) || dm_a32_cpu_read(nvn->cpu, regs[1], color, sizeof color))
            return -1;
        if (entry == SAMPLER_BUILDER_BORDER_COLOR) {
            for (unsigned i = 0; i < 4; ++i)
                if (!isfinite(a32_float(color[i]))) return -1;
            ((NVNT_nvnSamplerBuilderSetBorderColor)native)(builder, (const float *)color);
        } else if (entry == SAMPLER_BUILDER_BORDER_COLOR_I)
            ((NVNT_nvnSamplerBuilderSetBorderColori)native)(builder, (const int *)color);
        else
            ((NVNT_nvnSamplerBuilderSetBorderColorui)native)(builder, color);
        return 0;
    }
    case SAMPLER_BUILDER_REDUCTION:
        ((NVNT_nvnSamplerBuilderSetReductionFilter)native)(builder, (NVNsamplerReduction)regs[1]);
        return 0;
    case SAMPLER_BUILDER_ANISOTROPY:
    case SAMPLER_BUILDER_LOD_BIAS: {
        if (!fp_regs) return -1;
        const float value = a32_float(fp_regs[0]);
        if (!isfinite(value)) return -1;
        if (entry == SAMPLER_BUILDER_ANISOTROPY) ((NVNT_nvnSamplerBuilderSetMaxAnisotropy)native)(builder, value);
        else ((NVNT_nvnSamplerBuilderSetLodBias)native)(builder, value);
        return 0;
    }
    case SAMPLER_BUILDER_LOD_CLAMP: {
        if (!fp_regs) return -1;
        const float lo = a32_float(fp_regs[0]), hi = a32_float(fp_regs[1]);
        if (!isfinite(lo) || !isfinite(hi) || lo > hi) return -1;
        ((NVNT_nvnSamplerBuilderSetLodClamp)native)(builder, lo, hi);
        return 0;
    }
    default: return -1;
    }
}

static int call_native(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu,
                       enum nvn_entry entry, uint32_t regs[16], const uint32_t fp_regs[64])
{
    void *native = nvn->native[entry];
    struct nvn_object *object;
    const void *builder;
    void *queue, *sync, *device;
    switch (entry) {
    case GET_PROC_ADDRESS: {
        // The SDK resolves its table both before and after DeviceInitialize.
        // The lookup is independent of the device, as on the native backend.
        char name[128];
        if (read_name(cpu, regs[1], name, sizeof name)) return -1;
        regs[0] = dm_a32_nvn_lookup(nvn, name);
        if (!regs[0] || nvn->trace)
            fprintf(stderr, "[aarch32] NVN lookup %s -> %#" PRIx32 "\n", name, regs[0]);
        return 0;
    }
    case DEVICE_GET_INTEGER: return device_get_integer(nvn, cpu, regs);
    case DEVICE_SET_DEBUG_LABEL: {
        char label[256];
        return live_object(nvn, regs[0], DEVICE) && !read_name(cpu, regs[1], label, sizeof label) ? 0 : -1;
    }
    case DEVICE_SET_WINDOW_ORIGIN:
        device = live_object(nvn, regs[0], DEVICE);
        if (!device || regs[1] > NVN_WINDOW_ORIGIN_MODE_UPPER_LEFT) return -1;
        ((NVNT_nvnDeviceSetWindowOriginMode)native)(device, (NVNwindowOriginMode)regs[1]);
        return 0;
    case DEVICE_SET_DEPTH_MODE:
        device = live_object(nvn, regs[0], DEVICE);
        if (!device || regs[1] > NVN_DEPTH_MODE_NEAR_IS_ZERO) return -1;
        ((NVNT_nvnDeviceSetDepthMode)native)(device, (NVNdepthMode)regs[1]);
        return 0;
    case DEVICE_FAST_CLEAR_COLOR: {
        float color[4];
        device = live_object(nvn, regs[0], DEVICE);
        if (!device || !regs[1] || (regs[1] & 3) ||
            dm_a32_cpu_read(cpu, regs[1], color, sizeof color)) return -1;
        regs[0] = ((NVNT_nvnDeviceRegisterFastClearColor)native)(device, color, (NVNformat)regs[2]);
        return 0;
    }
    case DEVICE_FAST_CLEAR_DEPTH:
        device = live_object(nvn, regs[0], DEVICE);
        if (!device || !fp_regs || !isfinite(a32_float(fp_regs[0]))) return -1;
        regs[0] = ((NVNT_nvnDeviceRegisterFastClearDepth)native)(device, a32_float(fp_regs[0]));
        return 0;
    case DEVICE_GET_TIMESTAMP: {
        NVNcounterData data;
        device = live_object(nvn, regs[0], DEVICE);
        if (!device || !regs[1] || (regs[1] & 7) ||
            dm_a32_cpu_read(cpu, regs[1], &data, sizeof data)) return -1;
        const uint64_t result = ((NVNT_nvnDeviceGetTimestampInNanoseconds)native)(device, &data);
        regs[0] = (uint32_t)result;
        regs[1] = (uint32_t)(result >> 32);
        return 0;
    }
    case DEVICE_GET_TEXTURE_HANDLE: {
        device = live_object(nvn, regs[0], DEVICE);
        const uint32_t texture_id = regs[1], sampler_id = regs[2];
        if (!device || texture_id >= (UINT32_C(1) << 20) || sampler_id > INT32_MAX) return -1;
        const NVNtextureHandle handle = ((NVNT_nvnDeviceGetTextureHandle)native)(
            device, (int)texture_id, (int)sampler_id);
        regs[0] = (uint32_t)handle;
        regs[1] = (uint32_t)(handle >> 32);
        return 0;
    }
    case DEVICE_BUILDER_DEFAULTS:
        object = ensure_object(nvn, cpu, regs[0], DEVICE_BUILDER);
        if (!object) return -1;
        ((NVNT_nvnDeviceBuilderSetDefaults)native)(object->host);
        object->live = 1;
        return 0;
    case DEVICE_BUILDER_FLAGS: {
        NVNdeviceBuilder *b = live_object(nvn, regs[0], DEVICE_BUILDER);
        if (!b) return -1;
        ((NVNT_nvnDeviceBuilderSetFlags)native)(b, (int32_t)regs[1]);
        return 0;
    }
    case DEVICE_INITIALIZE:
        builder = live_object(nvn, regs[1], DEVICE_BUILDER);
        if (!builder) return -1;
        object = ensure_object(nvn, cpu, regs[0], DEVICE);
        if (!object || object->live) return -1;
        regs[0] = ((NVNT_nvnDeviceInitialize)native)(object->host, builder);
        object->live = regs[0] != 0;
        return 0;
    case QUEUE_BUILDER_DEVICE:
        device = live_object(nvn, regs[1], DEVICE);
        if (!device) return -1;
        object = ensure_object(nvn, cpu, regs[0], QUEUE_BUILDER);
        if (!object) return -1;
        ((NVNT_nvnQueueBuilderSetDevice)native)(object->host, device);
        object->live = 1;
        return 0;
    case QUEUE_BUILDER_DEFAULTS:
        object = ensure_object(nvn, cpu, regs[0], QUEUE_BUILDER);
        if (!object) return -1;
        ((NVNT_nvnQueueBuilderSetDefaults)native)(object->host);
        object->live = 1;
        return 0;
    case QUEUE_BUILDER_FLAGS:
        builder = live_object(nvn, regs[0], QUEUE_BUILDER);
        if (!builder) return -1;
        ((NVNT_nvnQueueBuilderSetFlags)native)((void *)builder, (int32_t)regs[1]);
        return 0;
    case QUEUE_BUILDER_COMMAND_SIZE:
    case QUEUE_BUILDER_COMPUTE_SIZE:
    case QUEUE_BUILDER_CONTROL_SIZE:
        builder = live_object(nvn, regs[0], QUEUE_BUILDER);
        if (!builder) return -1;
        if (entry == QUEUE_BUILDER_COMMAND_SIZE)
            ((NVNT_nvnQueueBuilderSetCommandMemorySize)native)((void *)builder, regs[1]);
        else if (entry == QUEUE_BUILDER_COMPUTE_SIZE)
            ((NVNT_nvnQueueBuilderSetComputeMemorySize)native)((void *)builder, regs[1]);
        else
            ((NVNT_nvnQueueBuilderSetControlMemorySize)native)((void *)builder, regs[1]);
        return 0;
    case QUEUE_BUILDER_MEMORY_SIZE:
        builder = live_object(nvn, regs[0], QUEUE_BUILDER);
        if (!builder) return -1;
        regs[0] = ((NVNT_nvnQueueBuilderGetQueueMemorySize)native)(builder);
        return 0;
    case QUEUE_BUILDER_MEMORY: {
        builder = live_object(nvn, regs[0], QUEUE_BUILDER);
        void *memory = regs[1] && regs[2] ? dm_a32_cpu_writable_span(cpu, regs[1], regs[2]) : NULL;
        if (!builder || !memory) return -1;
        ((NVNT_nvnQueueBuilderSetQueueMemory)native)((void *)builder, memory, regs[2]);
        return 0;
    }
    case QUEUE_INITIALIZE:
        builder = live_object(nvn, regs[1], QUEUE_BUILDER);
        if (!builder) return -1;
        object = ensure_object(nvn, cpu, regs[0], QUEUE);
        if (!object || object->live) return -1;
        regs[0] = ((NVNT_nvnQueueInitialize)native)(object->host, builder);
        object->live = regs[0] != 0;
        return 0;
    case SYNC_INITIALIZE:
        device = live_object(nvn, regs[1], DEVICE);
        if (!device) return -1;
        object = ensure_object(nvn, cpu, regs[0], SYNC);
        if (!object || object->live) return -1;
        regs[0] = ((NVNT_nvnSyncInitialize)native)(object->host, device);
        object->live = regs[0] != 0;
        object->fence_submit = 0;
        return 0;
    case QUEUE_FENCE_SYNC:
        queue = live_object(nvn, regs[0], QUEUE);
        object = find_object(nvn, regs[1], SYNC);
        if (!queue || !object || !object->live) return -1;
        ((NVNT_nvnQueueFenceSync)native)(queue, object->host, (NVNsyncCondition)regs[2], (int32_t)regs[3]);
        object->fence_submit = nvn->last_submit;
        return 0;
    case QUEUE_WAIT_SYNC:
        queue = live_object(nvn, regs[0], QUEUE);
        sync = live_object(nvn, regs[1], SYNC);
        if (!queue || !sync) return -1;
        regs[0] = ((NVNT_nvnQueueWaitSync)native)(queue, sync);
        return 0;
    case SYNC_WAIT:
        object = find_object(nvn, regs[0], SYNC);
        if (!object || !object->live) return -1;
        regs[0] = (uint32_t)((NVNT_nvnSyncWait)native)(object->host, regs[2] | (uint64_t)regs[3] << 32);
        if ((regs[0] == NVN_SYNC_WAIT_RESULT_ALREADY_SIGNALED ||
             regs[0] == NVN_SYNC_WAIT_RESULT_CONDITION_SATISFIED) &&
            object->fence_submit > nvn->completed_submit) {
            nvn->completed_submit = object->fence_submit;
            retire_completed_records(nvn);
        }
        return 0;
    case QUEUE_FLUSH:
        queue = live_object(nvn, regs[0], QUEUE);
        if (!queue) return -1;
        ((NVNT_nvnQueueFlush)native)(queue);
        return 0;
    case COMMAND_BUFFER_INITIALIZE:
        device = live_object(nvn, regs[1], DEVICE);
        if (!device) return -1;
        object = ensure_object(nvn, cpu, regs[0], COMMAND_BUFFER);
        if (!object || object->live || object->command_generation == UINT64_MAX) return -1;
        regs[0] = ((NVNT_nvnCommandBufferInitialize)native)(object->host, device);
        object->live = regs[0] != 0;
        if (object->live) ++object->command_generation;
        return 0;
    case MEMORY_POOL_BUILDER_DEFAULTS:
        object = ensure_object(nvn, cpu, regs[0], MEMORY_POOL_BUILDER);
        if (!object) return -1;
        ((NVNT_nvnMemoryPoolBuilderSetDefaults)native)(object->host);
        object->storage = (struct pool_storage){0};
        object->live = 1;
        return 0;
    case MEMORY_POOL_BUILDER_DEVICE:
        // Before or after SetDefaults, as for the other builders (Valkyria Chronicles sets the device first).
        device = live_object(nvn, regs[1], DEVICE);
        if (!device) return -1;
        object = ensure_object(nvn, cpu, regs[0], MEMORY_POOL_BUILDER);
        if (!object) return -1;
        ((NVNT_nvnMemoryPoolBuilderSetDevice)native)(object->host, device);
        object->live = 1;
        return 0;
    case MEMORY_POOL_BUILDER_FLAGS:
        object = find_object(nvn, regs[0], MEMORY_POOL_BUILDER);
        if (!object || !object->live || !physical_pool_flags(regs[1])) return -1;
        ((NVNT_nvnMemoryPoolBuilderSetFlags)native)(object->host, (int32_t)regs[1]);
        object->storage.flags = regs[1];
        return 0;
    case MEMORY_POOL_BUILDER_STORAGE:
        object = find_object(nvn, regs[0], MEMORY_POOL_BUILDER);
        if (!object || !object->live || !regs[1] || !regs[2] || ((regs[1] | regs[2]) & 0xfff) ||
            !dm_a32_cpu_writable_span(cpu, regs[1], regs[2])) return -1;
        object->storage.address = regs[1];
        object->storage.size = regs[2];
        return 0;
    case MEMORY_POOL_INITIALIZE: return initialize_pool(nvn, cpu, regs);
    case MEMORY_POOL_DEBUG_LABEL: {
        NVNmemoryPool *pool = live_object(nvn, regs[0], MEMORY_POOL);
        char label[256];
        if (!pool || (regs[1] && read_name(cpu, regs[1], label, sizeof label))) return -1;
        ((NVNT_nvnMemoryPoolSetDebugLabel)native)(pool, regs[1] ? label : NULL);
        return 0;
    }
    case MEMORY_POOL_GET_BUFFER_ADDRESS: {
        struct nvn_object *pool = find_object(nvn, regs[0], MEMORY_POOL);
        if (!pool || !pool->live) return -1;
        const NVNbufferAddress address = ((NVNT_nvnMemoryPoolGetBufferAddress)native)(pool->host);
        if (address != (uintptr_t)pool->storage.backing) return -1;
        regs[0] = pool->storage.address;
        regs[1] = 0;
        return 0;
    }
    case MEMORY_POOL_FINALIZE:
        object = find_object(nvn, regs[0], MEMORY_POOL);
        if (!object || !object->live) return -1;
        if (object->users && snapshot_shader_pool(nvn, object)) return -1;
        // A slot nothing draws with may outlive its texture and the memory: Ni no Kuni frees a pool that slot 8246 still names, on the way to its title.
        for (struct nvn_object *descriptors = nvn->objects[TEXTURE_POOL]; object->users && descriptors; descriptors = descriptors->next)
            if (descriptors->live) clear_texture_descriptors(nvn, descriptors, object);
        if (object->users && !has_tracked_pool_users(nvn, object)) {
            for (struct nvn_object *builder = nvn->objects[TEXTURE_BUILDER]; builder; builder = builder->next)
                if (builder->memory_pool == object) builder->memory_pool = NULL;
            for (struct nvn_object *builder = nvn->objects[BUFFER_BUILDER]; builder; builder = builder->next)
                if (builder->memory_pool == object) builder->memory_pool = NULL;
            object->users = 0;
        }
        if (object->users) {
            fprintf(stderr, "[aarch32] NVN memory pool %#" PRIx32 " still has %u live users\n",
                    regs[0], object->users);
            describe_pool_users(nvn, object);
            return -1;
        }
        finalize_pool(nvn, object);
        return 0;
    case TEXTURE_POOL_INITIALIZE:
    case SAMPLER_POOL_INITIALIZE:
        return initialize_descriptor_pool(nvn, cpu, entry, regs);
    case TEXTURE_POOL_REGISTER:
        return register_texture_descriptor(nvn, cpu, regs);
    case TEXTURE_POOL_FINALIZE:
    case SAMPLER_POOL_FINALIZE:
        object = find_object(nvn, regs[0], entry == TEXTURE_POOL_FINALIZE ? TEXTURE_POOL : SAMPLER_POOL);
        if (!object || !object->live || object->users) return -1;
        finalize_descriptor_pool(nvn, object);
        return 0;
    case TEXTURE_BUILDER_DEVICE:
        device = live_object(nvn, regs[1], DEVICE);
        if (!device) return -1;
        object = ensure_object(nvn, cpu, regs[0], TEXTURE_BUILDER);
        if (!object) return -1;
        ((NVNT_nvnTextureBuilderSetDevice)native)(object->host, device);
        object->live = 1;
        return 0;
    case TEXTURE_BUILDER_DEFAULTS:
        object = ensure_object(nvn, cpu, regs[0], TEXTURE_BUILDER);
        if (!object) return -1;
        ((NVNT_nvnTextureBuilderSetDefaults)native)(object->host);
        object->memory_pool = NULL;
        object->live = 1;
        return 0;
    case TEXTURE_BUILDER_TARGET:
    case TEXTURE_BUILDER_WIDTH:
    case TEXTURE_BUILDER_HEIGHT:
    case TEXTURE_BUILDER_DEPTH:
    case TEXTURE_BUILDER_SIZE_1D:
    case TEXTURE_BUILDER_SIZE_2D:
    case TEXTURE_BUILDER_SIZE_3D:
    case TEXTURE_BUILDER_LEVELS:
    case TEXTURE_BUILDER_FORMAT:
    case TEXTURE_BUILDER_SAMPLES:
    case TEXTURE_BUILDER_FLAGS:
    case TEXTURE_BUILDER_DEPTH_STENCIL:
    case TEXTURE_BUILDER_STORAGE_ALIGNMENT:
    case TEXTURE_BUILDER_STORAGE_SIZE:
    case TEXTURE_BUILDER_STORAGE:
    case TEXTURE_BUILDER_STRIDE:
    case TEXTURE_BUILDER_PACKAGED_DATA:
    case TEXTURE_BUILDER_PACKAGED_LAYOUT:
    case TEXTURE_BUILDER_GL_TEXTURE_NAME:
        return texture_builder_call(nvn, entry, regs);
    case TEXTURE_BUILDER_SWIZZLE: {
        NVNtextureBuilder *texture_builder = live_object(nvn, regs[0], TEXTURE_BUILDER);
        const uint32_t stack = regs[13];
        uint8_t alpha[4];
        if (!texture_builder || !stack || (stack & 3) || dm_a32_cpu_read(cpu, stack, alpha, sizeof alpha)) return -1;
        const uint32_t a = load_word(alpha);
        if ((regs[1] > NVN_TEXTURE_SWIZZLE_A) || (regs[2] > NVN_TEXTURE_SWIZZLE_A) ||
            (regs[3] > NVN_TEXTURE_SWIZZLE_A) || a > NVN_TEXTURE_SWIZZLE_A) return -1;
        ((NVNT_nvnTextureBuilderSetSwizzle)native)(texture_builder, (NVNtextureSwizzle)regs[1],
                                                  (NVNtextureSwizzle)regs[2], (NVNtextureSwizzle)regs[3],
                                                  (NVNtextureSwizzle)a);
        return 0;
    }
    case TEXTURE_INITIALIZE: return initialize_texture(nvn, cpu, regs);
    case TEXTURE_DEBUG_LABEL: {
        NVNtexture *texture = live_object(nvn, regs[0], TEXTURE);
        char label[256];
        if (!texture || (regs[1] && read_name(cpu, regs[1], label, sizeof label))) return -1;
        ((NVNT_nvnTextureSetDebugLabel)native)(texture, regs[1] ? label : NULL);
        return 0;
    }
    case TEXTURE_FINALIZE:
        object = find_object(nvn, regs[0], TEXTURE);
        if (!object || !object->live || object->users) return -1;
        finalize_texture(nvn, object);
        return 0;
    case TEXTURE_GET_LEVELS:
    case TEXTURE_GET_FORMAT:
    case TEXTURE_GET_WIDTH:
    case TEXTURE_GET_HEIGHT:
    case TEXTURE_GET_DEPTH:
    case TEXTURE_GET_TARGET: {
        const NVNtexture *texture = live_object(nvn, regs[0], TEXTURE);
        if (!texture) return -1;
        regs[0] = entry == TEXTURE_GET_TARGET ? (uint32_t)((NVNT_nvnTextureGetTarget)native)(texture)
            : entry == TEXTURE_GET_FORMAT
            ? (uint32_t)((NVNT_nvnTextureGetFormat)native)(texture)
            : (uint32_t)((NVNT_nvnTextureGetLevels)native)(texture);  // The other four getters return int.
        return 0;
    }
    case TEXTURE_VIEW_DEFAULTS:
    case TEXTURE_VIEW_LEVELS:
    case TEXTURE_VIEW_FORMAT:
    case TEXTURE_VIEW_TARGET:
    case TEXTURE_VIEW_DEPTH_STENCIL:
    case TEXTURE_VIEW_LAYERS:
    case TEXTURE_VIEW_SWIZZLE:
        return set_texture_view(nvn, cpu, entry, regs);
    case TEXTURE_VIEW_GET_LAYERS:
    case TEXTURE_VIEW_GET_LEVELS:
    case TEXTURE_VIEW_GET_TARGET:
        return get_texture_view(nvn, cpu, entry, regs);
    case WINDOW_BUILDER_DEVICE:
        device = live_object(nvn, regs[1], DEVICE);
        if (!device) return -1;
        object = ensure_object(nvn, cpu, regs[0], WINDOW_BUILDER);
        if (!object) return -1;
        ((NVNT_nvnWindowBuilderSetDevice)native)(object->host, device);
        object->live = 1;
        return 0;
    case WINDOW_BUILDER_DEFAULTS:
        object = ensure_object(nvn, cpu, regs[0], WINDOW_BUILDER);
        if (!object) return -1;
        ((NVNT_nvnWindowBuilderSetDefaults)native)(object->host);
        object->swapchain = (struct swapchain_references){0};
        object->native_window_handle = 0;
        object->live = 1;
        return 0;
    case WINDOW_BUILDER_PRESENT_INTERVAL:
        object = find_object(nvn, regs[0], WINDOW_BUILDER);
        if (!object || !object->live || regs[1] > 4) return -1;
        ((NVNT_nvnWindowBuilderSetPresentInterval)native)(object->host, (int)regs[1]);
        return 0;
    case WINDOW_BUILDER_NATIVE_WINDOW:
        object = find_object(nvn, regs[0], WINDOW_BUILDER);
        if (!object || !object->live || !regs[1] || regs[1] != nvn->window_handle || !nvn->window) return -1;
        object->native_window_handle = regs[1];
        return 0;
    case WINDOW_BUILDER_TEXTURES: return set_window_textures(nvn, cpu, regs);
    case WINDOW_INITIALIZE: return initialize_window(nvn, cpu, regs);
    case WINDOW_FINALIZE:
        object = find_object(nvn, regs[0], WINDOW);
        if (!object || !object->live) return -1;
        finalize_window(nvn, object);
        return 0;
    case WINDOW_CROP: {
        NVNwindow *window = live_object(nvn, regs[0], WINDOW);
        uint8_t height[4];
        const uint32_t stack = regs[13];
        if (!window || !stack || (stack & 3) || dm_a32_cpu_read(cpu, stack, height, sizeof height)) return -1;
        ((NVNT_nvnWindowSetCrop)native)(window, (int32_t)regs[1], (int32_t)regs[2], (int32_t)regs[3], (int32_t)load_word(height));
        return 0;
    }
    case WINDOW_PRESENT_INTERVAL: {
        NVNwindow *window = live_object(nvn, regs[0], WINDOW);
        if (!window) return -1;
        ((NVNT_nvnWindowSetPresentInterval)native)(window, (int32_t)regs[1]);
        return 0;
    }
    case WINDOW_GET_PRESENT_INTERVAL: {
        const NVNwindow *window = live_object(nvn, regs[0], WINDOW);
        if (!window) return -1;
        regs[0] = (uint32_t)((NVNT_nvnWindowGetPresentInterval)native)(window);
        return 0;
    }
    case WINDOW_ACQUIRE:
    case QUEUE_ACQUIRE:
        return acquire_window_texture(nvn, cpu, entry, regs);
    case QUEUE_PRESENT: {
        struct nvn_object *present_queue = find_object(nvn, regs[0], QUEUE);
        struct nvn_object *window = find_object(nvn, regs[1], WINDOW);
        if (!present_queue || !present_queue->live || !window || !window->live ||
            regs[2] >= window->swapchain.count) return -1;
        ((NVNT_nvnQueuePresentTexture)native)(present_queue->host, window->host, (int)regs[2]);
        present_queue->submitted = 1;
        dm_a32_presented();
        return 0;
    }
    case MEMORY_POOL_MAP: {
        struct nvn_object *pool = find_object(nvn, regs[0], MEMORY_POOL);
        if (!pool || !pool->live) return -1;
        const void *mapped = ((NVNT_nvnMemoryPoolMap)native)(pool->host);
        if (mapped && (mapped != pool->storage.backing || (pool->storage.flags & NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS)))
            return -1;
        regs[0] = mapped ? pool->storage.address : 0;
        return 0;
    }
    case POLYGON_DEFAULTS:
    case POLYGON_FRONT_FACE:
    case POLYGON_CULL_FACE:
    case POLYGON_MODE:
    case POLYGON_OFFSET:
    case COLOR_DEFAULTS:
    case COLOR_ALPHA_TEST:
    case COLOR_BLEND_ENABLE:
    case CHANNEL_MASK_DEFAULTS:
    case CHANNEL_MASK_SET:
    case VERTEX_ATTRIB_DEFAULTS:
    case VERTEX_ATTRIB_FORMAT:
    case VERTEX_ATTRIB_STREAM:
        return set_render_state(nvn, cpu, entry, regs, sizeof(uint32_t));
    case DEPTH_STENCIL_DEFAULTS:
    case DEPTH_FUNC:
    case DEPTH_WRITE_ENABLE:
    case DEPTH_TEST_ENABLE:
    case STENCIL_OP:
    case STENCIL_FUNC:
    case STENCIL_TEST_ENABLE:
    case BLEND_DEFAULTS:
    case BLEND_TARGET:
    case BLEND_FUNC:
    case BLEND_EQUATION:
    case BLEND_ADVANCED_MODE:
    case BLEND_ADVANCED_OVERLAP:
    case BLEND_ADVANCED_PREMULTIPLIED:
    case BLEND_ADVANCED_NORMALIZED:
    case COLOR_LOGIC_OP:
    case VERTEX_STREAM_DEFAULTS:
    case VERTEX_STREAM_STRIDE:
    case VERTEX_STREAM_DIVISOR:
        return set_render_state(nvn, cpu, entry, regs, sizeof(uint64_t));
    case MULTISAMPLE_DEFAULTS:
    case MULTISAMPLE_ENABLE:
    case MULTISAMPLE_SAMPLES:
    case MULTISAMPLE_ALPHA_TO_COVERAGE:
        return set_render_state(nvn, cpu, entry, regs, sizeof(ms_st));   // the game's own is 24 bytes
    case VERTEX_STREAM_GET_STRIDE:
    case VERTEX_STREAM_GET_DIVISOR: {
        NVNvertexStreamState state;
        if (!regs[0] || (regs[0] & 7) || dm_a32_cpu_read(cpu, regs[0], &state, sizeof state)) return -1;
        const ptrdiff_t value = entry == VERTEX_STREAM_GET_STRIDE
            ? ((NVNT_nvnVertexStreamStateGetStride)native)(&state)
            : ((NVNT_nvnVertexStreamStateGetDivisor)native)(&state);
        if (value > UINT32_MAX || value < 0) return -1;
        regs[0] = (uint32_t)value;
        return 0;
    }
    case SAMPLER_BUILDER_DEVICE:
        device = live_object(nvn, regs[1], DEVICE);
        if (!device) return -1;
        object = ensure_object(nvn, cpu, regs[0], SAMPLER_BUILDER);
        if (!object) return -1;
        ((NVNT_nvnSamplerBuilderSetDevice)native)(object->host, device);
        object->live = 1;
        return 0;
    case SAMPLER_BUILDER_DEFAULTS:
        object = ensure_object(nvn, cpu, regs[0], SAMPLER_BUILDER);
        if (!object) return -1;
        ((NVNT_nvnSamplerBuilderSetDefaults)native)(object->host);
        object->live = 1;
        return 0;
    case SAMPLER_BUILDER_WRAP:
    case SAMPLER_BUILDER_ANISOTROPY:
    case SAMPLER_BUILDER_LOD_BIAS:
    case SAMPLER_BUILDER_LOD_CLAMP:
    case SAMPLER_BUILDER_FILTER:
    case SAMPLER_BUILDER_COMPARE:
    case SAMPLER_BUILDER_BORDER_COLOR:
    case SAMPLER_BUILDER_BORDER_COLOR_I:
    case SAMPLER_BUILDER_BORDER_COLOR_UI:
    case SAMPLER_BUILDER_REDUCTION:
        return sampler_builder_call(nvn, entry, regs, fp_regs);
    case SAMPLER_INITIALIZE:
        builder = live_object(nvn, regs[1], SAMPLER_BUILDER);
        if (!builder) return -1;
        object = ensure_object(nvn, cpu, regs[0], SAMPLER);
        if (!object) return -1;
        regs[0] = ((NVNT_nvnSamplerInitialize)native)(object->host, builder);
        object->live = regs[0] != 0;
        return 0;
    case SAMPLER_FINALIZE:
        object = find_object(nvn, regs[0], SAMPLER);
        if (!object || !object->live) return -1;
        ((NVNT_nvnSamplerFinalize)native)(object->host);
        object->live = 0;
        return 0;
    case SAMPLER_POOL_REGISTER: {
        struct nvn_object *pool = find_object(nvn, regs[0], SAMPLER_POOL);
        const NVNsampler *sampler = live_object(nvn, regs[2], SAMPLER);
        if (!pool || !pool->live || regs[1] >= pool->descriptor_count || !sampler) return -1;
        // Native registration copies the sampler parameters into its descriptor table.
        ((NVNT_nvnSamplerPoolRegisterSampler)native)(pool->host, (int)regs[1], sampler);
        return 0;
    }
    case MEMORY_POOL_FLUSH: {
        const struct nvn_object *pool = find_object(nvn, regs[0], MEMORY_POOL);
        const int32_t offset = (int32_t)regs[1];
        if (!pool || !pool->live || !pool->storage.backing || (pool->storage.flags & NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS) ||
            offset < 0 || (uint32_t)offset > pool->storage.size || regs[2] > pool->storage.size - (uint32_t)offset)
            return -1;
        ((NVNT_nvnMemoryPoolFlushMappedRange)native)(pool->host, offset, regs[2]);
        return 0;
    }
    case MEMORY_POOL_GET_FLAGS: {
        const struct nvn_object *pool = find_object(nvn, regs[0], MEMORY_POOL);
        if (!pool || !pool->live) return -1;
        regs[0] = pool->storage.flags;   // as the game set them, not the host's own pool
        return 0;
    }
    case BUFFER_FLUSH: {
        const NVNbuffer *buffer = live_object(nvn, regs[0], BUFFER);
        if (!buffer) return -1;
        ((NVNT_nvnBufferFlushMappedRange)native)(buffer, (int32_t)regs[1], regs[2]);
        return 0;
    }
    case PROGRAM_INITIALIZE:
        device = live_object(nvn, regs[1], DEVICE);
        if (!device) return -1;
        object = ensure_object(nvn, cpu, regs[0], PROGRAM);
        if (!object || object->live) return -1;
        regs[0] = ((NVNT_nvnProgramInitialize)native)(object->host, device);
        object->live = regs[0] != 0;
        return 0;
    case PROGRAM_SET_SHADERS:
    case PROGRAM_SET_SHADERS_EXT:
        return set_program_shaders(nvn, cpu, regs, entry == PROGRAM_SET_SHADERS_EXT);
    case PROGRAM_FINALIZE:
        object = find_object(nvn, regs[0], PROGRAM);
        if (!object || !object->live || object->users) return -1;
        finalize_program(nvn, object);
        return 0;
    case PROGRAM_DEBUG_LABEL: {
        NVNprogram *program = live_object(nvn, regs[0], PROGRAM);
        char label[256];
        if (!program || (regs[1] && read_name(cpu, regs[1], label, sizeof label))) return -1;
        ((NVNT_nvnProgramSetDebugLabel)native)(program, regs[1] ? label : NULL);
        return 0;
    }
    case BUFFER_BUILDER_DEFAULTS:
        object = ensure_object(nvn, cpu, regs[0], BUFFER_BUILDER);
        if (!object) return -1;
        ((NVNT_nvnBufferBuilderSetDefaults)native)(object->host);
        object->memory_pool = NULL;
        object->live = 1;
        return 0;
    case BUFFER_BUILDER_DEVICE:
        device = live_object(nvn, regs[1], DEVICE);
        if (!device) return -1;
        object = ensure_object(nvn, cpu, regs[0], BUFFER_BUILDER);
        if (!object) return -1;
        ((NVNT_nvnBufferBuilderSetDevice)native)(object->host, device);
        object->live = 1;
        return 0;
    case BUFFER_BUILDER_STORAGE: return set_buffer_storage(nvn, regs);
    case BUFFER_INITIALIZE: return initialize_buffer(nvn, cpu, regs);
    case BUFFER_MAP:
    case BUFFER_GET_ADDRESS:
    case BUFFER_GET_MEMORY_OFFSET:
    case BUFFER_GET_SIZE:
        object = find_object(nvn, regs[0], BUFFER);
        if (!object || !object->live || !object->memory_pool ||
            object->storage_generation != object->memory_pool->storage_generation) return -1;
        if (entry == BUFFER_GET_MEMORY_OFFSET) {
            regs[0] = object->storage_offset;
            return 0;
        }
        if (entry == BUFFER_GET_SIZE) {
            regs[0] = object->storage_length;
            return 0;
        }
        if (entry == BUFFER_MAP && (object->memory_pool->storage.flags & NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS)) {
            regs[0] = 0;
            return 0;
        }
        if (UINT64_C(1) << 32 <= (uint64_t)object->memory_pool->storage.address + object->storage_offset)
            return -1;
        regs[0] = object->memory_pool->storage.address + object->storage_offset;
        if (entry == BUFFER_GET_ADDRESS) regs[1] = 0;
        return 0;
    case BUFFER_FINALIZE:
        object = find_object(nvn, regs[0], BUFFER);
        if (!object || !object->live || object->users) return -1;
        finalize_buffer(nvn, object);
        return 0;
    case COMMAND_ADD_MEMORY: return add_command_memory(nvn, regs);
    case COMMAND_ADD_CONTROL: {
        NVNcommandBuffer *command = live_object(nvn, regs[0], COMMAND_BUFFER);
        const uint32_t address = regs[1], size = regs[2];
        void *backing = size && address ? dm_a32_cpu_writable_span(cpu, address, size) : NULL;
        if (!command || (size && !backing)) return -1;
        ((NVNT_nvnCommandBufferAddControlMemory)native)(command, backing, size);
        return 0;
    }
    case COMMAND_BEGIN:
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || object->recording || !object->grant) return -1;
        ((NVNT_nvnCommandBufferBeginRecording)native)(object->host);
        object->recording = 1;
        return 0;
    case COMMAND_SET_SAMPLER_POOL:
    case COMMAND_SET_TEXTURE_POOL: {
        struct nvn_object *command = find_object(nvn, regs[0], COMMAND_BUFFER);
        struct nvn_object *pool = find_object(nvn, regs[1],
            entry == COMMAND_SET_SAMPLER_POOL ? SAMPLER_POOL : TEXTURE_POOL);
        if (!command || !command->live || !command->recording || !pool || !pool->live ||
            retain_command_resource(command, pool)) return -1;
        if (entry == COMMAND_SET_SAMPLER_POOL)
            ((NVNT_nvnCommandBufferSetSamplerPool)native)(command->host, pool->host);
        else
            ((NVNT_nvnCommandBufferSetTexturePool)native)(command->host, pool->host);
        return 0;
    }
    case COMMAND_BARRIER:
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording || (regs[1] & ~UINT32_C(0xff))) return -1;
        ((NVNT_nvnCommandBufferBarrier)native)(object->host, (int)regs[1]);
        return 0;
    case COMMAND_COPY_ROW_STRIDE:
    case COMMAND_COPY_IMAGE_STRIDE:
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        // The recorded uploads use tightly packed rows and slices.
        if (!object || !object->live || !object->recording || regs[1]) return -1;
        if (entry == COMMAND_COPY_ROW_STRIDE)
            ((NVNT_nvnCommandBufferSetCopyRowStride)native)(object->host, 0);
        else
            ((NVNT_nvnCommandBufferSetCopyImageStride)native)(object->host, 0);
        return 0;
    case COMMAND_COPY_BUFFER_TO_TEXTURE:
        return copy_buffer_to_texture(nvn, cpu, regs);
    case COMMAND_COPY_TEXTURE_TO_TEXTURE:
        return copy_texture_to_texture(nvn, cpu, regs);
    case COMMAND_CLEAR_TEXTURE:
        return clear_texture(nvn, cpu, regs);
    case COMMAND_SET_RENDER_TARGETS:
        return set_render_targets(nvn, cpu, regs);
    case COMMAND_BIND_PROGRAM: {
        struct nvn_object *command = find_object(nvn, regs[0], COMMAND_BUFFER);
        struct nvn_object *program = find_object(nvn, regs[1], PROGRAM);
        const uint32_t allowed_stages = NVN_SHADER_STAGE_ALL_GRAPHICS_BITS | NVN_SHADER_STAGE_COMPUTE_BIT;
        if (!command || !command->live || !command->recording || (regs[2] & ~allowed_stages) ||
            (regs[1] && (!program || !program->live || retain_command_resource(command, program)))) return -1;
        ((NVNT_nvnCommandBufferBindProgram)native)(command->host, program ? program->host : NULL, (int)regs[2]);
        return 0;
    }
    case COMMAND_BIND_POLYGON:
    case COMMAND_BIND_COLOR:
    case COMMAND_BIND_CHANNEL_MASK:
        return bind_render_state(nvn, cpu, entry, regs, 4);
    case COMMAND_BIND_DEPTH_STENCIL:
    case COMMAND_BIND_BLEND:
        return bind_render_state(nvn, cpu, entry, regs, 8);
    case COMMAND_BIND_MULTISAMPLE:
        return bind_render_state(nvn, cpu, entry, regs, sizeof(ms_st));
    case COMMAND_ALPHA_REF: {
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording || !fp_regs) return -1;
        const float reference = a32_float(fp_regs[0]);
        if (!isfinite(reference)) return -1;
        ((NVNT_nvnCommandBufferSetAlphaRef)native)(object->host, reference);
        return 0;
    }
    case COMMAND_POLYGON_OFFSET_CLAMP: {
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording || !fp_regs) return -1;
        const float factor = a32_float(fp_regs[0]), units = a32_float(fp_regs[1]),
                    clamp = a32_float(fp_regs[2]);
        if (!isfinite(factor) || !isfinite(units) || !isfinite(clamp)) return -1;
        ((NVNT_nvnCommandBufferSetPolygonOffsetClamp)native)(object->host, factor, units, clamp);
        return 0;
    }
    case COMMAND_DEPTH_CLAMP:
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording || regs[1] > 1) return -1;
        ((NVNT_nvnCommandBufferSetDepthClamp)native)(object->host, regs[1]);
        return 0;
    case COMMAND_BLEND_COLOR: {
        uint32_t words[4];
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording || !regs[1] || (regs[1] & 3) ||
            dm_a32_cpu_read(cpu, regs[1], words, sizeof words)) return -1;
        float color[4];
        for (unsigned i = 0; i < 4; ++i) {
            color[i] = a32_float(words[i]);
            if (!isfinite(color[i])) return -1;
        }
        ((NVNT_nvnCommandBufferSetBlendColor)native)(object->host, color);
        return 0;
    }
    case COMMAND_CONSERVATIVE_RASTER:
    case COMMAND_RASTERIZER_DISCARD:   // both take an NVNboolean, whose low byte counts
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording) return -1;
        ((NVNT_nvnCommandBufferSetRasterizerDiscard)native)(object->host, regs[1] & UINT8_MAX);
        return 0;
    case COMMAND_SAMPLE_MASK:
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording) return -1;
        ((NVNT_nvnCommandBufferSetSampleMask)native)(object->host, (int)regs[1]);
        return 0;
    case COMMAND_SET_SCISSORS:
    case COMMAND_SET_VIEWPORTS:
    case COMMAND_SET_DEPTH_RANGES:
        return set_command_ranges(nvn, cpu, entry, regs);
    case COMMAND_LINE_WIDTH:
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording || !fp_regs ||
            !isfinite(a32_float(fp_regs[0]))) return -1;
        ((NVNT_nvnCommandBufferSetLineWidth)native)(object->host, a32_float(fp_regs[0]));
        return 0;
    case COMMAND_STENCIL_MASK:
    case COMMAND_STENCIL_REF:
    case COMMAND_STENCIL_VALUE_MASK: {
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording ||
            regs[1] > NVN_FACE_FRONT_AND_BACK || regs[2] > UINT8_MAX) return -1;
        const NVNface face = (NVNface)regs[1];
        const int value = (int)regs[2];
        if (entry == COMMAND_STENCIL_MASK)
            ((NVNT_nvnCommandBufferSetStencilMask)native)(object->host, face, value);
        else if (entry == COMMAND_STENCIL_REF)
            ((NVNT_nvnCommandBufferSetStencilRef)native)(object->host, face, value);
        else
            ((NVNT_nvnCommandBufferSetStencilValueMask)native)(object->host, face, value);
        return 0;
    }
    case COMMAND_CLEAR_COLOR: {
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        const uint32_t index = regs[1], address = regs[2], mask = regs[3];
        uint8_t words[4][4];
        float rgba[4];
        if (!object || !object->live || !object->recording || index >= 8 || mask > 0xf ||
            !address || (address & 3) || dm_a32_cpu_read(cpu, address, words, sizeof words)) return -1;
        for (unsigned i = 0; i < 4; ++i) {
            rgba[i] = a32_float(load_word(words[i]));
            // The renderer may convert this value to an integer attachment format.
            if (!(rgba[i] >= -0x1p31f && rgba[i] < 0x1p31f)) return -1;
        }
        ((NVNT_nvnCommandBufferClearColor)native)(object->host, (int)index, rgba, (int)mask);
        return 0;
    }
    case COMMAND_CLEAR_DEPTH_STENCIL: {
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        const uint32_t depth_mask = regs[1] & UINT8_MAX, stencil = regs[2], stencil_mask = regs[3];
        if (!object || !object->live || !object->recording || !fp_regs || depth_mask > 1 ||
            (stencil_mask != UINT32_MAX && stencil_mask > UINT8_MAX) ||
            (stencil_mask && stencil > UINT8_MAX)) return -1;
        const float depth = a32_float(fp_regs[0]);
        if (!isfinite(depth) || (depth_mask && (depth < 0.0f || depth > 1.0f))) return -1;
        ((NVNT_nvnCommandBufferClearDepthStencil)native)(
            object->host, depth, depth_mask, (int32_t)stencil, (int)stencil_mask);
        return 0;
    }
    case COMMAND_SET_SCISSOR:
    case COMMAND_SET_VIEWPORT: {
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        const uint32_t stack = regs[13];
        uint8_t height_bytes[4];
        if (!object || !object->live || !object->recording || !stack || (stack & 3) ||
            dm_a32_cpu_read(cpu, stack, height_bytes, sizeof height_bytes)) return -1;
        const int32_t x = (int32_t)regs[1], y = (int32_t)regs[2], width = (int32_t)regs[3];
        const int32_t height = (int32_t)load_word(height_bytes);
        if (width < 0 || height < 0 || (int64_t)x + width > INT32_MAX || (int64_t)y + height > INT32_MAX)
            return -1;
        if (entry == COMMAND_SET_SCISSOR)
            ((NVNT_nvnCommandBufferSetScissor)native)(object->host, x, y, width, height);
        else
            ((NVNT_nvnCommandBufferSetViewport)native)(object->host, x, y, width, height);
        return 0;
    }
    case COMMAND_SET_DEPTH_RANGE: {
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording || !fp_regs) return -1;
        const float near = a32_float(fp_regs[0]), far = a32_float(fp_regs[1]);
        if (!isfinite(near) || !isfinite(far) || near < 0.0f || far > 1.0f || near > far) return -1;
        ((NVNT_nvnCommandBufferSetDepthRange)native)(object->host, near, far);
        return 0;
    }
    case COMMAND_PRIMITIVE_RESTART:
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording || regs[1] > 1) return -1;
        ((NVNT_nvnCommandBufferSetPrimitiveRestart)native)(object->host, regs[1], (int32_t)regs[2]);
        return 0;
    case COMMAND_SET_DEPTH_BOUNDS: {
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording || regs[1] > 1 || !fp_regs) return -1;
        const float minimum = a32_float(fp_regs[0]), maximum = a32_float(fp_regs[1]);
        if (!isfinite(minimum) || !isfinite(maximum)) return -1;
        return 0;
    }
    case COMMAND_PUSH_DEBUG_GROUP:
    case COMMAND_POP_DEBUG_GROUP: {
        // The native renderer ignores debug groups. Validate guest inputs
        // here rather than calling its untyped no-op through a typed veneer.
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording) return -1;
        char label[256];
        if (entry == COMMAND_PUSH_DEBUG_GROUP && regs[2] &&
            read_name(cpu, regs[2], label, sizeof label)) return -1;
        return 0;
    }
    case COMMAND_WAIT_SYNC:
        // Native replay already runs on a single ordered queue. Its
        // corresponding NVN command records no extra wait.
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        return object && object->live && object->recording && live_object(nvn, regs[1], SYNC) ? 0 : -1;
    case COMMAND_BIND_TEXTURE: {
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        const uint32_t stack = regs[13];
        uint8_t handle[8];
        if (!object || !object->live || !object->recording || regs[1] > NVN_SHADER_STAGE_COMPUTE ||
            regs[2] >= 256 || !stack || (stack & 7) || dm_a32_cpu_read(cpu, stack, handle, sizeof handle))
            return -1;
        const uint64_t value = load_word(handle) | ((uint64_t)load_word(handle + 4) << 32);
        if ((value >> 20) > INT32_MAX) return -1;
        ((NVNT_nvnCommandBufferBindTexture)native)(object->host, (NVNshaderStage)regs[1],
                                                    (int)regs[2], (NVNtextureHandle)value);
        return 0;
    }
    case COMMAND_BIND_TEXTURES: {
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        const uint32_t stack = regs[13], count = regs[3];
        uint8_t stack_pointer[4];
        uint64_t handles[256];
        if (!object || !object->live || !object->recording || regs[1] > NVN_SHADER_STAGE_COMPUTE ||
            regs[2] > 256 || count > 256 - regs[2] || !stack || (stack & 3) ||
            dm_a32_cpu_read(cpu, stack, stack_pointer, sizeof stack_pointer))
            return -1;
        const uint32_t address = load_word(stack_pointer);
        if ((count && (!address || (address & 7) ||
            dm_a32_cpu_read(cpu, address, handles, sizeof handles[0] * count))) ||
            (!count && address))
            return -1;
        for (unsigned i = 0; i < count; ++i)
            if ((handles[i] >> 20) > INT32_MAX) return -1;
        ((NVNT_nvnCommandBufferBindTextures)native)(object->host, (NVNshaderStage)regs[1],
                                                    (int)regs[2], (int)count,
                                                    (const NVNtextureHandle *)handles);
        return 0;
    }
    case COMMAND_BIND_UNIFORM_BUFFER: {
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        const uint32_t stack = regs[13];
        uint8_t args[12];
        if (!object || !object->live || !object->recording || regs[1] > NVN_SHADER_STAGE_COMPUTE ||
            regs[2] >= 16 || !stack || (stack & 7) || dm_a32_cpu_read(cpu, stack, args, sizeof args) ||
            load_word(args + 4)) return -1;
        const uint32_t address = load_word(args), size = load_word(args + 8);
        NVNbufferAddress native_address;
        if (command_buffer_address(nvn, object, address, size, &native_address)) return -1;
        ((NVNT_nvnCommandBufferBindUniformBuffer)native)(object->host, (NVNshaderStage)regs[1],
                                                          (int)regs[2], native_address, size);
        return 0;
    }
    case COMMAND_BIND_VERTEX_STREAM:
    case COMMAND_BIND_VERTEX_ATTRIB: {
        _Alignas(uint64_t) union {
            NVNvertexStreamState streams[16];
            NVNvertexAttribState attributes[16];
        } values;
        const size_t element_size = entry == COMMAND_BIND_VERTEX_STREAM ? sizeof values.streams[0] : sizeof values.attributes[0];
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording || regs[1] > 16 ||
            (regs[1] && (!regs[2] || (regs[2] & 3) || dm_a32_cpu_read(cpu, regs[2], &values, element_size * regs[1]))))
            return -1;
        if (entry == COMMAND_BIND_VERTEX_STREAM)
            ((NVNT_nvnCommandBufferBindVertexStreamState)native)(object->host, (int)regs[1], values.streams);
        else
            ((NVNT_nvnCommandBufferBindVertexAttribState)native)(object->host, (int)regs[1], values.attributes);
        return 0;
    }
    case COMMAND_BIND_VERTEX_BUFFER: {
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        const uint32_t stack = regs[13];
        uint8_t size_bytes[4];
        if (!object || !object->live || !object->recording || regs[1] >= 16 || regs[3] ||
            !stack || (stack & 3) || dm_a32_cpu_read(cpu, stack, size_bytes, sizeof size_bytes)) return -1;
        const uint32_t size = load_word(size_bytes);
        NVNbufferAddress native_address;
        if (command_buffer_address(nvn, object, regs[2], size, &native_address)) return -1;
        ((NVNT_nvnCommandBufferBindVertexBuffer)native)(object->host, (int)regs[1], native_address, size);
        return 0;
    }
    case COMMAND_DRAW_ARRAYS:
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording || regs[1] > NVN_DRAW_PRIMITIVE_PATCHES ||
            regs[2] > INT32_MAX || regs[3] > (uint32_t)INT32_MAX - regs[2]) return -1;
        ((NVNT_nvnCommandBufferDrawArrays)native)(object->host, (NVNdrawPrimitive)regs[1],
                                                  (int)regs[2], (int)regs[3]);
        return 0;
    case COMMAND_DRAW_ELEMENTS:
    case COMMAND_DRAW_ELEMENTS_BASE_VERTEX: {
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || !object->recording || regs[1] > NVN_DRAW_PRIMITIVE_PATCHES ||
            regs[2] > NVN_INDEX_TYPE_UNSIGNED_INT || regs[3] > INT32_MAX) return -1;
        if (!regs[3]) return 0;
        const uint32_t stack = regs[13], index_size = UINT32_C(1) << regs[2];
        const int based = entry == COMMAND_DRAW_ELEMENTS_BASE_VERTEX;
        uint8_t index_address[12];   // the 64-bit index address, then the base vertex
        if (!stack || (stack & 7) || regs[3] > UINT32_MAX / index_size ||
            dm_a32_cpu_read(cpu, stack, index_address, based ? 12 : 8) || load_word(index_address + 4)) return -1;
        const uint32_t address = load_word(index_address);
        if (address % index_size) return -1;
        NVNbufferAddress native_address;
        if (command_buffer_address(nvn, object, address, regs[3] * index_size, &native_address)) return -1;
        if (based) {
            ((NVNT_nvnCommandBufferDrawElementsBaseVertex)native)(
                object->host, (NVNdrawPrimitive)regs[1], (NVNindexType)regs[2], (int)regs[3], native_address,
                (int32_t)load_word(index_address + 8));
            return 0;
        }
        ((NVNT_nvnCommandBufferDrawElements)native)(object->host, (NVNdrawPrimitive)regs[1],
                                                    (NVNindexType)regs[2], (int)regs[3], native_address);
        return 0;
    }
    case COMMAND_END: return end_command_recording(nvn, regs);
    case COMMAND_FINALIZE:
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        if (!object || !object->live || object->recording) return -1;
        finalize_command_buffer(nvn, object);
        return 0;
    case COMMAND_HANDLE_FINALIZE: {
        device = live_object(nvn, regs[0], DEVICE);
        const uint64_t token = regs[2] | (uint64_t)regs[3] << 32;
        struct command_record **where = find_command_record(nvn, token);
        if (!device || !token || token > nvn->next_command_token) return -1;
        // Finished work already dropped its record: the game frees the handle when it records again (Valkyria Chronicles).
        if (!*where) return 0;
        ((NVNT_nvnDeviceFinalizeCommandHandle)native)(device, (*where)->native);
        retire_command_record(where);
        return 0;
    }
    case COMMAND_MEMORY_CALLBACK:
    case COMMAND_MEMORY_CALLBACK_DATA:
    case COMMAND_MEMORY_CALLBACK_ENABLED:
        // A32 command memory is backed by the explicit grants above. A guest
        // callback cannot be called from the host recorder's allocation path.
        object = find_object(nvn, regs[0], COMMAND_BUFFER);
        return object && object->live ? 0 : -1;
    case QUEUE_SUBMIT: return submit_command_records(nvn, cpu, regs);
    case QUEUE_FINISH:
        object = find_object(nvn, regs[0], QUEUE);
        if (!object || !object->live) return -1;
        ((NVNT_nvnQueueFinish)native)(object->host);
        nvn->completed_submit = nvn->last_submit;
        retire_completed_records(nvn);
        object->submitted = 0;
        return 0;
    case ENTRY_COUNT: return -1;
    }
    return -1;
}

int dm_a32_nvn_dispatch(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu,
                        unsigned entry, uint32_t regs[16], const uint32_t fp_regs[64])
{
    if (entry >= ENTRY_COUNT) {
        const unsigned index = entry - ENTRY_COUNT;
        if (index >= nvn->missing_count) return -1;
        fprintf(stderr, "[RED] AArch32 NVN called unavailable entry %s\n", nvn->missing_names[index]);
        return -1;
    }
    if (entry >= ENTRY_COUNT) return -1;
    const uint32_t r0 = regs[0], r1 = regs[1];
    const int result = call_native(nvn, cpu, (enum nvn_entry)entry, regs, fp_regs);
    if (result) {
        fprintf(stderr, "[RED] AArch32 NVN %s could not marshal r0=%#" PRIx32 " r1=%#" PRIx32 "\n",
                entry_names[entry], r0, r1);
    } else if (nvn->trace && entry != GET_PROC_ADDRESS) {
        fprintf(stderr, "[aarch32] NVN %s\n", entry_names[entry]);
    }
    return result;
}
