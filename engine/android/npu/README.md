# Optional Android NPU runtime plugin

The Android Vulkan backend can load `libdmnpu.so` to execute an explicitly selected neural upscaling model on the Qualcomm Hexagon tensor processor. The standard host and APK builds require no NPU SDK or runtime. The renderer uses its original dispatch when the optional runtime cannot initialize.

The current Vulkan integration is the experimental, guarded Ocarina of Time NDSR replacement. The plugin API provides reusable synchronous graph execution and tensor ownership. The bridge still uses fixed spatial dimensions, color conversion and a specific compute-pass signature. See the [Ocarina game note](../../../games/0400486024DEC000/README.md#hexagon-npu-reconstruction-experiment-2026-12-18) for the device results and the [rendering reference](../../../docs/engine/reference/rendering.md#initialize-fastrpc-before-guest-file-descriptors-accumulate) for the underlying implementation mechanisms.

The [cross-game upscaling pipeline](../../../docs/UPSCALING_PIPELINE.md) describes how this runtime can participate in automatic discovery and validated backend selection for other titles.

## Build and runtime provenance

The tested runtime uses the ARM64 QNN-enabled ONNX Runtime 1.29.0 AAR and Qualcomm QNN 2.51.0 AAR for Hexagon V81. Obtain those AARs through their respective distributions. Provide the two local archives and an Android NDK explicitly. The script makes no network requests.

From the repository root, run:

```sh
python3 engine/android/npu/build.py \
  --ndk /path/to/android-ndk \
  --ort-aar /path/to/onnxruntime-android-qnn-1.29.0.aar \
  --qnn-aar /path/to/qnn-runtime-2.51.0.aar \
  --out /path/to/npu-runtime
```

The output contains `lib/arm64-v8a/libdmnpu.so`, ONNX Runtime, QNN HTP, its graph preparation and system libraries, V81 stub and skeleton libraries, and `assets/licenses/`. The build records the supplied archives' SHA-256 hashes in `assets/runtime-versions.txt` and validates all plugin C ABI exports. The ONNX Runtime license and third-party notices are from the v1.29.0 source tag. The Qualcomm license is extracted directly from the supplied AAR. Preserve these licenses when packaging the runtime.

## Experimental package and storage

For an experimental Ocarina of Time run, the application must load the native libraries from its installed APK alongside the host. The adopted-volume native library directory is also required for FastRPC DSP library discovery. Supply an absolute path to a compatible model on portable storage.

```sh
export DM_OOT_UPSCALE=npu
export DM_VK_NPU_LIBDIR=/absolute/path/to/native/library/directory
export DM_VK_NPU_LIB="$DM_VK_NPU_LIBDIR/libdmnpu.so"
export DM_VK_NPU_MODEL=/absolute/path/to/portable/model.onnx
```

Shell execution also needs the installed native library directory on `LD_LIBRARY_PATH`. The test APK includes the headless executable as an extracted native library alongside the plugin. The Activity-based experimental package preloads the plugin through the application class loader before the existing NativeActivity host starts, resolves its native library directory and exposes the vendor `libcdsprpc.so` through the manifest. The plugin sets `ADSP_LIBRARY_PATH` to the supplied native library directory plus its standard system/vendor DSP search paths. The standard porter APK packer has no automatic QNN provisioning, model selection or NPU launcher setting.

On the benchmark tablet, the package and private files were on the adopted microSD volume. Game data, model, logs and test captures belong on the portable microSD volume. Check both mounts before installing or running, install on the actual adopted volume, and verify the package library directory and data paths used by the process. If either card volume is unavailable, ask before using internal storage. The Activity test uses a separately copied portable seed save and initializes an adopted private save slot. The headless benchmark used a unique disposable portable run folder and a test-only save-commit gate in a separate host source copy because the portable exFAT volume could not atomically exchange normal save directories. Keep that gate confined to the disposable benchmark.

Model conversion scripts, local model weights, the prior test APK packaging and the device benchmark scripts are in the Ocarina game work folder under `npu-sr-20261218/` and `npu-live-20261218/`. Proprietary guest assets and locally obtained runtime libraries and models belong outside the repository. Follow the license terms of the supplied plugin distributions and model for redistribution.

## Model contract and selectable paths

For the current title, `gfx_vk_exec.c` checks shader `7c511cc23ff85d14`, a direct `43×24×1` grid, the sampled input at binding 1 and storage output at binding 2, matching types and the actual Vulkan image views. The input is an 854×480 RGB9E5 perceptual color image and the destination is a 1920×1080 packed linear R11G11B10 image. The views must cover the single color layer and mip at index zero, with RGB identity swizzles, appropriate image creation usage, and `GENERAL` layout. The guard declines incompatible images, input and output backed by the same Vulkan image, sparse snapshots, feedback and alternate integer/atlas binding state, scratch texel buffers, indirect dispatch, raw writers, spill requirements and active diagnostic capture/tracing.

The validated QuickSRNetSmall models accept a fixed four-dimensional, batch-one RGB NHWC tensor `[1, 480, 854, 3]` and emit `[1, 960, 1708, 3]`. The bridge accepts either matched uint8 input/output tensors or matched external float32 tensors. The unpack shader reads the guest's perceptual RGB values and clamps to the unit range (UNORM8 packing for uint8). The pack shader bilinearly maps the 2× model result to the original destination dimensions and squares the perceptual RGB to store linear packed color. Code and source shaders are in `gfx_vk_npu.inc`, `gfx_vk_npu_spv.inc` and `probes/shaders/npu-*.comp` at the outer repository root. The two relevant local model files from the prototype are `quicksrnetsmall-qat-w8a8-854x480-x2-nhwc.onnx` and `quicksrnetsmall-float-854x480-x2-nhwc.onnx`.

The plugin in `npu_infer.cpp` accepts fixed NHWC and NCHW single-input/single-output RGB tensors, discovers dimensions and byte counts, and exposes metadata and bound allocations through its C API. The Vulkan bridge accepts NHWC and the exact dimensions above. The plugin sets `enable_htp_fp16_precision=1`; the float mode's external float32 buffers and HTP's FP16 execution precision are separate considerations. The live gameplay comparison used the quantized uint8 graph. Both models were exercised in captured-frame comparisons. The original title's learned residual, HDR range and any temporal semantics need independent evidence before further substitutions.

| Environment setting | Meaning |
| --- | --- |
| `DM_OOT_UPSCALE=ndsr` | Explicit original guest shader control. The usual renderer also runs the original shader with the setting absent or empty. |
| `DM_OOT_UPSCALE=npu` | Request the optional QNN/HTP model at the guarded dispatch. |
| `DM_OOT_UPSCALE=fsr` | Request the validated FSR 1 SPIR-V alternative at the guarded dispatch. Supply the local shader override as `$DM_VK_SPV_DIR/7c511cc23ff85d14.spv`. |
| `DM_OOT_UPSCALE=auto` | Try the preferred verified alternative, then the other alternative, and finally the original guest dispatch. Both NPU prewarm and supported DMA-BUF extension enablement occur at device initialization. |
| `DM_OOT_UPSCALE_PREFER=fsr\|npu` | Stable preference in `auto`; FSR is the default. A debug `DM_CTL` environment change can explicitly select the other backend for matched benchmark windows. |
| `DM_OOT_UPSCALE=cycle` | Alternate original NDSR, NPU and FSR in repeated present blocks. The prefix before the first block executes the original. An invalid mode also selects the original. |
| `DM_OOT_UPSCALE_FIRST` | First present of the A/B/C sequence, default `4200`. |
| `DM_OOT_UPSCALE_BLOCK` | Number of presents per mode, default `120`. A zero block size also uses `120`. |
| `DM_VK_SPV_DIR` | Directory holding the explicit FSR shader override for the measured pass. |
| `DM_VK_NPU_MODEL` | Model filename, preferably the absolute portable-card path. `DM_NPU_MODEL` is the alternate name. |
| `DM_VK_NPU_LIBDIR` | Extracted runtime library directory. `DM_NPU_LIBRARY_DIR` is the alternate name. |
| `DM_VK_NPU_LIB` | Optional full plugin library pathname. Uses `libdmnpu.so` if absent. |
| `DM_VK_NPU_PERFORMANCE` | QNN HTP performance mode, default `burst`. Other supported runtime modes require matched measurements. |
| `DM_VK_NPU_COPY=1` | Force host-visible staging buffers and tensor copies for comparison. Otherwise the bridge attempts importable DMA-BUF allocations and falls back to staging if either import fails. |
| `NPU_SHARED_PAD_BYTES` | Extra shared-allocation backing bytes. The Vulkan bridge sets `65536` if unset. Logical model tensor sizes stay the same. |
| `DM_VK_NPU_ASYNC_PACK=1` | Order the completed inference's GPU output packing with the normal guest submission. Absent or zero waits for the output packing to finish synchronously. |
| `DM_VK_NPU_TIMING=1` | Log each actual NPU bridge call. By default timings cover the first three calls and every 120th successful call. |

The alternatives are selected only after the exact dispatch guard passes. In `auto`, a missing or rejected override tries the other alternative before the original shader. The explicit `npu` and `fsr` settings retain their original-shader fallback. Actual backend selection is logged separately from the request. Normal renderer builds do not link ORT or QNN. QNN's execution provider is selected explicitly and graph CPU fallback is disabled. Changing to NPU after startup cannot initialize FastRPC because the guest may already hold too many file descriptors.

## Prewarm, sharing and submission boundaries

Set the model, library paths and `npu`, `auto` or `cycle` mode before starting Vulkan. `vk_init()` enables the supported external-memory extensions for those modes and prewarms an opted-in model after device functions are ready, before guest resource pools fill the descriptor table. `vk_npu_prewarm()` checks the open descriptor range, initializes the graph and executes one zero-input inference to trigger lazy FastRPC preparation and shared-memory registration. It checks the descriptor range again after preparation. The observed vendor listener uses `select()`, so late initialization can abort the process upon encountering a descriptor above `FD_SETSIZE`. See the [FastRPC finding](../../../docs/engine/reference/rendering.md#initialize-fastrpc-before-guest-file-descriptors-accumulate).

The C API owns model input and output allocations until `npu_destroy()`. Shared allocation file descriptors remain owned by the NPU runtime. The caller must duplicate descriptors before Vulkan import, check the imported memory size and type compatibility, synchronize GPU and NPU access, and release Vulkan resources before destroying the NPU session. The bridge uses external queue ownership barriers and waits for input conversion before calling the bound QNN graph. The staged path retains the same dependency ordering with explicit copies. See the [DMA-BUF finding](../../../docs/engine/reference/rendering.md#share-npu-tensors-through-padded-dma-buf-allocations).

With asynchronous packing, the output compute shader and release operate in order with the remaining guest work. The next input fence completes the previous output before its descriptor set and shared tensor may be reused. Input and output use separate descriptor sets. The input fence includes earlier queue work and can dominate the observed reconstruction latency. The [submission-boundary finding](../../../docs/engine/reference/rendering.md#order-npu-output-packing-with-guest-gpu-work) describes the timing scopes and safe lifetimes.

## Validation and debugging

Start with the same captured input and original output bytes to compare the standalone staged and direct reconstruction paths. Run the same graph on both, poison/repopulate the shared buffers, alternate dissimilar input frames and inspect the final packed images. Compare final image quality against the original pass after correct color-space conversion. The direct path's staged-versus-imported equality verifies the tested ownership and synchronization, while comparison against the original shader addresses reconstruction fidelity.

For live comparison, use the same save, replay route, shader bundle, cache, host, renderer settings and scene stationary windows. Record the exact installed runtime/model fingerprints, selected modes and observed device capabilities. With `cycle` mode, confirm that each measured block logs the actual requested mode and count, exclude initial and boundary frames, and compare frame-time distributions along with measured temperature and memory availability. A mode-specific output screenshot checks color, orientation, content and downstream HUD composition. Keep captured dispatch replay, full engine headless cadence, displayed cadence and sustained power measurements identifiable in reports.

The [interactive Ocarina forest comparison](../../../games/0400486024DEC000/README.md#interactive-npu-comparison-and-kokiri-forest-save-2026-12-18) used the debug `DM_CTL` file to change `DM_OOT_UPSCALE` after early prewarm, then measured the Activity's SurfaceFlinger display timestamps. Three inflight slots and 128 draws per command buffer were retained. Changing `DM_VK_CB_DRAWS` to 64 or 256 was tested with matched NPU windows and did not establish a repeatable whole-frame benefit. The input fence largely moves a wait that is otherwise paid during ordinary NVN synchronization. The test's isolated `bench_slot` has a committed Kokiri Forest save for further interactive runs.

| Log evidence | Interpretation and investigation |
| --- | --- |
| `NPU prewarm begin`, `NPU prewarm end`, `NPU prewarm complete` | Check initialization happened before guest allocation growth and the reported descriptor numbers fit the vendor range. |
| `NPU reconstruction ready: ... direct DMA-BUF` or `... staged tensor transfers` | Verify the actual transfer path. Missing or incompatible import capabilities can select staging. |
| `NPU direct DMA-BUF ... rejected/unavailable/bypassed` | Identifies disabled or missing extensions, memory allocation or mapping mismatches, incompatible Vulkan memory requirements, or deliberate staged-copy selection. |
| `NPU reconstruction unavailable`, `NPU prewarm refused`, `NPU prewarm failed` or `NPU inference failed` | Inspect the supplied model metadata, plugin path and ABI, DSP library discovery, packed image feature support, runtime/firmware pairing and descriptor diagnostics. The original shader remains available. |
| `OOT upscale guard declined` | Check shader reflection, grid and actual image/view description against the guarded pass. Captures and tracing retain normal replay. |
| `OOT upscale at present ... requested=... actual=...`, `OOT upscale summary ... calls=...` | The selected path is observable. Use actual successful replacements and counts when attributing an FPS block to a mode. |
| `NPU present=... input_wait_ms=... inference_ms=... output_wait_ms=... total_ms=...` | The input wait includes prior guest work. In async-pack mode the output field measures recording, and the total ends at recording; synchronous mode includes the output completion wait. The inference interval measures the synchronous graph run. |

Evidence for this implementation, including validation boundaries and the same-session A/B/C numbers, lives in the [Ocarina game note](../../../games/0400486024DEC000/README.md#live-vulkannpu-dispatch-and-forest-abc-2026-12-18) and its linked external work folders. The opt-in bridge and runtime builder are available now. Automatic candidate recognition, generic shader/profile descriptors and porter/launcher integration remain future work.
