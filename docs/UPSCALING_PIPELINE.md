# Cross-game upscaling pipeline

Engineering status as of December 19, 2026.

The goal is to discover scene reconstruction in Switch and Switch 2 ports, establish its input and output contract, and select a compatible reconstruction backend for the player's Android device. Snapdragon Hexagon is one possible execution target. Vulkan spatial and temporal implementations are also candidates when they improve the measured game.

The investigation began with [HexEn](https://github.com/Wildbiftek/HexEn). The Ocarina prototype uses a locally prepared QuickSRNetSmall model and the Qualcomm QNN execution provider for ONNX Runtime. The runtime guide records the tested SDK and model dependencies.

Ocarina of Time proves that an existing game dispatch can be replaced, that Adreno and Hexagon can share neural model tensors through DMA-BUF, and that the replacement can run repeatedly during gameplay. The general detector, profile-driven dispatch selection and Android temporal backend are still planned work. Every new replacement needs its own observed resource contract and image-quality and frame-pacing measurements.

## Start here

| Reference | Purpose |
| --- | --- |
| [Ocarina isolated reconstruction and live gameplay results](../nxnative/dm/games/0400486024DEC000/README.md#hexagon-npu-reconstruction-experiment-2026-12-18) | Validated model, formats, original shader, measured timing and quality |
| [Optional Android NPU runtime](../nxnative/dm/android/npu/README.md) | Build matching QNN/ORT libraries, set the experimental switches and diagnose runtime setup |
| [DMA-BUF tensor sharing](../nxnative/docs/reference/rendering.md#share-npu-tensors-through-padded-dma-buf-allocations) | Allocation compatibility, ownership transfers and staged fallback |
| [NPU output packing and GPU dependencies](../nxnative/docs/reference/rendering.md#order-npu-output-packing-with-guest-gpu-work) | Cross-processor ordering, resource lifetimes and timing interpretation |
| [NVN2 DLSS on MetalFX](../nxnative/docs/reference/rendering.md#nvn2s-dlss-on-metalfx) | Existing explicit DLSS semantic recording and Metal implementation |
| [Shader containers and translation](../nxnative/docs/reference/shaders.md) | NDSR extraction, shader identities, Ampere and resource bindings |
| [Android port reproduction recipe](ANDROID_PORT_RECIPE.md) | Build, installation, storage and displayed frame-pacing measurements |

Private game data, extracted models, original shader binaries, raw captures and test saves live in the game's work folder. For Ocarina, the evidence directories are `npu-sr-20261218/` and `npu-live-20261218/` under `0400486024DEC000-work/`. Each has a `REPORT.md` with its artifacts, source and commands. The isolated directory also contains `models/ndsr_analysis/README.md`, `inspect_ndsr.py`, and `inspection.json` for the original model investigation. Keep the measurements and game-specific discoveries in the game note and link to them from general documentation.

## What has been established

| Capability | Current implementation |
| --- | --- |
| Explicit NVN2 DLSS command | Recorded as `OP_DLSS` with scene inputs and temporal parameters. Android executes a spatial blit. Metal has an existing MetalFX temporal implementation. |
| Static NDSR asset discovery | The shader splitter extracts NDSR records from agl packs and embedded VIPR resources. Shader maps retain source provenance. |
| Spatial scene reconstruction substitution | The Vulkan renderer has an opt-in guard for Ocarina's validated NDSR compute dispatch. It can select its original implementation, a supplied FSR shader, or a compatible QuickSRNetSmall model. |
| Snapdragon NPU execution | Optional ORT/QNN plugin with HTP selected and CPU fallback disabled. Supported by the tested Android ARM64, Adreno 840 and Hexagon V81 combination. |
| Tensor interchange | Imported DMA-BUF allocations with explicit Vulkan external ownership transfers and fences. Host-visible staging provides a fallback to direct sharing when import is unavailable. |
| Quality and performance | Captured-frame parity checks, separate GPU/NPU timing, a matched headless comparison and a matched interactive comparison using actual SurfaceFlinger display timestamps. Sustained power remains open. |
| Faithful NDSR execution | Ocarina's weight layout and six groups of matrix operations have been recovered. The original spatial feature layout, intermediate arithmetic and RGB residual reconstruction remain under investigation. |
| Automatic cross-game setup | Ocarina now has a verified ordered `auto` selection and fallback mode for its guarded dispatch. Discovery reports, general replacement profiles and temporal Android reconstruction remain to be implemented. |

### Ocarina as the reference experiment

The original update 1.1.1 uses shader `7c511cc23ff85d14` from `agl_ndsr_vr_light.pck`. Our capture measures a 43×24×1 dispatch, a perceptual 854×480 RGB9E5 source and a 1920×1080 linear R11G11B10 destination. QuickSRNetSmall produces a 1708×960 intermediate which is resized and squared into the destination. The uint8 QAT model and the float32-input/output model with HTP FP16 execution were separately evaluated.

The isolated zero-copy uint8 pipeline took 1.707 ms median, including both GPU conversion passes and NPU execution. The original NDSR measured 6.06 ms per GPU dispatch. In the live stationary forest comparison the original rendered at 15.98 FPS, the NPU at 16.50 FPS, and the FSR alternative at 19.39 FPS. The NPU sampled inference time was approximately 1 ms, while its input fence included roughly 38 ms of preceding guest GPU work. Whole-frame performance therefore remains the primary criterion for backend selection. [Full measured comparison](../nxnative/dm/games/0400486024DEC000/README.md#live-vulkannpu-dispatch-and-forest-abc-2026-12-18).

A subsequent interactive comparison on the 120 Hz tablet display measured 12.20 displayed FPS for original NDSR, 13.61 for Hexagon and 14.02 for FSR in the matched Kokiri Forest view. The NPU's displayed p95 was 100.01 ms against 108.34 ms for both alternatives. A live sweep of 64, 128 and 256 draws per command buffer did not establish a repeatable improvement over the existing 128-draw setting. The test also created and verified a new Kokiri Forest save in an isolated adopted-volume slot. [Interactive comparison and save](../nxnative/dm/games/0400486024DEC000/README.md#interactive-npu-comparison-and-kokiri-forest-save-2026-12-18).

### Combining GPU and NPU reconstruction

The current NPU route already uses Vulkan for input conversion and final resizing, with inference on Hexagon. We also evaluated applying an RCAS sharpening filter to the existing bilinear neural output, and blending the neural output with the independently captured FSR EASU image in perceptual RGB. These combinations were simulated on real saved forest and house tensors before adding GPU work to the live renderer. Every tested sharpening strength increased error against the original NDSR. Blending improved error relative to QuickSRNetSmall alone, but remained slightly worse than FSR EASU alone even at 75% FSR weight. For example, the approximate CPU reconstruction from float tensors mixed with 75% FSR reached 0.843 forest and 0.0297 house mean absolute RGB error on the 8-bit sRGB scale, versus 0.796 and 0.0291 for the actual FSR EASU captures. Running a full second reconstruction therefore has no demonstrated quality or performance benefit on these captures.

Use the two accelerators through one reconstruction contract and an ordered backend preference. Select the preferred validated backend based on a device's whole-frame results and retain the other for compatible fallback. Keep the existing scene and history semantics stable during normal gameplay; benchmark mode changes in controlled scene windows. If future measurements establish a useful learned residual or a more faithful NDSR graph, combine it with the Vulkan reconstruction only after checking the actual workload, color domain, synchronization, and quality of the combined output.

The implemented Ocarina `auto` mode tries FSR first by default. `DM_OOT_UPSCALE_PREFER=npu` selects Hexagon first. The other compatible alternative is attempted on failure, with the original guest dispatch as the final fallback. Missing model and missing FSR override cases succeeded in live isolated save slots. The corrected automatic startup initialized direct DMA-BUF sharing and live preference changes ran both FSR EASU and NPU in the same interactive session. [Automatic selection and next profile targets](../nxnative/dm/games/0400486024DEC000/README.md#automatic-reconstruction-selection-and-next-gpu-bottlenecks-2026-12-18).

The existing prototype is the integration reference. It does not establish that one model, size or reconstruction backend will work on another title.

## Discovery and classification

Games can use multiple forms of reconstruction in one package or even in one frame. The scanner should distinguish the executed renderer path, reconstruction class, and available resources. It should record the evidence even when a title currently boots only to an early scene.

| Signal or class | Evidence to retain | Current or possible route |
| --- | --- | --- |
| NVN2 explicit DLSS | Runtime `nvnCommandBufferEvaluateDlss` recording and `OP_DLSS` replay, dimensions and texture snapshots | General semantic temporal adapter. Android currently uses a spatial blit. |
| Neural shader reconstruction | NDSR container records, shader keys and their actual dispatches, observed matrix operations and typed resources | Exact shader replacement, original network extraction or a compatible spatial/temporal substitute after classification. |
| Spatial compute or graphics upscaler | A live shader or draw reads smaller scene colour and writes a larger scene target consumed downstream | Candidate for a spatial Vulkan or NPU replacement, subject to verified colour and auxiliary effects. |
| Temporal shader upscaler | Current colour plus motion, depth, history or other temporal resources, reprojection and jitter | Temporal adapter preserving the existing history and coordinate contracts. |
| Final presentation scaling | The source presented image is smaller than the display viewport | Output scaling at the platform presentation boundary, potentially including the HUD and earlier effects. |
| Unclassified candidate | Imports, archive filenames, shader names, tensor instructions or mismatched dimensions without sufficient runtime evidence | Inventory and further tracing. Preserve the game's current path. |

An imported API, SDK companion module, NDSR pack or shader name establishes a discovery candidate. Actual execution in the selected build establishes that the path is active. A larger output target alone could be a reflection resolve, bloom, depth pyramid, shadow pass or another image processing operation. Tensor instructions can also occur in video and unrelated computation. Follow the actual resource producer and consumer chain to the reconstructed scene before deciding what a dispatch does.

### Explicit DLSS is a semantic entry point

The NVN2 HLE in [hle_nvn.c](../nxnative/dm/gfx/nvn/hle_nvn.c) implements the builder, network and parameter setters. `nvnCommandBufferEvaluateDlss` snapshots six texture references through `REC_SNAP` and records `p_dlss` in `OP_DLSS`. The payload includes:

- Scene colour, depth, motion vectors, output colour, optional bias-current-colour mask and exposure texture.
- Input and output dimensions, texture subrectangle bases, motion-vector scale, jitter offset, pre-exposure, network flags and history reset.
- A network token derived from the guest network object's address.

This information offers a stronger detector than scanning shaders for likely neural operations. Record actual evaluations per scene, including which optional resources are bound, rather than selecting every game that imports DLSS. The current builder maps methods to fixed 2×, 3× and 1× ratios, returns a single optimal input resolution and zero sharpness, stores preset in the network object and drops the preset from the replay payload. Texture views, evaluation index, texture IDs and network storage have incomplete or ignored semantics.

The existing Android `dlss_spatial` implementation in [gfx_vk_exec.c](../nxnative/dm/android/gfx_vk_exec.c) copies the colour subrectangle into the destination with linear filtering where supported. The depth, motion, jitter, pre-exposure and history fields remain available in the command but the spatial fallback does not consume them. A spatial replacement can retain the game's projection jitter. A correct temporal backend must resolve the actual jitter convention and history handling.

Metal's `dlss_eval` in [nvn_mtl.m](../nxnative/dm/gfx/nvn/nvn_mtl.m) uses MetalFX temporal scaling and is an established reference for resource routing. It preserves motion-vector scale, jitter, depth inversion, exposure and reset where supported. Its bias-current-colour mask and some conventions still have open validation items. A general Android temporal adapter should track network creation/finalization generations instead of treating the raw guest pointer as an indefinitely reusable network identity. It must handle input/output resizing and per-evaluation subrectangles without accidentally sharing history between viewports or networks.

### Static shader inventory

The shader splitter's `ndsr_shaders()` in [shader_split.py](../nxnative/dm/gfx/tools/shader_split.py) recognizes NDSR pack headers and emits source labels containing `#NDSR@` with control-section offsets. `scan_blob()` recognizes standalone packs and embedded NDSR records in VIPR resources. The VZIP reader validates decompressed length and CRC. The ordinary full splitter is the authoritative extraction path for these containers.

The existing [NVN2 shader census](../devtools/nvn2_shader_census.py) retains stage, key and source location in its in-memory program records. Its JSON currently writes aggregate stage and Ampere opcode counts, extraction failures, and per-key translation results. A reusable detection report will need to retain the per-program source records and relevant opcode facts as well. The census accepts an extracted Switch 2 folder and understands the game's zstd dictionaries through the shared readers. Its current candidate filter can miss Viper VIPR/VZIP carriers, so use the full splitter for Viper evidence. A missing dictionary or unsupported container means the inventory is incomplete and should be recorded as such.

Run the survey with the game's explicit profile selected. The game work folder can retain the JSON result and any shader build outputs.

```sh
export DM_GAME="<title ID>"
game_dump="/absolute/path/to/game/dump"
work_dir="/absolute/path/to/game/title-work/upscaling"
mkdir -p "$work_dir"
python3 devtools/nvn2_shader_census.py "$game_dump" --json "$work_dir/census.json"
```

The command above is the NVN2 shader census. Switch 1 titles use the ordinary shader split path for their architecture. Each profile's `shader_map.tsv` records stage and shader key with its first source label, and `shader_facts.tsv` includes the available texture, image, local-size and shared-memory facts. Variation and pipeline pair tables help identify the associated graphics draw. A shader's key is the truncated SHA-256 of its canonicalized control data and native code (`skey` in `shader_split.py`), so it is suitable for identifying shared programs across titles. The first source label might omit later NDSR provenance when a program occurs in more than one archive. Retain all source records in the discovery stage before deduplicating shader compilation. These tables already exist in the translator pipeline and should be reused when creating a candidate report.

A reproducible initial inventory across checked-in shader maps is:

```sh
rg -c '#NDSR@' nxnative/dm/games -g shader_map.tsv
rg -n -i 'UpscaleRenderTexture|#NDSR@' nxnative/dm/games -g shader_map.tsv
```

The exact `#NDSR@` marker avoids incidental matches to unrelated substrings. Retain the containing archive path, architecture and stage. An asset can contain shaders for another console.

### Initial cross-game evidence inventory

Counts below describe checked-in extracted shader-map rows containing the exact NDSR marker on December 18, 2026. They describe available evidence and may change with a new game build or fuller extraction.

| Game | Evidence in this checkout | What to verify next |
| --- | --- | --- |
| Ocarina of Time `0400486024DEC000` | 64 NDSR rows; active and substituted spatial dispatch | Recover original NDSR feature mapping and validate camera motion, further scenes and power. |
| Donkey Kong Bananza `040074A01BF12000` | 30 NDSR rows, 24 compute stages; active upscaler on Mac | Observe Android execution, sizes, workload and actual inputs; compare the original network and replacement performance. [Rendering and shader notes](../nxnative/dm/games/040074A01BF12000/README.md#rendering) |
| Splatoon Raiders `0400380020056000` | 28 NDSR rows; a Mac pass trace identifies spatial reconstruction key `c1b8edc09e3313b1` with one input texture | Capture the Android dispatch, formats, dynamic resolutions and later composition. [Rendering notes](../nxnative/dm/games/0400380020056000/README.md#rendering) |
| Mario Kart World `0400C3F00006E000` | 36 NDSR shader-map rows | Determine which dispatches run during gameplay and identify their output consumers. [Game profile](../nxnative/dm/games/0400C3F00006E000/README.md) |
| Star Fox `0400E88025B1A000` | 28 embedded NDSR rows; the HLE also observes DLSS network resize for this title | Trace NDSR and explicit DLSS separately on the flight route and establish which path produces the scene. [Build and Android notes](../nxnative/dm/games/0400E88025B1A000/README.md#build-inputs) |
| INAZUMA ELEVEN: Victory Road `0100B36008F90000` | 28 NDSR rows from Ounce NVN2 companion resources in the Switch 1 profile's CPK | Verify the executing architecture and shader use. This is an example where asset presence alone cannot establish that an NDSR replacement applies. [Startup and shader findings](../nxnative/dm/games/0100B36008F90000/README.md#startup-and-shader-findings) |
| Fire Emblem Fortune's Weave `04007EF01F8AE000` | Explicit DLSS, battle map verified with MetalFX | Use it as an explicit temporal command capture case. [Rendering notes](../nxnative/dm/games/04007EF01F8AE000/README.md#rendering) |
| Fallout 4 Anniversary Edition `0400B7A02454A000` | Explicit Android DLSS spatial fallback leaves projection jitter; engine scaler selected by the recipe | Evaluate a temporal substitute with correct jitter and motion semantics alongside the engine scaler. [Android bring-up](../nxnative/dm/games/0400B7A02454A000/README.md#android-bring-up) |
| Fire Emblem Engage `0100A6301214E000` (Switch 1) | Shader pair `126a45fc86e6103c` / `7d7de5a41935dc39` has the source name `Switch/Custom/UpscaleRenderTexture` | Establish whether it executes, and whether it scales the scene or another render target. [Shader map](../nxnative/dm/games/0100A6301214E000/shader_map.tsv) |
| Breath of the Wild (Switch 1) | Docked scene scales 900p to 1080p with one draw before HUD composition | Confirm the corresponding Android execution and draw signature. [Upscaling notes](../nxnative/dm/games/01007EF00011E000/README.md#upscaling-current) |

The static keys already show families of shared asset programs. All 28 NDSR keys in Splatoon Raiders and Star Fox coincide, and 13 of Ocarina's NDSR keys occur in both titles. Donkey Kong Bananza and Mario Kart World share nine keys. Ocarina's verified live key `7c511cc23ff85d14` appears only in its own map. Reusable shader and model preparation can exploit known common code, while each executing pass still needs independent binding, shape and image-semantics verification.

A future inventory should also classify engine-specific names, user settings, known semantic APIs, and relevant runtime draw/copy sequences. The table is a starting set for validation. Entries that lack an observed active stage remain discovery candidates.

## Verify the reconstruction boundary

For an unclassified candidate, inspect real frames and identify the producer of scene colour, the candidate pass, its downstream consumer and subsequent HUD or composition passes. Capture handheld and docked modes, settings that change resolution, and representative moving-camera frames. Include the loading/title/menu path to distinguish scene reconstruction from general image resizing or video processing.

The current Vulkan diagnostics provide the following building blocks.

| Diagnostic | Use |
| --- | --- |
| `DM_VK_PASS_TIMES=1 DM_VK_PASS_KEYS=1` | Pass and program timing inventory. Larger key reports can reveal short-lived passes. |
| `DM_VK_TRACE_CS=<key>[#count]` with `DM_VK_TRACE_CS_INPUTS=1` | Compute resources, texture registry and bounded uniform snapshots. |
| `DM_VK_TRACE_PASS=-2` and pass / texture tracing | Match draw or copy sequences and follow the producing and consuming surfaces. |
| `DM_VK_CAPTURE_CS=<key>#<minimum-present>` | A bounded raw input/output capture for exact compute replay. |
| `DM_VK_CAPTURE_FRAME=<present>` with optional `DM_VK_CAPTURE_FRAME_KEY` | Capture dispatches on a specific presented frame. |
| `DM_VK_SHOT=<p1,p2,...>` and `DM_NVN_TSV=<file>` | Scene comparison and rendered frame timing. Use screenshot capture outside the measured window or account for its cost symmetrically. |

The exact capture contract is in [gfx_vk_capture.inc](../nxnative/dm/android/gfx_vk_capture.inc). It deliberately refuses unsupported cases including arrays, mip chains, compressed/depth images, certain atlas bindings and indirect dispatches. Its pool capture options are for verified compute resource requirements. Temporal DLSS capture needs a dedicated semantic capture format for depth, motion, masks, history and network lifecycle. Use [vk_compute_replay.c](../probes/vk_compute_replay.c) for supported isolated Vulkan captures, and the normal game replay for performance. Replay GPU timestamp samples exclude transfers and host readbacks, so report those boundaries when comparing them against an entire GPU-to-NPU-to-GPU operation.

A single texture source and larger destination do not establish whether the shader combines sharpening, color grading, exposure, tone mapping, UI composition or auxiliary output writes with scaling. Compare all writable bindings and downstream reads. The Ocarina capture's storage binding 3 remains byte-identical in the tested FSR and NPU experiments, for example. Preserve that evidence with the candidate.

### Proposed reusable candidate record

The future inventory should generate an evidence record alongside the derived game profile, rather than put unverified constants into the replay. The precise schema is still a design decision. These are the fields the detector and runtime will need to exchange.

| Field group | Required information |
| --- | --- |
| Identity | Title ID, console, selected update and main build ID, SDK, shader chain/bundle digest, shader key or semantic API, stage and optional variant fingerprint. |
| Discovery evidence | Archive and record location or executed API, observed opcode or shader metadata, routes and counts, capture identifiers, source references. |
| Execution shape | Graphics/compute/direct command, dispatch dimensions and local size, descriptor kinds and roles, output writes and any side effects. |
| Resource contract | Source and destination actual view formats, layouts, sample/layer/mip counts, swizzles and subrectangles; logical sizes versus allocated dimensions; dynamic-size behavior. |
| Color contract | Scene-referred or display-referred colour, transfer function, exposure, HDR range, premultiplication, alpha and any format conversions. |
| Temporal contract | Motion direction/units/scale, depth convention, jitter, history buffer ownership, exposure, masks, resets and network/evaluation lifecycle. |
| Candidate backends | Supported tensor layout and precision, verified size ranges, model and runtime fingerprints, required hardware and shader support, and original fallback. |
| Validation | Standalone output and auxiliary resource checks, quality comparisons, actual mode selections, live/headless and display timing, memory, stability, temperature/power, and remaining limits. |

Use the record to distinguish discovery, observed execution, a verified resource contract, isolated replacement validation and matched live validation. Those are separate kinds of evidence for the same candidate, and a record should carry the highest demonstrated stage. A build identity or shader signature change requires rechecking the affected assumptions before using its verified replacement. Reuse an already verified implementation with a newly observed compatible contract rather than transporting fixed addresses from another game.

For illustration, Ocarina currently supplies a known shader identity and exact fixed input/output shape. A future candidate manifest could express that record without storing game data or model weights.

```json
{
  "title_id": "0400486024DEC000",
  "main_build_id": "e0f3ccfaf50065ae4ea01eb5aeb13b1a",
  "source": "compute_shader",
  "shader_key": "7c511cc23ff85d14",
  "dispatch_grid": [43, 24, 1],
  "source_view": {
    "binding": 1,
    "extent": [854, 480],
    "format": "VK_FORMAT_E5B9G9R9_UFLOAT_PACK32",
    "color_space": "perceptual_sqrt_linear"
  },
  "destination_view": {
    "binding": 2,
    "extent": [1920, 1080],
    "format": "VK_FORMAT_B10G11R11_UFLOAT_PACK32",
    "color_space": "linear"
  },
  "validation": "matched_headless_gameplay"
}
```

This is a proposed record example using observed values, not an accepted runtime file format. The complete guard and lifecycle requirements are wider than the example, and the current renderer still checks them directly.

## Generalize the runtime

Move the reusable reconstruction code behind a backend-neutral scene evaluation interface. Separate per-title detection and resource validation from backend selection, shader conversions, shared allocations, synchronization and model invocation. Preserve the existing backend when an evaluation is unsupported or its initialization failed. The shader path should require the proven candidate signature; explicit commands provide their own semantic operation boundary.

```mermaid
flowchart TD
    A[Game build and shader inventory] --> B[Candidate records]
    C[Executed NVN2 DLSS commands] --> D[Verified evaluation contract]
    B --> E[Runtime pass and resource tracing]
    E --> D
    D --> F[Device capability and model compatibility]
    F --> G[Original game or existing fallback]
    F --> H[Vulkan spatial or temporal scaler]
    F --> I[Hexagon model execution]
    I --> J[GPU unpack, shared tensors, GPU pack]
    H --> K[Declared scene output and auxiliary writes]
    J --> K
    G --> K
    K --> L[Ordinary guest rendering and HUD]
```

### Spatial adapters

The first reusable shader adapter should expose a typed scene-colour source and destination with a proven spatial contract. Refactor the fixed sizes, format conversions and model shapes in [gfx_vk_npu.inc](../nxnative/dm/android/gfx_vk_npu.inc) into fields supplied by that contract. Keep the existing fixed-size Ocarina variant as a regression fixture. For each approved shape, compile the conversion shaders and model for the correct tensor layout, precisions and color domain. If size changes within a game, choose an already prepared compatible shape or keep the game's current upscaler.

For the model registry, retain model provenance, checksum and license, quantization/precision, native input and output shape, required color transformation and matching device/runtime/skeleton versions. The current plugin accepts uint8 and float32 external tensors in NHWC for the measured 2× fixed-size path. Verify both inputs and outputs and ensure that the inference provider is HTP. Float32 external tensors with HTP FP16 inference preserved dark-scene detail more accurately in the experiments. The model, transfer overhead and extra resize costs vary with the title. The reference models are Qualcomm QuickSRNetSmall, prepared locally from public checkpoints, and their NPU output is a spatial approximation of the original NDSR.

### Temporal adapters

Build explicit `OP_DLSS` support separately from spatial shader substitution. The existing HLE payload carries most of the temporal inputs, but some fields and object lifetimes need to be recovered. Verify motion vector convention and scale, jitter coordinate sign and origin, depth range and reversal, clipping/exposure, masks and history reset boundaries. Maintain per-network history with accurate lifetime and generation. Ensure resize, scene cuts, pause, reset, frame-in-flight ordering and any fallback restore or invalidate history correctly.

A temporal replacement must integrate at the correct pre-HUD stage. Provide the applicable jitter and history policy for a spatial fallback in a temporal game, or keep the engine's appropriate anti-aliasing and scaler when supported. The Fallout 4 observations are a concrete reason to include fixed-camera temporal stability and moving-camera visibility in the quality gate.

### Original neural networks

A faithful replacement of a guest's neural shader requires recovering its actual dataflow and arithmetic. Ocarina's captured original has 24 FP16 16×16 matrices, grouped into six stages of 32 HMMA calls, with 6,144 recoverable coefficients. The inspection script and known weight layout are in the isolated experiment. Determine the feature tensor layout, ordered spatial taps, activation, accumulation and intermediate FP16 rounding, border sampling, luminance input and learned residual reconstruction. Preserve the exact texture formats and observed side effects.

Validate CPU and Vulkan reference outputs on multiple captures before compiling the equivalent QNN graph. Fusing matrix products or changing the accumulation precision can change the inferred values. Compare numerical and visual behavior at that boundary before introducing quantization or an approximate model. Derived game weights and compiled contexts remain in the local game work folder, subject to the source material's licensing.

### Execution and synchronization

The shared-memory experiment demonstrates a reusable mechanism when both processors support the buffer format and external-memory handle. Create the model session during initialization, before guest descriptors are allocated. Some FastRPC versions use a pipe with `select()` and crash if its descriptor exceeds 1023. The current early prewarm and refusal of late initialization address the observed device failure.

Use QNN shared allocations when available, duplicate their borrowed fds for Vulkan, and verify the file size, allocation offset, external buffer support, Vulkan memory requirements and compatible memory type. The Ocarina probe required extra backing capacity while keeping the logical tensor byte count unchanged. Explicit release/acquire barriers and completion waits must order GPU and HTP accesses; staging remains available when a true import is unsupported. Cache prepared sessions and tensors for the appropriate shape and lifetime, and retain all resources until any queued work finishes.

The existing asynchronous output pack records reconstruction output with normal guest commands and delays tensor reuse until the prior output completes. The input path still drains preceding same-queue work for the input tensor. Investigate moving input preparation closer to its producer, submission segmentation at the actual resource dependency, and inference on a worker with explicit completion before the destination's first use. Measure GPU idle time, CPU replay, fence waits and memory contention before and after each change. Avoid assuming the entire input wait is new NPU overhead; it includes original work earlier on the GPU queue.

### Packaging and fallback

The current [runtime builder](../nxnative/dm/android/npu/build.py) uses explicitly provided QNN-enabled ORT and QAIRT AARs. Standard Android builds retain their existing dependencies. Optional packages need the correct native runtime libraries, skeleton, license notices, application classloader setup where required, and a model file available on the game data volume. Confirm at runtime that the target supports the required execution provider, image format and sizes, and required memory interchange. A driver or model failure before output writes selects the appropriate original reconstruction path.

Default settings should only advertise backends supported by the actual game profile, device and validated runtime. Diagnostic selection and mode-cycling are useful during development. Player-facing options can use the existing profile settings and launcher infrastructure once the runtime and fallback paths have qualified for that title. A package may offer the Vulkan scaler, NPU scaler or original path based on measured differences in quality, frame pacing and power. The fastest isolated neural model is insufficient evidence for a general default.

For the tablet, check mounted volumes before any APK installation.

```sh
adb shell sm list-volumes all
adb shell pm path <test_package>
adb shell dumpsys package <test_package>
```

Install APKs and app-private data on the adopted microSD. Put game images, models, captures and benchmark logs on portable microSD. Verify the selected paths for each run, and ask before substituting internal storage if a card volume is absent. Use an independent save or isolated disposable replay rather than overwrite the player's save. The current headless experiment used an external test-only disposable-save commit gate because the portable exFAT filesystem did not support atomic exchange. Normal app saves retain their private adopted-volume path.

## Validation for a new title

A replacement should first reproduce the target scene and then demonstrate the performance benefit with actual device measurements.

### 1. Exact and isolated checks

- Verify the model and original captured pass perform nontrivial work. Confirm declared resource reads, expected output extents and formats, and every auxiliary write or state dependency.
- Compare original output against both the candidate and a simple baseline with correct color transfer, HDR range and output crop. Retain raw captures privately alongside reconstruction timings. Report image metrics and inspect corresponding visual detail; include dark interiors, highlights, HUD/text edges, foliage/alpha and fine geometry.
- Exercise original and replacement shapes, resource and model initialization failure, unsupported formats or capabilities, and runtime fallback.
- For shared-memory imports, verify actual tensor bytes, output equivalence to staging, and alternating distinct inputs after buffer poisoning. Validate synchronization and resource reuse through size changes or frame-in-flight transitions. Passing a single constant input is insufficient to check inter-device coherence.

### 2. Temporal and gameplay checks

- Choose a reproducible save, camera position and route. Test the same build, shader bundle, render settings, device driver, storage location, warmup policy, thermal conditions and frame cap for each backend.
- Keep stationary and moving-camera measurements separate. Add scene cuts, loads, menus, UI fades, dark-to-bright transitions, history resets and changes to dynamic resolution. Temporal methods also need visible disocclusion and fast panning checks.
- Alternate matched blocks and record actual selected backend and fallback counts. A block is usable only when the requested workload ran throughout its measured window. Ocarina used four rounds of 120-present blocks, with 90 central samples per block and exact dispatch counts.
- Measure isolated GPU pass and NPU inference time, submitted/rendered cadence, actual displayed cadence, frame p50/p95/p99, long stalls, CPU replay and wait intervals, GPU timestamp spans, memory and thermal/power behavior where available. Separate trace/readback runs from timing runs. A timestamp interval spanning submissions can include queue and CPU delay.
- When reconstruction becomes a small part of the frame, profile the remaining render passes by shader identity and geometry count. A temporary scissor reduction can bound the contribution of raster coverage while preserving draw and vertex work; restore the original scissor before validating picture quality. In Ocarina's expensive model pass, reducing coverage to about 1/64 lowered its measured time from 26.70 to 24.38 ms. Subsequent investigations should separate vertex shading, primitive processing, buffer bindings and dependencies. [Model pass attribution and evidence](../nxnative/dm/games/0400486024DEC000/README.md#model-pass-raster-and-geometry-attribution-2026-12-18).
- Maintain optional scene-quality overlays alongside reconstruction choices. If geometry is the bottleneck, investigate authoring controls for foliage density, distance and independently authored layers, then verify the asset's exact identity and actual read by the game. A device profile can select a qualified quality tier using GPU and driver identity, matched scene measurements and a tested full-quality fallback. Treat scene file schemas and settings as title- and update-specific until their semantics are established. Preserve the original resources and validate both depth and color coverage for any mesh-level simplification. [Foliage quality overlay workflow](../nxnative/docs/reference/rendering.md#qualify-scene-authored-foliage-quality-overlays).
- Ocarina's first qualified outdoor quality overlay is the child Kokiri Forest reduced preset on Adreno 840. Increasing the authored turf divisor and reducing two undergrowth distances reduced the observed leaf draw's indirect groups from 341 to 251–252 and raised stationary displayed FPS from 17.47 to 18.81. This is a device-and-scene measurement. The generated full and reduced profiles are explicitly selected at launch. Extending automatic GPU-tier selection requires measurements of additional scenes, GPU/driver combinations and the effect of disabling individual authored layers on gameplay. [Kokiri foliage evidence](../nxnative/dm/games/0400486024DEC000/README.md#scene-authored-foliage-quality-and-mesh-work-2026-12-19).
- The Ocarina scene inventory now verifies all 43 original foliage resources against the extracted mirror and records exact hashes and typed fields. Only the child Kokiri Forest and child/adult Graveyard resources explicitly author both undergrowth distances. Six additional scene-local overlays are prepared for eventual gameplay qualification. Several authored scenes have density and blade-floor values of one, making blanket parameter scaling inappropriate. The device selection policy therefore retains original quality when no exact measured GPU/driver, title build and source identity are qualified. The current startup mounts RomFS before Vulkan adapter initialization, so automatic runtime selection requires either a fresh pre-mount adapter identity or a verified matching persisted qualification.
- When a reconstruction problem follows excessive scene lighting, capture upstream image and buffer contracts before adjusting exposure. A new volume-capture diagnostic preserves actual 3D texel encodings and allows separate CPU reconstruction of compute outputs, with partial binding selection available for shaders with unsupported resources outside the selected diagnostic set. Ocarina's mask filter and final scattering integrator matched their independent CPU implementations with the captured inputs. This directs lighting investigation toward upstream coefficients rather than changing reconstruction math. [Volumetric capture and streaming findings](../nxnative/dm/games/0400486024DEC000/README.md#streaming-frame-pacing-and-volumetric-lighting-checks-2026-12-19).
- Reuse verified renderer and translator mechanisms across titles. The Ocarina read-only vertex range-cache trial applies the existing wide raw-address lookup cache to two compatible shader programs, reducing the matched model pass from 16.44 to 7.85 ms and raising displayed FPS from 14.32 to 15.78 with FSR active. Its current selection is key-scoped and experimental. Future automatic selection needs an independently validated helper signature, map and interface contract, original fallback, image parity and timing across supported scenes.
- Capture raw HDR scene inputs before evaluating reconstruction quality. In Ocarina's actual post-Saria gameplay checkpoint, matching recorded scene and bloom inputs to the tone-mapping draw reproduced its GPU output with mean absolute linear-RGB error 0.00403. Missing material coverage exposed bright sky through surfaces, and restoring 22 equal-depth draw combinations substantially reduced saturated output regions. With the restored coverage active, two native mesh draws produced localized HDR spikes. Validate material coverage, atmosphere and exposure alongside the upscaler. [Post-Saria gameplay evidence](../nxnative/dm/games/0400486024DEC000/README.md#live-post-saria-gameplay-and-visual-defect-attribution-2026-12-18).
- Attribute the first anomalous HDR write with an unfiltered draw history that includes indexed, mesh and indirect draws. Check the captured attachment, raw format, depth and draw order. Narrow the subsequent diagnostic to the confirmed producer and use a skip/return control plus numbered, stage-specific shader output probes that preserve its bindings and varying interface. A shader identity in a filtered history only establishes the point at which the value was observed. [Mesh-material attribution](../nxnative/dm/games/0400486024DEC000/README.md#unfiltered-mesh-material-attribution-2026-12-18).
- Qualify shader translation and reconstruction independently. Ocarina's lighting material transported integer array-layer indices as subnormal floating-point values, which caused an incorrect texture slice to be sampled on Adreno. A proof-checked SPIR-V bundle repair recovered 136 sites across 34 fragment programs. The isolated correction reduced the main-pass maximum HDR from 2944 to 43 and removed all 2024 pixels above 100, with matching geometry depth. Preserve the original bundle and a per-program repair manifest, and incorporate the validated repair into the shader preparation stage for future titles. [Array-layer correction](../nxnative/docs/reference/rendering.md#recover-integer-array-layer-indices-transported-through-float-phi).
- Attribute the residual GPU workload after installing an upscaler. The Ocarina corrected-scene comparison used repeated 20-second display windows and independent pass timestamps to qualify live compute and vertex range-cache candidates. The selected shader set increased mean FSR gameplay display from 16.86 to 17.87 FPS, with a separate NPU window at 17.33 FPS. The compute shader selector maintains independent cached pipelines and preserves runtime adaptations and reconstruction fallback. Keep the original shader bundle, validated candidate hashes, actual backend and module-selection logs, and matched motion trials with the device-specific preset. [Corrected-scene performance evidence](../nxnative/dm/games/0400486024DEC000/README.md#corrected-scene-performance-and-atmosphere-attribution).
- Keep timings and images under the title's work directory; publish game-note evidence and limitations. A headless complete run demonstrates renderer execution and rendered cadence. Displayed FPS requires a presentation-timestamp measurement on the device.

The Ocarina result is a useful comparison design. The current NPU inference is fast, but its live frame-rate improvement was 3.2% on the measured stationary forest scene. FSR delivered 21.3% there. Validation must therefore support choosing the GPU scaler when it performs best, even on devices that support the NPU.

## Integration into the port workflow

The production port already surveys/extracts the title, selects or derives a profile, rewrites modules, splits shader containers, translates shaders, builds the host APK and packages local game data. [Pipeline implementation](../porter/pipeline.py) and [architecture](ARCHITECTURE.md). Switch 2 developer builds currently have their own direct build paths for titles the standard porter does not accept, so use the same reusable inventory and backend contract in both workflows.

The proposed rollout has five milestones, with evidence-driven enablement per game.

| Milestone | Implementation work | Demonstration |
| --- | --- | --- |
| Inventory | Add upscaler candidate reporting to the shader split/profile survey and explicit runtime DLSS observations. Include architecture, build identity, provenance and classification. | Inventory the known candidate titles and filter out Switch 2 companion packs that are inactive on Switch 1. |
| Verified contracts | Capture a reconstruction boundary and its typed views, shape and layout, side effects and where it feeds the scene. Express the observed signature in profile data. | Ocarina's current guard represented as data, followed by a second spatial title with verified equivalent or different formats and dimensions. |
| Reusable spatial backends | Move Ocarina's fixed-shape GPU/NPU bridge into a generic scene evaluation path, with optional model/runtime preparation and explicit device capability selection. | A second title executes a validated spatial substitute; staging and original fallback work, and no unintended dispatch is replaced. |
| Explicit temporal DLSS | Implement an Android temporal adapter at `OP_DLSS` that consumes the recorded resources, with extended network lifetime and texture-view semantics where required. | An explicit DLSS title retains stable static views and correct moving-camera reconstruction across history resets, compared to the existing engine path. |
| Port-pipeline selection | Persist validated compatibility in build-specific profile metadata; package only the required optional provider/model and connect the existing launcher settings. Add representative cross-title regressions and per-device capability testing. | A port run reports candidates, verified supported choices and fallback behavior, while titles without a verified replacement continue normally. |

The original NDSR network work and faster asynchronous scheduling can advance alongside these steps. Start with the verified Ocarina signature, then use the existing asset and runtime evidence in the inventory above to prioritize representative titles. Preserve build gates and evidence when new game updates change shader keys or binding layouts. A model and runtime compiled for one Snapdragon generation must be verified on the actual target rather than assumed to work across the family.

The pipeline should eventually be able to answer, per game and device, which upscaler was detected, what evidence establishes it, which provider is compatible, what quality and timing were measured, and what path the renderer actually chose.
