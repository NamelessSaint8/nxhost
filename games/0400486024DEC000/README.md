# The Legend of Zelda: Ocarina of Time (Switch 2) — `0400486024DEC000`

A Switch 2 title, dumped loose as `exefs/` (`main` 29.9 MB, `sdk` 7.8 MB, `subsdk0` 533 KB, `rtld`) and `romfs/` (25 GB) from update **1.1.1**
(`Product.100`/`Product.111` tables, `RegionLangMask.txt` `111`). Nintendo EPD's engine (Nin_Ounce: sead / agl / gsys, Phive), SDK **22.2.8** (the `sdk`
names its spec `Ounce`), NVN2 with Ampere shaders. **Android now runs all eleven captured compute programs without abort parking or dispatch skips.**
Isolated precompilation avoids the native allocator failure. Logical-warp handling, two optimizer liveness bugs, storage-image usage and
transposed LDSM addressing are corrected. Earlier builds rendered a recognizable moonlit field while neural stores were missing.
Decoded pictures, CPU readback and GPU planes match the source movie; the earlier black captures were its opening fade.
**The corrected network now renders clean movie frames with every neural pass active.**
Logging and lookup improvements bring the ordinary game to about 241.64 ms per frame (4.14 fps).
A separate native cooperative-matrix experiment measures a further gain, with numerical equivalence still open;
see [the latest experiment](#follow-up-2026-11-17-cooperative-only-log-specialization).
The full rebuilt bundle now renders readable New Game and Options text over the title movie. The missing text was a guarded
deferred-register-write bug in the translator. Down selects Options, A opens it and B returns to the title menu.
Visible Options labels now render after adding omitted UI shaders, and New Game reaches the narrated tapestry opening.
The preserved autosave now reloads into player-controlled gameplay in Link's
house, with textured room surfaces, tunic, face and hair. Dark limbs and long
black triangles remain. The latest completed saved-route windows are about
35–37 ms at the median and 53–56 ms at p95 with diagnostics and image retention
enabled; this does not establish locked 30 FPS. See the
[November 21 follow-up](#follow-up-2026-11-21-character-materials-and-renderer-validation).

Reference: `NX2navi-0.5.0` beside the dump is a static recompilation of this game (v1.1.1) to Windows x86-64 with a Vulkan renderer. It is read for
**what the game asks of the SDK** — its architecture notes enumerate the services it had to serve (`fs`, `hid`, the audio renderer, `nn::codec`
movies, applet/account, the three-core scheduler) and the NVN2 commands it replays. Its additions are all rights reserved and its code is not copied
here; only the facts about the title are used.
The [December 10 comparison](#december-10-comparison-with-other-vulkan-renderers)
covers current ReLink and Triforce releases and Swap2-Native's Adreno measurements.

**Target order: Android first, Metal/Mac second.** Android has a profile and an observed-path Vulkan bundle. The tablet has 15.2 GB usable memory;
the guest's reported 12 GiB application pool and virtual reservations do not establish its resident-memory requirements.

## Resume here (2026-12-22)

**Paused by the user on 2026-12-22.** The full handover is outside the repo, with the kept builds, shaders, data pack and test
scripts: `/Volumes/Data/Switch/Zelda Ocarina of Time/0400486024DEC000-work/kept-20261222/RESUME.md`.

**Where it stands.**
- Presentation reaches 30 fps: tn35a walked the stream route at 29.2 fps with 96.4% of frames on time, and turning measured
  98-99.7% (tn19a, tn20a).
- The user reports that Link moves in slow motion (looks 15-20 fps) while the counter says 30, and that the colours are far off.
  Neither has been measured: on-time frames show present cadence, not the game's own speed.
- tn36a had two freezes of 9-11 s.

**Best recipe.** Test app v39, the player preset `player-v39-full158-env.txt`, bundle `bisect-route96-tex-full158.dmsv` and pipeline
cache `vk_pipeline_cache.player-20261222-full158.bin`. What each part of it buys:
- the terrain tile uploads in `game.tsv` (the black bands);
- `DM_VK_X_CUTANY=1` (39 to 33 ms a frame);
- cube faces and leaf compute every third frame;
- four slots and `DM_VK_PRESENT_DIVISOR=fit`;
- internal storage with the keep-awake read (the 1 s microSD stalls);
- pipeline warm-up on;
- lookup caches in vertex, pixel and mesh shaders;
- the missing route shaders (white Link) once the 256-key cap was lifted;
- speculative texture-handle reads;
- descriptor pool caps of 16,384 (the 3 GB of driver memory that `DM_VK_MEMREPORT=1` named).

**Next, in order.**
1. Game speed against wall time: time one action, `DM_FPS_PIN` 30 vs 60, and the vsync events the game waits on.
2. Colours against the real game.
3. The freezes.
4. The ~15% GPU gap in heavy views.
5. Bindless for the 1,404 per-pixel texture shaders.

The dead ends are listed in RESUME.md and in the dated sections below.

## What it needs

| Setting | Where | Why |
|---|---|---|
| `sys_resource 0x3000000` | [`game.tsv`](game.tsv) | the NPDM declares 48 MB, so the SDK's `IsVirtualAddressMemoryEnabled` is true (Donkey Kong Bananza's declares none) |
| the memory keys | `game.tsv` | 12 GiB reported application pool, 32 GiB virtual reservation; the title requests and receives a 9.20 GB heap; resident requirements remain unmeasured |
| `render_cond on` | `game.tsv` | agl's conditional clears, as on Bananza and Splatoon Raiders; to be confirmed on this game |
| zstd dictionaries | `Pack/ZsDic.pack.zs` | every RomFS `.zs` names one of four dictionaries (IDs 1 `zs`, 2 `bkprb`, 3 `bcett.byml`, 4 `pack`); `shader_split.zs_dicts` reads them and the census now loads them too |

The four dictionary IDs are not in pack order — `pack.zsdic` is third in the SARC and fourth by ID. Each dictionary records its own ID at +4 of its
0xEC30A437 header, which is what a frame's header names, so the table is read from the dictionaries rather than assumed.

## Boot (Mac)

The 2026-11-09 run reaches `nnMain` and the first NVN2 setup. Two steps stopped it on the way:

1. **`SetHeapSize OOM: req 0x18ce00000 > cap 0x130000000`** — the Splatoon Raiders split left 4.75 GB of heap for a title that asks 6.22 GB. Mario Kart
   World's reservation (25 GB reserve, 16 GB alias, 256 MB stack and a 256 MB gap) leaves 8.5 GB, and the host then reports
   `[mem] heap 6.70 GB (heap region 8.50 GB)` and carries on. This is the one measured memory number so far.
2. **`FATAL cannot read the shader map …/shader_map.tsv`** — until the split wrote the tables. Everything before it already ran: the RomFS mounted,
   `nvnDeviceGetInteger` answered API **231.40** (SDK 22, Switch 2), a 2560x1440 swap chain of 3 textures at interval 1 was created, the address
   regions were allocated, and CPU-written textures (serials 27–44) uploaded through the Metal layer.

3. **The 2,376 libraries it asks for are not the wall** (measured 2026-11-09, correcting the first reading). A targeted build of exactly the requested
   keys produced **2,324 of 2,376**; the 52 misses are all `Ampere 927 … task/mesh`. Booting on that cache gave **0 load failures** and the game aborted
   at the same `Result 0xa99` / `sdk+0x1f61ac`. The abort was never the missing libraries.
4. **`auddmg:u` is the wall.** Immediately before the abort the log says
   `[RED] sf: the game connects to service auddmg:u itself, which the host does not serve` — the Switch 2 audio device manager, a service the SDK does
   not proxy through its own registration. Its connect returned `ResultNotRegistered` and the title aborted. Serving the session and the HIPC close moves
   the failure one step later: `auddmg:u` command 0 (`OpenVirtualDeviceManager`) returns an **object/handle**, this host's generic session answers objects
   and handles with zeros, and the client dereferences null (`SIGSEGV at sdk+0x2ace08`, then inside the abort path at `sdk+0x2abf00`).

The reference port's `auddmg:u` shows what the manager answers afterwards: command 0 opens the manager, then `0` lists virtual output devices, `100`
returns the default output device's name, `300` checks a stream format, `401` returns a 0x228-byte properties block (a game this size sizes its mix from
it), `500` hands out a state-change event, and `700`/`800` attach and detach streams. So the next step on this title is a real service, not another
shader.

The modules rewrite as they are: `main` 48,889 plain sites, 861 conditional, 1,264 `tpidr` and 66 spin waits; `sdk` with 2 registered cuts, 5
observation gates and 57 SVC sites; `subsdk0` and `rtld`. The SDK's `AddressRegionManager node area 1 GB → 62 MB` patch matches; the
`AllocateAddressRegion` alignment patch still reports a version gap against SDK 22's code shape, as on Mario Kart World.

Run recipe:

```
make -C engine/host GAME=0400486024DEC000 -j8 dmhost
DM_MSL_DIR=$W/shader/metal_cache DM_MEM_CAP_GB=48 DM_ROMFS="…/dump/romfs" DM_SAVE=$W/save DM_TEMP=$W/tmp ./dmhost $W/patched
```

with `$W` this title's work tree (`.gamedump/OcarinaOfTime/` here) and `patched/` written by `engine/tools/patch_nso.py` for all four modules. The dump's
`main` is ZBIC-compressed (NSO flag bit 7), so the tooling needs the optional `zbic` package.

The shader build needs `TMPDIR` set to the work tree: `dmsh_build.py` puts its intermediate MSL under the system temp, and at this title's 56,339
programs that is several GB in `/var/folders` (measured: about 5.8 GB of a run in progress, and 19 GB left behind by two runs that were stopped). With
`TMPDIR=$W/tmp/dmsh` it stays on the external volume, and the build's content-addressed cache makes a restart cheap.

## Shaders

Census (`nvn2_shader_census.py`, after the dictionary fix):

| | |
|---|---|
| files holding shaders | 13 of 8,184 candidates |
| stage programs | **122,083** (57,085 vs, 60,612 ps, 3,566 ds, 820 cs) in **33,939 unique** programs |
| instructions | 38,060,208 in the unique programs |
| translator (arch sm86) | **33,056 of 33,939 translate (97.4%)**, 883 fail |
| failures | 845 task/mesh (`Ampere 927`, ISBERD/ISBEWR — no task/mesh pipeline), 22 opcode `243`, 10 `f8c`, 6 `3a9` |

The task/mesh set is this host's known Switch 2 gap (the 26 refused programs of Mario Kart World, a few hundred in Bananza's terms, here 845), and it
is large because the game draws with mesh shaders rather than because the translator is weaker here. The other 38 are ordinary unimplemented Ampere
instructions (`243`, `f8c`, `3a9`), 26 of them in compute.

122,083 stage programs is roughly ten times Mario Kart World's 11,603 and five times Bananza's 22,852, so the first full translation and pipeline
build will be long even though the unique-program count is smaller than the stage count suggests. That cost is the reason the profile's tables are
split and built in the background rather than inline in a probe.

## Found on this game

- [Queue file-backed image restores independently](../../../docs/engine/reference/rendering.md#queue-file-backed-image-restores-independently) — avoid CPU fence waits in eligible color/depth restores while retaining independent GPU-copy lifetime.
- [Elide file-backed restore before a proved whole depth clear](../../../docs/engine/reference/rendering.md#elide-file-backed-restore-before-a-proved-whole-depth-clear) — verified full-clear eligibility avoids restoring overwritten shadow-map pixels.
- [Capture full 3D compute image inputs and outputs](../../../docs/engine/reference/rendering.md#capture-full-3d-compute-image-inputs-and-outputs) — captured atmosphere volumes permit CPU verification of the actual integration and mask filter.
- [Qualify scene-authored foliage quality overlays](../../../docs/engine/reference/rendering.md#qualify-scene-authored-foliage-quality-overlays) — resource overlays give explicit grass and ground-cover quality choices, with an original-quality control and guest-read verification.
- [Initialize FastRPC before guest file descriptors accumulate](../../../docs/engine/reference/rendering.md#initialize-fastrpc-before-guest-file-descriptors-accumulate) — early NPU graph preparation avoids the observed vendor listener abort.
- [Share NPU tensors through padded DMA-BUF allocations](../../../docs/engine/reference/rendering.md#share-npu-tensors-through-padded-dma-buf-allocations) — validated direct sharing between Adreno and Hexagon with explicit ownership transfers.
- [Order NPU output packing with guest GPU work](../../../docs/engine/reference/rendering.md#order-npu-output-packing-with-guest-gpu-work) — asynchronous packing reduces an extra wait; live frame timing determines the benefit.
- [Select validated reconstruction backends with a shared fallback](../../../docs/engine/reference/rendering.md#select-validated-reconstruction-backends-with-a-shared-fallback) — either optional processor can fail while the other produces the scene.
- [Attribute GPU image restore stalls](../../../docs/engine/reference/rendering.md#attribute-gpu-image-restore-stalls) — timing split isolates adopted-storage reads, transfer waits and allocation; advisory kernel-cache retention remains experimental.
- [Rebase direct indexed draws within shared Vulkan buffers](../../../docs/engine/reference/rendering.md#rebase-direct-indexed-draws-within-shared-vulkan-buffers) — reduce index binding changes without modifying the index stream or merging draws.
- [Scope vertex and fragment shader experiments to selected pipelines](../../../docs/engine/reference/rendering.md#scope-vertex-and-fragment-shader-experiments-to-selected-pipelines) — live stage-specific alternate modules and numbered fragment output probes, with independent depth and color verification.
- [Recover integer array-layer indices transported through float Phi](../../../docs/engine/reference/rendering.md#recover-integer-array-layer-indices-transported-through-float-phi) — proof-checked texture array coordinate repair for subnormal integer register transport on Adreno.
- [Scope compute shader performance experiments](../../../docs/engine/reference/rendering.md#scope-compute-shader-performance-experiments) — live shader-key selection for unchanged-interface compute candidates, independent of reconstruction and graphics pipelines.
- [Preserve raw HDR values and source identities in pass captures](../../../docs/engine/reference/rendering.md#preserve-raw-hdr-values-and-source-identities-in-pass-captures) — inspect the actual HDR inputs to the bright exterior tone-mapping pass.
- [Batch native indirect mesh argument preparation](../../../docs/engine/reference/rendering.md#batch-native-indirect-mesh-argument-preparation): validated nested-stream batching removes 18 preparation runs per frame; mixed FPS results keep it experimental and off by default.
- [Inventory Vulkan counter use](../../../docs/engine/reference/rendering.md#inventory-vulkan-counter-use-before-adding-queries): real occlusion work and conservative unknown conditions are measured before implementing query results.
- [Completed Vulkan occlusion results](../../../docs/engine/reference/rendering.md#completed-vulkan-occlusion-results-retain-queue-and-report-lifetimes): cumulative query prefixes, submission storage and report-address lifetimes are checked before enabling culling.
- [Audit guest memory-budget queries](../../../docs/engine/reference/memory.md#audit-guest-memory-budget-queries): repeated queries omit 3.34 GiB of mapped alias pages in this route; reporting and enforcement need a coordinated change.
- [Ampere unsigned-byte F2IP conversion](../../../docs/engine/reference/shaders.md#ampere-unsigned-byte-f2ip-conversion-is-missing) — verified byte conversion restores missing foliage color shaders; packing and geometry agreement remain separate checks.
- [Compressed block views as Vulkan attachments](../../../docs/engine/reference/rendering.md#compressed-block-views-as-vulkan-attachments) — retain the integer block view and its attachment usage.
- [Array varyings need matching SPIR-V interface types](../../../docs/engine/reference/shaders.md#array-varyings-need-matching-spir-v-interface-types) — location padding alone can pass validation while returning wrong alpha.
- [Uniform texture-pool handles exceed the descriptor ABI](../../../docs/engine/reference/shaders.md#uniform-texture-pool-handles-exceed-the-descriptor-abi): prove read-only material expressions and resolve selected descriptors.
- [Per-fragment shadow handles](../../../docs/engine/reference/shaders.md#per-fragment-shadow-handles-cannot-be-evaluated-as-draw-constants): preserve pixel-dependent selection with a complete compact descriptor map; experimental and off by default.
- [Capture unavailable material draws](../../../docs/engine/reference/rendering.md#capture-unavailable-material-draws-before-pipeline-compilation): bound material captures and export prospective states.
- [Rasterizer discard ignores dynamic stencil declarations](../../../docs/engine/reference/rendering.md#rasterizer-discard-ignores-dynamic-stencil-declarations): preserve API validity around graphics storage producers.
- [Subgroup expressions move into divergent consumers](../../../docs/engine/reference/shaders.md#subgroup-expressions-move-into-divergent-consumers): preserve participating lanes in optimized mesh output and reductions.
- [Native compiler exhausts the host takeover stack](../../../docs/engine/reference/shaders.md#native-compiler-exhausts-the-host-takeover-stack): Android reserves adequate guarded compiler stack.
- [Vulkan mesh output accounting excludes primitive indices](../../../docs/engine/reference/rendering.md#vulkan-mesh-output-accounting-excludes-primitive-indices): admit interfaces that fit the actual output budget.
- [Native one-dimensional indirect mesh records](../../../docs/engine/reference/rendering.md#native-one-dimensional-indirect-mesh-records): replay the GPU-written count and first group.
- [Indirect waits and shader-identity timing](../../../docs/engine/reference/rendering.md#attribute-indirect-waits-and-gpu-passes-by-shader-identity): separate argument synchronization from expensive model passes.
- [Missing fragment shaders are not intentional depth-only programs](../../../docs/engine/reference/rendering.md#missing-fragment-shaders-are-not-intentional-depth-only-programs): unavailable fragments no longer create invisible depth writers.
- [Logical NVIDIA warps on wider Vulkan subgroups](../../../docs/engine/reference/shaders.md#logical-nvidia-warps-on-wider-vulkan-subgroups): corrected Android job configuration and Ampere lane exchanges.
- [Native compiler exceeds the allocator mapping budget](../../../docs/engine/reference/shaders.md#native-compiler-exceeds-the-allocator-mapping-budget): isolated cache preparation avoids the Scudo failure; cold compilation still needs substantial memory.
- [Dead matrix results detach live inputs or erase output calls](../../../docs/engine/reference/shaders.md#dead-matrix-results-detach-live-inputs-or-erase-output-calls): two shared optimizer liveness fixes, with separate-result and call-order GPU regressions.
- [Storage views require image creation usage](../../../docs/engine/reference/rendering.md#storage-views-require-image-creation-usage): ordinary conversion and reconstruction outputs lacked Vulkan storage permission.
- [Transposed LDSM scales byte addresses as a memory stride](../../../docs/engine/reference/shaders.md#transposed-ldsm-scales-byte-addresses-as-a-memory-stride): fixed the nondeterministic movie-reconstruction bands; the captured movie input remains nearly black.
- [Decoder-to-GPU provenance](#follow-up-2026-11-15-decoder-to-gpu-provenance): the early black input is the source movie's fade; later pictures render, with decoded/readback bytes and GPU planes independently verified.
- [Vector HMMA gathers with bounded tile reuse](../../../docs/engine/reference/shaders.md#vector-hmma-gathers-with-bounded-tile-reuse): integrated compute acceleration, preserving the scalar helper's results and reducing measured frame work by about 45%.
- [Guarded deferred writes overwrite newer register values](../../../docs/engine/reference/shaders.md#guarded-deferred-writes-overwrite-newer-register-values): corrected collapsed glyph geometry and restored menu text.
- [Android reserved global-memory descriptors bind zero buffers](../../../docs/engine/reference/shaders.md#android-reserved-global-memory-descriptors-bind-zero-buffers): binding and visibility corrected; the active neural path exposes another rendering defect.
- [Android raw global memory exceeds 4,095 pool ranges](../../../docs/engine/reference/shaders.md#android-raw-global-memory-exceeds-4095-pool-ranges): first-scene streaming exceeded the table and shader search capacity.
- [Expression propagation delays mutable reads past overwrites](../../../docs/engine/reference/shaders.md#expression-propagation-delays-mutable-reads-past-overwrites): the first incorrect nonzero weight fragment is traced to a shared-memory read moved past an overwrite; corrected full-network movie frames render cleanly on Adreno.
- [Raw write logs track pages the zero-copy backend does not consume](../../../docs/engine/reference/shaders.md#raw-write-logs-track-pages-the-zero-copy-backend-does-not-consume): controlled tensor replays isolate logging and lookup costs; coherent zero-copy outputs now omit redundant page tracking.
- [Repeated raw pointer accesses search every pool again](../../../docs/engine/reference/shaders.md#repeated-raw-pointer-accesses-search-every-pool-again): a validated invocation-private cache recovers the upsampling regression and improves the other mixed-memory pass; guarded timing can predict the wrong performance direction.
- [Native F16 cooperative matrices round products and additions separately](../../../docs/engine/reference/shaders.md#native-f16-cooperative-matrices-round-products-and-additions-separately): an independent model explains the native convolution's fractional differences.
- [Inactive multi-probe atomic logging slows a cooperative kernel](../../../docs/engine/reference/shaders.md#inactive-multi-probe-atomic-logging-slows-a-cooperative-kernel): controlled replays reproduce the gap and a coherent-only diagnostic recovers the full-game dispatch cost.
- [Offline play report sends need a completed async context](../../../docs/engine/reference/services.md#offline-play-report-sends-need-a-completed-async-context): the first post-intro abort comes from a user-scoped telemetry report.
- [Full linear virtual pools grant access to their physical backing](../../../docs/engine/reference/rendering.md#full-linear-virtual-pools-grant-access-to-their-physical-backing): a storage buffer binding in the first 3D scene exposes the lost access.
- [Trace GPU-written mesh and compute arguments](../../../docs/engine/reference/rendering.md#trace-gpu-written-mesh-and-compute-arguments).
- [The renderer's update lock](../../../docs/engine/reference/audio.md#the-renderers-update-lock-update_lock): this SDK moves the mutex used to protect voice updates.
- Every RomFS `.zs` is a **dictionary** frame: the census's first run reported no BNSH under the whole dump because the reader had no
  `Pack/ZsDic.pack.zs` table. `shader_split` already supported such frames (Tears of the Kingdom); the census did not load the table.
- `shader_map.tsv` names one shader source this dump has and Mario Kart World's does not: `Shader/ApplicationPackage.Nin_Ounce_NVN2.release.sarc.zs`
  carries the agl `sharcb` packs for the game's own passes (`FoliageShader.sharcb` among them), plus `Lib/agl/agl_resource…sarc.zs` for the engine's
  common set.

## Android (2026-11-14)

The Android host is built from the same profile (`engine/android/build.py --game 0400486024DEC000`, NDK 28.2) and the four modules are rewritten with
`DM_TARGET=android` (main 48,889 plain sites, 51,720 slot references). The 25 GB RomFS was streamed to the tablet's `/data/local/tmp` and the host run
headless over adb.

- **It reaches the same graphics frontier as the Mac and past it.** `SetHeapSize` is accepted (heap 6.70 GB of an 8.50 GB region), the 2560x1440
  swap chain is created, the Vulkan backend reports Adreno 840, `auddmg:u`'s manager (commands 0, 300, 401) and `audsmx:u`'s user session are served,
  and the run reaches `WindowCrop 0,0 2048x1152` and the first NVN2 submission.
- **The title presents at 60 fps once the abort is parked** (numbers under the abort entry below). Earlier post-assert runs that kept presenting
  did so through the host crash gate's `none == me` miss, not by design.
- **The abort is `std::terminate` from a name lookup, not an NVN check** (measured 2026-11-14, correcting the first reading). The `nn::diag`
  abort carries no message at all — `VAbortImpl` gets empty `fn`/`expr`/`file`/`fmt` — and the guest frame chain names only the SDK's
  forwarding stubs (`sdk+0xba138 ← sdk+0x7bd670 ← sdk+0x777f30`), because each stub keeps the caller's `lr`. The SDK's
  `nvnTextureBuilderSetFlags` client at `sdk+0x6b0d20` never runs in this frame: gates on its boss block and on the SetFlags slot
  (`sdk+0x6b0f50`) never fire, and `sdk+0x1055100` / `sdk+0x1055148` are simply still zero because the client was never entered.
  Two gates do fire: `sdk+0xba124` (the message-less abort entry, with a stack scan of the guest's stack) and `main+0x21f09b4` (a register
  dump inside the lookup). Together they place it: `main+0x21f0c7c` calls the SDK's terminate wrapper, guarded by `cbz x8` on a creator
  looked up at `main+0x21f0c9x` eleven instructions earlier; the registry at `main+0x4d330a0..f8` holds exactly two filled entries, `"poll"`
  (`main+0x21f1280`) and `"none"` (`main+0x21f0fb0`), the rest are sentinels with a null creator, and the name the game asks for is **`"all"`**
  (a `std::string` on the alias heap, three characters, whose `strcmp` matches nothing). The call chain is `main+0x21e3c30 → main+0x21eaa50
  → the lookup → terminate`; the surrounding strings (`grpc_poll_strategy`, `grpc.so_reuseport`, `rpc.experimental.tcp_max_read_chunk_size`)
  put it in the game's gRPC init, i.e. a background thread, not the render thread.
- **`DM_ABORT_CONT=1` parks the aborting thread and the title runs** (a diagnostic, not the console's behaviour: the parked thread may hold
  a lock). With it the run reaches **1,500+ presents**: `frame time p50 16.66 / p95 17.5 ms`, frame work p50 16.6 ms, GPU p50 1.6–3.1 ms —
  vsync-bound at 60 fps on black output. This measures presentation pacing; gameplay performance is unmeasured.
- **The picture is black because the draws have no program, not because of the abort.** One 600-present window reported
  `draws 1229, skipped (no program 1092)`. The host captured each missing key into `captured_shaders/` (35 files, 384 KB); 24 of them were
  already in the package and **11 were not — all compute**. `shader_vk.py … --capture captured_shaders` with a key list that includes them
  builds **2,398 of 2,409 shaders (168.8 MB)**, and the `is not in the bundle` errors are gone.
- **The new wall is Adreno compute pipeline creation.** With those 11 compute shaders present, the first dispatch of each compiles for
  `1.15 s`, `0.45 s`, `0.42 s`, then `45.9 s`, `13.9 s` and `2.3 s` — a run spends a minute in the driver before it can go on, and a second
  run pays the same numbers again even though `vk_pipeline_cache.bin` was saved (174 KB). Whether the driver ignores its cache for these
  pipelines or the creation cost is not caching at all is open.
- **Skipping the dispatches is not what makes the picture black** (measured 2026-11-14, `DM_VK_CSKIP=1`). With every dispatch skipped the run
  is fast and complete: `frame time p50 16.67 / p95 17.49 ms`, GPU p50 2.09 ms, **`draws 1119, skipped (no program 0, no target 0, no pipeline
  0)`** — the capture-merged bundle closed the shader gap entirely — and `dispatches 6874 (skipped 6874)`. Every presented frame is
  **0.00 % lit**. A pass dump of present 400 shows the frame is three passes, `2048x1152` twice and the `2560x1440` present target, and **all
  three read 0.00 % lit**, so nothing is lost in a composite: the passes are empty of content themselves.
- **The heap is sized from the reported total, and 9.20 GB still is not enough** (measured 2026-11-14). With `app_pool` at the console's 12 GiB
  (`0x300000000`, `mem_reserve` 34 GB) the game asks for a bigger heap and the host grants `[mem] heap 9.20 GB (heap region 15.50 GB)` — up
  from 6.70 GB at a 9.5 GiB total. The request tracks the reported number, so the constant matters: at 48 GiB (`0xc00000000`, a slip made once)
  the game asked for `0xb4ce00000` and died when the host refused.
- **The `std::bad_alloc` belongs to the three expensive compute programs, not to the heap.** Skipping exactly those three
  (`DM_VK_CSKIP=e6be82d835fbe4d3,9442573ee4ace011,0a56002cdc7e1fce`) and letting the other eight run, a 9.20 GB run gets to about 17 s and
  then aborts with no message at all. Letting **all** compute run, the same 9.20 GB heap reaches the three 45.9 / 13.4 / 2.3 s compiles and
  then `libc++abi: terminating due to uncaught exception of type St9bad_alloc` at about 40 s. So the failing allocation follows those three
  shaders — they are the ones this port added from run-time captures — and more heap does not move it.
- **`main` has no `__throw_bad_alloc` of its own** (measured 2026-11-14). Its dynamic table *imports* `__cxa_throw` and *defines*
  `_Znwm` (`main+0xf271c0`, 132 bytes) and `malloc` (`main+0x14c6c90`), so an allocation failure in `main` tails into the **sdk's**
  `__cxa_throw` — that is where the throw is, not in a local `__throw_bad_alloc`. `_ZTISt9bad_alloc` and `_ZTSSt9bad_alloc` are `main`'s
  (`0x4958438`, `0x3ed3339`) and the `sdk` binds to them, but no `adrp`/relocation in `main` refers to the typeinfo, which is what
  pointed away from a local thrower in the first place.
- **The gate on `sdk+0x7d8f44` was on the wrong address.** The dynsym's `_ZSt17__throw_bad_allocv` value `0x7d8f20` is a thunk cluster;
  the body is `sdk+0x7d91a0`, which is why the gate never fired. The live gate is now on `sdk+0x84f668` — `__cxa_throw`'s `mov x20,x1`,
  where `x1` is the `type_info` and its `+8` names the type — filtered to `*St9bad_alloc` so every other exception stays silent, and it
  prints the x29 chain of the code that threw.
- **The `bad_alloc` is intermittent, and now survivable.** It does not reproduce every run: one 120 s run with all three expensive
  pipelines compiled (`45.7 / 13.9 / 2.3 s`) threw nothing at all, while the next reached `libc++abi: terminating due to uncaught
  exception of type St9bad_alloc` again. `DM_ABORT_CONT` now also parks at a fatal **signal** (crash.c, after the dump, with
  `crash_gate`'s 15 s alarm cancelled), and the bad_alloc run then carries on: `DM_ABORT_CONT: sig 6 parks this thread, the rest of the
  process continues`, and its audio thread reports 24,000 callbacks, 19,708 of them not silent, after the park.
- **That abort never passes a hook the host can gate.** It arrives as the host's own bionic `abort` (`pc=abort+0xa0`, `lr=abort+0x7c`)
  on a guest thread whose stack is inside the guest heap, and neither the gate on `sdk+0x84f668` (`__cxa_throw`) nor the one on
  `sdk+0x7780a4` (inside the entry the loader binds for `abort`, `0x7780a0` — the `0x778080` prologue before it belongs to a different
  function) fires for it. So the signal park is the catch, not a guest-side hook.
- **The failing size is still unnamed, and it is not `main`'s `operator new`.** `main+0xf2722c` is where `_Znwm` (`main+0xf271c0`) gives
  up with no new handler installed — `x19` still holds the requested size there, and the next instructions tail-call the SDK's exception
  allocation with `w0 = 16` — so a gate sits there (id 29, `main.obs.tsv`). A run that *does* reproduce the `bad_alloc` fired it for
  nothing, which rules `main`'s `operator new` out. The `sdk` defines `_Znwm` as well — `sdk+0x84f260` is the **aligned** variant (`x0` size,
  `x1` alignment) and it gives up at `0x84f2d4` with `x19` the alignment and `x20` the size after rounding; the dynsym's value `0x84f2e0`
  is inside that function's cold block, not a separate function.
- **Neither memory refusal happens, now that both are reported.** `AllocateAddressRegion` is decided inside the guest (VammManager), so
  the host only ever saw the regions that succeeded; the ask gate now compares each request against `alias_room()` and names one that
  cannot be placed. `MapPhysicalMemory`'s refusal only existed behind `mem_map_limit`, which this profile does not set — the host was
  granting maps past the application pool in silence — so the condition is now reported either way, as a refusal when the limit is
  enforced and as a grant hardware would have refused when it is not. A 70 s run with every compute program enabled hit **neither**: 7
  address regions recorded (largest 0.30 GB of a 16 GB alias region) and 0.75 GB mapped of a 12.00 GB pool.
- **Five allocator gates are installed and all silent.** One callback (id 29) serves them by parameter: `main+0xf2722c` (`29`),
  `sdk+0x84f2d4` (`1<<8`), `sdk+0x84f270` (`2<<8`), `main+0x14c6cc8` (`3<<8`, `malloc`'s ENOMEM path), `main+0x14c6ca8` (`4<<8`,
  `malloc` entry) and `main+0xf204a4` (`5<<8`, `operator new[]` entry) — the entry gates log only from 64 MiB up. `main.obs.tsv` and
  `sdk.obs.tsv` list them. Two completed runs fired none of them: an 85 s one that reached all three expensive compiles
  (`60.3 / 13.6 / 2.3 s`) and had no `bad_alloc` at all, and a 95 s one that did abort — but with no `bad_alloc` message, so nothing in
  it is attributable to an allocation. `malloc`'s own failure path is the strongest of the five: if the heap were simply exhausted, that
  gate would fire, and it has not.
- **AV1 is now built for Android and decodes.** `android/movie_av1.c` was a stub; it is now the Mac's dav1d path, and `build.py` compiles
  `engine/third_party/dav1d` plus its arm64 assembly with the NDK (a small `android/dav1d/config.h` clears the Apple build's symbol prefix). A run
  reports `AV1: dav1d 1.5.4 decoding` and `decoder 1: first picture 1920x1080 into buffer 0`.
- **The shader bundle** covered the 2,376 keys the boot asked for; the title asks for 23 more (`vs_layout`/`ps_layout`), all in `shader_map.tsv`,
  and a title bundle with them loads (2,386 of 2,397). The full build (56,334 keys, 2026-12-22) completes: 52,417 shaders, a 4.9 GB v2 bundle,
  in 56 min on a 16-core Mac. `shader_vk.py` now keeps each module in a file and streams the bundle (`SpvFiles`, `BundleWriter`): Python peaks at
  1.7 GB, against 7.6 GB with every module resident, and the bundle is byte-identical. Left out: 3,868 pixel shaders with pooled texture handles
  (2,462 read the handle from storage inside a branch or convert a float index; 1,404 pick the texture per pixel), 32 task/mesh programs whose
  constant-buffer bindings `glslangValidator` refuses ("binding is too large"), 17 with no translator output, and 7 non-triangle mesh programs.
  The task/mesh wrap takes 43 of the 56 minutes. Three boot shaders (`TerrainGround`, `Model`) use the NVN2 `_cb0_40000000` texture pool array,
  which the Android chain does not implement yet: their reflection does not fit the bundle ABI and they are skipped.

Run recipe:

```
DM_GAME=0400486024DEC000 python engine/android/build.py --game 0400486024DEC000 --ndk <NDK 28.2> --out <W>/host --exe --lib
DM_GAME=0400486024DEC000 python engine/android/tools/shader_vk.py <W>/shader/pkg <W>/android/shaders_world.dmsv \
    --keys "$(cat <W>/android/keys_world.txt)" --capture <W>/android/captured_shaders
adb push <W>/host/dmhost <W>/android/shaders_world.dmsv /data/local/tmp/oot/
adb shell 'cd /data/local/tmp/oot && DM_ROOT=$PWD DM_ROMFS=$PWD/RomFS DM_SAVE=$PWD/save DM_TEMP=$PWD/temp DM_VK_SHADERS=$PWD/shaders.dmsv \
    DM_ABORT_CONT=1 DM_VK_METRICS=1 ./dmhost mods'
```

`keys_world.txt` is `keys_title.txt` union the captured keys: `--keys` filters, and it filters the captures out too, so a bundle built with the
title list alone silently leaves out the very programs a run just captured. `DM_ABORT_CONT` parks the gRPC `std::terminate` thread; without it
the run ends about three seconds in.

## Open

- **`auddmg:u`**: the session, the HIPC close, the manager object and the manager's answer buffer now work. Command 0 returns a move handle and the
  client sends on it; when the output descriptor resolves to the active caller's stack, the host admits it and `ListVirtualOutputDevices` writes the
  name and count (the Android run then sends commands 300 and 401). The general pointer-buffer translation is still not modelled
  (`QueryPointerBufferSize` answers 0), so a descriptor naming ordinary guest memory outside the caller's stack is not written.
- **The `"all"` lookup is resolved.** The poll factory failed its local EventFd probe; see [the current findings](#follow-up-2026-11-15-startup-fixes-and-the-native-compiler).
- **Compute execution geometry and cache preparation are corrected.** The initial minute-long per-run pipeline creation led to isolated
  prewarming with actual NVN2 local sizes and a working warm cache; see [the compiler/cache follow-up](#follow-up-2026-11-15-compiler-cache-and-logical-warps).
  Cold compilation still costs substantial time and memory.
- **The host's crash gate.** `crash_gate`'s `none == me` test never `_exit`s on the same thread, so a crashing process can keep presenting
  instead of failing cleanly. `DM_ABORT_CONT` is a deliberate park, not a substitute: the gate itself still needs fixing.
- **The opening movie picture is verified.** The bands were a transposed LDSM addressing error, and the early black pictures were the source's
  fade. Later captures show the moonlit field; see [the decoder-to-GPU follow-up](#follow-up-2026-11-15-decoder-to-gpu-provenance).
  Performance and gameplay remain open; see [the menu-coverage follow-up](#follow-up-2026-11-15-menu-shader-coverage-and-new-game) for current UI and opening verification.
- **Native allocation failure is attributed.** A fourth compute program, `d15370a382630d4e`, fails inside the Adreno compiler even with the original three skipped. See the current findings below.
- The full translation build (the rest of the 56,339 keys). The Android Vulkan chain translates the native task/mesh programs as EXT task/mesh, so
  the 845 refused by the Mac chain are not a wall there; the 3 `_cb0_40000000` pool-array shaders and the 8 Ampere-243 programs are skipped.
- The 38 unimplemented Ampere instructions (`243`, `f8c`, `3a9`).
- Memory: the 6.22 GB heap is the measured number; the game's `System/HeapSize` table is still unread, and the 12 GiB console layout the title plans
  from is not modelled.
- Android: the 25 GB RomFS reads from the tablet's data partition; the APK and its data pack are not assembled yet.

## Historical handoff (2026-11-15, before the follow-up fixes)

### What runs now

`dmhost` built from this profile, the four rewritten modules, `android/shaders_world.dmsv` (2,398 of 2,409 shaders,
168.8 MB) and `DM_ABORT_CONT=1`, on the Legion Y700 (TB323FU, Adreno 840).

| What | Measured | Commit |
|---|---|---|
| Title runs to 1,500+ presents, vsync-bound | `frame time p50 16.66–16.67 / p95 17.5 ms`, `GPU p50 1.6–3.1 ms` | `9353d726` |
| No draw lacks a program any more | `draws 1119, skipped (no program 0, no target 0, no pipeline 0)` per 600 presents | `9353d726` |
| Bundle covers what the game asks for | 35 keys captured on device, 11 of them absent (all compute); `shader_vk.py --capture` rebuild | `9353d726` |
| Heap sized as on hardware | reporting the console's 12 GiB makes the game ask more: `[mem] heap 9.20 GB (heap region 15.50 GB)`, was 6.70 GB | `517e1ade` |
| The ~3 s abort is named and survivable | gRPC creator lookup for `"all"` → `std::terminate`; `DM_ABORT_CONT` parks that thread | `eb4fa63e` |
| The `bad_alloc` is survivable too | `DM_ABORT_CONT` parks at the fatal **signal**; that run's audio thread then reports 24,000 callbacks | `21852d32` |
| Compute dispatch can be skipped, all or by key | `DM_VK_CSKIP=1` or a key list; replay summary reports the skipped count | `9353d726` |
| Both memory refusals are visible | `AllocateAddressRegion` vs `alias_room()`, and `MapPhysicalMemory` past the pool even where `mem_map_limit` is off | `7a4a4087` |

### The one open item: the picture is black, and nothing attributes it

Every presented frame measures 0.00 % lit, and so does each of a frame's three passes (`2048x1152` twice, then the
`2560x1440` present target) — so nothing is lost in a composite. Everything measurable behind it has been ruled out:

| Property | Verified by | Result |
|---|---|---|
| draws are not skipped | `replay up to present … skipped (no program N)` | 0 |
| no shader is missing from the bundle | host `is not in the bundle` lines | 0 |
| the three expensive compute programs compile | `compute pipeline end ms=` | 45.9–60.3 s, 13.4–14.5 s, 2.3 s |
| … and the cheap ones too | same | 1.1 / 0.44 / 0.42 s |
| the driver cache does not help | `vk_pipeline_cache.bin` 174 KB, same numbers on the next run | — |
| allocators never fail | gates at `main+0xf2722c`, `sdk+0x84f2d4`, `sdk+0x84f270`, `main+0x14c6cc8`, `main+0x14c6ca8`, `main+0xf204a4` | all silent |
| no C++ throw passes the sdk | gate at `sdk+0x84f668` (`__cxa_throw`) | silent |
| the guest is not refused memory | region refusal + pool-crossing reports | 0 of 0; 7 regions, largest 0.30 GB of 16 GB; 0.75 GB of a 12.00 GB pool |

These checks establish coverage and absence of the observed guest-memory refusals. They do not exclude incorrect translation, missing compute
results, incomplete initialization, or allocation failures inside the native driver.

### Pick up here — one run, no build

`DM_VK_CSKIP` with only the three expensive keys, so the cheap compute runs and the run reaches frames in ~10 s:

```
adb shell 'cd /data/local/tmp/oot && DM_ROOT=$PWD DM_ROMFS=$PWD/RomFS DM_SAVE=$PWD/save2 DM_TEMP=$PWD/temp \
  DM_VK_SHADERS=$PWD/shaders.dmsv DM_VK_NOPREWARM=1 DM_ABORT_CONT=1 \
  DM_VK_CSKIP=e6be82d835fbe4d3,9442573ee4ace011,0a56002cdc7e1fce \
  DM_VK_METRICS=1 DM_VK_PASSDUMP=400 DM_VK_SHOT=200,600 DM_VK_SHOT_DIR=$PWD/shots \
  timeout 90 ./dmhost mods > log.txt 2>&1'
```

Read `pass_00..02.ppm` luma and the `replay` line. Two branches:

- **Passes still 0.00 % lit** → the draws themselves produce nothing. Take `DM_VK_TRACE_PASS` on one frame to name the
  programs and their textures, then a `texraw` of what the present pass samples; a zero texture or an identity transform
  would be visible there.
- **Passes now have content** → compute is required for the picture, and the work is making the three pipelines compile
  *once* (a prebuilt/persistent driver cache, or a prewarm pass) rather than per run.

### Traps this hunt already paid for

- `nvnTextureBuilderSetFlags` was **not** the abort: its lazy client (`sdk+0x6b0d20`) is never entered (`eb4fa63e`, `13b50e8a`).
- A dynsym **value is not an entry point**: `_ZSt17__throw_bad_allocv` `0x7d8f20` is a thunk (body `0x7d91a0`), `_Znwm`
  `0x84f2e0` lies inside a cold block, `abort` `0x7780a0` is the bound entry of a 16-byte stub (`9b8c742d`, `10e9f99c`).
- `main` has **no** `__throw_bad_alloc`; it imports `__cxa_throw` and defines `_Znwm`/`malloc` (`9b8c742d`, `eb539566`).
- A guest abort can arrive as the **host's own bionic abort** on a heap-stacked guest thread, where no patched gate sees it
  — hence the park at the signal (`21852d32`).
- `shader_vk.py --keys` also filters the **`--capture`** keys out, so a capture-merged rebuild must pass the union.
- 48 GiB is `0xc00000000`, not 12 GiB (`0x300000000`); the wrong constant made the game ask for `0xb4ce00000` (`517e1ade`).
- `mem_map_limit` is off for this profile, so `MapPhysicalMemory` refusals were never enforced *or* logged (`7a4a4087`).

### Housekeeping left

- The `bad_alloc` itself is unnamed: it is intermittent (absent from an 85 s run, present in others) and its throw is not
  reached by any host-visible gate.
- `crash_gate`'s `none == me` bug is still there; `DM_ABORT_CONT` is a deliberate park, not a substitute.
- The three expensive pipelines are not cached between runs (174 KB cache, no effect).
- `engine/games/0400C3F00006E000/README.md` has local edits that are not part of this work.

## Follow-up (2026-11-15): startup fixes and the native compiler

These runs use a separate device host (`dmhost-eventfd`) and module set (`diag-20261115/mods`), without `DM_ABORT_CONT`.
Artifacts are preserved under `/Volumes/Data/Switch/Zelda Ocarina of Time/0400486024DEC000-work/bringup-20261115/`.
This section supersedes the earlier handoff's proposed causes and next probes.

### Resolved: gRPC startup and fiber authentication

- `"all"` is the wildcard, as in [upstream gRPC](https://github.com/grpc/grpc/blob/v1.40.0/src/core/lib/iomgr/ev_posix.cc#L150-L163).
  The guest matching branch is correct. Its poll factory (`main+0x21f1280`) reads availability through `main+0x21f3a10`.
  The probe at `main+0x21f3bd0` calls `nn::socket::EventFd(0, 0)` and closes the descriptor. ENETDOWN from the host disabled the engine.
  Local counters, read/write, poll/select and close now work; network sockets remain offline. See
  [the service mechanism](../../../docs/engine/reference/services.md#local-eventfd-wakeup-descriptors-work-offline).
- Passing that probe exposed `AUTIASP` failing at `sdk+0x16d40c` on a newly started fiber. Gates proved that signing and restore stack modifiers
  match. An independent tablet probe showed different APIA signatures on two pthreads, with identical APIB signatures.
  [Bionic resets APIAKey at pthread startup](https://android.googlesource.com/platform/bionic/+/master/libc/bionic/pthread_create.cpp).
  Android-only SDK cuts pair both initial `PACIA` instructions with `PACIB` and `AUTIASP` with `AUTIBSP`. Subsequent SDK fiber switches already
  use the shared B-key; PACGA integrity and expected-continuation checks remain intact. See
  [the thread mechanism](../../../docs/engine/reference/threads.md#initial-fiber-frames-on-android-pthreads).
- With both fixes, the run creates the gRPC dispatcher, timer and executor threads and reaches AV1 decoding without parking them.

### Corrected: captured compute execution geometry

All eleven captured compute programs had been translated with `local=[1,1,1]`, `shared=0`: they have no `shader_facts.tsv` row.
Both shader job builders now read ordinary NVN2 dimensions at control `+0x58` and shared bytes at `+0x64` directly.
For example, `d15370a382630d4e` declares `32x2x1` / 3072 shared bytes; `9442573ee4ace011` declares `32x4x1` / 5120 bytes.
All eleven rebuild with those sizes in SPIR-V/reflection. A fresh build of the complete 2,409-key observed-path request produces 2,398 shaders
(168.9 MB), with the same eight opcode-243 and three pool-array/reflection failures. Two non-triangle mesh records are reported as unparseable.
This correctness fix does **not** remove the native compiler failure below.

### Attributed: native compiler allocation failure

`DM_VK_PIPE_TIMING=1` now logs compute pipeline entry, naming creations that abort. The last unmatched entry is
`d15370a382630d4e`, dispatch groups `85x1x1`, including a run with the original three expensive keys skipped.
With corrected execution geometry the failure remains. The original three compile in 44.6 / 12.9 / 2.1 seconds before this fourth program starts.

Android backtraces now strip PAC bits from saved native return addresses and print library offsets for unexported functions.
Observed paths end in `malloc → operator new → libllvm-qgl.so+0xa050bc`, or `libc++.so → operator new[] → libllvm-qgl.so+0x369984`.
Process-filtered logcat reports `Scudo ERROR: internal map failure (error desc=Out of memory)`.

A skip-three run went from **14,515 to 65,993 VMAs**:

| Mapping kind | Before | At failure |
|---|---:|---:|
| Scudo secondary | 215 / 406 MiB | 25,956 / 2,897 MiB |
| anonymous (includes allocator guard/reservation mappings) | 5,783 | 31,520 |
| dma-buf | 6,420 | 6,420 |

RSS rose to about 3.8 GiB. The process address-space limit is unlimited; adb shell cannot read `max_map_count`.
Mapping exhaustion is supported by the count and allocator report; the exact kernel limit was not read. Stable dma-buf counts argue against
dirty-page fragmentation causing this spike. Increasing the guest heap does not address this native path.

The corrected shader is 1,592,244 bytes of SPIR-V. A bounded cleanup sequence (local load/store elimination, SSA rewrite, dead-code elimination,
instruction simplification and ID compaction) produces a validated 1,243,924-byte module in 0.4 seconds. A diagnostic bundle applying that sequence
to all eleven captures still aborts at the same program; the other three still take 43.0 / 13.1 / 2.1 seconds. No optimizer change was enabled
in the production build. Full `spirv-opt -O` was stopped after growing to 7.7 GB without completing.

### Checks and next step

EventFd passes 33 checks normally and with ASan/UBSan. SDK registry (16), paired fiber cuts (3), NVN2 compute job generation on both backends (4),
and shader-chain stamp tests (13) pass. The Android host compiles 267 sources. The available Mac regression harness has no packaged build of
this title. `make -C engine/gfx/tests GAME=0400486024DEC000 run` builds its tests but stops at `check_t_alpha` because the Metal compiler is unavailable.
Full docs checks have unrelated missing-note/link and guide-length failures. Full Python lint lacks ruff in its venv; clang-tidy is unavailable.
Targeted ruff checks pass.

A final diagnostic baseline with the freshly rebuilt bundle, `DM_VK_CSKIP=1`, and **no abort parking** reaches 1,200 presents without a crash.
The last timing window reports p50 16.68 / p95 17.72 ms, GPU p50 2.09 ms; no draw lacks a program, target or pipeline. Frames 200/400/600 and
all three passes dumped near present 400 are 0.00% nonzero RGB. Since all compute is deliberately skipped, this validates startup and pacing,
not rendering correctness or gameplay performance.

The new `DM_VK_COMPUTE_PROBE` mode reproduces the same native allocation failure **before loading any guest code**, allocating its heap or
textures, or dispatching compute. A small shader succeeds (6.73 ms), saves a 6,987-byte cache, and repeats in 0.08 ms with feedback `0x3`
(valid + application-cache hit). The failing shader can now be tested independently:

```
adb shell 'cd /data/local/tmp/oot/diag-20261115/probe && DM_ROOT=$PWD \
  DM_VK_SHADERS=/data/local/tmp/oot/diag-20261115/shaders-fixed.dmsv \
  DM_VK_COMPUTE_PROBE=d15370a382630d4e /data/local/tmp/oot/dmhost-eventfd'
```

An alternate SPIR-V representation through SPIRV-Cross GLSL and `glslangValidator -Od` passes validation and preserves descriptor interfaces
and `32x2x1` execution geometry. Its isolated creation did not finish within a 65-second diagnostic limit; no success or native failure was
observed before the timeout. It is not enabled in the build.

The isolated probe also supports `DM_VK_COMPUTE_PROBE_NOOPT=1` to request `VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT`.
This still aborts in `libllvm-qgl.so+0xa050dc`; it is not a runtime workaround.

Pre-movie frame 60/100 captures and their passes are 0.00% nonzero RGB. The investigation below subsequently gets beyond this failure with every
compute dispatch enabled. These earlier captures do not establish what a correctly rendered movie/title frame would contain.

## Follow-up (2026-11-15): compiler cache and logical warps

### Resolved for warm runs: native compiler mapping exhaustion

The failing program contains 384 global-load helper calls, 384 global-store helper calls and 768 HMMA helper calls.
Their bodies contain 522, 739 and 1,222 SPIR-V instructions respectively; exhaustive expansion would approach 1.5 million instructions.
`DontInline` does not prevent failure. Replacing helper bodies is useful only as a compile diagnostic: it permits dead-code elimination and
does not isolate a single culprit. Bounded-loop representations of the address search, dirty-page logging and HMMA accumulation also fail
under the normal allocator, including a version with local SSA cleanup. None of these shader substitutions is enabled in the build.

The decisive experiment changes **only the isolated process's allocator**. Microsoft mimalloc v3.6.1 compiles the original program in
53.47 seconds and saves a 2,414,277-byte driver cache. The normal allocator then loads it in 4.48 ms with feedback `0x3` (confirmed cache hit).
The warp-corrected program below compiles in 53.38 seconds; sampling records a maximum of **7,944 MiB RSS and 2,088 mappings**.
Its cache is 2,414,131 bytes and loads normally in 4.43 ms, also feedback `0x3`. The earlier Scudo run failed near 66,000 mappings with much
lower resident memory. This supports allocator mapping exhaustion, not a guest heap shortage. The actual kernel map limit remains unreadable.

This is a platform/driver workaround, not a fix to native compiler memory demand. The ordinary game process uses its normal allocator.
No shader operation is skipped or replaced in the successful compilation. Cache loss, a changed shader or an incompatible driver requires
cold preparation again. The external allocator is not added as a production dependency.

Reproduction artifacts are under `<NSP folder>/0400486024DEC000-work/bringup-20261115/allocator-probe/`.
The source is [Microsoft's tagged v3.6.1 archive](https://github.com/microsoft/mimalloc/archive/refs/tags/v3.6.1.tar.gz), SHA256
`2672e6a99d4579fb4bb32d9de0d63aa424ce600d31fbfaf06eb74d940d2e07a6`.
Build `src/static.c` with NDK arm64 clang, `-shared -fPIC -O2 -DNDEBUG -DMI_DEBUG=0 -DMI_SHARED_LIB -DMI_SHARED_LIB_EXPORT
-DMI_MALLOC_OVERRIDE -ftls-model=initial-exec`, the source's `include` directory, `-pthread -ldl`.
Only the cold standalone probe uses `LD_PRELOAD=/data/local/tmp/oot/diag-20261115/libmimalloc.so`.
See [the general mechanism](../../../docs/engine/reference/shaders.md#native-compiler-exceeds-the-allocator-mapping-budget).

### Fixed: physical wave64 was being treated as a 32-lane warp

A Vulkan property probe reports subgroup size **64**, minimum **64**, maximum **64**. The accessor previously inherited a default of 32.
Generated lane-ID reads were unmasked, shuffles could select the lower physical warp, and ballots/reductions selected word zero.
The upper half's HMMA lane-derived scratch offsets could also exceed the intended warp block.

Android jobs now select the existing wide-subgroup path (`subgroup_size=128`, a bound; actual lane IDs select the physical warp).
Ampere tensor shuffles and MATCH/REDUX additionally use warp-relative sources and active-mask words. Apple jobs retain the default 32-lane
path. The rebuilt translator and chain stamp are `05ce0731d5b8`; the host logs physical subgroup width.

`probes/make_warp32_proof.py` plus `probes/vk_warp32.c` pass **eleven GPU checks**, tested with both `64x1x1` and the game's `32x2x1`
workgroups. Lane IDs, LDSM, MOVM, MATCH, REDUX and all 128 HMMA result words match CPU references. Five safe legacy controls reproduce
upper-warp errors. Legacy HMMA is never dispatched because its scratch accesses can exceed their array. All six default-wave32 fixtures
remain byte-identical between the old and rebuilt translators. See [the general mechanism](../../../docs/engine/reference/shaders.md#logical-nvidia-warps-on-wider-vulkan-subgroups).

The complete bundle rebuild produces **2,398 shaders / 170.2 MB**. Exactly 195 modules change; reflection, keys, stages and flags are
identical for every entry. Runtime-captured modules independently pass SPIR-V validation. The same eight opcode-243 and three reflection
failures remain outside this observed path. The host rebuild compiles 267 sources.

### Current run: all compute executes; the image is corrupted

The corrected bundle's eleven captured compute programs are prewarmed into a 5,393,651-byte cache. The game then runs for a bounded
65 seconds using the normal allocator, **no `DM_VK_CSKIP` and no `DM_ABORT_CONT`**. Every observed compute pipeline creates successfully;
`d15370a382630d4e` creates in 7.79 ms. No native crash is reported before the diagnostic timeout.

Frames 60 and 100 remain black. Frame **200 is 25.71118% nonzero RGB**, with black-and-white rectangular corruption rather than a
recognizable movie or title screen. This supersedes the earlier all-black baseline. Steady frames after compute starts take roughly
**405–420 ms on the GPU** (about 2.4 fps); successful compilation does not make the emulated compute practical.
Artifacts are in `bringup-20261115/device/full-warp32/`, including `frame200.png`, the PPM captures, cache and log.

A second capture at present 200 localizes the corruption before final presentation: pass 0 (`2048x1152`, Vulkan format 122) is completely
black; pass 1 (same size/format) is already corrupted, with 36.60185% nonzero RGB; pass 2 (`2560x1440`, format 37) propagates it.
These images are in `device/trace-warp32/`. A live-control trace near frame 122 records the fourteen compute dispatches between pass 0
and pass 1, including two uses each of `0a56002cdc7e1fce`, `e6be82d835fbe4d3` and `a8b4fb48fee0ccf8`;
the exact ordered log is in `device/late-warp32/`. `DM_VK_TRACE_PASS` selects a **submission pass index**, not a present number:
set `env DM_VK_TRACE_PASS=1` through `DM_CTL` after compute begins to inspect the first corrupted pass's draw and bindings.

The next correctness step is to inspect pass 1's sampled inputs and distinguish bad compute output from its draw's decoding/binding.
The tablet advertises `VK_KHR_cooperative_matrix`, but its F16 shapes are `64x16x16`, `64x32x16` and `64x64x16`, all subgroup-scoped;
it does not advertise the guest's `16x8x16` shape. Hardware acceleration therefore needs a tested packing/lowering design across the
64-lane physical subgroup, not a direct replacement of each 32-lane HMMA. Correct intermediate pixels take priority over that optimization.

Focused checks pass: eleven on-device warp cases, fixture generation/validation, seventeen existing Ampere tests, four compute-state job
tests and thirteen chain tests. The five-title regression attempt selects Ocarina, Mario Kart World, Bananza, Splatoon Raiders and
Fortune's Weave because the shared Vulkan/Ampere paths reach them, but stops because none has a packaged Mac build in the configured
local regression store. Metal compilation is still unavailable. These are validation limits, not gameplay passes.

## Follow-up (2026-11-15): compute inputs and optimizer liveness

### Localized: the copy draw receives corrupted compute output

A late pass-1 trace identifies vertex `8f9728d9b2b88600` and fragment `29e3c9dd92b8a571`. The fragment shader performs a single texture
sample and copies RGBA. Its source is the `2560x1440` sRGB image at pool offset `0x348400`, written by compute
`4f41ccf24f163e0d`. A GPU capture of that sampled image already contains the block pattern, so pass 1 is not its first source.

`DM_VK_TRACE_CS=<hex key>[#n]` now traces a bounded number of dispatches using the existing descriptor trace path. It logs guest buffer
ranges, sampled/storage view formats, texture flags and Vulkan image usage, and saves the traced compute push constants under `DM_ROOT`.
The trace restores normal draw tracing afterward. This is a diagnostic mode; it does not substitute shaders or skip work.

Captures under `bringup-20261115/device/compute-inputs/` and `device/stages-liveness/` distinguish these stages:

| Stage | Observed data |
|---|---|
| AV1 Y plane, `1920x1080` | Y is 16 throughout the sampled frame |
| AV1 UV plane, `960x540` | neutral chroma, bytes 127–129 |
| conversion `49dff010b9832251` output | nearly black RGB; R/B zero, G at most one byte unit |
| reconstruction `4f41ccf24f163e0d` first sampled input | nearly black `1920x1080` RGB10A2, consistent with conversion |
| reconstruction's `512x512` sampled input | all zero in the capture; its intended contents remain to be checked |
| reconstruction's `2560x1440` output | monochrome blocks/bands despite the near-black RGB input |

The captures are from nearby presents, not simultaneous snapshots of an animated frame. Here the black planes and neutral chroma are
stable. Saved conversion push constants contain a plausible BT.709 limited-range matrix and offsets `-16/255, -128/255, -128/255`.
The final compute program also reads storage slot 2, a 12,288-byte buffer. Its real contents and expected role need isolated replay.
The external `pass1-analysis/capture-stages.py` reproduces the sequence, deriving addresses from live descriptors; zero pool offsets
must be accepted as `+0`, not just `+0x...`.

### Fixed: two optimizer errors lose live matrix computation

The old final reconstruction translation had one HMMA call with all ten input locals undefined. Its machine code contains **46** HMMA
instructions. Debug translation also retained the undefined inputs, ruling out expression propagation alone.

The IR dead-code walk followed an instruction when one result became unused without considering its other results. It detached the
inputs of retained multi-result instructions. Recursion now requires that the whole producer satisfies `IsUnused`, including every
destination and side effects. This restores all 46 matrix operations and their live input chains.

An additional GPU regression using only HMMA's second result then failed all 64 outputs: AST cleanup had removed the call assignment
because its returned value was unused. Moving a call into a later expression could also read an out parameter before the call wrote it.
AST optimization now retains call assignments in order, preserving out-parameter and memory effects. This fixes the relevant passes;
it does not disable optimization or force debug-mode shaders. See [the general mechanism](../../../docs/engine/reference/shaders.md#dead-matrix-results-detach-live-inputs-or-erase-output-calls).

The synthetic GPU proof now passes **15 cases**, including either matrix result alone, out-parameter-first reads, and varied lane
fragments/accumulators against an independent exact CPU matrix product. The unsafe pre-fix undefined-scratch cases were checked by
translation inspection before dispatch. Fixture generation additionally checks call retention, input definitions and execution order.

The updated chain is **`8d9d19113b56`**. The complete rebuild contains 2,398 shaders / 189.1 MiB; 305 modules change and all independently
validate as SPIR-V. Ten reflection records change as resource liveness is corrected; every compute-only record keeps its interface.
The same eight opcode-243 and three reflection-overflow failures remain. All eleven corrected compute programs prewarm successfully;
the cache grows to 10,717,318 bytes. Cold compilation sampling peaks at 7,952 MiB RSS and 2,097 mappings with the pooling allocator.

### Fixed: storage descriptors used images without storage usage

Both the conversion output and final reconstruction output were bound for storage writes while their Vulkan images had usage `0x17`,
which lacks storage bit `0x8`. Guest texture flags were zero or `0x8` (compressible), so creation's `IMAGE`-hint check omitted it.
Storage view creation cannot add a usage missing from the parent image.

Creation now includes storage permission for supported uncompressed single-sample colour formats and compatible linear views of sRGB
images. Restricted format lists retain extended usage when storage is available only through the twin. A storage view without the
required parent usage is rejected. Three GPU cases using the renderer's actual policy verify all 192 pixels after UNORM and sRGB
storage writes, including the restricted-list case. The real game now uses `0x1f`; corruption remains, so this is a validity fix rather
than a claimed complete explanation. See [the general mechanism](../../../docs/engine/reference/rendering.md#storage-views-require-image-creation-usage).

### Current result and next investigation

The optimizer-corrected run reaches 300 presents without a reported crash. Frames 105/110 are black; later frames have corrupted bands,
with steady GPU time roughly 380–410 ms. An additional 60-second run with corrected storage usage reaches the frame-200 capture and
still shows the bands. No compute skips, abort parking or shader substitutions are used. These are not recognizable title or gameplay
frames. Artifacts are in `device/full-liveness/` and `device/full-storage/`; the latter includes `frame200.png`.

The next useful reproducer is **`4f41ccf24f163e0d` with its actual sampled textures, 256-byte push block and slot-2 buffer**. Compare CPU
and GPU buffer bytes, then replay a small set of workgroups against known black input and inspect the packed matrix fragments and final
stores. This separates real-data addressing/translation from generic tensor layout, which the varied-fragment GPU test now covers.
Retain the valid storage policy while investigating. Acceleration remains secondary to correct pixels.

Validation passes: 15 warp/matrix GPU cases, three storage-write/readback cases, 305 changed-module validations, 17 existing Ampere
translation tests, four compute-state tests, 13 chain tests, four tool-lock unit tests and the 267-source Android build. The five-title
Mac regression attempt remains unavailable for the same missing packaged builds, and the Metal toolchain is absent.

## Follow-up (2026-11-15): BananaNative comparison and reconstruction replay

### Captured: one dispatch with its real inputs

BananaNative's Android profile lists the same `main`, `subsdk0` and `sdk` build IDs as this dump. Its
[tensor emitter](https://github.com/shamonj03/BananaNative/blob/341299f727c85fa5c58b1c44f7a7a8edabc905cc/dm/third_party/ryujinx/src/Ryujinx.Graphics.Shader/Instructions/InstEmitAmpereTensor.cs)
distinguishes LDSM's transposition encoding from the ordinary shared-memory stride. Its gameplay reports also
include NDVE movie bypasses, so they do not establish this movie path's correctness.

`DM_VK_CAPTURE_CS=4f41ccf24f163e0d#150` captures the first matching dispatch at or after present 150.
The opt-in debug path saves raw GPU buffer/image copies immediately before and after the dispatch, exact view
formats and sampler parameters, CPU storage bytes and push constants. It waits for readback and perturbs scheduling.
The reusable standalone runner is `probes/vk_compute_replay.c` in the parent workspace. Version 1 explicitly
refuses unsupported descriptor shapes or shader variants.

The captured dispatch is `80x180x1`, local `128x1x1`. Its 12,288-byte slot-2 buffer (Vulkan binding 4) matches the
CPU bytes exactly and is unchanged after dispatch. The sampled views are RGB10A2/Vulkan 64 at `1920x1080` and
`512x512`; the output is an sRGB/Vulkan 43 image with linear storage view 37 at `2560x1440`.
The first input is nearly black; the second contains zero bytes. The push segment matches the earlier 256-byte capture.

### Fixed: transposed LDSM multiplies a byte address by four

The original standalone replay reproduces the bands. Identical-input repeats differ at 723,686 of 3,686,400 pixels.
Pointer instrumentation finds 44 shared-memory access sites outside the shader's 4,608-byte allocation, each failing
in all 128 invocations of the first workgroup. LDSM's transpose bit was passed to the ordinary LDS/STS stride decoder,
which shifted the base byte address left by two. LDSM now bypasses that scaling while retaining the optional uniform
address and signed offset; other memory instructions retain their stride. See the general finding linked above.

With the fix, all 239 instrumented shared/storage pointer sites in the first workgroup stay in range. Two uninstrumented
full-dispatch replays are byte-identical. Only 46 output pixels have nonzero RGB, and every RGB byte is 0 or 1, consistent
with the captured near-black source; the bands are gone. The new transposed 8x8 half-matrix test and the previous fifteen
GPU cases pass on the Adreno 840. This fix does not add LDSM barriers or change HMMA arithmetic.

The full bundle remains 2,398 of 2,409 shaders / 189.1 MiB: **32 compute modules change**, all independently validated,
and no reflection changes. The same eight opcode-243 and three reflection-overflow failures remain. Current chain:
**`db201a5c1896`**. All eleven observed compute pipelines prewarm successfully; the cache is 16,034,104 bytes.
The allocator preload is used only for isolated cold compilation, as before.

### Measured separately: HMMA lowering

BananaNative's `hmma_lds` from the pinned revision was tested externally on the corrected reconstruction module.
With two retained tiles it lowers all 46 helper calls, validates and produces a byte-identical result for this capture.
One submit/readback measurement was 27.8 ms, against 66.6 ms for the corrected scalar helper; these single samples include
readback and are not a benchmark or a whole-frame prediction. The lowering remains an external experiment, not a shipped
shader-chain change. Non-black real inputs and broader precision/synchronization checks remain necessary.

### Current result

A normal-allocator 90-second game run reaches at least 300 presents without a reported crash or red log line,
then ends at its configured timeout.
Frame 200 is now fully black, with no bands. This is not a recognizable title/movie/gameplay frame. GPU time remains
about 400 ms: the performance experiment is not enabled. No compute skip, movie bypass, abort parking or shader substitution
is used. The decoder log reports dav1d 1.5.4 and a first `1920x1080` picture; it does not prove that later pictures are non-black.
The next investigation is the decoded movie input and its delivery into the conversion path, retaining this reconstruction replay
as a regression and comparing non-black input before adopting acceleration.

Artifacts: `bringup-20261115/reconstruction-replay/` (exact capture, scalar/experimental SPIR-V, bounds scripts/counts,
outputs and frame-200 image), `device/prewarm-ldsm/`, `device/full-ldsm/`, and `shaders-ldsm-build.log`.
Android host build, sixteen GPU cases, 32 changed-module validations, Ampere memory tests, compute-state tests and chain checks pass.
The five-title Mac regression remains unavailable because its packaged builds are absent. Documentation tests retain the pre-existing
missing game-note/Skyrim links and debugging-guide length failures.

## Follow-up (2026-11-15): decoder-to-GPU provenance

### Resolved as expected input: the early black movie frames

The early black captures did not establish a decoder or texture-delivery fault. The active movie is
`Event/Movie/Dm_Title_0005.webm`, identified by a byte-exact match of the decoder's first submitted packet to
the source file's first video packet (370 bytes, SHA-256 `4ece583d775fd427ff989538571db1285bf82aec5b904fa3a0f00db7081da89e`).
The source begins with a long dark fade. Its first submitted timestamp is zero; packet 60 is at 0.983 seconds.
Host elapsed time is not movie time: the roughly 400 ms GPU frames make this short fade take well over a minute.

`DM_CV_PIXELS=1` now traces decoder delivery and client NV12 readback. `DM_CV_DUMP=1` optionally saves sampled
pictures and each decoder's first packet under `DM_ROOT`. Both are opt-in diagnostics, with no change to normal
decode behavior. See [the general tracing procedure](../../../docs/engine/reference/movies.md#av1-movies-through-sdk-22s-decoder).

Independent checks on the longer run:

- Decoded pictures **153** and **420** match FFmpeg's source-file NV12 output byte for byte, all 3,110,400 bytes each.
  Their CPU NV12 readbacks are also byte-identical. Picture 153 has luma 16–33, picture 420 17–119.
- The GPU conversion capture at present **450**, shader `49dff010b9832251`, contains source movie picture **344** exactly:
  its R8 Y and RG8 UV bytes concatenate to the same NV12 frame. There is no observed plane upload corruption in that sample.
- A separate CPU BT.709 conversion, using the captured coefficients, limited-range offsets and bilinear chroma sampling,
  matches the GPU's RGBA8 output within **one byte per RGB channel**, with alpha 255 throughout.
- Presents **350**, **400**, **450** and **500** show the moonlit field without the former reconstruction bands. The run
  delivers at least 439 movie pictures and ends at the configured 180-second timeout without a reported crash or red log line.

The apparent lower/right border in raw screenshots is unused backing, not a demonstrated display fault. The game logs
`WindowCrop 0,0 2048x1152` for its `2560x1440` window image. Headless `DM_VK_SHOT` saves the entire backing image;
the window presenter already takes the crop. `decoder-analysis/frame500-crop.png` applies that explicit crop for inspection.
This is recognizable movie rendering, not title-menu or gameplay validation, and it remains far below real-time speed.

Artifacts: `bringup-20261115/device/decoder-long/` (raw source/readback samples, GPU conversion capture, original screenshots
and log), `decoder-analysis/` (independent source samples, conversion check and cropped screenshot), and the earlier
`reconstruction-replay/`. The Android host builds all 267 sources. The codec protocol/readback suite passes with ASan/UBSan,
both with tracing disabled and with `DM_CV_PIXELS=1`; the Mac run needs access to VideoToolbox outside the sandbox.

### Non-black reconstruction replay and acceleration candidate

An additional normal-allocator run captures `4f41ccf24f163e0d` at present 350 with non-black input.
The in-game output, two scalar replays and two replays with BananaNative's two-tile HMMA lowering are all byte-identical
(14,745,600 bytes each, SHA-256 `f2dd2d295aa9e7a5fed3de6dbf804aa297ce33fe080895134f5098765c3e62f1`).
The output has 10,501,741 nonzero RGB bytes. Scalar submit/readback times are 66.66 and 75.33 ms; lowered times are
33.65 and 32.69 ms. These few samples include readback, not a controlled throughput benchmark or a whole-frame prediction.
This extends the earlier black-input check to real movie data. The lowering remains external, not part of the production shader chain.
Artifacts: `device/reconstruction-colour/` and `decoder-analysis/reconstruction-colour-results.json`.
The next priority is compute acceleration with broader shader/precision checks, followed by the title-menu and gameplay path;
there is no observed decoder or NV12 upload bug to patch in these samples.

## Follow-up (2026-11-15): integrated HMMA acceleration

### Implemented and checked

The Android build now applies bounded vector HMMA gathers to the recognized translator helper. This is the narrow
BananaNative-derived lowering described in [the general mechanism](../../../docs/engine/reference/shaders.md#vector-hmma-gathers-with-bounded-tile-reuse),
with its MIT notice retained. Other upstream global-memory/SSA transformations are not imported. The pass preserves the original
FMA sequence and half rounding, tracks fragment changes and retains at most two converted tiles between calls.

The acceleration measurement uses chain **`81febb969b11`**, including `shader_vk.py` and `hmma_spv.py`. The full bundle builds **2,398 of 2,409** entries,
now 261.4 MiB. It lowers **15,832 calls in 62 compute modules**; all 62 independently validate, and every reflection record is
unchanged. The same eight unsupported opcode-243 and three reflection-overflow failures remain. All eleven observed movie
pipelines prewarm; the final cache is **20,762,829 bytes**. The ordinary game run uses the normal allocator and no compute skips.
Cold prewarming still uses the previously documented allocator preload; this change does not establish its removal.

The narrowed integrated pass reproduces the real non-black reconstruction capture byte for byte. Twenty GPU cases pass,
including dependent tile reuse and fragments overwritten by an earlier output. Fractional and subnormal cases compare exactly
with the original scalar helper on the same GPU. A one-half-ULP fractional difference from a strict CPU `fmaf` reference is present
in the original helper too; it is measured and retained, not silently attributed to the new pass. Integer CPU matrix cases remain exact.

The first integration (`a0a454bc03f9`) missed `ba079f68ae288dba`: its scratch variable has ID 40, and 72 `OpExtInst` instructions
outside the helper also contain the literal instruction number 40. The conservative scratch-use scan mistook those literals for IDs.
Excluding that literal operand recognizes the same exclusive-scratch contract without accepting actual outside accesses. A synthetic
opcode collision and a real outside access test both paths. This lowers 72 more calls; both real storage outputs match their captured
scalar counterparts byte for byte. This shader was unchanged in the first timing comparison, but it does contain HMMA.

Retaining zero, one or two tiles gives identical real reconstruction output. Two retained tiles remain the fastest tested setting:
about 34–35 ms including replay readback, versus 37 ms with one and 40–43 ms with zero. These are short, uncontrolled replay
measurements. For `a8b4` and `e6be`, retaining one already produces the same module as retaining two.

### Whole-frame measurement

`DM_VK_PASS_TIMES=1` now includes compute dispatches by key. `DM_VK_PASS_REPORT=200` reports at present 200;
setting it to 1 through `DM_CTL` requests the next report. The completion thread and report path synchronize their statistics.
The scalar and integrated runs use the same device, game route and graphics settings, with warmed pipelines:

| GPU work | Scalar | First integration | Final integration |
|---|---:|---:|---:|
| Sum of timed steps per frame | 401.61 ms | 221.16 ms | 215.40 ms |
| `e6be82d835fbe4d3`, each of two dispatches | 71.00 ms | 32.24 ms | about 32.1 ms |
| Reconstruction `4f41ccf24f163e0d` | 70.83 ms | 26.40 ms | 26.41 ms |
| `a8b4fb48fee0ccf8`, each of two dispatches | about 31.5 ms | about 25.9 ms | 25.92 ms |
| `ba079f68ae288dba` | 33.17 ms | 33.12 ms (unchanged module) | 27.56 ms |

This is about **46% less timed GPU work**, or **1.86x throughput**, still only around **4.6 fps**. It is not real-time playback.
The comparison is not controlled for clocks/temperature, and timed steps exclude unrecorded gaps. The unchanged shader's cost
in the first comparison is a useful control. Remaining major costs include the two `e6be` passes, two `a8b4` passes and `ba079`.
The final measurement also uses the corrected timestamp-reader lock: statistics are updated only after a successful query read.

### Navigation and remaining validation

Normal controller scripts use separate copies of the test save, with no host movie bypass or abort parking.
Short presses, five-frame holds and repeated Plus/A presses before present 600 do not establish a menu transition.
The longer `menu-long` run renders the title logo fading in at present 1,275 and fully visible at 1,500. Its route is
`f2600:A~f9,f2950:A~f9`, adapted from BananaNative's Mac test route. After the first A press the logo fades, the decoder reinitializes
at present 2,759 and the tapestry intro renders at 2,800 and 3,000. The second A does not establish another transition by the end of
the run. No missing shader keys or red diagnostics appear. This run uses the first integration; the final integration is separately
checked on the ordinary movie route. The lower title prompt appears as a dark rectangle without readable text; a recognizable menu,
its navigation and gameplay are still open. The test save contains only `account.sav`, without a gameplay checkpoint.

Artifacts: `hmma-acceleration/` (first build and `timings.json`), its `literal-guard/` (final build and 62-module validation),
`hmma-precision-proof/`, `device/prewarm-hmma/`, `device/timing-scalar/`, `device/full-hmma/`, `device/menu-long/`,
`device/timing-literal/`, and the `device/title-*` route folders.
Validation passes: twenty GPU cases, five lowering contract tests, sixteen existing warp/matrix cases, compute-state tests,
chain-header and tool-lock/environment checks, and the 267-source Android host build. The five-title Mac regression remains
unavailable for absent packaged builds; full Metal rebuilds remain unavailable for the missing Metal toolchain.

## Follow-up (2026-11-15): guarded scoreboards and menu text

### Missing text resolved at the glyph producer

The title's dark prompt was collapsed geometry, not an empty font or a failed upload. The first glyph target is
**242x40 RGBA8**, drawn with vertex shader `b19e1bdd247555ec` and fragment shader `9b310b3349825e9a`.
Its sampled **256x46 R8** atlas contains readable **New Game** text in both the CPU pool and an independent GPU readback.
The sampled view correctly maps `(ONE, ONE, ONE, R)`. The following blur masks were empty because their glyph input was empty.

Capturing the actual glyph SSBO and uniform inputs, then replaying the real vertex arithmetic as compute, shows that all
twelve vertices of each of the seven visible glyph instances have identical Y before the fix. Their X coordinates vary.
After the shared [guarded scoreboard correction](../../../docs/engine/reference/shaders.md#guarded-deferred-writes-overwrite-newer-register-values),
the same captured inputs produce positive glyph height and varying UV Y. Both glyph shaders retain identical reflection records.
A focused renderer run with only these two shader overrides restores readable **New Game** and **Options / ZELDA NOTES Setting**.
That focused run skips the eleven movie-network dispatches to reach the UI quickly; it establishes the glyph fix, not normal movie performance.

The relevant BananaNative lesson is its issue-time predicate handling, read at pinned MIT-licensed commit
`341299f727c85fa5c58b1c44f7a7a8edabc905cc`. The port is a shared translator fix; it adds no game-code skip or profile exception.

### Rebuild and validation

Current chain **`aea015ee5502`** rebuilds **2,398 of 2,409** observed-path entries into a **275,140,288-byte** bundle.
The same eight unsupported opcode-243 and three reflection-overflow failures remain. Compared with `81febb969b11`,
**1,508** modules change: 270 stage-0, 764 vertex, 439 compute and 35 stage-7 entries. Two reflection records change,
`6a1ceebb6cff56dd` and `eebdb9347d09b344`; each now retains an additional constant-buffer register 3, and neither is a glyph shader.
Three of the eleven movie compute modules change:
`4f41ccf24f163e0d`, `a8b4fb48fee0ccf8` and `ba079f68ae288dba`. All eleven pipelines prewarm successfully into a
**21,271,066-byte** cache. Isolated cold preparation retains the allocator preload; normal game verification does not.

An independent audit of every final module validates **2,391 of 2,398**. Seven vertex/stage-0 modules have an out-of-bounds
`OpCompositeExtract` (index 2 from a two-component vector); all seven reproduce the same error in `81febb969b11`.
These are pre-existing bundle defects, not resolved by this change: `1dc31f7fad13d519`, `21103450c76efd53`, `245a89d413e76f0f`,
`90c7de8d352a1650`, `94087d5d532eabb3`, `d9bb4bdb13d711fb` and `ee3c935e9b6080a7`. Runtime coverage of these keys remains open.

### Ordinary movie route

The full bundle, normal allocator and ordinary compute route render readable **New Game** and **Options / ZELDA NOTES Setting**
at present **1,500**, over the movie's field. This run uses neither shader overrides nor compute skips nor abort parking.
A live report measures **213.39 ms** in timed GPU steps per frame, consistent with the earlier acceleration result and still far below real time.
The scripted navigation route is `f1600:Down~f9,f1750:A~f9,f1900:B~f9`, with captures at 1,500, 1,650, 1,800 and 2,000.
Those captures verify the selection highlight moves to Options, the settings screen opens and B returns to the title with
Options still selected. The Options header and setting values render, but some setting labels are absent; this is a separate
remaining UI investigation. This does not establish gameplay or complete settings rendering.

Eleven synthetic scoreboard GPU cases pass; seven fail with the old translator. The automated regression independently
folds nine constant-predicate programs to their expected final register values. Twenty fresh warp/matrix GPU cases pass,
including fractional/subnormal HMMA comparisons, dependent reuse and output aliasing. The existing sixteen-fixture warp
translation test, five HMMA contract tests, four compute-state tests and thirteen chain tests pass. The Android host builds
all 267 sources. The five-title regression check was attempted for Ocarina, Mario Kart World, Bananza, Splatoon Raiders
and Fire Emblem Fortune's Weave; their packaged Mac builds are absent, so no cross-title runtime pass is claimed. Full Metal rebuilds
remain blocked by the unavailable Metal toolchain.

Artifacts under the external work folder's `bringup-20261115/ui-text/`: `guarded-shaders/` (full build, comparison and bundle),
`scoreboard-before-full/` and `scoreboard-after/` (eleven-case negative control and corrected GPU proofs), `vertex-replay/`
(identical-input vertex proof), `ui-glyph/` (captured inputs), `gpu-font-atlas.png`, `ui-fixed/frame_001553.png` (focused menu),
`hmma-guarded-proof/` (fresh twenty-case fixtures), and `menu-guarded/` (ordinary full-bundle route).
`guarded-shaders/validation.json` records the whole-bundle audit and its previous-chain negative controls.
`test-results.json` records the focused automated checks. Documentation checks still have the same three unrelated failures:
the absent `0100005027A18000` game note, missing `BRINGUP_SKYRIM.md` links and the over-length debugging guide.

## Follow-up (2026-11-15): menu shader coverage and New Game

### Resolved: the visible Options labels were absent from the bundle

The previous ordinary menu run captured **19 missing shader keys**. All are already in `shader_map.tsv`: layout
vertex/fragment programs and agl common/post-processing programs. They were omitted from the selected development
bundle, rather than failing translation. Rebuilding the selection with those keys produces **2,417 of 2,428** entries,
**275,602,400 bytes**, on the unchanged chain `aea015ee5502`. Every previous entry's stage, SPIR-V, reflection and flags
is byte-identical; all 19 added final modules independently pass `spirv-val`. The same eight opcode-243 and three
reflection-overflow failures remain, as do the previously documented seven invalid modules in the older portion.

The ordinary `options-newgame` run uses the normal allocator, no compute skips, no shader overrides and no abort
parking. Its route is `f1600:Down~f9,f1750:A~f9,f1900:B~f9,f2100:Up~f9,f2250:A~f9`, starting from a separate
empty test save. At present **1,800**, the Options screenshot now shows the amiibo/ZELDA NOTES panels, camera-axis
labels, rotation speed, motion aiming, targeting type, swap-jump label and right-hand explanation. The movie background
is blurred and the panels render correctly. This verifies the visible settings page; lower scrolled rows remain untested.
GPU p50 through frame 1,800 is **214.71 ms**, consistent with the earlier result. No new translator fix is needed for these labels.

### New Game reaches the narrated opening

After returning from Options, Up selects New Game and A begins its transition. Present **2,300** still shows the title
without a selected highlight; **2,500** shows the tapestry opening. Presents **2,700**, **3,200** and **3,551** show
readable narration subtitles and progression from the castle to the forest panel. The summaries through present 4,200
report **zero** draws skipped for missing programs, targets or pipelines, and zero skipped compute dispatches.
No missing shader keys, red diagnostics or crash are reported on this route.

Live Plus, X and A inputs are saved in `options-newgame/ctl`; these captures do not establish a complete movie skip or
attribute the narrative transitions to a particular press. The decoder state trace continues delivering pictures
(1,464 to 1,524 in consecutive observations), so the captured opening is progressing. `DM_KBD=Link` is configured
for any later software-keyboard request, but none has been observed. This verifies New Game's opening sequence,
not player-controlled gameplay or a gameplay save checkpoint. The normal movie route remains around 215 ms GPU per frame.
The run ends at its configured **900-second timeout** (exit 137); no owned test process remains on the tablet.

A separate coverage candidate translates **all 145 layout shaders**, with no translation failures and independent
validation of every final module. Merging them with the 2,417-entry bundle adds **113** entries and preserves every
existing entry byte for byte, yielding **2,530** entries / **278,465,164 bytes**. This candidate is staged separately on
the tablet; it is not the bundle used for the frame-1,800 verification.

Artifacts: `ui-text/options-complete/` (build and `comparison.json`), `ui-text/options-newgame/` (exact run command,
log and `frame_001800.png`), and `ui-text/layout-coverage/` (145-program bundle, merged candidate and `validation.json`).
The implementation checkpoint is commit `f56081c4`; the 43 focused shader/SDK/chain/patch tests and 33 EventFd checks
pass. Fresh documentation checks retain exactly the same three failures listed above; no new link failure is reported.

## Follow-up (2026-11-15): shuffle experiment and missing global writes

### Result: retain the current gather lowering

The Triforce review at commit `93eeb714c2f2d9dda543447564ee953f417b9c38` suggested a compact shuffle helper
and separate numerical checks. `probes/hmma_shuffle.py` independently implements our translator's fragment mapping
and FMA order; no Triforce code is copied. The default candidate retains final-only half rounding, a bounded loop
and helper calls. Production chain `aea015ee5502` and the 2,417-entry bundle remain unchanged.

Both kernels were captured from the ordinary movie route on the Adreno 840 tablet, driver `0x8034a01f`, physical
subgroup 64. Each comparison uses the same complete captured dispatch and input bytes. After four warmups, each
implementation has 48 timestamp samples in gather/shuffle/shuffle/gather order, resetting every input between samples.
Pipeline compilation, transfers and readback are excluded. Rounded aggregate medians:

| Kernel / dispatch groups | Current gather | Compact shuffle | Candidate cost |
|---|---:|---:|---:|
| `e6be82d835fbe4d3` / `120x1x1` | 31.97 ms | 86.02 ms | 2.69x |
| `a8b4fb48fee0ccf8` / `720x1x1` | 25.93 ms | 69.34 ms | 2.67x |

Both use local size `32x1x1`. The candidate reduces SPIR-V size from 4,068,356 to 1,170,596 bytes and from
427,484 to 204,508 bytes respectively, but is substantially slower. A separate unrolled version is slower again:
321.73 and 106.94 ms (12 samples each). These are measurements of the currently incomplete workload, not a
gameplay FPS estimate or evidence of correct neural reconstruction.

### Numerical checks and the deeper blocker

The default candidate passes all twenty existing GPU warp/matrix checks, including varied nonzero fragments,
both result-use orders, aliasing, reuse, fractional halves and subnormals. Fractional and subnormal results match
the separately compiled scalar GPU helper. The separate `--rounding 8` model changes 32 of 128 words in the
fractional fixture; nineteen checks pass. This establishes a numerical difference, not which model matches Ampere.

Neither real capture changes any of its bound storage buffers, even with the production shader. The `a8b4`
scalar/default/midpoint matrix traces are identical but entirely zero; the completed `e6be` default trace is also
entirely zero. Scalar and midpoint `e6be` trace pipeline creation fails with native `std::bad_alloc`; no numerical
comparison is claimed for those variants. All-zero traces are inconclusive even where both versions execute.

The [reserved global-memory descriptor defect](../../../docs/engine/reference/shaders.md#android-reserved-global-memory-descriptors-bind-zero-buffers)
explains the missing raw stores. This qualifies earlier movie and timing results: source decoding, GPU movie
planes, readable menu pixels and navigation were verified, but faithful neural feature propagation was not.

The replay tool now reports observable writes, can reject unchanged outputs, and times independently reset
dispatches. An incrementing-buffer proof changes the expected 32 words, preserves the remaining 32, and stays
identical over two warmups and nine samples. The no-change guard rejects the real `a8b4` capture with exit 4.
Three new shader-interface/rejection tests pass; the probe builds with `-Wall -Wextra -Werror`.
The 27 existing HMMA, warp, compute-state, chain and toolchain checks pass. Documentation checks retain the same
three unrelated failures listed above; the regenerated symptom index is current and no new broken link is reported.

### Next work

1. Implement Android's reserved pool table and write log, including Vulkan device-address translation, pool
   lifetime and CPU/GPU visibility. Verify a synthetic indirect global store with nonzero data before another game run.
2. Recapture actual neural feature propagation, including raw-address destinations; extend replay to capture and
   relocate those pools. Establish meaningful nonzero output equivalence, then remeasure the full ordinary route.
3. Revisit native matrix tiling only after that baseline. The tablet exposes F16 cooperative tiles of `64x64x16`,
   `64x32x16` and `64x16x16`, with subgroup size fixed at 64. It does not expose Triforce's direct `16x8x16` shape;
   using native matrices requires retiled work and a fresh fragment-layout/rounding proof.

Artifacts remain under external `bringup-20261115/hmma-shuffle/`: `report.json` (hashes, results and limitations),
`capture/`, `abba/results.json`, `fixtures-r16.log`, `fixtures-r8.log`, `trace-results/`, `replay-reset-proof/`,
`device-properties.log` and `nochange-guard.json`. No performance candidate is promoted to production.

## Follow-up (2026-11-15): global writes execute and expose neural corruption

### Reserved bindings and device addresses corrected

The shared [Android global-memory correction](../../../docs/engine/reference/shaders.md#android-reserved-global-memory-descriptors-bind-zero-buffers)
implements the translator's reserved pool map and write log, Vulkan device addresses and visibility of indirect writes.
There is no game-specific exception or compute skip. The first implementation conservatively waits after each operation
with indirect stores, before later replay operations can read guest data. It does not predict future write pools.

Chain **`4f0c7f8b9136`** rebuilds the complete development selection: **2,417 of 2,428** programs. All existing shader
SPIR-V, stages and entry flags are byte-identical; **88** reflection records change. There are **88 map** and **8 log**
bindings. The same eight unsupported opcode-243 and three reflection-size failures remain. The earlier seven invalid
vertex/stage-0 modules are unchanged. The Android host builds all **267** sources.

The actual renderer passes **27** new device checks: nine each with ordinary zero-copy, forced copied and lazy-copied
pools. The targets are never bound directly. Checks cover nonzero indirect atomics, preserved canaries, repeated writes,
log overflow, unmapped addresses and re-registering the same guest address. The copied-pool test caught a real first-pass
bug: synchronization published indirect destinations but left ordinary bound outputs stale. Both now become visible.
Another **135** related device checks pass for driver state, pool registry, copied bindings, scratch retirement,
timestamps and shared spill. **47** targeted Python tests pass, including three new reserved-descriptor tests.

### Actual feature propagation and remaining wrong picture

The ordinary 300-second diagnostic run uses the normal allocator and complete rebuilt bundle, with no movie bypass,
abort parking, shader override or skipped dispatch. `e6be82d835fbe4d3` is captured at present **350**, and
`a8b4fb48fee0ccf8` at **515**. The first kernel's 8,294,432-byte feature binding now contains **4,243,639 nonzero bytes**;
the second kernel's 16,588,832-byte binding contains **15,830,365**. Both older captures had only **21** nonzero bytes.
Their weight bindings are still populated. The pool map now has 131,072 bytes with valid ranges, and each fresh 4,100-byte log
changes after dispatch. Most large dispatches overflow the 1,024-page log; the visibility path handles that explicitly.

The feature bindings are inputs, so they stay unchanged across these individual producer dispatches; their raw-address
destinations are separate. These captures establish active propagation, not complete output equivalence. They explicitly
mark raw global bindings, and the v1 replay tool rejects their unrelocated physical pointers. Capturing indirect pools
and relocating them remains necessary before an exact-input replay can validate all writes.

Presents **350**, **500** and **800** show colored blocks, incorrect colors and a visible pixel grid. The field remains
recognizable at 800, but this is not a correct reconstructed movie. The missing stores had concealed this next defect.
No corrected nonzero-network image or hardware-accurate matrix result is claimed. The binding fix is retained in the
diagnostic build; that build is not promoted as a rendering improvement.

### Performance of the active path

Through frame 900, GPU p50 is **310.64 ms** and frame-time p50 **313.92 ms** (about **3.2 fps**). The pass report totals
**299.95 ms** in timed steps. The largest costs are `ba079f68ae288dba` at **41.53 ms**, the two `e6be` passes at
**39.74 / 40.01 ms**, and the two `a8b4` passes at **39.93 / 39.98 ms**. Reconstruction `4f41ccf24f163e0d` costs
**26.33 ms**. Most frame time is in the GPU steps, although the conservative synchronization also costs time.
These numbers are not directly comparable to the older incomplete network as an implementation speed regression.

A separate **180-second** run of the final source disables compute capture and limits global-write diagnostics. It reaches
frame **600** with GPU p50 **307.83 ms**, frame-time p50 **310.73 ms**, and **297.74 ms** in timed steps. It reports no
red diagnostic, skipped draw or skipped dispatch, and ends at the configured timeout. The final source's three pool-mode
proof runs also pass. No owned test process remains on the tablet. The bad movie colors remain visible in this run.

Next: find the first incorrect nonzero feature or reconstruction result, validate its layout and arithmetic independently,
then revisit performance. The earlier shuffle comparison does not establish which method wins on the now-active network.
Native matrix retiling remains deferred until that correctness baseline exists.

Artifacts under external `bringup-20261115/global-memory/`: `proof/` (synthetic and related device results), `shaders/`
(full build, exact command and byte comparison), `run/` (two captures, feature summaries, screenshots and log), and the
run command/exit records. The first run ends at its configured 300-second timeout, not a game crash.
Cross-title Mac checks remain unavailable for absent packaged builds. A full Mac shader build was attempted, but stops
at `ValueError: NVN2 mesh output is not a triangle list` while reading unsupported mesh metadata; no full Mac/iOS library
stamp is validated. Metal itself is now available and the host's thirteen built-in Mac libraries compile successfully.
Python lint reports unrelated findings in untouched files, and clang-tidy is not installed. Documentation checks retain
the three known unrelated failures. No change has been committed in this follow-up.

## Follow-up (2026-11-16): nonzero layer replay and memory ordering

### Current: full neural movie reconstruction renders cleanly on Adreno

The first incorrect nonzero operand is now traced and corrected in the shared translator. With the full rebuilt bundle,
ordinary allocator, every movie dispatch enabled and no shader overrides, **frame 350** shows the moon, clouds and landscape
without the previous colored blocks or green moon. The run reaches frame **600** and is deliberately stopped after its
capture and timing report. This validates the observed movie route on the Adreno 840; it does not repeat menu/gameplay UAT.

This is a correctness improvement. The frame-600 report gives frame time p50 **315.51 ms**, p95 **322.31 ms** and GPU p50
**312.38 ms**, p95 **318.80 ms**, approximately **3.17 fps**. The one captured frame is excluded from steady-state conclusions;
its readbacks cost extra time. No frame-rate improvement is established. Per-dispatch timing of the corrected network is
the current performance baseline; earlier results with missing global writes are not a valid complete-network comparison.

A separate warm Adreno run disables capture and enables `DM_VK_PASS_TIMES=1 DM_VK_PASS_REPORT=200`. Its 17 timed steps
sum to **303.70 ms** per frame. The dominant compute work is:

| Shader | Dispatches per frame | GPU time per dispatch | Combined |
|---|---:|---:|---:|
| `e6be82d835fbe4d3` | 2 | 41.93 / 41.75 ms | 83.68 ms |
| `a8b4fb48fee0ccf8` | 2 | 39.15 / 39.14 ms | 78.29 ms |
| `ba079f68ae288dba` | 1 | 41.49 ms | 41.49 ms |
| `4f41ccf24f163e0d` reconstruction | 1 | 28.77 ms | 28.77 ms |

The first three keys account for **203.46 ms, 67%** of timed work. They all use raw output stores. The next experiment
should separate matrix work from raw address lookup and write-log cost using the complete-pool replays, then improve
the dominant proven path. This timing does not yet attribute their cost to either mechanism or establish that compact
shuffle arithmetic is faster. Input conversion takes only **0.39 ms**; render steps are below **0.2 ms** each.
The 50-second timing run ends at its configured TERM timeout with a graceful exit, not a crash.

### Trace from complete pools to the first wrong fragment

One movie frame now captures all **14 dispatches**, including both uses of repeated kernels. All neural weights, activations
and raw output destinations reside in one **50,569,216-byte pool**. Capturing its full before/after contents preserves
aliases between bound SSBO ranges and raw destinations, which separate descriptor allocations would lose. The guarded v2
replay relocates actual Vulkan addresses and rejects uncaptured physical accesses; its valid synthetic aliased case passes
reset repetitions, while the missing-range control fails with exit 6 before dereference.

Across **13 of the 14 dispatches**, 25 production/scalar replays reproduce complete pool and storage-image outputs byte for
byte, with no uncaptured accesses. Both guarded variants of `d15370a382630d4e` abort during cold driver compilation, so that
isolated comparison remains unavailable. The input conversion also passes an independent CPU check across **2,073,600 pixels**:
maximum error one byte, no channel over one byte. Equality between shader implementations alone would not prove correct math.

Independent sampled convolution checks stay close through the downsampling stages, then first diverge substantially at
the 64-channel 3x3 convolution `0a56002cdc7e1fce` (sequence 6). The original scalar helper's first-warp operand trace identifies
calls **68/69**: their B tiles contain kernel tap 8, input channels **48–63**, where **32–47** are required. The next two calls
consume 48–63 again. A operands, the other B tiles and accumulator chaining agree with the expected tensor layout.
The [general finding](../../../docs/engine/reference/shaders.md#expression-propagation-delays-mutable-reads-past-overwrites)
describes the delayed shared load and the AST correction. No Triforce implementation was copied.

On identical captured inputs, maximum sampled error against CPU float32 FMA/K16-half convolution falls from **1.20325** to
**0.00585938**. A fresh layer capture from the corrected full game has the same maximum and **zero of 33,088 checked values**
over 0.01. Small half-rounding differences remain; this does not claim bit-exact Nintendo hardware arithmetic.
Two focused Adreno GPU fixtures return the overwritten integer 99 in all 64 words before the correction and the saved 17
in all words afterward. The same two small fixtures also pass on the Mac GPU as a shared-translator regression; full-game
rendering and frame-rate evidence in this follow-up come from the Adreno tablet.

### Rebuild, compiler cache and validation

Chain **`dd39582388d1`** produces **2,417 of 2,428** programs, **277,209,504 bytes**. Relative to the preceding global-memory
bundle, **2,349** SPIR-V modules and **10** reflection records change; keys, stages and flags are unchanged. Nine reflection
records retain additional buffers, and one only changes binding-record order. The same eight opcode-243 and three reflection
overflow failures remain. Independent validation of every final module retains exactly the seven previously documented
vector-extract failures. Both translator launch architectures build, the universal launcher and pinned tool fingerprints
are updated, and the Android host rebuild compiles **267 sources with zero failures**.

The first ordinary cold launch aborts while compiling the large neural kernel. The existing isolated allocator workaround
prepares all eleven compute pipelines, including `d15370a382630d4e` in **34.35 seconds**, into a **4,585,700-byte** cache.
The successful full game then uses that cache with its normal allocator. This remains a cold-compiler workaround, separate
from the memory-ordering fix; cache loss still requires preparation.

The focused capture/guard/CPU tests, Ampere memory, scoreboards, HMMA, control flow and chain checks pass. Required five-title
Mac regression is attempted for OOT, Mario Kart World, Bananza, Raiders and Fortune's Weave because they share translator
memory/tensor paths; all lack packaged Mac builds. The full Mac shader rebuild again stops on unsupported mesh metadata.
Python lint retains fifteen findings in untouched files, and documentation checks retain the three known unrelated failures.
Full Mac/iOS game validation remains open. No changes in this follow-up are committed.

Artifacts remain in the external `bringup-20261115/neural-replay/` work folder: `capture/`, `replays/`, `proof/`, matrix traces,
`conv-cpu-reference.json`, `yuv-cpu-reference.json`, `snapshot-fixed/` (CPU/device regressions), `shaders-fixed/`, `runtime/`,
`prewarm-fixed/`, `fixed-game/`, `fixed-frame350.png`, `timing-report/`, and exact command/exit records. The capture/replay and CPU-reference
instructions are in [probes/README.md](../../../probes/README.md#bounded-android-vulkan-proofs).

## Follow-up (2026-11-16): Adreno isolation and zero-copy write logs

### Controlled isolation with complete nonzero tensors

A fresh frame-350 capture uses the corrected neural network from `dd39582388d1`. The five hot dispatches retain complete
before/after backing pools, their descriptor aliases and original guest pointers. All comparisons run on **Adreno 840**,
reset every input, require observable nonzero storage writes, guard raw accesses and compare every output byte. Only
write-log contents are excluded from equality because their hash insertion order is not deterministic.

The diagnostic variants retain the matrix instructions. One removes only log CAS probes, another specializes lookup to
the real captured pool entry, and a fourth combines both. Sixteen GPU samples follow three warmups, with variant order
reversed between captures; subsequent confirmation uses warm pipeline caches, **16 warmups and 24 samples**.
Representative first-capture medians are:

| Shader | Original | No log | Captured-entry lookup | Both |
|---|---:|---:|---:|---:|
| `ba079f68ae288dba` | 41.80 ms | 27.02 ms | 33.51 ms | 19.58 ms |
| `a8b4fb48fee0ccf8` | 39.84 ms | 26.28 ms | 30.99 ms | 17.05 ms |
| `e6be82d835fbe4d3` | 41.29 ms | 35.93 ms | 36.39 ms | 29.22 ms |

All **20** comparisons across the five dispatches pass complete-pool equality and reset stability checks. These are
guarded replay timings, not uninstrumented frame measurements. Removing both mechanisms still leaves matrix work,
operand gathers, tensor traffic and the guard, so the remainder is not a pure arithmetic measurement. Compiler effects
also mean the two savings are not strictly additive. The captured-entry specialization remains diagnostic only.

### Selected production optimization

The [general mechanism](../../../docs/engine/reference/shaders.md#raw-write-logs-track-pages-the-zero-copy-backend-does-not-consume)
now suppresses logging only for actual coherent zero-copy destinations. Copied pools retain page publication and the
same conservative overflow behavior; the host still waits after raw writers. No matrix rounding, tensor layout,
dispatch or game-code behavior is changed.

Helper shape matters on this driver. A plain branch around eight unrolled probes slows one tracked `e6be` case to
58.9 ms. A bounded loop removes that penalty; returning directly for ordinary zero-copy stores further improves the
store-only network kernels. The first full-game optimization measures **25.62 ms** for `7f7ff0f36b54d90f`, versus
**10.93 ms** before. Keeping a single store block gives an exact-input guarded replay of **5.56 ms**;
`d15370a382630d4e` measures **2.82 ms** in its replay. The final structural choice uses the presence of raw-read helpers,
not game or shader keys. It emits
**byte-identical SPIR-V** to the separately validated fast forms for all five investigated keys.

With logging suppressed, the selected guarded replay medians are **27.70 ms** for `ba079`, **26.44 ms** for each `a8b4`
dispatch and **29.56 ms** for each `e6be` dispatch. Tracking remains correct and the large `e6be` tracking slowdown is gone.
The final selection does **not** reproduce the mixed-memory replay gains in the full game: `7f7f` still costs
**25.58 ms** and `d153` **8.57 ms**. The upsampling regression remains open. Byte comparison confirms the selected
bundle contains the intended modules, and fresh native compilation rules out an obsolete pipeline-cache hit.
Including the completion barrier in the guarded `7f7f` replay still measures **5.56 ms**, as does allowing the guard
wrappers to inline. Neither experiment explains the discrepancy. Guard instrumentation and the standalone allocation
path still differ from the runtime; their effects have not been isolated. Do not count these replay-only gains as
achieved frame-rate improvements.

### Full tablet result and remaining costs

With all fourteen compute dispatches active and the ordinary game allocator, the final frame-600 interval improves
p50 frame time from **315.51 ms to 261.05 ms**, or about **3.17 to 3.83 fps** (**17.3% less frame time, 20.9% more fps**).
Frame-time p95 is **264.40 ms**; GPU p50/p95 is **258.11/261.02 ms**. The earlier full optimization measures
260.58 ms, so the structural refinement adds no demonstrated full-game improvement. Frame 350 remains visually clean.
The bounded run exits via its configured 180-second TERM timeout, with no red error lines and no skipped neural passes.

The last full-game report totals **248.20 ms** in timed steps. The two `e6be` dispatches cost **34.27/34.20 ms**,
reconstruction **28.79 ms**, `ba079` **27.32 ms**, the two `a8b4` dispatches **26.03/26.06 ms**, and upsampling
`7f7f` **25.58 ms**. Logging removal is a demonstrated gain; address lookup is the next independently measured
overhead. Before further compiler shaping, reproduce the mixed-memory timing gap with the runtime's allocation path
and guarded versus native modules under comparable conditions. The residual convolution time cannot yet be attributed
solely to matrix arithmetic.

### Rebuild and coverage

Final chain **`7453f031ea67`** builds **2,417 of 2,428** shader entries. Exactly **eight** raw-writing compute modules change
from the clean baseline; the final selection changes only the two shaders that use raw reads and writes compared with the
first full-game optimization. Reflection, shader keys, stages and bundle flags are unchanged. Independent validation of
every final module retains the same seven existing vector-extract failures. The eight opcode-243 and three reflection
overflow build failures are unchanged. The host rebuild checks **267 sources with zero failures**.

The real-backend proof passes **48 checks**: twelve each in zero-copy, forced-copy, lazy forced-copy and mixed-pool modes.
These include unbound atomic destinations, CPU visibility before NVN completion, repeated writes, complete canaries,
overflow, null addresses, pool removal/address reuse and returned pool flags. The new flag's ABI mirror, guarded-capture
rejection, CPU convolution, Ampere memory, scoreboards and control-flow tests pass. The broader ABI suite retains two
unrelated pre-existing failures (task/mesh table expectations and its literal ratchet); documentation/lint retain their
previous unrelated findings. Five-title regression remains unavailable for absent packaged Mac builds, and a full Mac
shader rebuild still stops on unsupported mesh metadata. No Mac GPU performance work is part of this follow-up.

All artifacts are external under `bringup-20261116/isolation/`: `report.json`, exact captures, `variants/`, `bench/`,
`proof/`, `mixed-memory/`, `timing-boundary/`, `adaptive/comparison.json`, full bundle comparisons, native-cache
preparation, `optimized-selected/frame350.png` and exact run commands.
The isolated native compiler still uses the documented allocator workaround; ordinary game runs use the normal allocator.
Changes remain uncommitted.

## Follow-up (2026-11-16): last-pool cache and the 30 FPS budget

### Allocation isolated; guarded timing remains a different workload

The replay now optionally uses the same BLOB hardware-buffer usage, dma-buf mapping and dedicated Vulkan import as
the runtime. Imported pools use device-local memory type 1 (flags `0x1`); ordinary replay pools use host-visible,
coherent Vulkan allocations. Core buffer robustness and dynamic uniform descriptors can be selected independently,
including a static support buffer and dynamic driver buffer matching this capture. Every mode retains physical
address guards, reset inputs and complete-pool output comparisons.

The exact production `7f7ff0f36b54d90f` module, including HMMA vector-gather lowering, still takes about **5.56 ms** in
guarded replay versus **25.58 ms** in the preceding full game. Imported allocation, robustness, dynamic descriptor
layout, including the completion barrier, and selectively inlining only the guard wrappers do not explain the gap.
The guarded module extracted anew from the production bundle is byte-identical to the previous guarded replay;
the build-stage-mismatch hypothesis is rejected. Replaying the original module against a fresh frame-350 capture
from the cache experiment also reproduces every output byte and the same fast guarded timing, ruling out those
captured inputs as the explanation. The remaining instrumentation/compiler-context effect is **open**.

### A generic lookup cache improves the ordinary game

The [general mechanism](../../../docs/engine/reference/shaders.md#repeated-raw-pointer-accesses-search-every-pool-again)
uses an invocation-private last index and checks both pool bounds before reusing it. Misses retain the full search;
the final range check, relocation, page-log policy and neural arithmetic remain. Production eligibility follows
recognized mixed raw-read/write structure, with no game or shader-key branch.

A one-module diagnostic first reduces upsampling to **10.89 ms** and frame-600 p50 to **246.09 ms**. The final complete
build enables the same generic cache in both eligible modules:

| Ordinary full-game measurement | Before this follow-up | Final cache build |
|---|---:|---:|
| `7f7ff0f36b54d90f` upsampling | 25.58 ms | 10.89 ms |
| `d15370a382630d4e` | 8.57 ms | 4.50 ms |
| Total timed steps | 248.20 ms | 228.77 ms |
| Frame-600 p50 | 261.05 ms | 241.64 ms |
| Frame-600 p95 | 264.40 ms | 245.51 ms |
| GPU p50 / p95 | 258.11 / 261.02 ms | 238.60 / 242.68 ms |
| Approximate frame rate | 3.83 fps | 4.14 fps |

This recovers the upsampling regression documented above. It is **7.4% less frame time and 8.0% more fps** than the
previous build. Relative to the clean 315.51 ms baseline before page-log optimization, frame time is **23.4% lower**
and frame rate **30.6% higher**. All fourteen compute dispatches remain active, with the normal game allocator.
The bounded 180-second run exits through its configured TERM timeout, with no red error lines. Frame 350 is saved
for visual inspection.

The cache's guarded `7f7f` replay improves from about **5.56 to 3.13 ms**, but guarded `d153` instead changes from
about **2.82 to 6.71 ms**, despite improving in the ordinary game. These timings demonstrate why a guarded replay's
performance direction must not select production changes without a full-game measurement. They are useful output
proofs, not interchangeable hardware-throughput measurements.

### What would 30 FPS require?

At the current workload, 30 fps requires **33.33 ms per frame**, about **7.25 times** faster than the final run.
One of the two dominant `e6be` dispatches alone still takes **34.17 ms**, already more than that entire budget.
The pair costs about 68.4 ms, reconstruction another 28.8 ms, and the other convolution passes remain substantial.
Logging and pool lookup improvements cannot by themselves establish a route to 30 fps.

There is a reason to test a larger change: the tablet exposes native F16 cooperative matrix operations, while the
current translation lowers HMMA into scalar operations and operand gathers. Its reported `64x16x16`, `64x32x16`
and `64x64x16` tiles do not directly match guest `16x8x16` fragments. A native implementation needs new packing,
reuse across logical warps, and checks of lane layout and K16 rounding on actual nonzero tensors. The next decisive
experiment is one captured convolution layer with native tiling, including packing overhead and an independent
numerical reference. **30 fps remains plausible enough to investigate, but is not demonstrated or promised.**

### Rebuild, tests and artifacts

Chain **`cf82d6110b10`** builds **2,417 of 2,428** entries. Only the two mixed-memory modules change from the prior
complete bundle; every other module, all reflection records, keys, stages and flags are byte-identical. Independent
validation of every final module retains the same seven pre-existing vector-extract failures. The eight opcode-243
and three reflection-overflow build failures remain unchanged. The Android host compiles **267 sources with zero
failures**. The existing isolated allocator workaround prepares the native compiler cache; the full game uses its
normal allocator.

All four independent baseline/cached, ordinary/imported-memory GPU comparisons pass, including whole-pool canaries
and reset repetitions. Real captured outputs remain byte-identical. **39** focused Python tests and **13** chain tests
pass, and focused lint, tool-lock and diff checks pass. Five-title regression is attempted for OOT, Mario Kart World,
Bananza, Raiders and Fortune's Weave but their packaged Mac builds are unavailable. The required full Mac shader
rebuild again stops on unsupported mesh metadata. Existing broader ABI, documentation and lint findings remain
outside this change; this follow-up establishes no additional game or Mac/iOS validation.

Artifacts are external under `bringup-20261116/runtime-memory/`: `report.json`, exact production-module extraction,
the one-module native experiment and its capture, `validation/`, `timing-controls/`, independent lookup fixtures,
full bundle comparisons, compiler-cache preparation, and final `cache-final/` logs and screenshot. Exact commands
and exit codes are retained. Changes remain uncommitted.

## Follow-up (2026-11-16): native cooperative convolution experiment

### A measured gain remains diagnostic because numerical equivalence is open

A native F16 `64x16x16` cooperative-matrix kernel now runs a complete captured `270x480x32 -> 32` convolution.
It includes 3x3 halo loading, tensor packing, all eighteen K16 accumulations, bias/ReLU and output packing.
The tablet again reports only F16 accumulators for its F16-input native tiles; it offers no F32 accumulator variant.
This is an explicit experimental kernel using this captured driver ABI and dimensions, not a production translator rule.

The ordinary game compares two bundles on the **same newly compiled host**, with the normal allocator and no dispatch skips.
Exactly one of the 2,417 shader modules changes (`e6be82d835fbe4d3`, used twice per movie frame).
Its local size becomes `64x1x1`; its other reflection records and flags remain unchanged.
Every other module and reflection record is byte-identical. Both bounded runs exit through their configured 180-second TERM timeout.

| Frame-600 interval / timed step | Original shader | Native diagnostic |
|---|---:|---:|
| Frame p50 / p95 | 241.54 / 246.42 ms | 229.23 / 232.94 ms |
| GPU p50 / p95 | 238.61 / 242.95 ms | 226.16 / 229.58 ms |
| Approximate frame rate | 4.14 fps | 4.36 fps |
| First / second `e6be` dispatch | 34.26 / 34.24 ms | 27.86 / 27.75 ms |
| Total timed steps | 229.35 ms | 216.75 ms |

This is **5.1% less frame time**. All fourteen compute dispatches remain active, and neither run logs a red error.
The diagnostic frame-350 screenshot shows the moonlit field without visible corruption. It does not establish
numerical equivalence or player-controlled gameplay. The ordinary shader bundle remains the baseline.

### Integer and memory checks pass; fractional agreement needs more work

The independent synthetic integer convolution matches every output exactly. It exercises zero padding, negative inputs,
bias/ReLU and a partial final tile. Both real captures and the fractional fixture preserve all input bytes and both
64-byte output canaries. Repeated GPU submissions reset inputs and reproduce their initial outputs.
An additional original-descriptor replay guards every raw physical load/store and compares the complete backing pool:
**zero bytes change outside the output tensor**, and its output matches the direct-buffer native kernel bit for bit.

Native arithmetic does not reproduce the current scalar K16 reference for fractional values:

| Input | Maximum difference from captured/reference output | Full-output values differing by more than 0.01 |
|---|---:|---:|
| First real `e6be` capture | 0.0107421875 | 1 |
| Second real `e6be` capture | 0.015625 | 82 |
| Synthetic fractional halves | 0.017578125 | 12 |

Against 4,101 deterministic sampled pixels, the second native layer differs from the independent CPU model by at most
0.013671875, versus 0.005859375 for the current shader. Six sampled values exceed 0.01 with native arithmetic;
none do with the current shader. Native F16 accumulation order/precision needs investigation before promotion.
The [GLSL cooperative-matrix contract](https://docs.vulkan.org/glslext/latest/glslext/khr/GLSL_KHR_cooperative_matrix.html)
allows implementation-dependent operation order. Matching the present CPU or scalar model would itself remain
separate from proving the original Ampere hardware's rounding behavior.

### Standalone speed does not explain full-game speed

After sixteen warmups and twenty-four samples, direct-buffer native replays take **4.09 ms** and **4.16 ms** for the two captures.
Pipeline compilation, transfers and readback are excluded; packing executes inside the timestamps.
A controlled comparison with the current looping kernel uses identical inputs and produces identical output at both grids:
`2025x2x1` takes **4.16 ms**, while the game's `120x1x1` grid takes **6.37 ms**.
Launch geometry explains part of the gap, but does not explain the full game's roughly 27.8 ms native dispatches.
The guarded raw replay takes about 82.7 ms and is an output proof, not a throughput estimate.
Raw access/compiler context and native accumulation remain the next separate questions. No route to 30 fps is established.

### Checks and artifacts

The Android host compiles **267 sources with zero failures**. Fourteen focused Python tests pass, including independent
CPU convolution, native Vulkan-memory-model guard validation, alias rejection and diagnostic bundle preservation.
Focused lint and diff checks pass. The requested five-title regression covers OOT, Mario Kart World, Bananza, Raiders
and Fortune's Weave because the host's feature setup is shared; it exits 2 because these packaged Mac builds are absent.
Documentation checks retain the same three existing failures: a missing game note/row, the debugging guide's word limit,
and unrelated broken links. None names a new link from this experiment.
No Mac/iOS or broader gameplay validation is claimed.

Reproduction tools and numerical checks are in [probes/README.md](../../../probes/README.md#native-cooperative-convolution-experiment).
Artifacts are external under `bringup-20261116/cooperative-matrix/`: `report.json`, `commands.json`, `grid-commands.json`,
the original and native diagnostic bundle hashes, source snapshots, exact captured tensors, synthetic proofs, replay outputs,
full-game/baseline logs, `frame350.png`, the isolated host and exact run commands. Chain `cf82d6110b10` is unchanged.
Changes remain uncommitted.

## Follow-up (2026-11-16): native arithmetic and inactive write logs

### Both numerical effects are measured; the native kernel remains diagnostic

The [native arithmetic finding](../../../docs/engine/reference/shaders.md#native-f16-cooperative-matrices-round-products-and-additions-separately)
now explains this experiment's fractional behavior. Separate scalar, native and half-packing GPU probes identify
per-product/per-add half rounding and toward-zero final packing. The resulting CPU model matches all sampled native
values exactly in both original `e6be` captures, the fractional fixture and a fresh game capture.
It does not match the current float32-FMA/K16 model or establish original Ampere behavior.
The production translator therefore keeps its existing lowering.

### The inactive atomic log loop explains the raw-kernel timing gap

All comparisons use the same first real capture, `120x1x1` workgroups, sixteen warmups and twenty-four GPU samples.
Owned-buffer fixtures assign only the replay's own allocation addresses and preserve whole-tensor bounds checks.
Every variant produces identical output; every byte outside the output tensor stays unchanged, and the log stays empty.
The [general finding](../../../docs/engine/reference/shaders.md#inactive-multi-probe-atomic-logging-slows-a-cooperative-kernel)
records the compiler-context limitation and why copied-pool logging must remain intact.

| Controlled variant | Median GPU time |
|---|---:|
| Direct descriptors | 6.36 ms |
| Owned physical addresses | 6.39 ms |
| Original raw map and log helper | 27.65 ms |
| Raw read-only qualifiers | 27.65 ms |
| Fixed lookup entry, full bounds checks | 27.36 ms |
| Early-return / no-inline helper shapes | 27.66–27.69 ms |
| Original lookup, logging omitted | 6.40 ms |
| Inactive non-atomic log probes | 6.46 ms |
| One inactive atomic | 6.40 ms |

Physical addressing and lookup are not the missing 21 ms. The inactive multi-probe atomic loop triggers the penalty;
the driver's precise code-generation mechanism remains open. The non-atomic and single-atomic controls are diagnostics,
not substitutes for correct copied-pool publication.

### A separate full-game diagnostic reaches 5.36 fps

The no-log kernel changes only the same `e6be` module in a copy of the complete bundle. It uses the existing isolated
cooperative-capable host with the normal allocator, a copied save and private caches. The frame-350 capture independently
confirms that its destination is coherent: all **2,140 valid map entries** have the no-write-log flag set.
Its sampled output matches the measured native CPU model exactly. Neither comparison changes arithmetic relative to
the preceding native experiment; both remain numerically different from the production shader.

| Ordinary full-game measurement | Previous native diagnostic | No-log native diagnostic |
|---|---:|---:|
| Frame-600 p50 / p95 | 229.23 / 232.94 ms | 186.47 / 191.08 ms |
| GPU p50 / p95 | 226.16 / 229.58 ms | 183.49 / 187.47 ms |
| Approximate frame rate | 4.36 fps | 5.36 fps |
| First / second `e6be` dispatch | 27.86 / 27.75 ms | 6.45 / 6.43 ms |
| Total timed steps | 216.75 ms | 174.24 ms |

The frame-900 interval is 185.73 ms p50 / 190.69 ms p95. All fourteen compute dispatches remain active; there are no red
errors, and the bounded run exits through its configured 180-second TERM timeout. The saved frame shows the moonlit
field without visible corruption. Relative to the same-host original shader run at 241.54 ms, frame time is 22.8% lower;
relative to the preceding native diagnostic it is 18.7% lower. These gains belong to the diagnostic experiment.
A production implementation still needs compatible arithmetic and a safe static specialization for destinations that
do not require logging; omitting logs for copied pools is not valid. No 30 fps result is established.

### Checks and artifacts

Eleven focused Python tests pass, including exact rounding counterexamples and existing CPU convolution, guard and
memory-snapshot checks. The updated replay builds with NDK clang and `-Wall -Wextra -Werror`; all generated modules
independently validate. Focused lint and diff checks pass. The required five-title regression again finds no packaged
Mac builds for OOT, Mario Kart World, Bananza, Raiders or Fortune's Weave. Existing unrelated documentation failures remain.

Artifacts are external under `bringup-20261116/cooperative-followup/`: `report.json`, `commands.json`, arithmetic
models, owned-buffer comparisons, exact source and runner snapshots, the diagnostic bundle, `game-fast/` capture/logs,
and `frame350.png`. [Probe instructions](../../../probes/README.md#native-cooperative-convolution-experiment)
cover the new arithmetic and owned-allocation modes. Chain `cf82d6110b10` is unchanged. Changes remain uncommitted.

## Follow-up (2026-11-17): cooperative-only log specialization

### Runtime selection now preserves copied-pool tracking

The runtime implementation of the [inactive logging finding](../../../docs/engine/reference/shaders.md#inactive-multi-probe-atomic-logging-slows-a-cooperative-kernel)
keeps a separate log-free module and pipeline for cooperative compute programs. It selects that module only when the
complete current map contains coherent allocations. Copied pools retain the original module, including overflow handling;
the completion wait remains in both paths. Pool generation changes invalidate the decision. The transform refuses
unknown uses of the reserved log pointer and leaves arithmetic instructions intact.

Broad application to the ordinary gather kernels is **rejected**: a bounded test reaches roughly 2.1–2.3 seconds of GPU
work per frame. This is a new compiler-context regression, not a correct performance result. The final eligibility rule
requires an actual cooperative-matrix type, so the production gather modules remain byte-identical.
A fresh original-bundle run returns to **240.12 ms p50 / 245.29 ms p95** at frame 300, with no red errors.
This selection rule is structural; it contains no game or shader-key condition.

The new native backend fixture tests coherent, copied, lazy-copied and mixed pools, then removes/replaces the destination
at the same guest address and switches between copied and coherent backing. Eighty native checks and twenty ordinary
scalar checks pass with Khronos validation active and zero API errors. The scalar fixture confirms that its original
module stays selected. A/B matrix scalar constructors fail native compilation on this driver; the fixture uses the
same shared-memory matrix-load interface as the convolution.

### Two more native dispatches raise the diagnostic to 6.93 fps

The `a8b4fb48fee0ccf8` kernel is a `540x960x16 -> 16` stride-1 convolution. A complete captured-pool replay of the
native implementation takes **5.19 ms** at its ordinary `720x1x1` launch grid. Every byte outside the output tensor stays
unchanged. Its sampled output matches the measured native half-product/half-add/toward-zero model exactly; its maximum
difference from the existing shader is 0.0074462890625, with mean absolute difference 0.00019353.

The final private bundle replaces only `a8b4` and `e6be` relative to the complete production baseline. All other modules,
reflection records and flags remain unchanged; the two selected modules use `64x1x1` local size. Unlike the previous
no-log experiment, both modules retain the full tracked path in their bundle. The host selects the coherent variant
at replay time. No shader operation or neural dispatch is skipped.

| Full-game measurement | Previous one-module native diagnostic | Two-module native diagnostic |
|---|---:|---:|
| Frame-600 p50 / p95 | 186.47 / 191.08 ms | 144.20 / 148.42 ms |
| GPU p50 / p95 | 183.49 / 187.47 ms | 141.21 / 144.81 ms |
| Approximate frame rate | 5.36 fps | 6.93 fps |
| First / second `a8b4` dispatch | 26.03 / 25.97 ms | 5.23 / 5.24 ms |
| First / second `e6be` dispatch | 6.45 / 6.43 ms | 6.41 / 6.42 ms |
| Total timed steps | 174.24 ms | 131.82 ms |

Frame-900 p50/p95 is 143.82/147.87 ms, and frame 1200 is 142.16/147.52 ms. The run uses the normal allocator and
exits through its configured 180-second TERM timeout, with all fourteen compute dispatches active and no red errors.
The frame-350 moonlit field has no visible corruption. The comparable frame-600 interval is **22.7% shorter** than
the preceding native diagnostic, or **29.3% more fps**.

The fresh `a8b4` capture contains 2,140 valid map entries, all coherent. Its 65,616 sampled output values match the native
CPU model exactly. Captures now also save the **actual selected SPIR-V module**, so replay need not infer a coherent
variant from the source bundle. That captured module independently validates and contains no logging atomics.

### A float32 alternative still needs arithmetic investigation

The tiled `FLOAT32_K16` candidate measures 15.55 ms on the original `e6be` capture and matches its explicit FMA/K16 CPU
model exactly. It differs from the current shader in 1,462,794 output bytes, with maximum absolute error 0.001953125.
That is insufficient for promotion. The candidate, both native convolutions and their rounding models remain diagnostic;
the production translator still selects the original lowering. Original Ampere rounding is not established.
The next largest measured costs are reconstruction at 28.77 ms and the first convolution at 27.03 ms.

### Checks and artifacts

The final Android host compiles **267 sources with zero failures**. Seventeen focused Python tests pass, including
sanitizer checks of the exact runtime transform and refusal of unsupported log reads/atomics. Every raw-writing compute
module in the baseline was independently transformed and validated during the audit; the final runtime applies that
transform only to cooperative modules. Focused lint and diff checks pass. The five-title regression again lacks packaged
Mac builds for OOT, Mario Kart World, Bananza, Raiders and Fortune's Weave. Existing unrelated documentation failures remain.

Artifacts are external under `bringup-20261117/coherent-specialization/`: `report.json`, `commands.json`, `audit/`,
the rejected broad-run logs, final original-bundle control, active-layer backend proofs, `a8/`, `precision/`, `native-two.dmsv`,
`game-two-native/` with its actual module capture, `frame350.png`, and isolated runtime/source snapshots.
Chain `cf82d6110b10` is unchanged. This checkpoint includes the runtime, translator, diagnostics and evidence above;
native arithmetic remains diagnostic and is not selected by the production translator.

## Follow-up (2026-11-17): first convolution reaches 8.27 fps

The preceding runtime/translator checkpoint is committed as `1d0a24ac`. The next
diagnostic replaces `ba079f68ae288dba`, the first convolution, alongside the two
previous native modules. Its input is a `1920x1080` RGBA8 UNORM texture: four
row-major pixels form sixteen channels at each `960x540` output position. The
kernel applies a zero-padded 3x3 convolution, sixteen output channels, bias and
ReLU. Every fourth weight input is zero (alpha padding). The independent CPU
checker establishes the unshuffle order rather than inferring it from a rendered
picture.

An owned full-pool replay takes **6.46 ms median / 6.66 ms p95**, with every byte
outside the destination unchanged. All **65,616 sampled values** match the native
half-product/half-add/toward-zero model exactly. Relative to the existing shader,
maximum absolute difference is 0.004150390625 and mean difference is 0.00007702.
The tracked kernel retains bounds checks and copied-pool logging; the runtime
selects the coherent specialization under the same complete-map rule.

| Full-game measurement | Two-module native diagnostic | Three-module native diagnostic |
|---|---:|---:|
| Frame-600 p50 / p95 | 144.20 / 148.42 ms | 120.89 / 124.73 ms |
| GPU p50 / p95 | 141.21 / 144.81 ms | 118.51 / 121.84 ms |
| Approximate frame rate | 6.93 fps | 8.27 fps |
| First convolution | 27.03 ms | 6.58 ms |
| Total timed steps | 131.82 ms | 111.75 ms |

The comparable interval is **16.2% shorter**, or **19.3% more fps**. Frame-900
p50/p95 is 120.41/124.31 ms; frame 1200 is 119.88/123.06 ms. The normal-allocator
run reaches frame 1500 and exits gracefully through the configured 180-second TERM
timeout. All fourteen compute dispatches remain active, none are skipped, and no
red errors are logged. The fresh first-convolution capture again matches the
native model exactly at 65,616 sampled values. The saved moonlit-field frame has
no visible corruption. These results remain diagnostic: neither CPU-model agreement
nor visual inspection establishes original Ampere numerical equivalence.

### Generic native reconstruction packing is rejected

The remaining largest pass is `4f41ccf24f163e0d`, at about 28.79 ms. A separate
experiment retains its original sampling, weights, image writes, all 46 HMMA calls
and `128x1x1` workgroup. It packs each pair of logical warp products into diagonal
blocks of a native `64x16` output. Seven integer fixtures match 768 reference
words exactly, including dependent and aliased calls; a further two-subgroup
fixture matches 256 distinct words with intact canaries.

On the same non-black captured inputs, current reconstruction takes **28.77 ms**
and generic native packing takes **88.51 ms**. Both source pools stay unchanged.
The current shader reproduces the captured image byte for byte; native packing
changes 121,645 of 14,745,600 output bytes by at most one byte value. It is slower
and numerically different, so it is excluded from the three-module game bundle.
Further reconstruction work needs a different tile/data-reuse strategy; replacing
each existing helper call independently does not provide a performance gain.

### Checks and artifacts

Twenty-three focused tests pass, including the new unshuffle reference and native
helper interface/convergence checks. Generated SPIR-V validates independently;
focused lint and diff checks pass. The required five-title check again reports no
packaged Mac builds for OOT, Mario Kart World, Bananza, Raiders or Fortune's Weave.
Existing unrelated documentation failures remain.

Artifacts are external under `bringup-20261117/remaining-kernels/`: `report.json`,
`commands.json`, `first/`, `fresh-first-model.json`, `native-three.dmsv`,
`game-three/`, `frame350.png`, `reconstruction-proof/`, `reconstruction-native/`,
`regression/` and source snapshots. Chain `cf82d6110b10` is unchanged. The follow-up
probe and documentation edits remain uncommitted after the requested checkpoint.

## Follow-up (2026-11-17): wider convolution tiles reach 8.62 fps

The `e6be82d835fbe4d3` native diagnostic now packs all 32 output channels into a
`64x32x16` cooperative tile. The prior `64x16x16` layout packed the same input
twice for two output-channel tiles. The wider layout reuses that input packing;
its K16 product/add order, bias, ReLU, bounds checks and tracked write path remain
the same. It changes no production translation rule.

On the original complete-pool capture, an N16/N32/N32/N16 comparison gives
**6.39 / 3.73 / 3.73 / 6.39 ms** median over sixteen samples each, after eight
warmups. All four resulting pools are byte-identical, and every byte outside the
output tensor stays unchanged. Integer and fractional synthetic convolutions
also produce byte-identical N16/N32 outputs, retain their canaries and inputs,
and match the independent native half-product/half-add model. These include
padding and a partial final 64-pixel tile.

| Full-game measurement | Previous three-module native diagnostic | Wider convolution tile |
|---|---:|---:|
| Frame-600 p50 / p95 | 120.89 / 124.73 ms | 116.05 / 120.07 ms |
| GPU p50 / p95 | 118.51 / 121.84 ms | 113.22 / 116.40 ms |
| Approximate frame rate | 8.27 fps | 8.62 fps |
| First / second `e6be` dispatch | 6.44 / 6.43 ms | 3.77 / 3.76 ms |
| Total timed steps | 111.75 ms | 106.60 ms |

The comparable interval is **4.0% shorter**, or **4.2% more fps**. Frame-900
p50/p95 is 113.91/118.81 ms; frame 1200 is 113.79/118.57 ms. The normal-allocator
run reaches frame 1500 and ends through its configured 180-second TERM timeout.
All fourteen compute dispatches remain active, none are skipped, and no red
errors are logged. Existing late-route texture-alias notices also occur in the
preceding run. The moonlit frame-350 picture shows no visible corruption.

The fresh in-game convolution capture matches the native CPU model exactly at
**131,232 sampled values**; all captured pool bytes outside its output stay
unchanged. Its actual selected module validates and contains no logging atomics.
Relative to `native-three.dmsv`, only `e6be` code changes: all 2,416 other modules,
reflection records and flags are unchanged. Native arithmetic remains diagnostic,
with original Ampere numerical equivalence still open.

### Reconstruction tile sharing is established, but both candidates lose

An instrumented scalar reconstruction checks every operand at all 46 matrix
calls over 14,400 workgroups: each call records 1,843,200 invocations. The first
44 calls form 22 pairs with identical A fragments within each pair. Across the
four logical warps, each pair shares either A or both B tiles, allowing a full
native tile through transposition or row packing. Verification builds check the
selected sharing condition again during the actual paired execution, with zero
faults. The final two matrix calls retain the original arithmetic.

Both full-workgroup and padded-subgroup mappings pass independent integer and
fractional CPU matrix models, including dependent accumulation and intact
canaries. A deliberately invalid sharing fixture sets the fault flag in both
mappings. Alternating baseline/candidate/candidate/baseline measurements still
reject them: **52.27 ms** for full-workgroup packing and **99.07 ms** for separate
subgroups, against **28.77 ms** for the current gather shader. Both candidates
change 120,884 of 14,745,600 image bytes, by at most one byte value. Neither enters
the game bundle. Shortening the synchronization scope alone does not recover
performance in these layouts.

An exact-arithmetic cache experiment also provides no gain: retention limits
2, 3, 4 and 8 emit identical modules and replay at about 28.77 ms, with outputs
byte-identical to the captured image. Raising the current two-tile limit has no
effect on this call sequence. Reconstruction remains the largest pass; the two
`0a56002cdc7e1fce` passes together cost about 21.2 ms and are the next substantial
unmodified workload.

### Checks and artifacts

Twenty-seven focused tests pass. New checks cover paired-call dependencies,
intervening side effects, output aliasing, verification-binding collisions,
both executable tile layouts and wider convolution grid/tensor preservation.
Generated modules independently validate; focused lint and diff checks pass.
The five-title Mac regression still lacks packaged builds for OOT, Mario Kart
World, Bananza, Raiders and Fortune's Weave. The same unrelated documentation
failures remain.

Artifacts are external under `bringup-20261117/reconstruction-tiles/`:
`report.json`, `commands.json`, `sharing/`, both matrix proof folders,
`paired/`, `subgroup/`, `exact-cache/`, `wide-convolution/`,
`native-three-wide.dmsv`, `game-wide/`, `frame350.png`, `regression/` and source
snapshots. Chain `cf82d6110b10` is unchanged; probe and documentation edits remain
part of this checkpoint. Native arithmetic remains diagnostic.

## Follow-up (2026-11-17): both 64-channel passes reach 9.81 fps

Checkpoint `38d059fc` commits the preceding probe, test and documentation work.
The next diagnostic replaces both uses of `0a56002cdc7e1fce`, a zero-padded 3x3
`135x240x64 -> 64` convolution followed by bias/ReLU. A fresh full-frame capture
uses the preceding three-module native bundle, including the wider `e6be` tile,
so both test inputs contain the current upstream feature data.

### N32 wins over the larger native tile

Six GPU fixtures cover integer and fractional 64-output-channel convolutions
with N16, N32 and N64 tiles. Each three-way comparison produces byte-identical
complete output buffers, preserves both canaries and all inputs, and matches
the independent native-half model. Partial final pixel tiles are included.

Both real dispatches then replay from complete owned pools, with eight warmups
and sixteen timestamp samples per measurement:

| Captured dispatch | First N16 | N32 | N64 | Final N16 |
|---|---:|---:|---:|---:|
| Sequence 6 | 6.142 ms | 3.738 ms | 4.002 ms | 6.137 ms |
| Sequence 7 | 6.136 ms | 3.731 ms | 4.007 ms | 6.140 ms |

All tile widths produce byte-identical full pools within each dispatch; every
byte outside its destination stays unchanged. Each selected output matches the
native CPU model exactly at 262,464 sampled values. N32 is selected for the game
experiment; the 64-wide tile is correct under this model but slower.

### Full-game gain and numerical limits

| Full-game measurement | Previous three-module native diagnostic | Four-module native diagnostic |
|---|---:|---:|
| Frame-600 p50 / p95 | 116.05 / 120.07 ms | 101.91 / 104.41 ms |
| GPU p50 / p95 | 113.22 / 116.40 ms | 99.14 / 101.60 ms |
| Approximate frame rate | 8.62 fps | 9.81 fps |
| First / second `0a56` dispatch | 10.64 / 10.56 ms | 3.81 / 3.80 ms |
| Total timed steps | 106.60 ms | 93.50 ms |

The comparable interval is **12.2% shorter**, or **13.9% more fps**. Frame-900
p50/p95 is 101.16/103.99 ms, and frame 1200 is 99.67/103.90 ms. The run reaches
frame 1800, uses the normal allocator and ends through the configured 180-second
TERM timeout. All fourteen compute dispatches stay active, none are skipped,
and no red errors are logged. Full-frame capture causes a 1.4-second outlier in
the frame-600 interval; later intervals contain no capture work.

Fresh in-game captures check both chained native dispatches, including the second
pass's changed input from the first native pass. Together, **524,928 sampled
values** match the native model exactly. Bytes outside each output remain
unchanged, and both selected modules validate without logging atomics.
Only this shader key changes relative to the preceding bundle; all other 2,416
modules and flags are retained. Its reflection only changes local size from
`32x4x1` to `64x1x1`.

The numerical difference from the current float32-FMA/K16 shader is larger at
this depth. On identical captured inputs, the first pass differs by at most
0.021484375 (mean 0.00053087), and the second by 0.078125 (mean 0.00096031).
The first pass has 558 of 2,073,600 values differing by more than 0.01; the second
has 22,925. Original Ampere numerical equivalence remains open. The saved
moonlit frame has no visible corruption, but the two full-game captures have
different first-pass source tensors, so their final pixels cannot establish
controlled numerical equivalence. Native arithmetic remains diagnostic and is
not selected by the production translator.

### Checks, artifacts and next costs

Twenty-eight focused tests pass, including the expanded 64-channel fixture and
rejection of partial N16 channel counts. Generated SPIR-V independently validates;
focused lint and diff checks pass. The five-title Mac check still has no packaged
builds for OOT, Mario Kart World, Bananza, Raiders or Fortune's Weave. Existing
unrelated documentation failures remain.

Artifacts are external under `bringup-20261117/pointwise/`: `report.json`,
`commands.json`, the fresh original `capture/`, `proof/`, `real/`,
`native-four.dmsv`, `selection.json`, `game-native-four/`, `frame350.png`,
`regression/` and source snapshots. The folder name predates identification of
the 3x3 kernel. Chain `cf82d6110b10` is unchanged; follow-up fixture/test and
documentation edits remain uncommitted after the requested checkpoint.
Reconstruction remains about 28.7 ms, followed by `7f7ff0f36b54d90f` at 10.9 ms
and `5a7d69b067a7f011` at 7.9 ms.

## Follow-up (2026-11-17): residual upsampling reaches 10.80 fps

`7f7ff0f36b54d90f` expands `270x480x32` features into `540x960x16`. Four
row-major subpixel matrices share each source pixel. Its weights are
`4x32x16` half values; the larger captured SSBO range also contains neighboring
data. Driver word 212 supplies a separate skip tensor. The shader initializes
matrix C from that residual, accumulates K16 fragments, then applies shared bias
and ReLU. Moving the residual to a final add changes native rounding; a new
counterexample test distinguishes those orders.

The diagnostic packs source pixels and phase/channel columns into native
cooperative tiles. It retains tensor bounds checks, the original launch grid,
copied-pool logging and residual order. The existing structural coherent-map
specialization removes logging only when all map entries are coherent.

### Small tiles win, with independent residual and phase checks

Six GPU fixtures cover integer and fractional inputs across N16/N32/N64.
Every complete output pool matches its dense CPU oracle byte for byte, including
all untouched inputs and canaries. The cases include partial final pixel tiles,
negative values and bias/ReLU. Separate reference tests check all four subpixel
positions and channels with explicit expected values.

The same fresh feature capture from the four-module native game then measures
**1.850 / 1.928 / 2.269 / 1.849 ms** for N16/N32/N64/N16, after eight warmups and
sixteen timestamp samples per measurement. All resulting full pools are
byte-identical; bytes outside the output tensor stay unchanged. N16 is selected.
Its 65,616 sampled values match the native half-product/half-add model exactly.
Against the current shader on those same inputs, maximum absolute difference
is 0.00213623046875, mean difference is 0.00009505, and no value differs by more
than 0.01. The separate FMA/K16 reference stays within 0.00048828125 of the
current shader. These comparisons establish the experiment's layout and arithmetic
model, while original Ampere numerical equivalence remains open.

### Full-game gain

| Full-game measurement | Four-module native diagnostic | Five-module native diagnostic |
|---|---:|---:|
| Frame-600 p50 / p95 | 101.91 / 104.41 ms | 92.57 / 95.93 ms |
| GPU p50 / p95 | 99.14 / 101.60 ms | 89.90 / 92.94 ms |
| Approximate frame rate | 9.81 fps | 10.80 fps |
| Upsampling dispatch | 11.09 ms | 1.90 ms |
| Total timed steps | 93.50 ms | 83.90 ms |

The comparable interval is **9.2% shorter**, or **10.1% more fps**. Frame-900
p50/p95 is 91.87/95.11 ms, and frame 1200 is 90.50/94.61 ms. The run reaches
frame 1800 and exits gracefully through its configured 180-second TERM timeout.
It uses the normal allocator, retains all fourteen compute dispatches without
skips, and logs no red errors. The saved moonlit frame shows no visible corruption.

The fresh upsampling capture again matches the native CPU model exactly at
65,616 sampled values, preserving every pool byte outside the output. Its actual
selected module independently validates and contains no logging atomics.
Only `7f7f` changes relative to `native-four.dmsv`; all other 2,416 modules and
flags remain. Its reflection only changes local size from `32x1x1` to `64x1x1`.
The host and production translator are unchanged; this remains a native-arithmetic
diagnostic bundle.

### Checks and artifacts

Thirty-two focused tests pass, including residual-rounding and phase-order
counterexamples, complete fixture outputs, invalid driver extents, alignment,
missing captured ranges and unsupported launch grids. Generated modules validate
independently; focused lint and diff checks pass. The five-title Mac regression
still lacks packaged builds for OOT, Mario Kart World, Bananza, Raiders and
Fortune's Weave. Existing unrelated documentation failures remain.

Artifacts are external under `bringup-20261117/upsample/`: `report.json`,
`commands.json`, `mapping.json`, `capture/`, `proof/`, `real/`,
`native-five.dmsv`, `game-native-five/`, `frame350.png`, `regression/` and source
snapshots. Chain `cf82d6110b10` is unchanged. Follow-up code and documentation
are included in this checkpoint. Reconstruction is still about 28.7 ms; the final
`5a7d69b067a7f011` pass is now next at 7.9 ms.

## Follow-up (2026-11-17): output-image convolution reaches 11.37 fps

Checkpoint `840e1e09` commits the preceding 64-channel convolution and residual
upsampling work. The next experiment replaces `5a7d69b067a7f011`: a zero-padded
3x3 `540x960x16 -> 16` convolution whose sixteen channels become four RGBA
subpixels at `1080x1920`. For phase `p`, RG comes from channels `2p,2p+1` and BA
from `8+2p,9+2p`. Each output adds the original RGBA8 image to the convolution,
then half bias, before RGB10A2 UNORM conversion. There is no intermediate ReLU.
Independent border and channel-layout comparisons distinguish this mapping from
clamped padding and contiguous RGBA phase layouts.

### Paired source loads cut packing cost

Four complete GPU fixtures cover integer and fractional inputs under native
half arithmetic and scalar float32 FMA with direct K16 half packing. Every trace
and packed output byte matches its dense oracle; source buffers and trace canaries
stay unchanged. The fixtures include descriptor prefixes, all phases/channels,
negative values, fractional image values and a partial final pixel tile.

On fresh captured inputs from the five-module native game, eight warmups and
sixteen timestamp samples give **7.918 / 5.034 / 9.021 / 7.925 ms** for original,
native, scalar FMA and original. Both original replays reproduce the captured
image byte for byte. Reading each 32-bit source word once and unpacking both half
values then reduces native packing cost: alternating scalar-load/paired-load/
paired-load/scalar-load measurements are **5.028 / 2.804 / 2.804 / 5.037 ms**.
Both synthetic fixtures and the real capture retain byte-identical full traces
and packed outputs across the two load variants. Paired loads are selected.

Against the current shader on identical captured inputs, native arithmetic changes
27,173 of 2,073,600 pixels and 27,369 RGB components, each by at most one RGB10
quantization step. Mean difference across all RGBA components is 0.003300 steps;
alpha is unchanged. The scalar direct-pack alternative changes 40,713 components,
also by at most one step. An external explicit-nearest-even conversion experiment
reduces that count to 7,994 but takes 15.659 ms and still is not byte-identical.
Both real traced arithmetic variants match their respective CPU models exactly
at 65,616 sampled residual values and 16,404 packed color components. These
comparisons establish the diagnostic models; original Ampere equivalence remains
open, including the preceding native feature passes.

### Full-game gain

| Full-game measurement | Five-module native diagnostic | Six-module native diagnostic |
|---|---:|---:|
| Frame-600 p50 / p95 | 92.57 / 95.93 ms | 87.94 / 90.66 ms |
| GPU p50 / p95 | 89.90 / 92.94 ms | 85.13 / 87.76 ms |
| Approximate frame rate | 10.80 fps | 11.37 fps |
| Output-image dispatch | 8.00 ms | 2.87 ms |
| Total timed steps | 83.90 ms | 79.02 ms |

The comparable interval is **5.0% shorter**, or **5.3% more fps**. Frame-900
p50/p95 is 86.69/90.58 ms, frame 1200 is 85.74/89.85 ms, and frame 2100 is
86.77/91.57 ms. The run uses the normal allocator, keeps all fourteen compute
dispatches active, skips none and logs no red errors. It exits gracefully through
the configured 180-second TERM timeout. The saved moonlit frame has no visible
corruption.

The fresh selected-module capture matches the native CPU model at all 16,404
sampled packed color components. Every byte in input buffers 4/5/6 and the complete
captured feature pool remains unchanged. The selected module independently
validates. Only `5a7d` changes relative to `native-five.dmsv`; all other 2,416
modules and flags remain. Reflection changes only local size from `32x1x1` to
`64x1x1`. The host and production translator are unchanged; this remains a
diagnostic bundle.

### Checks, artifacts and next costs

Thirty-six focused tests pass, covering phase mapping, border padding, RGB10A2
packing, dense fractional oracles, trace canaries, paired builds, tensor extents,
alignment, texture scale, image formats and unsupported launch grids. Generated
SPIR-V independently validates; focused lint and diff checks pass. The five-title
Mac regression still lacks packaged builds for OOT, Mario Kart World, Bananza,
Raiders and Fortune's Weave. Existing unrelated documentation failures remain.

Artifacts are external under `bringup-20261117/output-conv/`: `report.json`,
`commands.json`, `mapping.json`, `proof-report.json`, `bench-report.json`,
`paired-report.json`, `rne-report.json`, `capture/`, `proof/`, `real/`, `paired/`,
`rne/`, `native-six.dmsv`, `game-native-six/`, `frame350.png`, `regression/` and
source snapshots. Chain `cf82d6110b10` is unchanged. This follow-up remains
uncommitted after the requested checkpoint. Reconstruction still costs about
29 ms. Applying the verified paired source-word packing to the other native
convolution kernels is the next structural experiment; its benefit there is
unmeasured.

## Follow-up (2026-11-18): paired convolution packing reaches 13.21 fps

Checkpoint `7a91627f` commits the output-image convolution experiment. The next
diagnostic applies its paired source-word packing to four existing native
convolution keys: `ba079f68ae288dba`, `a8b4fb48fee0ccf8`, `e6be82d835fbe4d3` and
`0a56002cdc7e1fce`, covering seven dispatches. Each load unpacks both halves
while filling shared matrices. The first convolution also reads two adjacent
channels from one RGBA fetch. Accumulation, halo padding, bias/ReLU, output
packing and copied-pool logging keep their preceding behavior.

### Complete outputs stay identical

Twelve GPU fixtures cover integer and fractional tensors, N16/N32/N64 tiles,
64 output channels and partial final pixel tiles. Scalar and paired packing
both match an independent dense native-half oracle byte for byte, including
output canaries; every input stays unchanged. A thirteenth fixture checks the
fractional RGBA8 texture unshuffle against its complete dense expected pool.

A fresh full-frame capture from `native-six.dmsv` supplies all seven real
dispatches. Alternating baseline/paired/paired/baseline measurements use eight
warmups and sixteen timestamp samples each. The table averages each variant's
two medians:

| Captured dispatch | Baseline | Paired loads | Saving |
|---|---:|---:|---:|
| First convolution, sequence 1 | 6.495 ms | 4.745 ms | 1.750 ms |
| `a8b4`, sequence 2 | 5.190 ms | 3.262 ms | 1.928 ms |
| `e6be`, sequence 4 | 3.726 ms | 2.354 ms | 1.372 ms |
| `0a56`, sequence 6 | 3.733 ms | 2.289 ms | 1.444 ms |
| `0a56`, sequence 7 | 3.731 ms | 2.288 ms | 1.443 ms |
| `e6be`, sequence 9 | 3.728 ms | 2.355 ms | 1.373 ms |
| `a8b4`, sequence 11 | 5.194 ms | 3.268 ms | 1.927 ms |

The combined replay saving is **11.236 ms**. For every dispatch, all four
complete output pools are byte-identical and reproduce the captured pool after
the original module. Every byte outside the output tensor stays unchanged.
Together, 984,240 sampled output values match the independent native arithmetic
model exactly. Pairing loads adds no numerical difference to the preceding
native diagnostic; original Ampere equivalence remains open for that diagnostic.

### Full-game gain

| Full-game measurement | Previous native diagnostic | Paired convolution diagnostic |
|---|---:|---:|
| Frame-600 p50 / p95 | 87.94 / 90.66 ms | 75.69 / 79.10 ms |
| GPU p50 / p95 | 85.13 / 87.76 ms | 73.04 / 75.77 ms |
| Approximate frame rate | 11.37 fps | 13.21 fps |
| First convolution | 6.59 ms | 4.81 ms |
| Two `a8b4` dispatches | 5.31 / 5.26 ms | 3.35 / 3.38 ms |
| Two `e6be` dispatches | 3.77 / 3.76 ms | 2.39 / 2.41 ms |
| Two `0a56` dispatches | 3.76 / 3.75 ms | 2.33 / 2.34 ms |
| Total timed steps | 79.02 ms | 67.97 ms |

The comparable interval is **13.9% shorter**, or **16.2% more fps**. A fresh
unchanged-bundle baseline with the same full-frame capture measures 87.26/90.28 ms
at frame 600; the paired run improves fps by 15.3% against that control. Frame-900
p50/p95 is 74.73/78.47 ms, frame 1200 is 73.77/77.88 ms, and frame 2400 is
75.15/78.73 ms. Full-frame capture contributes a 1.48-second outlier in the
frame-600 interval; later intervals contain no capture work. The normal-allocator
run keeps all fourteen compute dispatches active, skips none and logs no red
errors. It reaches frame 2400 and exits gracefully through the configured
180-second TERM timeout.

All seven fresh in-game outputs again match the native model exactly at 984,240
sampled values. Every feature-pool byte outside each destination stays unchanged.
Each captured module validates and is byte-identical to the exact runtime
coherent-log transform of the selected tracked module. The bundle changes only
the four named compute modules; all 2,413 other modules, reflection records and
flags remain identical. The saved moonlit frame shows no visible corruption.

### Validation and next costs

Thirty-seven focused tests pass. The new checks cover paired direct/raw modules
at all supported tile widths, preserved replay buffers, all four guarded physical
accesses, texture unshuffle, address-table interfaces and float32 compilation.
Generated SPIR-V independently validates; focused lint and diff checks pass.
The five-title Mac regression still lacks packaged builds for OOT, Mario Kart
World, Bananza, Raiders and Fortune's Weave. The same three unrelated documentation
failures remain.

One unchanged-bundle baseline attempt crashed before the capture frame at
`sdk+0x249874`, reading address `0x20`. Its log is preserved; the cause remains
open. Repeating the baseline with the same host and bundle completed normally.

Artifacts are external under `bringup-20261117/paired-conv/`: `report.json`, `commands.json`,
`proof-report.json`, `real-report.json`, `next-kernels.json`, `capture/`, `proof/`,
`real/`, `native-six-paired.dmsv`, `game-paired/`, `frame350.png`, `regression/`
and source snapshots. Chain `cf82d6110b10`, the host and production translator
are unchanged. This follow-up
remains uncommitted after the requested checkpoint. Reconstruction still costs
about 29 ms. The next unconverted passes are `e2eebd7ba18fe35f` at 5.72 ms and
`d15370a382630d4e` at 4.55 ms; their captures fit the existing stride-2 convolution
and residual upsampling references, with numerical equivalence still to establish.

## Follow-up (2026-11-18): multiscale passes reach 15.22 fps

Checkpoint `db67e8c1` commits the paired convolution packing work. The next
diagnostic replaces the two remaining downsample convolutions and the first
residual upsampler:

| Shader | Operation | Input features | Output features |
|---|---|---|---|
| `e2eebd7ba18fe35f` | 2x2 stride-2 convolution, bias/ReLU | `540x960x16` | `270x480x32` |
| `9442573ee4ace011` | 2x2 stride-2 convolution, bias/ReLU | `270x480x32` | `135x240x64` |
| `d15370a382630d4e` | Four-phase residual upsampling, bias/ReLU | `135x240x64` | `270x480x32` |

The downsample kernels use non-overlapping row-major taps without padding. The
upsampler uses `4x64x32` half weights and a separate skip tensor at driver word
212, which initializes matrix C before K16 accumulation. Captured ranges,
shader data flow and independent sampled references establish these layouts.
The convolution probe now derives weight bounds, output extents, tiles and
indices from stride; stride 1 keeps its preceding 3x3 behavior. The existing
upsample kernel needs no shader change for the larger channel counts.

### Independent proofs and tile selection

Eighteen GPU fixtures cover integer and fractional inputs, N16/N32/N64 tiles,
partial pixel tiles and all output channels. Twelve check stride-2 scalar/paired
packing against a dense native-half oracle, including both output canaries and
all immutable inputs. Six check complete residual-upsample pools against an
independent dense phase oracle, including residual initialization and all
untouched regions. Every byte matches.

Real captures come from the preceding paired-convolution game. Each timing uses
eight warmups and sixteen timestamp samples:

| Captured pass | Original before | Native N16 | Native N32 | Native N64 | Original after |
|---|---:|---:|---:|---:|---:|
| `e2ee` | 5.655 ms | **0.937 ms** | 0.944 ms | Unsupported | 5.655 ms |
| `9442` | 2.346 ms | 0.893 ms | **0.616 ms** | 0.662 ms | 2.341 ms |
| `d153` | Compiler failure | **1.390 ms** | 1.807 ms | 1.458 ms | Compiler failure |

N16/N32/N16 are selected. Within each pass, every native tile width produces the
same complete pool, and every byte outside its destination stays unchanged.
The two original downsample replays reproduce their captured pools byte for
byte. All native outputs match the independent half-product/half-add/RTZ model
at sampled positions, covering 524,928 values across the three selected passes.

Standalone compilation of original `d153` raises Adreno `std::bad_alloc` in this
replay fixture, with both default and required-64 subgroup settings. The cause
remains open. Its original performance is established by the preceding full-game
run; no standalone original-upsample speedup is claimed. Native outputs are
compared with the saved original output on identical captured inputs.

### Numerical limits

These replacements change arithmetic from the current float32-FMA/K16 lowering.
On identical captured inputs, the full-tensor comparisons are:

| Pass | Maximum absolute difference | Mean absolute difference | Values differing by more than 0.01 |
|---|---:|---:|---:|
| `e2ee` | 0.0029296875 | 0.00011329 | 0 / 4,147,200 |
| `9442` | 0.00830078125 | 0.00017216 | 0 / 2,073,600 |
| `d153` | 0.009765625 | 0.00017632 | 0 / 4,147,200 |

These isolated comparisons do not bound accumulated differences through the new
chain. Native arithmetic remains diagnostic; original Ampere numerical
equivalence is still open. The production translator keeps its existing lowering.

### Full-game gain

| Full-game measurement | Paired convolution diagnostic | Nine-module native diagnostic |
|---|---:|---:|
| Frame-600 p50 / p95 | 75.69 / 79.10 ms | 65.70 / 68.79 ms |
| GPU p50 / p95 | 73.04 / 75.77 ms | 62.97 / 65.52 ms |
| Approximate frame rate | 13.21 fps | 15.22 fps |
| First downsample | 5.72 ms | 0.97 ms |
| Second downsample | 2.39 ms | 0.64 ms |
| First residual upsample | 4.55 ms | 1.45 ms |
| Total timed steps | 67.97 ms | 58.42 ms |

The comparable interval is **13.2% shorter**, or **15.2% more fps**. Frame-900
p50/p95 is 65.19/68.65 ms, frame 1200 is 63.84/68.05 ms, and frame 2100 is
65.06/69.25 ms. Frame 2700 is 65.61/70.09 ms. Full-frame capture contributes a
1.28-second outlier in the frame-600 interval; later intervals contain no capture
work. The normal-allocator run retains all fourteen compute dispatches without
skips or red errors and exits gracefully through the configured 180-second TERM
timeout. The saved moonlit frame shows no visible corruption.

All three fresh chained outputs match the native model exactly at 524,928 sampled
values, and every feature-pool byte outside each destination remains unchanged.
Each captured module validates and is byte-identical to the exact runtime
coherent-log transform of its selected tracked module. Only the three named
modules change relative to `native-six-paired.dmsv`; all 2,414 others and all flags
remain. Reflection changes only local size to `64x1x1`, from `32x2x1` for `e2ee`
and `d153`, and `32x4x1` for `9442`.

### Checks, artifacts and next cost

Forty focused tests pass, including explicit stride-2 tap-order counterexamples,
output extents, driver bounds/alignment, metadata-based reference selection,
odd-dimension rejection and the wider fractional upsample oracle. Generated
SPIR-V independently validates; focused lint and diff checks pass. The five-title
Mac regression still lacks packaged builds for OOT, Mario Kart World, Bananza,
Raiders and Fortune's Weave. The same three unrelated documentation failures
remain.

Artifacts are external under `bringup-20261118/multiscale/`: `report.json`, `commands.json`,
`proof-report.json`, `real-report.json`, `original/`, `proof/`, `real/`,
`native-nine.dmsv`, `game-native-nine/`, `frame350.png`, `regression/` and source
snapshots. Chain `cf82d6110b10` and the host remain
unchanged. This follow-up remains uncommitted after the requested checkpoint.
Reconstruction `4f41ccf24f163e0d` now accounts for about half of timed GPU work:
29.03 ms out of 58.42 ms. Its sampling and data reuse are the next substantial
performance target.

## Follow-up (2026-11-18): reconstruction arithmetic and scheduling controls

Checkpoint `be7df166` commits the multiscale gains. Reconstruction still costs
about 29 ms, so this round tests operand lifetime, cache retention, arithmetic
and FMA scheduling on its fresh `native-nine.dmsv` capture. All experiments keep
sampling, weights, output writes, 46 logical matrix operations and `128x1x1`
workgroups. The reconstruction module in the game bundle remains unchanged.

### Exact FMA alternatives do not recover a substantial gain

The packed helper keeps half words compact until arithmetic; streaming reads
them within the K16 loop. Both preserve float32 FMA order and direct half packing.
Independent proofs cover integer and fractional inputs, subnormals, both result
words, output order, dependent calls and aliased registers. All 36 candidate
fixture outputs and canaries match the scalar helper byte for byte.

Each real-capture timing uses eight warmups and sixteen timestamp samples:

| Reconstruction variant | Median GPU time |
|---|---:|
| Current cached scalar lowering, controls | 28.749–28.755 ms |
| Packed operands | 42.790 ms |
| Packed, unroll hint | 45.409 ms |
| Streaming operands | 77.356 ms |
| Streaming, unroll hint | 74.807 ms |
| Packed, inline hint | 42.792 ms |
| Packed, unroll and inline hints | 45.330 ms |
| No converted-tile retention | 34.811 ms |
| One retained converted tile | 34.011 ms |
| Two-component FMA vectors, cache preserved | 28.679 / 28.679 ms |
| Four-component FMA vectors, cache preserved | 28.687 / 28.688 ms |

Every variant in this table produces the same complete 14,745,600-byte image
as the captured current shader. Both source pools and the weight buffer remain
unchanged. The vector pass retains the original operand gathers and cache,
replacing independent sixteen-term scalar chains with vector FMAs. Sixteen
rewritten matrix fixtures and two unchanged controls match scalar results and
canaries exactly. Additional tests reject external consumers, unsupported widths
and source overwrites. Four-component packing moves only direct scalar aliases
past the neighboring pack, with no intervening writes, barriers or branches.

The repeatable vectorization saving is only about 0.07 ms. It does not justify
an FPS claim or a reconstruction replacement in the game bundle. The slower
cache-retention controls confirm that removing reuse is costly in this workload;
they do not establish the driver's register or scheduling mechanism.

### Vector half arithmetic is also slower

Both the source-level half `fma` variant and explicit half multiplication/addition
take about **47.24 ms**. Eighteen matrix fixtures pass the separately rounded
half-product/half-add model, including subnormals. A further 131,072-value audit
per variant covers random matrices, zero C, one-product, tiny-increment and
cancellation cases. Every output matches RNE half products followed by RNE half
additions. Fused half-FMA differs at 61,747 values; the cancellation case yields
zero rather than the fused result `-2^-20`. These observations apply to the
tested programs on Adreno 840 driver `0x8034a01f`.

On the real image, both half variants change 11,974 RGB bytes across 11,854
pixels, by at most one byte value. Alpha and both source pools remain unchanged.
They are excluded on performance grounds and remain distinct numerical models
from the current float32-FMA shader. Original Ampere equivalence remains open.

Artifacts are external under `bringup-20261118/reconstruction-packed/`:
`report.json`, `commands.json`, `build-report.json`, `proof-report.json`,
`half-proof-report.json`, `vector-arithmetic-report.json`, `bench-report.json`,
`second-bench-report.json`, `vector-proof-report.json`, `vector-bench-report.json`,
`proof/`, `real/`, `vector-arithmetic/` and source snapshots. The next experiment
targets the first convolution's repeated RGBA texture fetches.

## Follow-up (2026-11-18): whole-texel packing reaches 15.64 fps

The first convolution's paired loader fetches the same RGBA texel twice to
unpack four channels. `QUAD_LOADS` fetches it once and fills all four shared
half values. The buffer variant reads two adjacent words for the same four
channels. Neither changes native accumulation, bias/ReLU, output packing,
bounds checks or copied-pool logging.

### Texture fetch reduction wins; buffer packing mostly loses

Thirteen GPU fixtures cover integer/fractional tensors, both strides,
N16/N32/N64 tiles and RGBA8 texture unshuffle. Complete outputs, canaries and
inputs match independent dense native-half oracles. The texture fixture matches
every byte of its expected pool, including untouched regions.

Nine fresh convolution captures from the preceding game then use alternating
baseline/quad/quad/baseline replays, each with eight warmups and sixteen samples.
Every complete output pool is byte-identical across variants and reproduces the
captured pool. Every byte outside its destination stays unchanged, and 1,377,936
sampled output values match the native CPU model exactly.

| Shader | Baseline median | Quad median | Selection |
|---|---:|---:|---|
| First convolution `ba079` | 4.731 ms | 3.065 ms | Select |
| `a8b4`, both uses | about 3.26 ms | about 3.39 ms | Keep paired |
| `e6be`, both uses | about 2.35 ms | about 2.41 ms | Keep paired |
| `0a56`, both uses | about 2.29 ms | about 2.31 ms | Keep paired |
| `e2ee` downsample | 0.940 ms | 0.934 ms | Keep paired |
| `9442` downsample | 0.616 ms | 0.592 ms | Keep paired |

The selected first convolution saves **1.666 ms** in replay. For the buffer
interfaces, quad packing still reads two words; it does not halve the physical
load count. The small downsample savings fall below this experiment's 0.05 ms
selection threshold. Only the first convolution enters the game bundle.

### Matched full-game comparison

Both runs copy the same preceding save/cache, use the normal allocator and
capture only the first convolution at frame 350. The baseline runs for 90 seconds;
the selected variant runs for 180 seconds. Their comparable frame-600 interval is:

| Measurement | Fresh baseline | Quad texture loading |
|---|---:|---:|
| Frame p50 / p95 | 65.45 / 68.05 ms | 63.93 / 67.15 ms |
| GPU p50 / p95 | 62.71 / 65.28 ms | 61.23 / 64.00 ms |
| Approximate frame rate | 15.28 fps | 15.64 fps |
| First convolution | 4.83 ms | 3.10 ms |
| Total timed steps | 58.09 ms | 56.25 ms |

The matched interval is **2.3% shorter**, or **2.4% more fps**. Against the
preceding checkpoint's 15.22 fps, the new result is 2.8% higher. Frame-900
p50/p95 is 63.24/66.84 ms, frame 1200 is 61.73/65.94 ms, and frame 1500 is
61.48/66.52 ms; frame 2700 is 63.83/67.05 ms. Both runs exit gracefully through
their configured TERM timeout. The candidate reaches frame 2700 with all fourteen
compute dispatches active, none skipped and no red errors. The saved moonlit
frame shows no visible corruption. Reconstruction remains about 28.9 ms; its experimental
replacements above are excluded. Quad packing adds no numerical difference to
the preceding native diagnostic, whose original Ampere equivalence remains open.

Both fresh first-convolution captures match the native model exactly at 65,616
sampled values each, with every byte outside the destination unchanged. Their
actual modules validate and match their respective replay modules byte for byte.
Only `ba079` changes relative to `native-nine.dmsv`; all other 2,416 modules,
reflection records and flags remain identical, including local size `64x1x1`.

### Checks and artifacts

Forty-four focused tests pass, including paired/quad conflict rejection, both
raw words' guards, replay extents at both strides, texture/address-table/float32
interfaces, packed arithmetic modes and conservative FMA-vectorization admission.
Generated SPIR-V independently validates; focused lint and diff checks pass.
The five-title Mac regression still lacks packaged builds for OOT, Mario Kart
World, Bananza, Raiders and Fortune's Weave. The same three unrelated documentation
failures remain.

Artifacts are external under `bringup-20261118/quad-packing/`: `report.json`,
`commands.json`, `proof-report.json`, `real-report.json`, `selection.json`, `proof/`,
`real/`, `native-nine-quad.dmsv`, `game-baseline/`, `game-quad/`, screenshots,
`regression/` and source snapshots. Chain `cf82d6110b10`, the host and production
translator remain unchanged. The residual-upsample follow-up below tests its remaining
single-half loads; reconstruction requires a broader data-layout investigation.

## Follow-up (2026-11-18): residual packing saves another 1.1 ms

Both residual upsamplers load each half channel separately when filling shared
source, weight and accumulator matrices. `LOAD_WIDTH=2` unpacks each word once;
width four reads two adjacent words for four channels per iteration. Whole
K16/N16 channel counts keep groups inside their source rows, weight rows and
residual subpixels, including N64 tiles spanning multiple phases. The residual
still initializes C before multiplication. Accumulation order, bias/ReLU,
output packing, driver bounds and copied-pool logging stay unchanged.

### Complete-pool proofs and tile selection

Twenty-four GPU fixtures cover CI32/CO16 and CI64/CO32, integer/fractional
inputs, N16/N32/N64, both packing widths and partial final pixel tiles. Every
pool byte matches the dense native-half oracle, including residuals, other
inputs and canaries. These packing variants add no numerical change to the
preceding native diagnostic; equivalence to original Ampere arithmetic remains
open.

The two real captures come from the preceding nine-native-pass run. First-conv
quad packing preserves those inputs bit-for-bit. Each pass tests six packed
variants, bracketed by baseline replays, then repeats the winner and baseline.
Every run uses eight warmups and sixteen timestamp samples. All twenty complete
output pools reproduce their captures exactly and preserve every byte outside
the destination. The independent CPU model checks 196,848 sampled values across
the two selected outputs with zero error.

| Pass | Baseline | N16 paired / quad | N32 paired / quad | N64 paired / quad |
|---|---:|---:|---:|---:|
| `d153`, CI64/CO32 | 1.393 ms | 1.048 / 0.931 ms | 1.379 / 1.147 ms | 1.084 / 0.896 ms |
| `7f7f`, CI32/CO16 | 1.849 ms | 1.433 / 1.326 ms | 1.520 / 1.392 ms | 1.804 / 1.666 ms |

The repeated winners are **N64/quad at 0.894 ms** for `d153` and **N16/quad at
1.324 ms** for `7f7f`. Final baseline medians remain 1.392 and 1.849 ms. Packing
therefore saves about **1.02 ms** in replay. Quad packing changes the best tile
for `d153`; selecting a width without retuning N would miss part of the gain.

### Full-game results include the capture interval

The baseline uses `native-nine-quad.dmsv`; the candidate replaces only the two
upsamplers. Both copy the same save/cache, use the normal allocator and capture
all fourteen dispatches at frame 350. The baseline runs for 90 seconds and the
candidate for 180 seconds. Comparable intervals are:

| Interval ending at | Baseline frame p50 / p95 | Packed frame p50 / p95 | Baseline / packed fps |
|---|---:|---:|---:|
| Frame 600 | 63.35 / 66.99 ms | 62.97 / 65.73 ms | 15.79 / 15.88 |
| Frame 900 | 63.36 / 66.96 ms | 62.07 / 65.65 ms | 15.78 / 16.11 |
| Frame 1200 | 61.96 / 66.21 ms | 60.74 / 64.97 ms | 16.14 / 16.46 |

The first interval includes full-frame capture overhead and improves by only
0.6% in fps. The subsequent intervals improve by **2.1% and 2.0%**. At frame 600,
the upsamplers fall from 1.46/1.94 ms to 0.92/1.36 ms and total timed work falls
from 56.78 to 55.64 ms. At frame 1200, they fall from 1.42/1.89 ms to
0.90/1.33 ms, and timed work falls from 55.87 to 54.78 ms. Reconstruction
stays at 29.04 ms at frame 600 and 28.74 ms at frame 1200. The roughly **1.1 ms** reduction
in GPU work therefore agrees with replay, despite the smaller frame-600 gain.

The candidate reaches frame 2700 at 62.89/67.20 ms p50/p95. Both runs exit
gracefully through their configured TERM timeout, with no red errors or skipped
dispatches. Cumulative counters confirm fourteen dispatches per frame throughout
each measured interval; later UI draws can push a small compute pass out of the
timing summary's sixteen slowest entries. The saved moonlit frame has no visible
corruption.

Fresh captures from both runs add four complete-pool comparisons. Replaying
the selected packed modules reproduces every captured byte, including the
baseline's scalar-load outputs. All bytes outside each destination stay unchanged;
393,696 sampled output values match the native CPU model exactly. Actual captured
modules validate and match their respective expected coherent-log variants.
Only `d153` and `7f7f` change relative to `native-nine-quad.dmsv`; the other
2,415 modules, every reflection record and every flag remain identical.

### Checks and artifacts

Forty-five focused tests pass. The new check covers packed widths at all three
tile sizes, unchanged owned pools/grid, guarded physical accesses and invalid-width
rejection before output creation. Focused lint, generated-SPIR-V validation and
diff checks pass. The same three unrelated documentation failures remain;
the five-title Mac regression still lacks the five packaged builds listed above.

Artifacts are external under `bringup-20261118/upsample-packing/`: `report.json`,
`commands.json`, `proof-report.json`, `real-report.json`, `fresh-report.json`,
`proof/`, `real/`, `fresh/`, `native-nine-up-packed.dmsv`, `game-baseline/`,
`game-packed/`, screenshots, `regression/` and source snapshots. Chain
`cf82d6110b10`, the host and production translator remain unchanged.
Reconstruction's roughly 29 ms remains the largest
cost; the rejected arithmetic/scheduling variants above are still excluded.

## Follow-up (2026-11-18): split scratch rows speed up reconstruction

Moving the two vectors of each shared scratch row into separate regions reduces
the reconstruction pass from **28.75 to 27.12 ms** in replay. The existing layout
stores both vectors together, with a two-vector stride from row to row. The
split layout puts 24 rows into each of two 32-vector regions in the same
translator-owned 256-word warp block. That makes adjacent row indices adjacent
within each region. The lowering still gathers the same words in K16 order and
keeps the same converted tiles, synchronization, FMA sequence and half packing.

The layout sweep uses a non-black frame-350 capture and brackets the variants
with the current shader. Each timed run uses eight warmups and sixteen GPU
timestamps, with the captured inputs restored between iterations.

| Layout | One scratch region | Alternating scratch regions |
|---|---:|---:|
| Existing interleaved rows | 28.749 ms | 29.284 ms |
| Three vectors per row | 31.266 ms | 30.959 ms |
| Five vectors per row | 31.865 ms | Image mismatch |
| Separate regions for each half-row | **27.118 ms** | 27.388 ms |
| Scalar word planes | 52.440 ms | 42.950 ms |

All timed variants reproduce the complete captured image and both source pools.
The five-vector alternating variant fails the image comparison and is excluded.
The split layout retains the existing allocation size. The sweep measures the
cost of the new access pattern on Adreno 840. It does not identify a particular
shared-memory bank conflict or scheduling change.

The final diagnostic rebuild repeats at 27.119 and 27.122 ms between baseline
medians of 28.751 and 28.750 ms. This removes **1.63 ms**, or **5.7%**, from the
largest dispatch. The ordinary Android lowering is byte-identical on all 46
calls in this module. The diagnostic bundle replaces only reconstruction and
keeps its 128×1×1 workgroup.

### Matched game measurements

Both runs copy the same save and pipeline cache, use the normal allocator and
capture only reconstruction at frame 350. The baseline uses the packed
upsamplers from the preceding checkpoint. Its configured run is 90 seconds.
The split variant's Android shell exits with status 255 around its 180-second
timeout and leaves the host running. After frame 3300, a direct TERM lets the
host drain GPU work and exit cleanly. The matched windows precede that event.

| Interval ending at | Baseline frame p50 / p95 | Split frame p50 / p95 | Baseline / split fps |
|---|---:|---:|---:|
| Frame 600 | 62.93 / 66.30 ms | 61.13 / 64.21 ms | 15.89 / 16.36 |
| Frame 900 | 62.20 / 65.61 ms | 60.32 / 63.91 ms | 16.08 / 16.58 |
| Frame 1200 | 61.03 / 65.11 ms | 59.39 / 63.46 ms | 16.39 / 16.84 |

At frame 1200, reconstruction falls from **28.74 to 27.13 ms** and total timed
GPU work falls from **54.77 to 53.18 ms**. Across matched intervals the frame
rate improves by 2.8–3.1%. The peak measured interval, ending at frame 1500
in the longer run, is 58.63/62.57 ms p50/p95, or 17.06 fps at the median.

### Validation

Both runs log zero skipped dispatches and no red errors. Cumulative counters
show fourteen compute dispatches per frame over the measured windows. Each
fresh capture replays with the other layout and reproduces all 14,745,600
reconstruction image bytes and both source pools exactly. The runtime-selected
modules validate, and the captured moonlit frame shows no visible corruption.
The diagnostic changes one of 2,417 bundle modules and preserves every
reflection record and flag. The surrounding native convolution and upsample
passes retain the diagnostic arithmetic described above.

Fifty-one focused tests and twenty independent Android GPU checks pass. The GPU
checks cover two logical warps, each matrix result, dependent tile reuse,
aliased operands, fractional halves and subnormals. Lint and diff checks pass.
Three existing documentation failures persist. The Mac regression reports
missing packaged builds for all five selected games.

Artifacts are external under `bringup-20261118/reconstruction-layout/`.
They include `report.json`, `commands.json`, `bench.json`, `selected-bench.json`,
`native-nine-split-rows.dmsv`, both game captures, GPU proofs, screenshots and
source snapshots. The split layout remains an opt-in diagnostic.

## Follow-up (2026-11-18): four-channel loads in output convolution

The output convolution `5a7d69b067a7f011` fills four shared half channels from
two adjacent 32-bit words per iteration. The paired version fills two channels
per iteration. Both use the same word-aligned descriptor offsets, pad the same
pixels, process the taps in the same order and combine the residual image in
the same way.

Four GPU fixtures cover integer and fractional inputs under both the native
half and float32 K16 modes. Complete RGB10A2 images and intermediate residual
traces match independent CPU oracles, including trace canaries. The weights,
features and bias match their input bytes. On the latest full-frame capture
of this pass, the paired shader matches the runtime-selected shader byte for
byte. Every replay reproduces its 8,294,400-byte image exactly. The sampled
native model matches all 16,404 color components.

| Feature loads | Replay medians |
|---|---:|
| Paired controls | 2.800 / 2.800 ms |
| Four channels | **2.661 / 2.662 ms** |
| Four channels with a shared feature strip | 2.655 / 2.656 ms |

Each run uses eight warmups and sixteen timestamps. The strip experiment loads
three 66-pixel rows once for interior tiles and reads overlapping K16 windows
from shared memory for the nine taps. Edge tiles use the same bounds checks as
the four-channel loader. The strip reproduces the complete output but saves
less than 0.01 ms against its bracketed four-channel controls. The game test
uses four-channel loads without the additional shared storage.

### Matched game runs confirm the pass timing

Both 90-second runs start from the same save and pipeline cache with the split
reconstruction layout active. The four-channel bundle changes only the output
convolution module. All 2,416 other modules, every flag and every reflection
record stay byte-identical.

| Interval ending at | Paired frame p50 / p95 | Four-channel frame p50 / p95 | Paired / four-channel pass |
|---|---:|---:|---:|
| Frame 600 | 63.20 / 65.95 ms | 62.96 / 66.02 ms | 2.83 / 2.70 ms |
| Frame 900 | 62.40 / 64.85 ms | 62.22 / 65.15 ms | — |
| Frame 1200 | 60.91 / 64.58 ms | 60.84 / 64.97 ms | 2.83 / 2.68 ms |

The pass saves **0.13–0.15 ms**. Frame medians move by 0.07–0.24 ms and the
95th percentile rises slightly. These runs do not establish a separate FPS
gain. Both exit cleanly at timeout, with all fourteen compute dispatches
active and zero skips. Replaying each fresh capture with the other layout
reproduces every output byte and the complete backing pool. Both images also
match the native model at all 16,404 sampled components per capture.

Fifty-one focused tests, SPIR-V validation, lint and diff checks pass. The
five-title Mac check still lacks the packaged game builds. The opt-in
four-channel diagnostic and its findings remain uncommitted. Artifacts are
under `bringup-20261118/output-quad/`, including the three JSON reports,
command logs, both game captures, the diagnostic bundle and source snapshots.

## Follow-up (2026-11-18): reconstruction sequence and SSA cleanup

The 46 matrix calls occupy blocks of 44, one and one. Static operand identities
show 22 reused A tiles and 12 reused B tiles in the main block. The existing
two-tile cache already hits all 34 opportunities. Splitting A by row or B by K8
does not reveal additional repeated operands. Ten calls consume the two rounded
outputs of an earlier call.

The sequence prototype stages several independent scratch writes before a
single subgroup publication barrier and retains the original FMA and final
half-pack order. A dependency check partitions straight-line instructions
between setup and computation. Calls, side effects, block boundaries and
scratch inputs dependent on earlier matrix math stop the partition. Dependent
C inputs can stay on the computation side. Compact pairs use the spare
eight vector slots per plane for the second B tile and keep the same A tile.

| Reconstruction variant | Scratch barriers removed | Replay median |
|---|---:|---:|
| Split-row controls | 0 | 27.120–27.125 ms |
| Two-call batches, double allocation | 32 of 80 | 26.813 ms |
| Compact two-call batches, original allocation | 32 of 80 | 26.986 / 26.990 ms |
| Three-call batches | 44 of 80 | 27.689 ms |
| Up to four calls per batch | 54 of 80 | 27.076 ms |
| Two-call batches plus vector FMA | 32 of 80 | 26.683 ms |
| Split rows plus local SSA and redundancy cleanup | 0 | **25.829 / 25.830 ms** |

All timed variants reproduce the complete 14,745,600-byte captured image and
both source pools. Each run restores the inputs across eight warmups and
sixteen timestamp samples. Doubling the scratch allocation without batching
costs 27.668 ms. The smallest useful batches recover that cost and save about
0.31 ms against split rows. Larger batches do not improve on the two-call
result.

The strongest variant applies local store and load elimination, SSA rewriting,
dead-code elimination, and local and global redundancy elimination to the
split-row shader. Its SPIR-V shrinks from 413,612 to 249,412 bytes, with load
instructions falling from 2,922 to 429 and stores from 1,453 to 227. Static
instruction counts do not measure the physical traffic. Redundancy elimination
alone takes 25.917 ms, while local SSA preparation without redundancy
elimination takes about 107.9 ms. The complete cleanup slows the two-call
variant to 32.567 ms. The compiler's register use and scheduling are unmeasured.

The game diagnostic uses the split-row cleanup, which saves **1.29 ms** in
replay. All tested variants fall short of the 3 ms target. The tool retains
the same reflected descriptors and `128×1×1` local size. The candidate bundle
changes one shader module, with byte-identical reflection and flags.

### Matched Android runs

Both 90-second runs use the same save and cache from the four-channel
output-convolution checkpoint. The normal allocator runs all fourteen
dispatches with zero skips. Each run captures reconstruction at frame 350
and exits cleanly at timeout.

| Interval ending at | Baseline frame p50 / p95 | Cleanup frame p50 / p95 | Baseline / cleanup fps |
|---|---:|---:|---:|
| Frame 600 | 63.02 / 65.99 ms | 61.62 / 64.31 ms | 15.87 / 16.23 |
| Frame 900 | 62.41 / 65.51 ms | 60.92 / 63.38 ms | 16.02 / 16.41 |
| Frame 1200 | 61.36 / 64.91 ms | 59.83 / 63.57 ms | 16.30 / 16.71 |
| Frame 1500 | 59.55 / 64.47 ms | 57.95 / 63.93 ms | 16.79 / 17.26 |

At frame 1200, reconstruction drops from **27.14 to 25.84 ms** and total timed
GPU work drops from **53.07 to 51.73 ms**. GPU p50 drops from 58.76 to 57.44 ms.
In both directions, the alternate shader reproduces every fresh reconstruction
image byte and both complete source pools. The captured runtime shaders
validate and match the expected modules.

The cleanup passes all twenty independent GPU fixtures. A modified six-call
fixture with repeated A inputs and dependent C actually exercises scratch
coalescing. Its final 128 words match the independent integer reference. The
batching variants remain experiments. Three existing documentation test
failures persist.

The uncommitted diagnostic bundle and artifacts are under
`bringup-20261118/reconstruction-batch/`. The reports, capture logs,
synthetic fixtures and source snapshots record both the batching experiment
and the selected SPIR-V cleanup.

## Resume point for movie shader research (2026-11-18)

Player-route profiling and movie shader research now have separate baselines.
The movie baseline is the diagnostic bundle
`bringup-20261118/reconstruction-batch/native-nine-split-rows-output-quad-ssa.dmsv`.
Its matched frame-1200 interval is 59.83 ms p50, with 51.73 ms of timed GPU
steps and 25.84 ms of reconstruction. The frame-1500 interval reaches
17.26 fps. These measurements cover the title movie.

| Experiment | Where to resume under the external game work folder |
|---|---|
| Split reconstruction rows and scratch layout alternatives | `bringup-20261118/reconstruction-layout/report.json` |
| Four-channel output convolution and shared feature strip | `bringup-20261118/output-quad/report.json` |
| Cross-call batching, vector FMA and cleanup subsets | `bringup-20261118/reconstruction-batch/summary.json` |
| Residual upsampler and first-convolution packing | `bringup-20261118/upsample-packing/report.json`, `bringup-20261118/quad-packing/report.json` |

The snapshot under `bringup-20261118/player-route/shader-checkpoint/` records
the source commit, scoped working-tree patch, bundle digest and artifact paths.
To resume, replay on the saved reconstruction captures and use the split-row
cleanup as the control. Keep complete image and pool comparisons. A larger
reconstruction redesign can revisit storage and scheduling across multiple
pairs. The two `a8b4` convolutions are the next largest combined shader
target. The native convolution and upsampling arithmetic still needs an
original Ampere reference before production promotion.

## Follow-up (2026-11-18): handheld movie route and player profiling

The Android profile sets `docked=0`. The front end maps it to
`DM_OPMODE=0`, which the host reads on its first mode query. The same
Android host binary runs the matched headless controls with explicit modes
0 and 1. Both use private copies of the same save and pipeline cache, the
full diagnostic shader bundle, and a 68-second timeout. They do not measure
APK presentation overhead.

| Measurement | Handheld | Docked |
|---|---:|---:|
| Observed render target | 1920×1080 | 2048×1152 |
| Reconstruction storage image | 2560×1440 | 2560×1440 |
| Reconstruction grid | 80×180×1 | 80×180×1 |
| Frame-600 p50 / p95 | 61.33 / 64.44 ms | 61.42 / 63.88 ms |
| Frame-900 p50 / p95 | 60.81 / 63.44 ms | 59.91 / 63.36 ms |
| Warm timed steps | 51.74 ms | 51.76 ms |
| Warm reconstruction | 25.87 ms | 25.87 ms |

The frame-350 reconstruction captures show identical image dimensions in both
modes. The smaller handheld target is also visible in the frame-900 screenshots.
Both runs report fourteen compute passes with zero skips and exit cleanly. The
handheld switch does not reduce the measured movie network cost.

The full-frame and GPU p50 values are medians. The pass report sums averages
per step position, while the GPU column sums timestamp spans per frame before
computing its median. Their difference points to work outside the pass brackets
but does not isolate its cost. A follow-up should compare pass and submission
spans on the same steady frames, then attribute the uncovered intervals to
copies, barriers or other operations before optimizing them.

### New Game reaches the post-intro title card

The separate handheld run uses a private save and
`DM_KEYS=f1850:A~f9`. The visible title menu selects New Game in frame
1700. The narrated tapestry appears by frame 2200, Link asleep appears at
6500, and the castle sequence appears at 8500. A normal Plus press at about
frame 3072 does not skip the opening. Frame 10915 shows the title card over
Link's doorway. A normal A press at about frame 11662 is followed by continued
movie dispatches. Movement and a gameplay save remain unverified.

The run exits cleanly at its 780-second timeout after the frame-12600
report. Its private save still has only `account.sav`. The 600-frame
interval to frame 12600 contains 8,400 compute dispatches and zero compute
skips. It measures the intro's movie network, with frame p50 63.67 ms and
GPU p50 59.94 ms at frame 12600. In the preceding 600-frame report, summed
submission spans average 58.49 ms versus 51.89 ms of timed steps. The
approximately 6.60 ms difference is a starting point for measuring uncovered
GPU intervals, subject to the completion thread's reporting boundaries.

The late title card requests two mapped layout shaders missing from the
selected diagnostic bundle. `bd15363ecf2cc38f` is the vertex shader and
`71c52029888cc200` the fragment shader. The report at frame 11400
records 1,629 skipped draws for missing programs. Both modules already exist
in the earlier layout-coverage build. They independently validate and are
added to a separate `player-route-ui.dmsv` bundle, leaving all 2,417
existing entries byte-identical.

### The complete intro reaches offline telemetry

The handheld retest uses the augmented bundle and a 1,200-second timeout
with no compute skips. The missing-program draw counter stays at zero through
frame 11400. The title card fades while the decoder continues delivering
pictures through frame 12900. The AV1 decoder reports end-of-stream after
9,254 pictures. The earlier run's 780-second timeout occurred before that
transition.

After end-of-stream the SDK requests `prepo:u` and aborts with result
`0xe15` at `sdk+0x5ab400`. The stack reaches
`PlayReportImpl::Send(Uid const&)` through the game call at
`main+0x379164c`. The caller waits on the returned context before
continuing. See [offline play report sends](../../../docs/engine/reference/services.md#offline-play-report-sends-need-a-completed-async-context)
for the host fix.

The logs, frame captures, mode comparison, bundles and replay commands are
under `bringup-20261118/player-route/`. The full intro retest is in
`gameplay-handheld-ui/`. Its private save contains only `account.sav`.

### First 3D scene exposes buffer aliasing and shader coverage

The diagnostic replay in `gameplay-prepo-fast/` skips the known movie
compute keys to reach the same end-of-stream sooner. With the offline
telemetry hook the game passes that transition and starts submitting a
3D scene at about frame 15316. The first scene aborts in Vulkan descriptor
binding. A second replay in `gameplay-buffer-trace-fast/` identifies
compute shader `f8965bffbdf51d78`, descriptor binding 5, storage slot 8
and a 583,200-byte range inside the 305 MiB physical pool (flags `0x18c`).
The game maps that whole range through a GPU-accessible virtual pool.
See [full linear virtual pools](../../../docs/engine/reference/rendering.md#full-linear-virtual-pools-grant-access-to-their-physical-backing)
for the host fix.

The first replay logs 256 missing programs, the capture logger's limit,
and saves 184 shader records. The tracked map covers 254 of those keys.
The translator also recognizes one additional runtime capture. Of 253
attempted translations, 206 modules are produced and validate with
`spirv-val --target-env vulkan1.2`. The distinct
`player-route-gameplay.dmsv` bundle adds them and preserves all 2,419
prior entries byte-for-byte.

The remaining keys expose three translation issues. Forty-three modules
overflow the 16-bit binding or count fields with their bindless descriptor
layout. For example, `0234f634ed411a85` declares two 1,048,576-entry
texture arrays and places a uniform buffer at binding 2,101,272. Four
shaders stop on Ampere opcode `0x243`, and two mesh shaders declare
non-triangle output. The replay also logs seven mesh programs that fail
the loader's metadata or device-limit check and calls the unimplemented
`nvnCommandBufferDrawMeshTasksIndirect`. Coverage reports in
`bringup-20261118/player-route/` retain the keys and the compiler output.

The retest in `gameplay-linear-alias-fast/` uses the alias fix and
the coverage bundle. The host registers the 305 MiB mapping without
allocating a GPU buffer at boot. At the scene transition it creates
one zero-copy buffer, reaches the shader variant for
`f8965bffbdf51d78` and proceeds to later descriptors. It then aborts
on a Vulkan storage view of an RGB9E5 image (Vulkan format 123, NVN
texture flags `0x8`). The crash occurs before the first scene is
presented or a gameplay save is written.

The tablet reports storage support for `R32_UINT` and none for
RGB9E5. The standalone device proof in `oot-rgb9e5-storage.log` writes
64 packed words through a compatible `R32_UINT` storage view of an
RGB9E5 image, both with and without a format list, and reads every word
back unchanged.

The game trace in `gameplay-rgb9e5-trace-fast/` identifies shader
`a335c1db6270c355`, binding 3 and image slot 2. The 1440×810 texture has
format RGB9E5 and the guest explicitly registers an `R32UI` view. The
translated shader's two image stores assemble the packed RGB9E5 word in
integer operations before bitcasting it to the formatless operand. The
backend grants storage usage through the alternate view, and its
existing unsigned-image variant passes the same bits to Vulkan.
The production replay fixture verifies packed readback and the native
sampling view with each image creation mode. The fixture and logs are
under `bringup-20261118/player-route/`.

### Intro audio update lock

The first patched run in `gameplay-rgb9e5-storage-fast/` stops early in the
intro after 230 decoded pictures. Its audio thread faults at address
`0x20` in `AddressInfo::GetReference` at `sdk+0x249874`. The SDK
checks a valid voice address from `this+0x10`, reloads it from the same
object, and then dereferences the now-null pointer. The two readings
happen inside the host's `GenerateCommand` call.

The host announced a lock at `AudioRenderSystem+0x2d0`. Both
`UpdateImpl` at `sdk+0x238530` and `SendCommandToDsp` at
`sdk+0x238e70` pass `this+0x2d8` to the same PLT entry, which resolves
to `SdkMutexType::Lock`. Mario Kart World's local SDK uses `+0x2d0`
at the same calls. See [the renderer's update lock](../../../docs/engine/reference/audio.md#the-renderers-update-lock-update_lock)
for the SDK-derived selection.

The startup smoke test and the combined replay both report
`SdkMutexType at +0x2d8`. The combined replay decodes all 9,254 pictures
and reports no audio crash before or during the transition. The earlier
replay in `gameplay-rgb9e5-fresh-fast/` stopped presenting after its
frame-7800 report and was stopped after a thread dump. Its stall has not
been attributed to a specific wait.

### Post-intro dialogue and the raw memory table limit

The `gameplay-rgb9e5-audio-fast/` replay uses the packed-view and audio
fixes, with the original 2,625-entry gameplay coverage bundle. After the
movie it successfully runs the unsigned variant of `a335c1db6270c355`
and presents the 3D scene's dialogue. Frames 16200 and 17753 show
successive lines of text on a black background. The sampled 1920×1080 and
2560×1440 color targets at present 17016 are black.

The 600 frames ending at 16200 execute 47,138 compute dispatches with
zero new skips. They skip 93,084 draws for missing shader programs.
The 300-frame report ending at 17700 is 34.33 ms p50 and 50.06 ms p95
wall time, with 30.79 ms GPU p50. This measures the incomplete
post-intro scene. Player movement and the first gameplay save remain
unverified. The save directory still contains only `account.sav`.

The replay then stops at `raw global-memory pool table capacity
exceeded`. Vulkan now supports [a wider pool table and shader lookup](../../../docs/engine/reference/shaders.md#android-raw-global-memory-exceeds-4095-pool-ranges).

The later replay captured 148 shader records and exposed 112 keys beyond
the earlier missing-key lists. The translator produced 97 modules from
those keys, each validated for Vulkan 1.2. The separate
`player-route-gameplay-dialogue.dmsv` bundle includes those 97 and the
17 validated additions from the prior trace, preserving all 2,625
entries used by this replay. The expanded bundle awaits an on-device run.

The wider table passed 20 synthetic checks on the tablet with 4,152
registered ranges. The Mac then panicked and rebooted at 14:55 EST during
the ten-worker build of the widened gameplay bundle, before the full game
replay launched. The panic report records 94 seconds without a
`watchdogd` check-in, 100% of the memory compressor's segment limit,
and 67 swapfiles. This establishes host memory pressure at the panic.
The report gives no per-process memory totals for assigning the cause.
The reboot cleared the temporary translation outputs. The resumed build
reads only the source archives it needs and writes each batch to
`bringup-20261118/player-route/wide-gmem-resume/`. Its memory guard
stopped the size-optimized compile of mesh shader `6311cb728285f17d`
when system-wide free memory reached 39%. The remaining 19 mesh stages
compiled with glslang optimization disabled. Those batches finished at
62–65% free memory. The resulting diagnostic bundle contains 122
Vulkan-validated widened stages and leaves the other 2,617 entries
byte-identical, including the saved movie variants.

The handheld replay `gameplay-wide-gmem-fast/` uses that bundle and the
same movie compute skips as the previous route. It reaches 4,108 live
ranges after present 18000 and continues through the former abort at
17753. At present 16200 the raw capture shows the Deku Tree and forest
in the 1920×1080 region of the 2560×1440 texture, with the dialogue on
top. The matching frame from the previous replay shows only dialogue.
Over the 600 presents ending at 16200, draws skipped for missing
programs fall from 93,084 to 25,251. The 300-frame report ending at
16200 measures 57.59 ms wall p50 and 72.04 ms p95. The report ending
at 18600 measures 36.13 ms wall p50 and 52.57 ms p95. These are
cutscene timings from the expanded shader bundle.

The replay reaches player control in Link's house. Present 23756 shows
the movement and camera prompts, and frames 24087, 24129, and 24174
show the view before input, after a right-stick turn, and after
forward movement. The run generates `save/slot_00/progress.sav` and
`caption.sav`. The save, warmed pipeline cache, 187 captured shader
records, and screenshots are archived with the run. The host publishes
exit status 0 after a graceful stop beyond frame 24900.

The 300-frame gameplay window ending at 24900 measures 77.54 ms wall
p50 (12.9 fps), 93.81 ms wall p95, and 75.87 ms GPU p50. Three
dispatches of upscaling shader `7c511cc23ff85d14` account for 18.49 ms
in the final 70.44 ms GPU pass report. Several mesh stages still fail
device-limit checks, `nvnCommandBufferDrawMeshTasksIndirect` is
unimplemented, and the room renders very dark. The gameplay save has
been preserved for a shorter profiling route.

### Reloaded Link's house gameplay benchmark

The Kokiri Forest autosave reloads into Link's house with the movement
and camera prompts. The archived `source/oot_gameplay_benchmark.py`
starts from a copy of that save and the warmed pipeline cache. It
selects and confirms the save at fixed presents, holds the initial
view, then turns the camera at 5100 and moves forward at 5350. Both
runs in `bringup-20261118/player-route/gameplay-benchmark-{a,b}/`
exited cleanly. The benchmark captures the 1920×1080 region written
inside the 2560×1440 present texture.

| Window, 300 frames | Run A wall p50 / p95 | Run B wall p50 / p95 |
| --- | ---: | ---: |
| Fixed view, ending at 4800 | 36.20 / 51.31 ms | 37.83 / 49.75 ms |
| Turn and move, ending at 5400 | 35.19 / 50.63 ms | 34.67 / 55.52 ms |

Both runs skip 103,101 draws for missing programs in the 600 presents
ending at 4800. The two runs skip 107,196 and 107,199 respectively in
the following 600 presents. The faster reloaded route has a different
draw and dispatch workload from the first arrival at the house.

`7c511cc23ff85d14` comes from `agl_ndsr_vr_light.pck`. Its three
captured dispatches, at presents 6000 and 7050 in run A and 4950 in
run B, sample packed RGB9E5 at 854×480 and write packed R11G11B10 at
1920×1080. Each captured present has one call to this shader. The
standalone tablet replay matches the captured storage bytes for all
three cases and takes 6.06 ms median per call. An SSA cleanup reduces
the module from 1,341,204 to 1,090,176 bytes and takes 5.97 ms median,
with both storage bindings still matching byte for byte on all three
inputs. Each measurement uses four warmups and 24 timed dispatches.
The original captures and the diagnostic SPIR-V are archived with the
run. The gameplay bundle still uses the original shader.

All ten rejected mesh stages are over the tablet's 32 KiB mesh-output
allocation limit. Its 256-vertex and 256-primitive allocation
granularities put their calculated requirements at 35–47 KiB. Seven
are foliage shaders and three are model shaders. The six observed
foliage pixel partners declare every corresponding mesh output
location. Analysing their scalar loads by interpolation mode suggests
three of the six pairs could fit in 27 KiB with packed outputs. The
other three still project to 35 KiB. These estimates use the host's
allocation formula and await a matching mesh and fragment variant.

The unimplemented indirect mesh call reaches the HLE from
`main+0x18690c` after the call instruction at `main+0x186908`. The
caller loads a command-buffer handle into x0 and computes the GPU
argument address in x1. It does not set x2 for the call. The argument
record contents still need verification before implementing replay.

### Vulkan FSR 1 experiment on the Y700

On December 10, the 854×480 to 1920×1080 replay ran the original
shader and four FSR 1 variants on the same three inputs. Each case
used four warmups and 24 GPU timestamp samples. The table reports the
median of the three per-capture medians.

| Upscaler | GPU time per dispatch |
| --- | ---: |
| Original NDSR | 6.06 ms |
| FSR 1 FP32 EASU | 0.52 ms |
| FSR 1 FP32 EASU with RCAS | 0.91 ms |
| FSR 1 FP16 EASU | 0.38 ms |
| FSR 1 FP16 EASU with RCAS | 0.68 ms |

Ocarina's RGB9E5 input is already perceptual. The translated NDSR shader
squares its base color before adding the learned residual. FSR 1 uses
the RGB9E5 values directly, sharpens with FP32 RCAS in the same dispatch,
then squares the result before storing R11G11B10. The timings include
that conversion. The original reproduced all three captured outputs
byte for byte. Every variant left storage binding 3 byte-identical.

The three dark room captures averaged 0.03–0.04 levels of absolute RGB
difference on an 8-bit sRGB scale. NDSR produced brighter peaks around
Navi than FSR 1. The first FSR 1 prototype treated the input as linear
and visibly lifted the shadows. On a brighter forest entrance capture
at present 4596, NDSR took 6.05 ms, EASU took 0.38 ms, and EASU with
RCAS took 0.68 ms. EASU with RCAS averaged 0.99 levels of absolute RGB
difference on the same sRGB scale. NDSR wrote a channel above 1.0 in
0.39% of pixels on that input. The prototype caps output channels at
1.0, so this comparison leaves the downstream effect of the brighter
NDSR highlights open.

The headless Vulkan replay held the camera in Link's house and alternated
the original and replacement pipelines in four pairs of 120-present
blocks. The comparison uses the middle 90 frames per block, 360 per
mode. The replacement checks the shader key, direct dispatch grid,
image dimensions and packed formats before selection. The benchmark
used a disposable copy of the save.

| Link's house | NDSR | FSR 1 with RCAS |
| --- | ---: | ---: |
| Wall frame time p50 | 48.64 ms | 46.04 ms |
| Wall frame time p95 | 74.65 ms | 69.64 ms |
| GPU frame time p50 | 40.13 ms | 38.56 ms |

Median wall time improved in three of the four pairs. The fixed-camera
captures retain the room and HUD. Moving-camera quality and outdoor
frame timing remain open. The diagnostic host, shader source,
[AMD FSR v1.0.2 reference](https://github.com/GPUOpen-Effects/FidelityFX-FSR/tree/v1.0.2),
timings, and screenshots are in `fsr1-20261210/` in the game work folder.

#### Link's house environment cubemap refresh

The 128×128 model passes render mip 0 of two R11G11B10 cubemaps in
rotation. The game updates one face per present for six presents,
then leaves two presents before starting the other cube. A filter
reads the completed cube while the game renders its partner. The
filter writes a third cubemap used by the room's model shaders.
The trace covers three refresh cycles at presents 4176–4199.

Face 0 at present 4197 drew 124 times and took 35.37 ms on the GPU.
On the next present, the game thread spent 50.14 ms waiting on the
fence queued at the end of present 4197. That wait includes earlier
queued GPU work. The longest face in the trace took 45.49 ms at
present 4183. The target, reader, timestamps, and NVN fence sequence
are in `room-refresh-20261210/trace/` in the game work folder.

The Y700 test held the camera still in Link's house and kept FSR 1
with RCAS active. A diagnostic host omitted clears and draws for held
faces. The filter and its readers continued to run. Each run cycled
through normal refreshes, half-rate refreshes, and frozen cubemaps in
128-present blocks. Each block contributes its middle 96 presents.

| Cubemap refresh | Pass timestamps on, wall p50 / p95 | Pass timestamps off, wall p50 / p95 | Within 33.33 ms, timestamps off |
| --- | --- | --- | --- |
| Normal | 47.63 / 73.26 ms | 48.91 / 76.86 ms | 4 of 192 |
| Half rate | 49.46 / 77.11 ms | 52.79 / 79.50 ms | 2 of 192 |
| Frozen | 60.89 / 71.95 ms | 67.68 / 77.04 ms | 0 of 192 |

Half rate omitted half of the scheduled face renders and freezing
omitted all of them. Both had slower median frame times in both runs.
The profiled frozen block still spent GPU time on full-scene model and
foliage draws. The fixed-camera captures retain the room and HUD, with
visible changes to Link and Navi between samples. The comparisons use
the same block order in both runs. The source of the slowdown and
performance outside the room remain open. The scripts, timings, and
screenshots are under `room-refresh-20261210/` in the game work folder.
The two runs are in `ab/` and `ab-clean/`.

#### December 10 comparison with other Vulkan renderers

- ReLink v0.7.9.5 documents the same wait on the previous present's
  fence. Releasing it early caused shadow flicker in its test. This
  release also disables parallel recording by default after a slowdown
  on the team's PC. [Release notes](https://github.com/pixl27/ProjectReLink/releases/tag/v0.7.9.5)
  · [Frame pipeline notes](https://github.com/pixl27/ProjectReLink/blob/54c76d55c8182a9eaca0db82a12c438842236038/docs/dev/reference/architecture.md#the-frame-pipeline)
- Triforce v0.9.3 added attachment-optimal depth layouts and folded
  full clears for AMD and Intel, along with pipeline prewarming for
  the next area. v0.9.3.1 fixes the launcher. nxhost already folds
  eligible clears into the pass load and currently keeps Vulkan depth
  attachments in `GENERAL`. The layout change needs an Adreno timing
  and image comparison. [Release notes](https://git.triforceproject.com/triforce/downloads/releases/tag/v0.9.3.1)
  · [Depth-layout rules](https://git.triforceproject.com/triforce/source/src/tag/v0.9.3.1/docs/depth-layouts.md)
- Swap2-Native measured 25.2 to 27.2 FPS in Hyrule Field on a POCO F7
  Ultra with Qualcomm 891.14 and FSR. It recorded commands while the
  previous frame ran, then held submissions on the host until the
  game's event signaled. nxhost currently stubs `nvnCommandBufferWaitEvent`.
  Matching the wait and signal around the fence on the Y700 would
  establish where there is room to overlap recording safely.
  [Android measurements](https://github.com/mamcjr/Swap2-Native/blob/9beee113784a78d8391b80da582c2a8c9909bd1c/docs/reference/nvn-objects.md#the-gpu-idle-between-frames-the-next-frame-recorded-only-after-the-last-one-android)

#### Y700 frame event and submission timing

The diagnostic host traced Link's house at presents 4232–4463 with
FSR 1, normal cubemap refresh, and three submission slots. It kept the
existing queue order and recorded the NVN event waits for observation.
231 frames matched the previous present's fence, the CPU event, and
the main Vulkan submissions. The scene entered the recording path a
median 23.35 ms before the CPU event. That includes waiting for a free
submission slot. Its first wait marker was recorded a median 0.06 ms
after the game's previous-frame wait returned. Its first Vulkan submit
followed fence publication by 0.98 ms at the median. The CPU event
was already satisfied when the final guest submission reached its wait
in all 232 sampled presents.

| GPU timestamp interval | p50 | p95 |
| --- | --- | --- |
| Previous fence submission end to next submission start | 0.014 ms | 0.016 ms |
| Previous fence submission end to scene submission start | 3.81 ms | 6.36 ms |
| Scene submission span | 7.54 ms | 8.85 ms |
| Scene submission end to final guest submission start | 3.47 ms | 10.95 ms |
| Final guest submission span | 29.89 ms | 51.87 ms |

The first interval includes the transition to a small helper submission.
The scene start follows more queue work and uploads. Submission spans
can include gaps within a split submission. The trace and captures are
in `event-gap-20261210/room-retry/` in the game work folder.

A second trace at presents 4152–4239 also logged GPU event publication.
Of 2,200 equality wait markers, 792 already matched the requested value.
Of the rest, 264 matched signals published at completion of their own
host submission and 1,144 matched signals from later host submissions.
An ordered hold on all these markers would wait for work behind the
hold. The CPU frame event and GPU-produced events therefore need separate
handling in any scheduler change. See the `depth-ab/signal-order.json`
report under the same work folder.

#### Y700 cubemap depth layout comparison

An eight-block test alternated the D32 cubemap producer's depth layout in
Link's house. The candidate used `DEPTH_STENCIL_ATTACHMENT_OPTIMAL`
inside the render pass and returned to `GENERAL` at its end. Both arms
used the same clears, 192 measured cubemap passes, and 20,224 draws.
Only the targeted passes received per-pass timestamps. Each arm supplied
256 measured presents, with FSR 1 and normal cubemap refresh active.

| Inside the render pass | Wall p50 / p95 | GPU p50 for cubemap passes with at least 80 draws | Within 33.33 ms |
| --- | --- | --- | --- |
| `GENERAL` | 43.34 / 66.52 ms | 16.82 ms | 36 of 256 |
| `DEPTH_STENCIL_ATTACHMENT_OPTIMAL` | 44.05 / 68.49 ms | 17.83 ms | 23 of 256 |

The pass-local layout change gave no speedup. The comparison captures
show the same room and HUD, with changes in Link's animation and Navi's
position. Persistent attachment layouts between passes remain untested.
The patch, logs, pass timings, and images are under
`event-gap-20261210/` in the game work folder, with the run in `depth-ab/`.

#### Y700 final Vulkan submission, December 11

The fixed Link's house route captured every render pass, compute dispatch,
and main-command-buffer boundary in the final guest submission for 64
presents. The trace covers two 32-present windows with FSR 1 and the
normal cubemap refresh schedule. Joining queries by submission fence
accounts for all requested samples.

| GPU interval | p50 | p95 |
| --- | --- | --- |
| Final submission span | 31.39 ms | 53.78 ms |
| Union of timed graphics and compute intervals | 28.57 ms | 52.51 ms |
| Time outside the timed main command buffers | 0.20 ms | 5.98 ms |
| Time inside main command buffers outside timed work | 1.19 ms | 1.43 ms |

The 128×128 cubemap face draws contributed 13.40 ms per sampled present
on average. The pass starting with `65d281ec666939bc` /
`36a7367fe0cdcd6d` took 35.60 ms at the median across eight occurrences.
The largest recurring scene-resolution draw, `fed302d791a4ba43` /
`0fb4823639295a2d`, averaged 3.44 ms per sampled present. Median
whole-frame time was 52.10 ms in the full trace windows and 42.33 ms in
the adjacent control windows. The experiment uses the full trace to
attribute GPU work and a lighter A/B to measure frame pacing. The trace,
source patch, and analyzer are under `final-submit-20261211/` in the
game work folder.

The follow-up alternated 1×1 and 2×2 fragment shading in eight blocks
with the same refresh cadence, clears, 192 measured cubemap passes, and
20,224 draws per arm. The 2×2 rate applied to eligible color draws in
the cubemap producer. The Adreno driver exposed that rate for single
samples, and all 192 candidate refreshes used the variant. Each arm
contributed 256 measured presents after pipeline warmup.

| Cubemap shading rate | GPU p50 for cubemap passes with at least 80 draws | Whole frame p50 / p95 | Within 33.33 ms |
| --- | --- | --- | --- |
| 1×1 | 17.67 ms | 45.54 / 69.57 ms | 18 of 256 |
| 2×2 | 14.33 ms | 45.64 / 72.05 ms | 6 of 256 |

The two 139-draw faces saved about 3 ms each at the median. The slowest
face, with 124 draws, took 33.26 ms with 1×1 shading and 34.59 ms with
2×2. Whole-frame pacing did not improve, so the candidate stopped at the
room test. Fixed-camera captures retain the room and HUD. The A/B logs,
per-face timings, and image comparison are in `capture-vrs/` under the
same work folder.

#### Y700 64×64 cubemap face rendering

The Link's house replay alternated 128×128 and 64×64 cubemap producer
passes in eight blocks. The 64×64 path seeded color from the previous
face, rendered with a half-size viewport and a matching D32 attachment,
and blitted the result back to the original 128×128 face. The filter
continued to sample the original cube and mip chain. The GPU timer
includes both blits. The first build required an initial color clear,
so it rendered both arms at 128×128. Their median whole-frame times
differed by 0.66 ms.

The revised run scaled all 192 scheduled candidate faces. Both arms
used the same refresh cadence, 20,224 draws, FSR 1, and output size.
Each arm contributed 256 measured presents.

| Producer resolution | Heavy cubemap pass p50 / p95 | Whole-frame p50 / p95 | Within 33.33 ms |
| --- | --- | --- | --- |
| 128×128 | 16.71 / 33.35 ms | 43.13 / 66.44 ms | 35 of 256 |
| 64×64 | 15.06 / 27.75 ms | 44.88 / 64.56 ms | 8 of 256 |

All six face phases improved at the median, including 30.95 to 26.46 ms
for the slowest face. Median whole-frame time and the number of frames
within the deadline worsened. The fixed-camera captures retained the
room lighting and HUD. A native 64×64 cubemap with no blits remains
untested. The diagnostic patch, both runs, and the image comparison are
in `cubemap-resolution-20261211/` in the game work folder.

### Packed foliage mesh and indirect argument trace

The diagnostic bundle in `bringup-20261118/player-route/mesh-pair-proof/`
changes only mesh `3fa631a86435d3e8` and fragment `1019c4564aa0d265`.
This foliage pair reads 17 scalar components across seven locations.
The variant packs them into four smooth locations and one flat
location. The fragment keeps its operations and resource bindings, and
the mesh wrapper still reads the same original stage-buffer words.
Both modules pass SPIR-V validation. The Vulkan loader accepts the
new 27 KiB allocation, down from 35 KiB within the same 32 KiB budget.

The saved-game replay reaches the same room and exits cleanly. Its
first eight indirect calls with the packed pair bound, at presents
3531–3538, address two alternating buffers. Each 16-byte record reads
as four zero words on the GPU after the preceding commands. The
saved-game route does not establish a nonempty draw for this material.
The new trace records the selected pair and arguments at replay time.

An isolated pipeline using both game stages initially aborts during
Adreno compilation with a Scudo mapping failure. An SSA cleanup reduces
the mesh module from 309,272 to 170,380 bytes, but the ordinary allocator
still returns `std::bad_alloc`. With the existing process-local
mimalloc and the smaller module, Vulkan creates the exact paired
pipeline successfully. The standalone suite passes all 19 checks.
Its draw checks use synthetic geometry, and the real game pipeline is
compiled only. The shader sources, captures, and compiler outcomes
are archived under `mesh-pair-proof/`. Replaying a nonempty indirect
record for the material remains open.

### Foliage indirect buffer producers

The saved-game trace for mesh `3fa631a86435d3e8` identifies compute
`60dd0e6eac91f712` as the draw-argument producer. Its translated atomics
update the instance counter at byte 12 and the mesh group count at
byte 0 in binding 9. GPU readbacks across twelve dispatches show
`(0, 1, 1)` group counts and all-zero draw records before and after
the dispatch. The zero X count leaves this dispatch with no work.

Binding 6 of the earlier foliage compute `f85fe64924e7e6f5` covers the
dispatch arguments for `60dd0e6eac91f712`. Its translated atomics
update the count at byte 12 and use the accumulated count to compute
the X group count at byte 0. The next replay observes `(0, 1, 1)`
on the GPU before both indirect dispatches. The first dispatch's
input is part of its own binding 2. No earlier resolved binding in
that trace covers the record. The first two GPU traces are archived as
`gameplay-mesh-chains/log.txt` and `gameplay-mesh-upstream/log.txt`
under `bringup-20261118/player-route/`.

The first direct pass, `5a2e37058f21c8a5`, runs 169 workgroups.
Its shader uses a raw output pointer table. At byte `0x150` of
binding 1, the pointer alternates with the exact argument address
consumed by `f85fe64924e7e6f5`. Both records stay at `(0, 1, 1)`
across the direct dispatch in `gameplay-mesh-raw/log.txt`.
The separate capture at present 3520, in
`gameplay-mesh-candidate/captures/`, confirms the target pointer
has Vulkan backing. It assigns logical warps 614–651 to this output
category and finds identical bytes before and after dispatch in every
resolved storage binding.

The remaining question is whether the room's culling produces zero
accepted candidates or translation loses a live candidate or write.
A capture of the same pass in a view with visible foliage is the
comparison. The traces synchronize GPU work and supply no frame-time
measurement.

### Moving Link activates both indirect foliage passes

Holding the left stick down for two seconds from the initial Link's
house view produces a second repeatable view. The screenshot is
still very dark. In the GPU trace at presents 4889–4891, direct
compute `5a2e37058f21c8a5` produces 12 X groups for
`f85fe64924e7e6f5`, which in turn changes the next X count from
zero to four. Compute `60dd0e6eac91f712` receives those four
groups and leaves the selected mesh's four words at zero. This
establishes that the first two producers can write live counts in
the saved-game route. The run and recorded controls are under
`bringup-20261118/player-route/gameplay-mesh-outdoor-nav/`.

The scripted repeat starts the same move at present 3957. Across
12 samples starting at present 4500, binding 6 contains
`(4, 1, 1, 218)` at dispatch entry. Binding 9 remains zero.
The companion output in binding 10 changes from zero to
`(14, 0, 0, 218)`. The translated group-count calculation divides
the candidate count by 16 and rounds up. The selected draw's zero
record is consistent with the shader assigning all candidates to
the companion output.

A trace of eight mesh calls at present 5098 finds three nonempty
records. The first words are 290, 156 and 1 for mesh keys
`65a079a285d693a0`, `d98076e4148db34f` and `839241636fce850a`,
respectively. The middle words are zero for each call. These are
game-authored records read back on the GPU in
`gameplay-mesh-moved-bindings/log.txt`.

### Live replay of nonempty mesh records

The opt-in readback replay of `839241636fce850a` with fragment
`37c8ff9d85f7eb20` reads `(1, 0, 0, 10)` at present 4500.
Graphics pipeline creation succeeds in 81.25 ms and Vulkan records
one mesh group at first group zero. The next GPU wait returns
`VK_ERROR_DEVICE_LOST`. The process exits at 139 after the host's
fatal handler, and the tablet remains accessible. The failing run
is archived in `gameplay-mesh-indirect-live/`.

The alternate pair `d98076e4148db34f` and `31939e82a58a9fbc`
uses the same path for eight nonempty records at presents 4500–4507.
Their counts are 157–158 groups. The GPU completes the draw submissions
and the game continues presenting beyond 4508. The run is archived as
`gameplay-mesh-indirect-alt/`.

The isolated GPU fixture passes all four pixel checks using the same
readback and draw path. Both real pairs pass SPIR-V validation for
Vulkan 1.2. Visual correctness in the game and the cause of device
loss for the first pair remain open. The opt-in replay synchronizes
every sampled draw and supplies no performance measurement.

## Follow-up (2026-11-20): gameplay mesh corrections

The methodical saved-game investigation first isolated mesh
`839241636fce850a` / fragment `37c8ff9d85f7eb20`, with completing mesh
`d98076e4148db34f` / fragment `31939e82a58a9fbc` as its control. The
original failing mesh completed standalone but changed no depth pixels;
the control changed 93,609. Both used real captured resources with zero
Vulkan validation errors.

The cause was [subgroup expression propagation](../../../docs/engine/reference/shaders.md#subgroup-expressions-move-into-divergent-consumers).
A bounded replay of the original body produces 108 incorrect primitive-index
words out of 120, all out of range. Retaining subgroup operations at their
original execution points gives all 120 independently calculated indices,
40 triangles and 50 changed depth pixels with the real fragment. A private
live-game replay completes the formerly failing draw at present 4500 and
continues beyond 5700. Six synthetic shuffle/ballot/REDUX tests pass on both
Adreno840 and Metal; the original optimized ballot and REDUX fail on both.

The fixed shipped translator has chain `b05abe366895`. The full affected
subset rebuild changes 183 modules (91 fragment, 47 compute, 43 mesh,
two task), validates all modules and preserves their resource signatures.
The diagnostic bundle preserves the prior movie experiments and packed
foliage pair. A full production Metal shader rebuild is still blocked by
the pre-existing installed-versus-pinned Metal compiler version mismatch
(32023.922 versus 32023.921); the compiler pins were retained.

[Correct output-budget accounting](../../../docs/engine/reference/rendering.md#vulkan-mesh-output-accounting-excludes-primitive-indices)
admits four previously rejected mesh interfaces. Four other isolated foliage
pairs have diagnostic packed interfaces retaining smooth, flat and
no-perspective interpolation: `eed1add7c89f5d34/bc214ce5c4f88db8`,
`73dc0b90c4082e43/4a1bf8a23dd76493`,
`17c8ab6419068d4b/73f646b30d90fd57` (32 KiB each), and
`4c7d6be5a7717c8d/4b825abdc0916973` (24 KiB).
Two additional model interfaces still exceed the output limit.

Android now records the ordinary
[indirect mesh command](../../../docs/engine/reference/rendering.md#native-one-dimensional-indirect-mesh-records)
with its eight-byte `{count,first}` ABI. Four GPU checks pass under validation,
including nonzero first and a record at the pool boundary. That initial
correctness path waited for the GPU once per draw. The performance follow-up
below replaces those argument readbacks while retaining count and first.

Compiling the first packed foliage pipeline exposed a separate
[512 KiB takeover-stack overflow](../../../docs/engine/reference/shaders.md#native-compiler-exhausts-the-host-takeover-stack).
The Android reserve is now 8 MiB with its guard retained. The larger stack
then exposes the known native compiler allocator mapping limit. With a
process-local pooling allocator, all four packed foliage pipelines compile
in isolation, taking roughly 47–52 seconds each. Ordinary gameplay with
the resulting cache creates these four pipelines in 1.5–3.8 ms. Other newly
admitted states were prepared from their exact recorded recipes as needed.

The live replay exposed 216 additional missing keys. Bounded extraction and
one-worker translation produce 113 independently validated modules (53 vertex,
52 fragment, four compute, four mesh), with no unknown reflection bindings.
The 2,852-entry diagnostic bundle preserves all prior entries. Ninety-four
other shaders need texture-pool arrays beyond the current reflection ABI;
five stop on Ampere opcode `0x243`, two use non-triangle mesh output and two
have no recovered source. These remaining 103 keys are explicitly open.
The expanded picture shows pots, baskets and hanging objects previously
absent from the room, but large surfaces and Link remain missing or dark.

A separate [missing-fragment fix](../../../docs/engine/reference/rendering.md#missing-fragment-shaders-are-not-intentional-depth-only-programs)
prevents an absent translated fragment from becoming a depth-only draw. Its
sensitive negative writes depth zero where the corrected replay retains the
clear value one. Genuine depth-only draws and masked fragment rebinding still
work; stage identity survives release of the caller's control section. All
17 checks pass under Vulkan validation. This fixes incorrect depth writes
without supplying the missing materials.

Artifacts, original translator backup, exact bundle hashes, recipes and
logs remain external under `methodical-20261120/` in this game's work folder.
The full Mac graphics suite passes. The five-game regression harness cannot
run because the selected OoT, MKW, Bananza, Xenoblade 3 and Persona 5 Royal
Mac builds are absent from the supplied games directory; this is not a
five-game regression pass. The scene's darkness remains open.

### Matched saved-game measurements

Four runs use the same preserved save, handheld mode, frame-key route and
compatible initial pipeline caches, in baseline A / candidate A / candidate B /
baseline B order. The baseline is the preserved `dmhost-mesh-capture-v2`
(`a17e85a412d0…`) and 2,739-entry packed-pair bundle (`8da268b41f70…`).
The candidate host is `97325df70ac7…`, with the 2,852-entry bundle
`dd812de08640…`. Full binary, bundle, initial-cache and source-save hashes,
commands and memory samples are in the external benchmark manifests.

Shader capture, indirect-argument tracing, pipeline capture and program-bind
diagnostics are off. Screenshots at 4200 and 6000 fall outside the measured
300-frame windows ending at 4800 and 5400. The runtime's ordinary indirect
draw readback remains part of its implementation and timing. All four runs
reach 6000, respond to the camera/movement input and exit gracefully with
status zero, without device loss.

| 300-frame window ending at | Baseline A p50 / p95 | Baseline B p50 / p95 | Candidate A p50 / p95 | Candidate B p50 / p95 |
| --- | ---: | ---: | ---: | ---: |
| 4800, fixed view | 33.47 / 39.77 ms | 30.84 / 35.55 ms | 83.14 / 132.83 ms | 86.50 / 132.85 ms |
| 5400, turn and movement | 32.94 / 43.42 ms | 33.41 / 41.33 ms | 86.20 / 136.44 ms | 89.03 / 137.81 ms |
| 6000, after movement | 33.22 / 40.19 ms | 33.03 / 38.55 ms | 85.86 / 130.43 ms | 85.86 / 135.12 ms |

Baseline A has a 1,502.25 ms maximum in the movement window; baseline B's
maximum there is 49.45 ms. These runs compare different rendering coverage,
so they do not isolate the cost of any one correction. They establish that
the initial correctness path was substantially slower, approximately 11–12 fps
from the candidate window medians. The per-indirect-draw GPU wait remains a
performance target; a GPU-only implementation must preserve both count and
first group.

In the 600 presents ending at 4800, baseline A issues 285,611 draws and
52,800 dispatches; candidate A issues 294,259 draws and 55,200 dispatches.
The program-skip counters are 103,102 and 107,397 respectively. The candidate
now counts unavailable fragments as failed programs rather than silently
issuing them depth-only, so those skip counters cannot directly measure a
coverage regression. Both report zero pipeline skips in that interval.

Sampled process RSS peaks at 2,962 / 3,546 MiB in the baseline runs and
3,432 / 3,442 MiB in the candidate runs. This is not total GPU-plus-process
memory: Vulkan allocation figures overlap process residency. Candidate runs
reach only 620.5 / 525.7 MiB sampled system MemAvailable, above the diagnostic
512 MiB stop guard; memory headroom remains tight.

Both candidate screenshot pairs show restored furnishings and the changed
camera position, while Link and large room surfaces remain missing or dark.
Material coverage remains the next graphics task, particularly dynamic
texture-pool handling for the 94 rejected shaders in the initial missing-key
batch. The missing-key logger reaches its 256-key cap in the complete route;
the initial batch is not an exhaustive full-game inventory. Complete material
coverage before assessing the remaining lighting arithmetic. Cold native
compilation still requires the separately documented cache preparation.

### Performance follow-up: GPU indirect arguments

The first CPU profile completes through 4800 with the same 2,852-entry
`dd812de08640…` bundle. Its twelve largest indirect groups account for at least
44 ms/frame blocked; about 35 ms/frame is in groups whose counts are always
zero in that interval. These are elapsed waits, including real GPU work,
not a prediction of the time removable from the frame.

The [GPU conversion and snapshot](../../../docs/engine/reference/rendering.md#native-one-dimensional-indirect-mesh-records)
keep count and first on the GPU without changing the bundle or direct modules.
All 59 native task/mesh modules independently pass SPIR-V validation after
the runtime transformation. Five portable parser/ABI controls pass.
The first live GPU replay still reads back two rejected interfaces:
`65a079a285d693a0/781c35b5844c09bd` and
`eb021183bf9b0092/087ef21b3a72ad3a`. They account for 1,200 calls in 600
presents and roughly 28–30 ms/frame blocked before the existing direct
interface check rejects them. Sharing that check before argument access
removes their readbacks without changing which interfaces can draw.

The revised profile reports 19,800 calls per 600 gameplay presents:
18,600 GPU indirect commands and 1,200 preflight rejections, zero CPU argument
groups and zero argument-wait time. GPU zero-count draws encode commands;
their draw-counter increase is not evidence of additional visible geometry.

Identity-based timing identifies a 128x128 model-pass family beginning with mesh
`65d281ec666939bc`, task `a5288d0a6c4971fd`, and fragments
`36a7367fe0cdcd6d` / `eac11c8140d0b809`. The old 2,739-entry benchmark bundle
contains the task but lacks that mesh and both fragments. This is additional
rendering work restored by the coverage expansion, separate from argument
synchronization. In the revised profile's 600 presents ending at 4800, the
five reported sequence groups total 9.71 ms/frame of queried GPU time. These
are whole-pass timings, not isolated costs of the first shader. The
ordered-transition identity and query budget limits are
documented in [the profiling mechanism](../../../docs/engine/reference/rendering.md#attribute-indirect-waits-and-gpu-passes-by-shader-identity).

GPU zero-count states require native pipelines that CPU replay previously
skipped. A first partial prewarm missed one and reproduced the known Scudo
mapping failure. The exact-state CPU diagnostic exports 21 GPU variant states
over the complete 6000-frame route. Isolated process-local allocator preparation
accepts all 21 under validation in 57.88 s, producing a 48,828,879-byte cache.
Normal gameplay uses the ordinary allocator. This prepares the observed route;
new states elsewhere can still expose the cold compiler limit. Artifacts are
external under `perf-attribution-20261120/`.

#### Matched CPU/GPU comparison

CPU A / GPU A / GPU B / CPU B use the identical final host
`5495ff71d610…`, unchanged 2,852-entry bundle `dd812de08640…`, initial cache
`dceb9db277dc…`, original save and frame-key route. Both paths include the
same early interface check; only CPU runs set `DM_VK_MESH_INDIRECT_CPU=1`.
Argument tracing, recipe export, shader-key profiling and pipeline capture
are off. Screenshots at 4200 and 6000 sit outside the primary measured
300-frame windows ending at 4800 and 5400. All four reach 6000 and exit zero
without device loss.

| Window ending at | CPU A p50 / p95 | CPU B p50 / p95 | GPU A p50 / p95 | GPU B p50 / p95 |
| --- | ---: | ---: | ---: | ---: |
| 4800, fixed view | 85.65 / 131.27 ms | 87.06 / 134.68 ms | 32.55 / 45.00 ms | 32.65 / 44.76 ms |
| 5400, turn and movement | 88.26 / 134.65 ms | 90.04 / 136.65 ms | 32.12 / 46.35 ms | 32.53 / 45.39 ms |
| 6000, after movement | 84.67 / 131.22 ms | 86.99 / 133.86 ms | 32.00 / 45.93 ms | 32.61 / 43.61 ms |

The average of the two run medians falls 62.25% in the fixed view and
63.74% through movement, about 2.65–2.76 times the throughput implied by
those medians. These are averages of run medians, not pooled percentiles.
The large frame-time regression is removed on this route while retaining
the expanded shader coverage. Both GPU screenshot pairs retain the restored
furnishings and changed camera position; Link and large surfaces remain
missing or dark. Dynamic texture-pool material coverage remains open.

Sampled peak RSS is 3,420.5 / 3,294.6 MiB for CPU A/B and
3,229.7 / 3,338.8 MiB for GPU A/B. Minimum sampled system MemAvailable is
724.5 / 809.8 and 1,057.5 / 696.4 MiB respectively, above the private 512 MiB
stop guard. Memory headroom remains tight; these RSS values exclude some
GPU/driver residency and must not be added to overlapping Vulkan allocations.

Final runtime controls pass under Vulkan validation: eight native indirect
checks on each path, ten general draw checks, two mesh-output-limit checks
and seventeen missing-fragment/stage checks, 45 total with zero API errors.
The incompatible-task case reports one rejection and no argument readback;
the GPU suite reports seven GPU commands and zero argument-wait time.
The 26 translator/chain/parser tests also pass. The five-game harness remains
unavailable because the selected local Mac builds are absent. Documentation
checks retain three existing failures: a missing game note, an oversized
debugging guide and old broken links; regenerated indexes are current.

The final synthetic 128-draw comparison runs without validation after two
warmups and compares every output byte. All six image comparisons pass:

| GPU-written count | Direct completion p50 | CPU indirect completion p50 | GPU indirect completion p50 |
| --- | ---: | ---: | ---: |
| 0 | 0.59 ms | 62.93 ms | 19.93 ms |
| 1 | 13.91 ms | 154.21 ms | 25.58 ms |

GPU conversion still has overhead relative to direct draws. These are
synthetic batch times, not gameplay FPS. Full commands, source/save/binary/
bundle/cache hashes, memory samples, validation logs, screenshots and the
tested host are preserved in the external performance artifact folder.

## Follow-up 2026-11-20: uniform material handles

**Current:** material coverage work is in progress. The previous measured
GPU-indirect performance result remains the baseline; this work does not yet
establish complete rendering or locked 30 FPS. Evidence is external under
`0400486024DEC000-work/materials-20261120/`.

The initial missing-shader batch contains 94 texture-pool reflection failures.
These declare up to 1,048,576 textures and 4,096 samplers. A registry snapshot
contains 18,123 distinct texture serials with about 9.62 GiB of declared storage;
eagerly creating the entire pool would exceed available memory. The general
[uniform-handle extraction](../../../docs/engine/reference/shaders.md#uniform-texture-pool-handles-exceed-the-descriptor-abi)
instead proves the selected descriptor expressions. Sixty-five of these 94
modules qualify and independently validate. Twenty-eight require guarded
storage-load recipes, and one uses an unsupported conversion. Rejection is
retained for those 29; these counts cover the initial batch, not every game
shader.

Two captures of fragment `03ab1cfada13bafc`, paired with vertex
`9b1e86f3733415da`, independently reproduce all three production-evaluator
handles. In the `material-inputs` capture they select IDs 22981/22982/22983 and
sampler 258: a 3048x1856 2D texture and two 1524x928x3 arrays, all sparse. IDs
change between runs, so each capture must use its own descriptor registry.
The constant-magenta diagnostic identifies only a narrow strip in the saved
room; this is not evidence that the draw is Link.

The first real candidate adds fragments `03ab1cfada13bafc` and
`792f87d4fb3b972d` while preserving every baseline entry, for 2,854 shaders.
Each uses three proven expressions and checked atlas sampling. A recipe-only
private-save replay completes through 4,500 and evaluates 7,200 expressions
with 21,600 buffer reads and zero GPU input waits in its final reported window.
It deliberately suppresses those new draws, so it is not visual validation.
Four exact prospective pipeline states precompile successfully in 7.83 seconds
in an isolated process; the ordinary gameplay host retains its normal allocator.

Eleven synthetic GPU checks pass with Vulkan validation clean, including actual
expression-selected sparse sampling. Six compiler/evaluator tests and seven
existing mesh/warp tests also pass, with both translator-dependent tests enabled.
The graphics-producer negative deliberately omits write metadata and reads the
stale red texture; the correctly tracked producer reads green. The same work
corrects stencil-state commands around rasterizer-discard producers.

The first validation-enabled gameplay candidate stops at the existing 512 MiB
system-memory guard before present 4,200, with an orderly exit. The original
2,852-entry bundle, using the exact same host, also reaches that guard. Both
report the same ten Vulkan errors: compressed BC4 attachment usage and missing
stage-interface locations 9/11/13. These are baseline defects, not a clean
gameplay validation pass. The ordinary run without validation completes through 6,000 with exit 0 and
sampled available system memory at least 873.9 MiB. The bed surface is visible
at 4,200; Link and most room surfaces remain dark. Every reported expression
window has zero GPU input waits. Medians at 4,800/5,400/6,000 are
36.56/33.16/32.84 ms, with p95 53.08/50.05/48.47 ms. These are instrumented
coverage diagnostics, not a balanced performance comparison or locked 30 FPS.
Host SHA256 is `7a2a84721e8420670140f458769b766627c65f2100aa9391f12d550c29eec64d`;
bundle SHA256 is `2bd77bad326444af1daade50b5fc3bd2f04e7796fb2908c7b815edb4e0189afd`.

A separate diagnostic adds constant colors for the 13 missing main-view
fragments with usable vertex stages. It exposes floor/wall/bed geometry, but
Link remains a dark silhouette. His visible draw therefore requires tracing
an already available program rather than attributing it to one of these
missing fragments. False-color output is not promoted as material correctness.

The final shader-chain fingerprint includes `texture_expr.py`; the Android
host and fixture rebuild successfully. All 48 selected GPU checks pass with
validation clean (ordinary draws, native indirect mesh, mesh limits, missing
fragments and texture expressions). The previously observed compiler pin mismatch has been resolved by concurrent
work. An initial Mac/iOS rebuild attempt used the wrong package directory.
The actual packages and a concurrent full Metal build are under `.gamedump`;
this turn has not completed the new fingerprint’s Metal rebuild. The selected OoT, MKW, Bananza, XC3 and P5R Mac regressions remain
unavailable because their Mac builds are absent.

The next bounded batch enables eleven of the thirteen observed missing
main-view fragments. One requires a guarded storage recipe; one is outside
this pool batch. All eleven real modules validate, and their 29 exact states
precompile in 37.25 seconds. The recipe run reports 77,958 expressions and
233,874 buffer reads with zero GPU input waits in its final window.

The real 2,863-entry bundle restores floor, wall, bed-frame and lighting
textures at 4,200 and completes the movement route through 6,000 with exit 0.
Link remains black, and long black triangles cross the room. Sampled available
system memory stays above 878.0 MiB. Handle evaluation reports zero GPU input
waits throughout. Diagnostic timings are:

| Window ending | Frame p50 | Frame p95 | GPU p50 |
| --- | ---: | ---: | ---: |
| 4,800 | 36.73 ms | 52.39 ms | 36.38 ms |
| 5,400 | 36.84 ms | 56.28 ms | 36.58 ms |
| 6,000 | 34.46 ms | 49.64 ms | 34.52 ms |

Capture, pipeline export and a late allocation census are enabled in this
coverage run. These numbers do not establish a balanced performance delta;
they already exceed the 33.3 ms budget, especially in the tails. Host SHA256:
`ebdaed40952d4e26b9d9609d5e2fccca07c6d8c9913b3656e083bac34ed3b055`.
Bundle SHA256:
`e8e835c832b1d1dd552ff95e755e04f7803d4a0fd3eccc0d3278c9bea369e1c3`.

A one-frame main-view trace records 256 draws in 70 program groups. Eight
constant-color variants around vertex `299a846c030b7a5c` identify room props,
not Link. A second model family also colors scenery, not Link. Available-draw
capture now saves current driver/push segments and pool bases as well as
bounded GPU-visible buffers, so the actual material inputs can be traced.
Eleven API-validated GPU checks still pass with capture enabled; the captured
constant bytes, material words, SSBO driver descriptor and texture-handle
segment independently match the fixture's expected values.

Two larger candidates remain diagnostic. Enabling four missing vertex/fragment
pairs adds seven proven modules; eleven expression GPU checks cover both
stages, including GPU-produced vertex handles. The real candidate restores more
upper-room detail but still leaves Link black and stops at the 512 MiB system
guard after 5,100, with exit 0. Its last allocation census reports about
7.30 GiB of explicit Vulkan allocations, including 5.32 GiB of pool buffers and
1.90 GiB of images. These overlap process RAM; the source of growth still needs
attribution.

Six additional model shaders omitted by the initial capped inventory translate
and validate without unknown bindings. Five exact states precompile, but the
real run reaches the memory guard around 3,600. Its early screenshot still
shows black Link and long triangles. This candidate is not a completed route
or performance result. Keep `room-materials.dmsv` as the completed 6,000-present
coverage result while investigating the remaining draw and baseline BC4
attachment/interface errors. No candidate establishes locked 30 FPS.

### Follow-up 2026-11-21: character materials and renderer validation

**Initial material pass:** Link's tunic, face, hair, arms, legs, boots and belt render
with real materials. At this stage the eyes and remaining character details are incomplete;
restored surfaces do not establish complete character texturing. The focused
material candidate reaches 6,000 presents
with exit 0 using the separately checked lossless image-retention option.
Long black streaks remain; this is not complete rendering or locked 30 FPS.
Evidence is external under `draw-attribution-20261121/` and
`foliage-colour-20261121/`.

An original-shader pixel history at internal coordinate (426,300) identifies
what owns the torso. The depth prepass uses `e3d81ddfed3e0ec8` /
`00ce4088af2c8e12` for 6,996- and 9,702-index draws. Their material programs
were omitted from the earlier capped shader inventory. Five focused real
programs translate and independently validate. The 9,702-index color pair
`6b0608a302dc88bd` / `47e804143a060733` writes packed torso color `41d5e2b6`;
the screenshot confirms the textured tunic. No constant-color replacement is
used. The history ends passes and waits, so its timings are diagnostic.

`link-owner-live` completes the stationary/turn/movement route through 6,000,
exit 0, with sampled available memory at least 724.9 MiB. Its bundle has 2,868
entries and SHA256
`bd32fad8487cb524d042055817bf8181430d768d15e73867aea6178cfa417449`.
The final allocation census is about 7.30 GiB of explicit Vulkan allocation:
5.32 GiB pool buffers and 1.92 GiB image allocations, overlapping RSS/PSS.
It reports no completed dedicated-free backlog. Memory remains tight.

Two shared renderer defects are now attributed and corrected:

- [Compressed block attachment views](../../../docs/engine/reference/rendering.md#compressed-block-views-as-vulkan-attachments): retain the game's integer view and the corresponding image usage and block-sized render area. Eight BC4/BC5 GPU checks verify exact blocks and decoded colors across odd extents, mips and an array layer. Disabling only reinterpretation fails all eight. The real-game validation count falls from ten to three errors.
- [Array varying types](../../../docs/engine/reference/shaders.md#array-varyings-need-matching-spir-v-interface-types): a fragment array and separate vertex vectors need the same interface representation. Merely padding missing locations removes validation errors but fails an alpha comparison. The accepted conversion preserves indexing in a private array and exposes individual varyings. Seven GPU checks pass exact color/alpha with zero API errors.

With both corrections, `interface-validation` reports zero API errors up to
its memory guard during scene loading, then exits cleanly. It does not reach
its screenshot. Isolated preparation of 514 observed/prospective states also
reports zero API errors, about 590,040 KiB RSS and 3.0 seconds elapsed. The
complete affected GPU suite passes 73 checks with zero API errors; all 58
Android Python checks and 13 chain checks pass. The selected five-game Mac
regression cannot run because those builds are absent under the external
games root.

A larger seven-shader candidate adds two fragments paired with an 8,340-index
draw, but those are other surfaces, not the head. It retains a black head and
long triangles, and reaches the memory guard after 5,100. Do not promote it as
the completed route. The head history at (426,235) instead identifies a
31,608-index depth draw, `900e3d2ce5aa4ea0` / `4292480dd28ad72a`. Its missing
color pair is `892dc7cbb498bc9e` / `d58cfc53e4dbb2b6`. A preceding 7,770-index
draw uses missing `f53a20e518d016e7` / `77442785c7d3d2b9`. These four real
programs translate and validate; their focused candidate excludes the two
unrelated fragments. The head pair writes packed color `45561302` at the
measured coordinate, and the screenshot confirms face and hair.

`head-owner-retained` completes through 6,000 with exit 0 using
`DM_VK_IMAGE_BUDGET_MB=1024`, with sampled available memory at least 528.6 MiB.
The existing lossless retention implementation passes 30 independent GPU
checks, including changed pixels and multiple subresources, with zero API
errors. Its implementation and default remain the concurrent workstream's;
this run changes only an isolated launch setting. The bundle has 2,872 entries
and SHA256
`126bc261838b965d7e88fcd64b5eca73066819e8e32fbca9c25e56ccdf2957a8`.

| Window ending | Frame p50 | Frame p95 |
| --- | ---: | ---: |
| 4,800 | 37.39 ms | 56.01 ms |
| 6,000 | 35.37 ms | 53.09 ms |

Single-frame history and allocation diagnostics are enabled; pass timing is
disabled. These are route measurements, not a balanced performance delta.
Late retention holds about 264 MiB in private file storage. Individual
3.46-MiB restores take about 9–18 ms and saves about 22–32 ms, so retention
preserves correctness and headroom but still adds stalls. A single point
missed the moving triangles; a bounded grid ownership trace is in progress.

The completed 8×8 ownership trace records 24,832 samples. Sampled long black
regions acquire their nearest depth from mesh `d98076e4148db34f` / fragment
`31939e82a58a9fbc`, with another region from `eebdb9347d09b344` /
`4dac13209a57b654`; their material color remains zero. This attributes the
occlusion to specific foliage draws, not a room material guess. A bounded
standalone replay of the earlier exact 150-group `d98076e4148db34f` capture
finds no invalid primitive counts or indices, no unwritten/nonfinite referenced
positions, and canonical triangle/quad topology in every group. That rules
out those output-validity failures on that capture; it does not prove the
live depth/color pair agrees. Compare its paired material draw and inputs
next. No foliage draw is suppressed and no index/position clamp is added.


#### Foliage color coverage and limb ownership

The two depth owners have missing color mesh partners:
`d98076e4148db34f` pairs with `fed302d791a4ba43` / `0fb4823639295a2d`, and
`eebdb9347d09b344` with `604134a5262ff670` / `bff828d56948fe9c`.
Both mesh translations failed on opcode `0x243`. The shared
[F2IP correction](../../../docs/engine/reference/shaders.md#ampere-unsigned-byte-f2ip-conversion-is-missing)
accepts only independently established unsigned-byte conversion forms.
Both meshes now translate and independently validate.

Their original interfaces still request 40,960 bytes of mesh output on this
device, exceeding 32,768. Bounded paired-interface packing retains 21/19
material input scalars across 6/7 packed locations, including interpolation
modes. Device-rounded output becomes 28,672/32,768 bytes. Resource signatures
remain unchanged. This uses the existing external paired-interface diagnostic;
a general production packing pass remains open. Two exact states precompile
with zero API errors in 18.38 seconds and about 2,062,224 KiB final RSS.

`foliage-live` completes through 6,000 presents, exit 0, with both real color
meshes enabled. Sampled available memory stays above 1,201.7 MiB. The bundle
has 2,874 entries, SHA256
`680a7be6be1f4d26fa60b8456c0d5ec2bc93c66b3164a7e761a3ebe8ca2d307d`.
The streaks and dark limbs remain in its screenshot. Thus missing shader
coverage was a real defect, but restoring it does not establish the streaks'
root cause. At present 4,199 the color meshes are available (`failed=0`),
yet the sampled black foliage pixel remains zero. The paired-input comparison
below narrows the remaining material-coverage investigation.

Diagnostic frame p50/p95 is 42.34/59.40 ms at 4,800 and 38.22/58.49 ms at
6,000. History samples end passes and wait, so these are not balanced timings
or evidence of locked 30 FPS. Eight targeted samples identify missing
7,842-index color pair `bdc03c2561a6f998` / `f75776d624b1e66b` for the arms,
and 12,378-index `7aef469cbe763c3b` / existing `47e804143a060733` for boots.
All three missing programs translate and independently validate. Their two
exact states precompile in 3.50 seconds with zero API errors. `limb-live`
visibly restores the arms, legs, boots and belt, and completes 6,000 presents
with exit 0 and sampled available memory at least 766.4 MiB. Its bundle has
2,877 entries, SHA256
`5ac080386cb7ab979d34e2d7d6454e321513648931e4be447ebfa67b5c0899b7`.
Diagnostic final-window p50/p95 is 40.91/58.82 ms. Both foliage captures in
the same frame use indirect address `0x643e97d000`, command `(103,0)`, and
identical instance-pool and shared-frame uniform bytes. Their storage-slot
order differs, so compare inputs by reflected resource identity. Captures
and pixel history perturb these timings; capture-free bracketed measurements
follow below.

The current pinned translator and generated chain are `8a64e74686fd`.
The full Mac shader rebuild completed in a separate external directory. Of
56,332 reported programs, 56,303 build, 27 still fail translation and two retain
their previous Metal nesting failures; seven unsupported mesh topologies are
separately skipped. Compared with the prior `d830194ceb56` report, sixteen
previously failing programs now build and no previously successful program
regresses. All resource slots decode, the profile stamp is `022ae1d1539a`, and
generated uniform/storage extent tables name the current chain and inputs.
The 650 unproven c1 bounds match the previous build. Full iOS refresh and Mac
gameplay remain separate validation items; all twelve synthetic conversion
cases also pass on Metal. Exact comparison: external `metal-regression.json`.
The selected five-game regression
reports absent Mac builds for OoT, BotW, TotK, Unicorn Overlord and Mario Kart
World. All 58 Android Python tests, 13 chain tests, two new F2IP tests and the
existing scoreboard test pass. GPU validation passes 12 conversion checks,
76 affected renderer checks and eight additional paired-capture checks.
Documentation retains the same three pre-existing failures. Evidence is under
external `foliage-colour-20261121/`; no full-game completion claim is made.


Capture-free bracketed runs retain the same host, source save, frame-key route,
starting union cache and 1,024-MiB image budget. History, captures, pass timing
and allocation census are disabled. All three reach 6,000 with exit 0.

| Bundle / order | Fixed-view p50 / p95 (4,800) | Moving-view p50 / p95 (6,000) |
| --- | ---: | ---: |
| Previous head materials A | 37.79 / 58.82 ms | 34.63 / 54.08 ms |
| Complete focused materials B | 42.31 / 59.06 ms | 41.20 / 58.61 ms |
| Previous head materials C | 37.23 / 57.73 ms | 35.06 / 54.25 ms |

The added real draws cost about 4.80 ms in the fixed view and 6.36 ms while
moving relative to the bracketed control mean. The complete candidate's
median corresponds to about 24 FPS; reaching 30 needs roughly 8 ms less per
frame, with tail latency still open. This is a measured coverage cost, not a
claim that rendering is complete. GPU medians also rise (40.28 ms complete
versus 34.56/34.96 ms controls at 6,000). Sampled available-memory minima are
737.8/540.2/516.6 MiB in run order, so headroom is still tight. Battery readings
rise from 28.7 to 30.3°C across the bracket; the controls differ by only 0.43 ms
in the final median. Exact launch/hash/thermal records and windows are retained
in `bracketed-timing.json` beside the external run directories.

A separate instrumented run attributes **10.08 ms per frame** to the five
128×128 model-pass groups first identified by mesh `65d281ec666939bc`, task
`a5288d0a6c4971fd` and pixels `36a7367fe0cdcd6d`, `eac11c8140d0b809` or
`239076f65dfbeb66`. These are whole-pass timestamps over 600 presents ending
at 6,000, not isolated shader costs. The two restored foliage-color groups
account for about 2.9 ms per frame. The model-pass family is the next measured
performance target. The first program keys identify each pass; they do not
attribute all its work to those programs.

A private fragment lookup-cache experiment changes only those three pixels;
resource/IO signatures are unchanged and all modules validate. Independent
GPU references pass for both 4,096- and 8,192-entry maps, and all 518 recorded
pipeline states precompile with zero API errors. Its quiet sequential comparison
uses the same archived host, save, route and starting union cache. Both runs
complete 6,000 with exit 0, but control/candidate fixed-view p50 is
44.41/46.36 ms and moving-view p50 is 38.41/42.13 ms. The candidate is rejected:
there is no demonstrated repeatable median gain, and production fragment
translation remains unchanged. Earlier mixed timings are excluded from
acceptance because stage-replay overlap was not ruled out. Exact records are in
external `fragment-cache-comparison.json`; scripts and source hashes are under
`evidence/`.

A subsequent size-filtered trace, armed after present 3,900, completes through
4,500 with exit 0. One 128×128 pass records 96 pipeline preparations and 93
ordinary indexed draws spanning eleven vertex/pixel program triplets. The most
frequent triplets occur 27 and 20 times. This reinforces the need to measure
the complete scene pass before targeting its first model fragment. The existing
trace omits per-preparation native mesh identities, so this inventory does not
establish the exact keyed timing sequence or per-draw GPU costs. Those remain
the next performance attribution step. Full inventory and limits are in external
`model-pass-members.json`; the diagnostic is excluded from FPS comparisons.

The first color-stage replay lacked pointee data and counted 833,382 missing
global reads; its output is invalid for geometry comparison. The expanded
same-frame capture follows pointer-table qwords 0 and 4 into two bounded
registered-pool windows. Replaying the unmodified depth/color stage bodies as
bounded compute now reports **zero missing descriptor/global reads and zero
physical guard faults**, with all captured inputs unchanged. Across 103 groups,
all primitive-map words and all 13,096 referenced vertices' position and
UV/texture-layer words match bit for bit. Unused stage outputs are sentinel
initialized; only referenced vertices are compared. Mesh output uses a fixed
128-vertex bound; `map[1]` is not a vertex count. This rules out those captured
body-output differences, while native rasterization, depth-equality coverage
and fragment material behavior remain open. No geometry clamp, skipped draw or
depth-test workaround was added. Exact results are in external
`paired-stage-comparison.json`, with inputs in `foliage-two-pointer-inputs`.

## Follow-up 2026-11-21: indirect preparation batching

**Current: experimental, off by default.** The Triforce v0.6.0 review led to
the general [bounded argument-preparation candidate](../../../docs/engine/reference/rendering.md#batch-native-indirect-mesh-argument-preparation).
No Triforce code was copied. The existing material bundle, shader chain and
shadow quality are unchanged. Enable the candidate with
`DM_VK_MESH_INDIRECT_BATCH=1`; zero retains one preparation run per draw.

The initial linear scanner completes a 6,000-frame diagnostic but reuses no
records. Allowing completion-only counter reports and resets is insufficient:
73% of preparation runs then stop at calls into child command buffers.
The final scanner follows actual calls, returns and jumps with bounded live
ancestry. In steady 600-present windows it prepares the same 19,800 records
in **9,000 runs, with 10,800 reused records**: 33 to 15 runs per frame, a 55%
reduction. Actual render-pass totals also fall by about 18 per frame in the
fixed view. A full 6,000-frame diagnostic completes with exit 0; inspected
4,200/6,000 captures retain Link and the furnishings. Known foliage streaks
remain. Synthetic complete-image comparisons are exact; game captures have
animation differences and are not byte-identical.

After the user confirmed exclusive tablet access, Persona 5 was closed.
Earlier memory-guard interruptions during concurrent tablet use are excluded.
Three quiet off/on/off runs use one frozen host, the accepted
`limb-materials.dmsv`, the same starting union cache, source save, route and
1,024-MiB image budget. Extra tracing, pass timing and screenshots are off.
All reach 6,000 with exit 0; all input hashes match.

| Batching / order | Fixed-view p50 / p95 (4,800) | Moving-view p50 / p95 (6,000) |
| --- | ---: | ---: |
| Off A | 42.61 / 60.46 ms | 39.55 / 56.59 ms |
| On B | 43.27 / 59.12 ms | 39.24 / 58.36 ms |
| Off C | 41.53 / 58.23 ms | 42.26 / 58.52 ms |

This is **not a demonstrated consistent FPS gain**. The candidate is 1.20 ms
slower than the bracketed control mean in the fixed view and 1.67 ms faster
while moving, where the controls themselves differ by 2.71 ms. It remains off
by default. The best moving median here is about 25.5 FPS; stable 30 FPS and
tail latency are still open. Sampled available-memory minima are
730.0/694.8/719.0 MiB, and battery readings rise from 30.3 to 31.5°C.
The frozen timing binary is `100406189acd…`; the final build additionally
avoids scanning or repeating buffer resolution when batching is disabled and
contains opt-in audit hooks. Its separate hash and validation are archived.

### Counter and memory audit (2026-11-21)

A separate diagnostic completes through 4,500 with exit 0. In the 600 presents
ending at 4,200 it records **193,058 samples-passed resets and reports**,
about 322 per frame. Of 107,120 conditional comparisons, 86,720 remain unknown
and keep drawing, about 145 per frame; 4,200 known comparisons skip their
blocks. A one-submission trace independently records 320 resets, 359 reports
of all types and 178 conditional comparisons. Unknown trace values are
placeholders, not measured zero-sample results.

At this audit snapshot Android publishes fixed nonzero samples-passed values. Real culling
needs completed query accumulation across passes/submissions and correct
report/condition lifetimes. A query whose required draw was omitted by the
host because a shader or interface is unsupported must remain unknown:
zero host samples would not prove that the guest object was occluded.
Auxiliary host draws must not contribute to NVN sample counts. These are
correctness requirements for the implementation below; the audit itself adds no culling.

The game repeatedly asks `GetInfo` for total/used non-system memory (IDs
21/22), at least 6,600 times each by the end of the diagnostic. A late query
reports **9.2637 GiB used**: a 9.2012-GiB opened heap plus 0.0625 GiB of
profile/module accounting, while **3.3427 GiB of mapped alias pages** are
omitted with `mem_map_limit=0`. Adding them to the current accounting would
total 12.6064 GiB against a 12-GiB application pool. Reporting and allocation
enforcement therefore need a coordinated change, checked against the SDK's
budget use and multi-area eviction/retry behavior. The diagnostic changes no
returned value or allocation decision. These are guest accounting figures,
not resident host RAM. No empirical memory slack or shadow-quality reduction
was copied from Triforce.

Validation includes 72 ASan/UBSan planner checks, 42 batching GPU checks,
eight native-indirect controls, eleven texture-expression checks and six
direct/CPU/GPU indirect image comparisons, with no Vulkan API errors.
The focused five Python indirect-module tests and configured Ruff check pass.
The memory-info probe passes with diagnostics off/on across the limited,
unlimited and 16-KiB sanitizer variants. The full allocator matrix still hits
the same native-page alignment assertion reproduced against pre-audit HEAD;
this is not a full memory-suite pass. Missing non-memory IPC link stubs in
that fixture were supplied so the dispatcher can be tested.

Commands, source/binary/bundle/cache/save hashes, memory/thermal samples and
captures are in external `indirect-batch-20261121/`, with updated evidence in
`evidence-v2/`, `bracketed-timing.json` and `counter-memory-audit.json`.
The five-game Mac harness is blocked by absent selected builds. The docs
suite retains three pre-existing failures; clang-tidy and pyright remain
unavailable. No commit or cross-game gameplay pass is claimed.

## Follow-up 2026-11-21: real occlusion and coherent memory budget

**Current: experimental occlusion, off by default; memory policy remains in a
private derived profile.** The general
[completed-query implementation](../../../docs/engine/reference/rendering.md#completed-vulkan-occlusion-results-retain-queue-and-report-lifetimes)
uses precise samples-passed results while preserving cumulative reset/report
prefixes and conservative unknown results for unsupported work. No game shader,
shadow-quality setting or additional skip was changed. Native indirect scratch
now retains the original count even when its launch is rejected, so that an
invalid launch cannot be mistaken for a genuinely empty query.

A separate 6,000-frame occlusion diagnostic exits 0. The 600-present window
ending at 4,200 records 252,979 GPU queries, 167,092 known sample reports
(80,691 zero) and 24,469 unknown reports. Conditional blocks skipped rise from
about 4,200 in the earlier audit to 9,600 per 600 presents, roughly nine more
per frame. Unknown comparisons remain about 86,700, so completed-report totals
do not establish usable conditions; their remaining causes need targeted tracing.
Published zero reports
are not a count of eliminated draws. Inspected 4,200/6,000 captures retain Link
and the room furnishings; the existing foliage streaks remain. This first
diagnostic is slower and does not establish an FPS benefit.

Three quiet off/on/off runs then use one frozen host (`a693490ddafd…`), the
same material bundle, starting pipeline cache, save and frame-key route.
Input hashes match; every run reaches 6,000 and exits 0. History, captures,
extra counter/memory inventory and pass timing are disabled.

| Occlusion / order | Fixed-view p50 / p95 (4,800) | Moving-view p50 / p95 (6,000) |
| --- | ---: | ---: |
| Off A | 42.53 / 59.78 ms | 41.43 / 61.80 ms |
| On B | 57.39 / 84.93 ms | 49.62 / 73.29 ms |
| Off C | 44.59 / 63.44 ms | 41.66 / 61.75 ms |

The query implementation is **slower**, adding 13.83 ms in the fixed view
and 8.08 ms while moving against the bracketed median means (32%/19%).
It stays off by default. The implementation supplies correctness machinery
and evidence about usable conditions; it does not move this route toward
30 FPS. Available-memory minima are 1,264/859/1,029 MiB and battery readings
rise from 28.1 to 30.3°C. These measurements still use incomplete character
materials and are not the final visual baseline.

The private profile changes only `mem_map_limit` to `on`. The existing key
charges mapped alias pages in used-memory queries and enforces the same pool
in `MapPhysicalMemory`; it adds no invented slack or changed total. Its first
6,000-frame diagnostic exits 0 with the same fixed-view contents. Late guest
accounting is 12,748,603,392 bytes used against 12,884,901,888 total: opened heap
9,877,585,920, mapped alias 2,803,908,608 and profile/BSS 67,108,864 bytes.
Alias storage is about 749 MiB below the previous unlimited snapshot. Sampled
system MemAvailable never falls below 1,516 MiB, compared with about 695 MiB
in the occlusion diagnostic. These are separate diagnostics, not a matched
performance comparison. There are no physical-map refusals in this route, so
SDK retry after an enforced refusal is not demonstrated. Cross-area behavior
and adoption in the normal profile remain under evaluation.

The GPU proof covers 108 checks, repeated with argument batching enabled and
command-buffer pre-reset disabled. It checks exact raster coverage, cumulative
prefixes, native/task/indirect draws, argument mutation, unsupported and
bisection-omitted work, report/pool reuse, mixed timestamp/sample incarnations,
query-capacity overflow and forty submissions through the slot ring. Existing
timestamp (nine checks with occlusion on and off), native-indirect (eight),
batching (42), texture-expression (eleven) and indirect-image benchmark (six)
fixtures also pass without Vulkan validation errors. Six focused Python tests
and all six memory-info probe configurations pass. The earlier full allocator,
docs, tooling and absent five-game Mac-build limitations still apply.

Exact commands, frozen executables, source/input hashes, captures and memory/
thermal samples are in external `occlusion-memory-20261121/`. Quiet occlusion
off/on/off measurements are separate from these diagnostics. The private-profile
transition check remains open. No commit or cross-game gameplay pass is claimed.

### Remaining character textures take priority

The next correctness pass targets Link's missing eye appearance and hat
patterns before further FPS tuning. The source child model names dedicated
`Mt_Eye_Inner` and `Mt_Eye_Outer` materials and references separate iris,
sclera, eye-normal and mask textures; those texture files exist in RomFS.
This establishes source assets, not successful GPU sampling. Trace actual
surface ownership, missing stages, texture bindings and sampled data before
choosing a fix. Skin-colored eye regions alone cannot distinguish omitted eye
draws from incorrect material inputs. The localized original-shader history and
head input capture use the existing material bundle with experimental occlusion
and indirect batching off; their timings are diagnostic. Evidence is external
under `texture-recovery-20261121/`.

A 64-point head history records 24,832 samples at present 4,199. Eighteen
points on the black hat fabric have nearest depth from the 3,090-index draw
`25e5ed4318651b7d` / `00ce4088af2c8e12`. Its color counterpart is
`54351d4a850d0e9b` / existing `47e804143a060733`, skipped with missing-vertex
mask 1. Restoring that one real source program (shader-map vertex index 3,959)
produces private `hat-materials.dmsv`, 2,878 entries, SHA256
`4640fd1622f5c13c7a76bfe7961889bb321d4dc5e594cdfccad11122453e217e`.
Translation and independent SPIR-V validation pass. `hat-restored-validation`
reaches 4,500 with exit 0 and zero Vulkan validation errors. At the measured
hat pixel (426,217), the formerly omitted color draw now contributes real
material color; the fixed-view comparison restores green fabric and trim.
This is an original-program restoration, with no constant-color replacement.
It does not establish complete hat detail in every view or complete character
rendering. The eyes remain visibly incomplete.

The source iris, sclera, eye-normal and mask containers all decompress. All
sixteen captured face-fragment texture handles resolve to registered textures;
that does not establish correct contents or sampling, nor identify a separate
eye draw. Eye ownership and material sampling remain the next investigation.
The restoration run uses Vulkan validation and pixel history, so its timing
does not measure an FPS delta. No new performance experiments are accepted
against this incomplete visual baseline.

The earlier material restoration already added 4.80 ms in the fixed view and
6.36 ms while moving against bracketed controls. All current FPS measurements
therefore describe partial rendering. Establish the known visible character
and room materials, check the existing foliage defects, then repeat a quiet
representative-route baseline before accepting performance changes.

### Eye-material attribution and per-fragment shadow candidates

The late forward candidates `8125e436cced8a78` / `fa20be590aae1d99`
(two 24-index draws) and `1e85a147a97f7ebd` / `e2f868a2799ed178`
(726 indices) require pixel-dependent shadow selection. Their float-to-integer
handle-expression rejection comes from pixel-position-driven light addressing,
not a missing uniform integer operation. The final packed handles come from
read-only fragment storage slot1. The captured 98,368-byte source references
three valid 2D depth maps, rather than the whole 32,768-entry texture registry.
The general compact-pool mechanism is linked above; it preserves the original
per-pixel calculations and comparison samplers.

All three original stage programs translate and independently validate.
The combined diagnostic bundle has 2,881 entries, SHA256
`6bf3a4a01fa8393872d2ea20a14d1fa72f6ac6f0077fe9a2f52fae17aa7668ac`.
Two exact pipeline states precompile in isolation in 10.45 seconds with zero
Vulkan validation errors. The initial recipe capture stops at the available-
memory guard; its images and timing are not correctness or performance results.

Separate `eye-pair24-visual` and `eye-single726-visual` runs each reach 4,500
and exit 0 with zero Vulkan validation errors, using the previously tested
private memory-limit profile. Neither restores the eye appearance at frame
4,200. Original-shader history samples 35 points over the eye region: the
24-index draws change none of those color values; the 726-index draw changes
all 35 but does not recover iris/sclera detail. These candidates stay
diagnostic; `hat-materials.dmsv` supplies the following restoration's baseline.
The 24-index vertex translator also reports unknown attribute offset 0x5C;
its meaning and relevance remain open. No eye ownership is inferred from
shader acceptance or index count.

The same history exposes a separate missing 1,320-index forward fragment,
`f2ea38def967e793`, with existing vertex `f53a20e518d016e7`. Its prepass uses
`76136fb7171479cd` / `00ce4088af2c8e12`. Source-model parsing now identifies
that mesh as `C_Eyelid_U__Mt_Face_Eyelid`, rather than the inner eye.
The eight shadow-lowering tests, six uniform-expression tests and interface
test pass; ten shadow GPU checks pass in both buffer modes, and all eleven
existing texture-expression GPU checks pass. Ruff passes. The docs suite
retains its three previously recorded failures, and the five-game Mac harness
cannot run because the selected builds are absent. Sources, frozen binaries,
commands and test logs are external under `texture-recovery-20261121/shadow-proof/`.
The synchronous shadow path is expensive and stays off by default; these
validated diagnostic runs do not establish a route toward 30 FPS.

The read-only `player-shape-inventory.json` parses all 25 consecutive FSHP
records and their three LOD meshes from the verified source model. Shape 13,
`Eye_Inner__Mt_Eye_Inner`, has index counts 2,280/384/189; shape 14,
`Eye_Outer__Mt_Eye_Outer`, has 2,280/312/153. Runtime forward draws 350 and 360
have the matching middle-LOD counts and share missing vertex
`9e1f7a7ed5e897b9`, with missing inner fragment `f14f0f8863871723` and outer
fragment `74a006f0005b2f7a`. The latter needs the compact shadow-pool path;
the inner fragment uses existing ordinary texture bindings. The source layout
is checked against BfresLibrary's
[shape reader](https://raw.githubusercontent.com/KillzXGaming/BfresLibrary/master/BfresLibrary/Switch/Model/ShapeParser.cs)
and [mesh reader](https://raw.githubusercontent.com/KillzXGaming/BfresLibrary/master/BfresLibrary/Shared/Models/Shape/Mesh.cs).

The three eye stages translate with no undecoded bindings and pass SPIR-V
validation. On top of the one restored eyelid fragment and accepted hat bundle,
private `eye-true-materials.dmsv` has 2,882 entries, SHA256
`eedff16de4ed38d8fd709e6a9ab502930c64fd613b7db3a364d006e5ba6120ca`.
The shared eye vertex's offset 0x5C warning is an AST output store at code+0x840,
whose last source assignment is immediate 2. Its export semantics remain open.
The isolated eye recipe capture and two-pipeline prewarm succeed in 2.78 seconds.

`eye-true-visual` reaches 6,000, including the scripted camera/player movement,
and exits 0 with zero Vulkan validation errors. At frame 4,200 the original
inner and outer draws both execute with failed mask0 and change the two
sampled eye centers (418,250) and (434,250). The screenshot restores irises and
eye whites. The measured eyelid draw changes none of these 35 sample points.
The post-movement frame 5,600 retains the detailed rear hat pattern, but faces
away from the camera, so it is not a second-angle eye appearance check.
Sampled available RAM stays above 850.8 MiB; battery readings start/end at
29.3 degrees C. The invalid overlapping recipe attempt is explicitly excluded;
the successful retry is `eye-true-recipes-b`.

`eye-true-materials.dmsv` is the new private visual candidate, with
`DM_VK_SHADOW_POOL=1` and the private memory-limit host. The production profile
and shader package remain unchanged. No additional compute skips, reduced
shadows or replacement colors are introduced. All fifteen focused portable
tests and the existing eleven texture-expression GPU checks pass; the ten
shadow GPU checks pass in both buffer modes. The default-off shadow path
still performs synchronous readbacks. These validation timings are expensive
and are excluded from FPS comparisons; no 30 FPS result is established.

The subsequent source-confirmed character omissions were the eyelashes (63/132/141
indices) and eyebrows (1,527). Their prepass lacks vertex `e858f344f31860a3`
with existing fragment `f48e795040c5dc9a`; their forward draws lack vertex
`cbc29952118b817f` and fragments `b41a4c84b127d96f` / `8ac95631120e59e0`.
The 291-index eye-shadow forward layer `a54e73f06620e432` /
`f7f79cd89bdeea5e` was also omitted. These supplied the following restoration
pass. The foliage streaks and full room rendering remain open.
The before/after comparison, original-shader history, exact commands, frozen
executables, recipes and hashes are external in `texture-recovery-20261121/`.

### Eyelash and eye-shadow material recovery

**Current:** the six stage programs listed above translate with all bindings
decoded and pass independent SPIR-V validation. Private
`face-details-materials.dmsv` has 2,888 entries, SHA256
`3583513535d8eae1453315b013ce1f22385d1c38bd295e15bc50a2ad1fc5d1d9`.
Every one of the preceding bundle's 2,882 stage records is byte-for-byte
unchanged. The three new vertex translations retain the already recorded
unknown AST output at 0x5C; no translator or renderer change is made here.

`face-details-recipes` captures six distinct pipeline states, including two
depth variants and two eyelash variants. Isolated prewarm completes all six
with validation clean in 2.85 seconds. `face-details-visual` then reaches
6,000, including the same camera/player movement, and exits 0 with zero Vulkan
validation errors. The frozen private memory-limit host, original save,
existing compute-skip list and experimental-feature settings are retained.
Sampled available RAM stays above 917.5 MiB; battery readings are 28.1 to
28.5 degrees C. These instrumented timings are not an FPS comparison.

The first image shows the darker upper-eye detail. The broad 64-point face
history misses the thin lashes but measures three eye-shadow color changes.
Two supplementary 4,500-frame captures use dense 8-by-8 regions over the left
eye and right brow. The left region proves original 132- and 63-index lash
draws: their depth prepass changes (416,249) and (415,250), and the matching
color draws change those same pixels. The eye-shadow draw changes seven
left-region pixels. All restored draws have failed mask0. The 141-index lash
draw loads but has no measured pixel contribution in these samples.

The eyebrow program also loads, but neither dense region measures its color
or depth contribution. This establishes shader availability, not visible brow
recovery; another pose or a full-draw coverage diagnostic remains open. The
rear-facing movement image likewise does not establish alternate-angle facial
appearance. The separate captures can differ in animation and are not treated
as identical pixel frames. Exact valid-attachment comparisons are in
`face-details-restoration.json`; the visual comparison is
`face-details-before-after.png` under the external work folder.

`face-details-materials.dmsv` is the new private visual candidate. It retains
the original eye materials and requires the existing experimental shadow-pool
path. The normal profile/package and default switches remain unchanged.
Remaining character-count matches include fur, collar, metal, feather and
teeth passes; their visibility and purpose require attribution before treating
them as missing visible materials. `character-missing-before-face-details.json`
records those candidates without inferring ownership from count alone.

A related read-only foliage audit projects the previous bounded body output:
6,520 triangles and 13,096 referenced vertices are finite, all referenced W
values are positive (2.0681 to 33.1805), and the largest projected edge is
0.21795 in normalized device coordinates. This excludes a near-zero/negative-W
explanation in that captured body. It does not validate the actual native mesh
export, native raster coverage or fragment alpha, and does not fix the streaks.
The native export comparison is recorded in the follow-up below.
The source/output hashes and exact calculation are in external
`foliage-colour-20261121/projected-body-audit.json`.

## Follow-up 2026-11-21: native foliage exports

**Current: native geometry and UV/layer exports match; foliage streaks remain
open.** The [output-store observer](../../../docs/engine/reference/shaders.md#observing-native-mesh-exports-without-reading-output-variables)
checks the exact accepted depth mesh `d98076e4148db34f` and packed color mesh
`fed302d791a4ba43` from the private 2,888-entry `face-details-materials.dmsv`.
No production renderer or game bundle changes are introduced by this check.

Both meshes run with the saved 103-group inputs on Adreno840. All 6,520
triangles' index words and all 13,096 referenced positions match their bounded
body results bit for bit. Original, observed and dynamic-uniform-buffer cases
produce identical whole depth attachments, including equality between the
depth and packed color meshes. Every run exits 0 with zero Vulkan validation
errors, zero observation overflows and no nonfinite depth pixels. Descriptor
inputs remain unchanged; the color mesh's ten read-only raw pools remain
unchanged, and map range/flag words are preserved during address relocation.
Static inspection of the accepted color module finds no resource or physical
address writes, allowing separate read-only descriptor and pool copies.

Optional varying observations compare 52,384 depth words and 314,304 packed
color words with the saved body results. Referenced UV and layer values match
bit for bit between both native meshes and both bodies. They are finite; UV
ranges are approximately -0.22583..1.40257 and -0.38211..1.48467, with layer
values 48.1..71.1. This establishes exported values, not the texture view or
sampling behavior at the fragment stage.

The other color varyings are not entirely bit-identical: 2,281 words differ in
packed location 4 z/w and location 5 x/y/z/w, by 1–3 float32 ULP and at most
2.38419e-7 absolute. No differing value is nonfinite. Their cause and effect on
the real fragment output remain unestablished; no tolerance-based whole-shader
pass is claimed. Observing all varyings leaves the whole depth image unchanged.

The fixture uses a constant fragment with controlled depth state and cleared
attachments. It does not reproduce the game's alpha test, actual textures,
interpolation or color/depth-pass coverage. The next useful check is a bounded
capture of the original foliage fragment resources and texture bytes, followed
by real cutout coverage comparison. Geometry and UV exports alone do not fix
the streaks or establish full scene correctness.

The five synthetic observer cases pass on the tablet, including overflow and
changed-output controls. NDK compilation with warnings as errors, SPIR-V
validation and Ruff pass. The documentation suite retains its three previously
recorded failures; the five-game Mac harness remains blocked by absent selected
builds. Exact modules, input/output hashes, comparison scripts, validation logs
and the frozen standalone replay are external in `foliage-native-20261121/`.
The accepted private bundle, normal package and experimental feature settings
remain unchanged. These diagnostics provide no new FPS measurement.

Found on this game: [native mesh output observation](../../../docs/engine/reference/shaders.md#observing-native-mesh-exports-without-reading-output-variables).

## Follow-up 2026-11-21: leaf cutout and streak depth

**Current. The original leaf texture and cutout work in isolation. The leaf
prepass writes the depth at seven sampled black streaks in gameplay.**
The texture capture at present 4,199 contains all 1,924,736 BC3 bytes of
`Foliage_ShootLeaf_Alb.bntx.zs`. They match the source across all eight
mips and 88 layers. On Adreno840 the 104-group native mesh covers 105,272
pixels with an unconditional fragment. Its original depth fragment retains
87,979 pixels. Making only the texture alpha transparent reduces that count
to zero. An independent CPU rasterizer reproduces the geometry mask exactly
and the alpha mask with 99.74% intersection over union. At (160,90) both
retain layer 48, where the CPU samples alpha 0.996 against a 0.5 cutoff.
This draw was captured with other indirect draws suppressed.

Normal full-scene gameplay establishes ownership separately. All seven
sampled streak centers retain D32 written by `leaf` mesh
`d98076e4148db34f`. Each color target still reads zero immediately after
its paired `fed302d791a4ba43` draw. The final screenshot has intensities
0–3 out of 255 at these points. Thirteen of fourteen nearby controls show
nonzero color after the same draw. One pair of controls brackets the streak
at (576,155) with visible background at (576,151) and (576,159).

A private diagnostic bundle changes only six RGB export operands in the two
`leaf` and `stalk` fragment programs. In the 64-point marker capture,
3 of 16 retained leaf depths receive magenta and 0 of 4 retained stalk
depths receive cyan. The ordered CPU indirect-argument path also misses
color on 40 of 43 retained samples in its own capture. Animation varies
between runs. The frozen 103-group standalone fixture produces bit-identical
D32 at all 854 × 480 pixels for direct and production-converted indirect
submissions of either native mesh, including the packed color mesh with a
fragment that consumes all six varyings.

A second gameplay run captures the 103-group guest draw buffers and pixel
history together. Six of the seven streak coordinates acquire new leaf
depth in this run. With the same buffers and camera, four of those six
coordinates have no isolated geometry even before the alpha test. The other
two have geometry at a different depth. One nearby control, (32,229),
reproduces the live depth write exactly. Enabling and disabling core Vulkan
buffer robustness produces bit-identical geometry and cutout depth images.
The guest capture reads registered buffers. The runtime can also bind host
copies when it applies deferred uniform updates.

Moving only the five position exports of the `leaf` depth mesh offscreen
removes the long black streaks from the room. All seven sampled centers
show background color again. Leaf depth changes at 0 of 56 sampled positions
in this control, versus 36 of 56 in the original run. It also removes
legitimate leaf coverage, so the control bundle is for diagnosis only.
The two independent same-camera screenshots are in `leaf-depth-control.png`.

The final normal-draw capture retains every gameplay draw. It copies D32
immediately before and after the native indirect submission and records the
resolved descriptor bytes, dynamic offsets, shader modules and effective
viewport. Both stage descriptor sets were built fresh. The recorded viewport
is (0,480,854,−480), with a 0–1 depth range and GL clip depth.
The GPU converted {103,0} to {103,1,1} and supplied the same {103,0} to
the mesh. The post-draw image matches all 56 pixel-history samples.

Using this capture, gameplay changes 48,316 depth pixels and the isolated
original cutout over the same pre-draw image changes 28,241. The masks share
18,119 pixels, of which 6,974 have bit-identical resulting D32. The 30,197
gameplay-only pixels include the long triangular streaks. The 10,122
replay-only pixels follow leaf silhouettes. Even an opaque fragment over the
isolated mesh cannot win the depth test at 27,603 of the live writes.
Submitting directly or indirectly gives identical isolated results. Loading
the real prior D32 also reproduces the per-pixel minimum of the prior D32
and a cleared-target replay exactly. A discard-only control preserves every
input depth word. All five runs exit 0 with zero Vulkan validation errors.
See `normal-bound-comparison.json` and `leaf-depth-coverage.png`.

Fitting the live depth planes to the captured vertex exports identifies
triangles that cross the source index boundaries. Workgroup 8 emits [40,42,43]
and [44,45,46]. One live streak instead uses [42,43,44], starting one
scalar index into the first triangle. Twelve streak planes independently
yield a unique vertex triple with this pattern. All 48,316 gameplay depth
writes fit triangles assembled one index late to within four D32 ULP.
Among the 41,342 live writes whose depth differs from isolated replay,
40,524 match only the +1 phase when testing phases 0, +1 and +2.
This comparison checks geometric consistency at written pixels. Full
alpha and occlusion ordering are outside that fit. The normal unmodified
standalone module still produces canonical triangles with the game's warm
pipeline cache, imageless render pass and dynamic viewport state, including
confirmed cache hits. The index-plane evidence and tolerances are in
`normal-bound/triangle-attribution/summary.json`.

A separate control keeps all original vertex positions and primitive counts
and exports [0,0,0] as each index triple. The leaf draw then changes depth
at 0 of 56 samples, and all seven streak centers regain background color.
The live result depends on the exported indices.

Rotating the exported index stream back by one scalar per workgroup did
not repair the scene. Six of the seven streak centers remained dark. The
repeated capture verified the rotated mesh module by SHA-256 and recorded
the actual cached BC3 view and sampler. Gameplay changed 49,715 depth
pixels. All 49,715 still fit the original stream at +1, and the full depth
image differs from the canonical original replay at 52,530 pixels.
At least 51,830 of those differences cannot be attributed to the final
triangle in each workgroup. The initial rotated run omitted the cached
texture view from its diagnostic manifest and is excluded from this
comparison. The probe now explicitly rejects a real-fragment replay whose
manifest lacks its texture row.

The inverse rotation and degenerate bundles are private controls. Retain
`face-details-materials.dmsv` as the gameplay candidate. The evidence for
the inverse rotation is in `phase-control-comparison.json` and
`phase-control/boundary/`.

The game archive also identifies an unavailable color mesh for `leaf_near`
and an unavailable task stage for `moss`. The sampled streak depth belongs
to `leaf`. The private face-detail bundle remains the gameplay baseline.
These diagnostic captures provide no FPS measurement. Raw histories, draw
inputs, standalone runs and source comparisons are under external
`foliage-cutout-20261121/` and `texture-recovery-20261121/cutout-*/`.

#### Live leaf mesh exports on Adreno 840 (current)

At present 4199, event 151, an observer on the normal indirect leaf draw
copied the operands of its position and primitive-index stores into a
separate GPU buffer. All 103 workgroups completed. They emitted 13,184
clip-space positions and 6,521 local triangle triples. Replaying the same
draw inputs on the same tablet reproduced every triple and all four
position components of every one of the 13,099 referenced vertices bit for
bit. The 85 unused positions differed. All indices were in range and the
observer buffer guards were intact. The original and observed shaders
produced identical full depth images in standalone replay.

Gameplay changed 53,294 depth pixels. The standalone replay changed
28,126. All 56 pixel-history samples agree with the live depth copies
before and after the draw. Six of seven sampled streak centers acquired
leaf depth. Each of the six fits only a triangle starting one scalar index
late among the three alignments tested. At pixel (576,155), workgroup 6
emitted primitives 19 and 20 as [36,38,39] and [40,41,42]. The recorded
depth fits the triangle [38,39,40] across those two triples.

Across the full depth image, 53,263 live writes fit the one-index shift
within four D32 ULP using the projected vertices, including 45,095 that
fit it exclusively. The remaining 31 pixels fit a single shifted triangle
from workgroup 12 after clipping it to the right viewport edge and rounding
its screen coordinates to 1/256 pixel. Its largest depth error is then
1.55 D32 ULP. All 28,126 standalone writes fit the emitted triangles.
The observed difference is downstream of the values supplied to the mesh
output stores.

The raw draw is under `texture-recovery-20261121/live-leaf-observer-a/` in
the game work folder. Under `live-leaf-exports-20261121/analysis/`,
`live-vertices.csv.gz` includes workgroup, local vertex, reference status
and clip coordinates in decimal and raw float bits. `live-triangles.csv.gz`
contains the three local vertex indices for each primitive.
`comparison.json`, `pixel-witnesses.json` and `unmatched.json` record the
depth fits and the viewport-edge check.

#### Minimum live sequence for the leaf streak (current)

One direct leaf draw in a fresh game command buffer reproduces the original
gameplay D32 bit for bit. At present 4199 of `leaf-retained-prefix-b`, the
original event 149 changed 49,158 depth pixels. With the same prior D32
restored before each trial, all nine drawing trials reproduced the full
854×480 result. These included a direct launch of 103 workgroups, a rebuilt
pipeline with new color and depth attachments, and a repeat with the
original argument converter. An empty pass preserved the input D32. The
game's original post-draw D32 was restored and verified before continuing.

The native trace shows the previous draw's queue submission completed
before the leaf command buffer began. The immediate predecessor
`a667b8bba94befa2` launched zero workgroups. Replaying its bindings and
draw, followed by the leaf's 27 captured commands through its draw, in a
separate process produced 28,333 changed pixels and a final D32 differing
from gameplay at 51,916 pixels. The earlier `839241636fce850a` pipeline
was also tested as a bind only. Its full draw arguments were unavailable.
The single-draw result establishes sufficiency within the running game.

In `leaf-retained-clones-c`, the same test used new descriptor sets, an
independent allocation for each of the eight buffer bindings, a new
argument buffer and device address, and a new BC3 image, view and sampler.
The texture's eight mip levels and 88 layers matched after a GPU readback.
All eleven drawing trials reproduced the 42,436 gameplay depth writes and
the full depth image exactly. The all-cloned direct draw also reproduced
all index triples and all 13,127 referenced clip-space positions.

The standalone renderer also ran inside that same game process, on the
game's own Vulkan device and queue. It changed 28,299 pixels and produced
the separate-process reference image bit for bit. Loading the game
pipeline cache and repeating on a new device and a new instance gave the
same result. At the shader stores, active indices and referenced positions
agreed in all four cases. The two rendering paths therefore provide a
controlled comparison on one device using the same frame.

In `leaf-pipeline-cross-d`, both renderers used the same live device and
queue and exchanged their actual Vulkan pipeline handles. The game issued
one direct draw with the independent renderer's pipeline. Its 49,216
depth writes reproduced the original streak image at every pixel. The
independent renderer issued the draw with the game's pipeline. Its 28,226
writes reproduced the clean reference image at every pixel. The two images
differed at 51,993 of 409,920 pixels. The reciprocal draw matched all
19,587 active index words and all 13,115 referenced positions. All 18
independent-renderer pipeline controls produced the clean image.

Each renderer still supplied its own command buffer, descriptors and
attachments during the pipeline crossover. The shared-recorder tests
below held those resources and the recorded draw fixed.

The game work folder `leaf-prefix-20261121/` holds the native command
traces, both standalone sequence comparisons and the in-process results
in `retained/results.json`, `binding-clones/results.json` and
`embedded/results.json`. `crossover/results.json` records the two-way
swap, and `pipeline-swap.png` shows its four measured depth-write masks.

#### Command buffer used for the leaf draw (Adreno 840)

At present 4199 in `leaf-shared-command-e`, the same function recorded
the same Vulkan commands against the same pipeline, descriptor sets,
argument buffer and attachments. Four draws on the original game primary
command buffer reproduced all 45,675 gameplay depth writes. Six draws on
new primaries, including one allocated from the game's own pool, reproduced
the separate-process reference's 27,870 writes. The two final depth
images differed at 48,498 of 409,920 pixels. The draw emitted the same
6,519 triangles and all 13,095 referenced positions in both cases. The
empty pass preserved the starting depth.

In `leaf-shared-resources-f`, all 24 resource and recording-state swaps on a
fixed fresh primary reproduced that capture's reference image. In
`leaf-shared-handle-g`, sending the original primary through a direct
queue submit kept the streak. Sending a fresh primary through the game's
submission function produced the clean reference. Submitting the same
executable buffer three times with alternating fence and queue-idle waits
preserved its result. Resetting the affected primary with
`VK_COMMAND_BUFFER_RESET_RELEASE_RESOURCES_BIT` also preserved the streak.
Two other previously allocated game buffers produced the clean result.

The ordinary indirect leaf draw gave the same result in gameplay.
`leaf-normal-fresh-h` selected a fresh primary from the same pool for
that one draw. All 409,920 depth values matched the independent original
shader, including 28,280 pixels written by the leaf. Replaying the same
frame's inputs on the original primary changed 42,677 pixels and differed
from the reference at 46,569. Both emitted the same 6,527 triangles and
13,111 referenced positions. In the matched control `leaf-normal-original-i`,
the same submission boundary kept the original primary. The actual draw
again differed from its own reference at 48,068 pixels.

The black triangles across the room disappeared in the presented frame
after the fresh-buffer draw. At seven previously sampled streak locations,
the foliage color pass left six black in the original-buffer control and
gave all seven nonzero color in the fresh-buffer run. In the external game
work folder, `leaf-shared-recorder-20261121/saved-room-foliage.png` compares
the two screenshots. `normal-leaf-depth.png` compares the two command
buffers and the independent reference using one frame's draw inputs.

Explicitly binding a new 8-, 16- or 32-bit index buffer immediately before
the mesh draw on the affected primary preserved its depth image at both
tested offsets for each type. The history that puts a primary into the
affected state remains open.

#### Reusing foliage command buffers in gameplay (Adreno 840)

The private Android host under `leaf-reuse-20261122/reproduction/host/`
supports `OOT_LEAF_REUSE=1` with the face-details material bundle. It
records the indirect leaf depth draw in a primary reserved for that
in-flight slot. The original primary, foliage primary and following primary
enter the existing queue submission in draw order. The slot's existing
completion signal governs reuse. The foliage path adds no queue wait.

All 2,498 leaf draws from presents 3516 through 6013 reached their reserved
buffers. Six primaries served the route, with 2,492 reuses after recorded
fence retirement. Nine paired screenshots covered the original view, the
camera turn and Link's movement. The black triangles disappeared in all
nine. At present 4200 all seven preselected streak locations had color in
the candidate, while six were black in the stock image. The gameplay
screenshots and handle histories are in
`leaf-reuse-20261122/visual-comparison/`.

Three capture-free runs used the same private host, 2,888-shader bundle,
starting pipeline cache, save and inputs. Only the foliage switch changed.
Presentation intervals over frames 3900–5999 included a camera turn and
a short walk.

| Foliage command buffer | Mean FPS | Mean frame time | p95 frame time |
| --- | ---: | ---: | ---: |
| Original, first run | 12.77 | 78.31 ms | 118.08 ms |
| Dedicated, reused | 12.76 | 78.39 ms | 118.66 ms |
| Original, repeat | 12.58 | 79.46 ms | 121.27 ms |

The corrected run stayed within the two controls on mean FPS. None of its
2,100 gameplay frames met the 33.33 ms budget for 30 FPS. The native Vulkan
pipeline total rose from 509 at present 4200 to 528 at 6000 in the first
control despite the seeded cache. The timing evidence is in
`leaf-reuse-20261122/benchmark.json`.

In a separate profile of stationary frames 3900–4499, the renderer waited
once per frame to read about 98,400 bytes of shadow texture handles from
the GPU. That wait averaged 19.30 ms (median 16.13 ms). Scanning the handle
recipes took another 8.08 ms on average. The full aligned range had no
tracked pending GPU write on 598 of 600 frames. A same-draw comparison of
CPU-visible bytes against the existing GPU copy can now test whether those
waits are necessary. Earlier work in the queue contributes to the measured
wait, so removing it can shift time to another point in the frame.
`leaf-reuse-20261122/shadow-profile-summary.json` records this separate run.

#### Link's cap fringe and tunic hem (Adreno 840)

A separate 2,889-entry trial added the original fragment program
`c81fc5a23826cad2` to the timed foliage bundle. All 2,888 prior entries
are byte-identical. The 27,904 bytes of guest shader code match both the
retail package and the gameplay capture. The rebuilt 352,136-byte SPIR-V
module compiled on the tablet with its original vertex program
`c34adddc3ec22544`.

At presents 4200 and 5601 the complete GPU-read index stream matched the
child-player model's `Angin_Knot_Head_Band__Mt_Cloth_Parts_AlphaMask`
mesh at LOD1. All 4,653 U16 indices and the base vertex (2,926) matched.
The 9,306 index bytes occur once in the decompressed model. A before/after
copy around the ordinary indexed draw reproduced its contribution in the
same frame. In the front view 44 pixels on the crown and 86 on the hem
changed from black to color. In the rear view 42 pixels on the crown/edge
and 62 on the hem changed from black to color. Depth matched throughout
each 854×480 image. The dark loops in the center of the rear cap were
already present before the draw. All 342 near-black samples in the
measured central patch were also exactly zero in the material's color
attachment. A rear pixel at (426, 258) has surface depth and zero color,
while the nearby cloth at (415, 240) has color. The draw producing the
pattern and its intended shading remain open. The matched crops, original programs and texture-binding
evidence are in `leaf-reuse-20261122/hat-check/`.

With all draw capture and screenshots off, the fringe-restored bundle ran
the same 2,100 gameplay frames at 12.71 FPS (78.70 ms mean, 119.00 ms p95).
The regular foliage host, seed cache, save and input sequence matched the
12.76 FPS foliage-only measurement. The difference was 0.31 ms per frame,
smaller than the 1.16 ms difference between the two foliage-off controls.
No frame in the fringe-restored run met 33.33 ms. The single additional
timing run is recorded in `leaf-reuse-20261122/hat-timing.json`.

#### Reading shadow texture handles without a GPU wait (Adreno 840)

The private host in `leaf-reuse-20261122/reproduction/shadow-snapshot/`
checks the whole aligned storage-buffer range. It restricts CPU snapshots
to ordinary, unaliased zero-copy pools with no tracked pending GPU writes.
The snapshot overlays the same deferred updates as the renderer's other
CPU reads. Pending writes, copied pools and ineligible ranges keep the
ordered GPU copy.

In audit mode the host took the CPU snapshot before the queue wait and
then performed the ordinary GPU copy. Across frames 3900–5999, 2,098
comparisons matched across all 206,443,264 bytes, including during the
camera turn and walk. The two remaining snapshots had pending GPU writes
and used the GPU path. See `leaf-reuse-20261122/shadow-snapshot-audit.json`.

The dedicated foliage draw, Link's recovered fringe, and the room
lighting remain visible in all three paired views. Each pair has a
median absolute RGB-channel difference of one after local registration.
The separately captured views include animation differences. See
`leaf-reuse-20261122/shadow-snapshot-cpu-visual.png`.

Both recipes for fragment `74a006f0005b2f7a` read only the current packed
word. A separate CPU test of two captured source buffers kept the same
ordered texture and sampler IDs while evaluating only changes between
adjacent words. Each recipe went from 24,593 evaluations to 391,
including the case for robust out-of-range reads.

The same-binary timing runs use the fringe-restored 2,889-entry bundle,
matching save, pipeline cache and input script. Each covers 2,100 gameplay
frames with screenshots and byte auditing off.

| Shadow snapshot | Mean FPS | Mean frame time | p95 frame time |
| --- | ---: | ---: | ---: |
| Ordered GPU readback | 13.45 | 74.34 ms | 115.83 ms |
| Guarded CPU snapshot | 17.81 | 56.14 ms | 82.55 ms |

The earlier fringe-restored benchmark averaged 12.71 FPS. The guarded
path saves 18.20 ms per frame against the fresh GPU control and reaches
14.99 FPS through the camera turn and walk. Its last cumulative receipt
records 2,397 CPU snapshots and three pending-write fallbacks. Raw timings
and the executable's rebuild record are linked from
`leaf-reuse-20261122/shadow-snapshot-CHECKPOINT.json`.

The combined private host enables adjacent duplicate elimination with
`OOT_SHADOW_WORD_RUNS=1` only for recipes whose loads use the snapshot
parameter. It averages **20.77 FPS** (48.14 ms mean, 72.50 ms p95) across
the same 2,100 frames, with 103 intervals at or under 33.33 ms. The turn
and walk average 16.66 FPS. The cumulative counter at frame 5929 shows
1,439,410 evaluations for 118,084,800 input words including robust zero.
Three paired images preserve the room lighting, foliage and fringe, with
median absolute RGB-channel error of one in each separately captured view.
The additional FPS observation uses a separate executable. The initial
interrupted launch is excluded because Persona 5 Royal resumed during
the run and the tablet crossed the memory guard.

#### Remaining raw-write wait and rear cap (Adreno 840)

With both shadow-handle optimizations enabled, the remaining regular
synchronous submit comes from foliage culling compute `5a2e37058f21c8a5`.
It averaged 14.19 ms per stationary frame and 9.80 ms during the turn and
walk. The raw address table was coherent in all 1,650 profiled writes
and no copied-pool bytes needed publication. Three samples with GPU
logging enabled for zero-copy pools each tracked ten written pages in
six allocations. These samples show no overlap with tracked CPU shadow
reads. They do not establish a general destination bound. See
`leaf-reuse-20261122/remaining-waits-and-cap/findings.json`.

The same-binary lossless image-cache test measured 21.13 FPS and 66.49 ms
p95 with ordinary writeback for the already unlinked process-local file.
The forced-flush control measured 20.58 FPS and 72.39 ms p95. All captures
and material inputs used the same bundle. The timing record is in
`leaf-reuse-20261122/image-writeback-timing.json`.

At rear present 5600 the opaque depth sample at (426, 258) came from
the 8,340-index prepass. The corresponding color draw was missing
fragment `2cc0745bb4bfff50`. Adding that original program retains all
2,889 validated entries. At presents 4200 and 5601 the color draw's
16,680 GPU-read index bytes and base vertex match the original
`Angin_Parts_Collar_R__Mt_Cloth_Parts` LOD1 index stream. The front
view has 208 black-to-color changes and the rear has 906, including
353 in the central cap patch. Both full depth attachments match
before and after. The rear feature is visible with its original
color in `leaf-reuse-20261122/rear-cap-material-diagnostic/rear-cap-same-draw.png`.

With the original cap pattern and collar enabled, changing the command
submission threshold from 128 to 64 draws raises the quiet route from
20.91 to 21.70 FPS. Mean frame time falls from 47.82 to 46.09 ms. The
64-draw run measures 67.61 ms p95 and meets 33.33 ms on 126 of 2,100
frames. See `leaf-reuse-20261122/rear-cap-restored-timing.json`.

A private coherent-output trial submitted the foliage producer early and
waited on its dedicated fence only if a later CPU read could conflict.
Its address audit and three visual pairs passed on this route. With
address logging off, the same-binary control averages 21.29 FPS and the
extra submission averages 16.54 FPS. No late CPU fence wait occurred.
The earlier command boundary is rejected for this route. See
`leaf-reuse-20261122/raw-defer-timing.json`.

A second variant keeps the ordinary submission boundary and retires the
coherent producer with its existing fence. The audit attributed 21,000
written pages across 2,100 dispatches to the observed small coherent pools.
Three paired views passed the visual comparison. With write logging off,
the same-host control averaged 21.46 FPS and the deferred path 21.66 FPS.
The turn and walk fell from 17.79 to 16.54 FPS and from five frames within
33.33 ms to zero. The ordinary publication path remains the comparison
baseline. See `leaf-reuse-20261122/raw-natural-timing.json`.

#### Original boot fur and clothing draws (Adreno 840)

The 2,898-program clothing bundle adds the original vertex and fragment
programs for two layers of boot fur, pants, and pants stitching. Each of
the four draws uses the original LOD1 index bytes and base vertex in both
checked views. Main fur fills 299 previously zero color pixels in the
front view and 469 in the rear. The alpha-mask layer changes two and
fifteen color pixels, respectively. All sampled depth attachments match
before and after. Pants and stitching issue successfully and leave the
sampled attachments unchanged in both views.

See `leaf-reuse-20261122/player-cloth-material-diagnostic/clothing-comparison.png`
and the same directory's `source-index-match.json`.

The quiet same-host test changes the lossless image residency budget
and uses the same clothing bundle, seed cache, save and five input
steps in both runs. Each arm covers 2,100 gameplay frames.

| Image budget | Mean FPS | Mean frame time | p95 frame time | Image save sweeps |
| --- | ---: | ---: | ---: | ---: |
| 1,024 MiB | 21.34 | 46.85 ms | 67.12 ms | 256 |
| 1,536 MiB | 22.12 | 45.21 ms | 61.65 ms | 42 |

The 1,536 MiB arm records 126 frames within 33.33 ms and at least
1,503.8 MiB of sampled system memory available. This budget carries
forward into the next private route comparisons. See
`leaf-reuse-20261122/player-cloth-timing.json`.

#### Driver constant reuse trial (Adreno 840)

A private renderer reuses driver constant banks within a submission
when their NVN input generations, any affected draw or dispatch
parameters, and scratch storage lifetime match. Indirect compute
retains its GPU snapshot. The diagnostic rebuilds and compares
every hit's 4,096 bytes, with 354,119 matches through present 5700.
The independent timing arms use the same host and clothing bundle.
The reuse arm records 21.40 FPS and 73 frames within 33.33 ms. The
control records 21.70 FPS and 102. The trial remains disabled.
See `leaf-reuse-20261122/driver-bank-timing.json`.

#### Roof material around the opening (Adreno 840)

The depth history attributes seven black samples around the opening
to the 1,551-index draw using `ab00a7150d4383ac/00ce4088af2c8e12`.
The room's color pass had neither `d13b90bdeeb8b4b3` nor
`b789801d14d63e75`. Both original programs match live captures
and are added to the 2,900-program trial bundle. Both recorded
pipeline states prewarm under Vulkan validation.

On present 4199 the depth and color draws read the same 3,102 index
bytes at base vertex zero. The original color draw replaces 9,954
zero color samples, including all seven roof samples, and keeps
the full depth attachment identical. See
`leaf-reuse-20261122/room-roof-verified/roof-comparison.png`
and its draw receipts.

#### Shader and buffer reuse trials (Adreno 840)

Two smaller task and mesh modules pass SPIR-V validation and prewarm
in all eleven recorded pipeline states. The offscreen probe captures
land on different frames, and the optimized view at present 4200
shows dark streaks. This trial did not advance to quiet timing.
See `leaf-reuse-20261122/probe-mesh-visual-rejected.json`.

Directly binding a deferred uniform upload requires the newest
overlapping update to cover the entire binding. The instrumented
route finds zero eligible bindings.

The raw address-table cache takes a complete copy for each submission
and avoids requerying device addresses for an unchanged pool registry.
The audit compares 1,085,538,304 bytes against fresh tables with exact
matches and passes the three room visual comparisons. The quiet
2,900-program control with the restored roof averages 22.06 FPS
and 61.36 ms p95. Table caching averages 21.62 FPS and 62.61 ms p95.
The cache remains disabled. See
`leaf-reuse-20261122/raw-map-cache-timing.json`.

The retired GPU write scan audit checks 1,710,343 lookups against the
full scan, with identical overlap decisions and 908,145,684 retired
records eligible to skip. Three room captures pass the visual check.
The same-host timing records 21.78 FPS and 64.01 ms p95 with the
shortcut, and 22.44 FPS and 61.65 ms p95 with the full scan. The
shortcut remains disabled. The control reaches the 33.33 ms budget
on 153 of 2,100 intervals. See
`leaf-reuse-20261122/pending-scan-timing.json`.

#### Additional indoor model colors (Adreno 840)

A single-frame GPU inventory records 174 depth draws and 34 indexed
draws with missing color stages. Three missing draws exactly match the
index bytes, base vertex and vertex stream bindings of earlier depth
draws. Five original stages reproduce the live guest program bytes
and all three recorded Vulkan states prewarm cleanly.

The three original color draws change 739, 1,304 and 6 color samples
at present 4199. The first two replace 2,043 zero samples. All three
preserve the captured depth attachment bit for bit. The instrumented
present still shows intermittent foliage lines. The 2,905-program
bundle remains a diagnostic candidate until the scene comparisons
are complete. See
`leaf-reuse-20261122/room-colors-verified/findings.json`.

The submitted-fence trial keeps the device-to-host memory barrier
and uses a Vulkan fence for the same command buffers. Its first
matched run improves from 21.21 to 22.11 FPS and from 65.47 to
61.05 ms p95. Three room captures pass. The average of 2,400
measured waits falls from 13.98 to 13.40 ms across the run.
The reverse-order pair averages 22.23 FPS with queue idle and
22.44 FPS with the fence. Across both pairs, the fence averages
22.28 FPS with a 61.05 ms p95 and 264 of 4,200 intervals within
33.33 ms. Queue idle averages 21.71 FPS with a 62.90 ms p95 and
219 intervals within budget. See `leaf-reuse-20261122/sync-fence-timing.json`
and `leaf-reuse-20261122/sync-fence-repeat-timing.json`.

The same room inventory locates fourteen further indexed color pairs
whose 24 missing stages match the original package keys and live
program captures. The diagnostic checks the original index buffer for
all fourteen pairs. The original color writes fill another 5,702
zero samples across four pairs. Two small draws in a different pair
also change depth with depth writes enabled. The captured other
pairs execute on the same geometry without newly coloring zeros.

One fragment needs texture-handle loads outside the entry block.
A control-flow proof establishes those loads run on all paths. A
second fragment retains its per-invocation indexing and uses one
typed table for ordinary 2D and depth-comparison textures. Both
translations validate, and all seventeen recorded Vulkan states
prewarm cleanly. See
`leaf-reuse-20261122/room-indexed-color-draws/findings.json`.
The 2,929-program bundle is a diagnostic candidate. Its setup incurs
one extra ordered shadow-buffer read per frame because a restored
material uses a bound range over the 1 MiB CPU snapshot limit.

Register 3 of the new draw uses a 5,767,200-byte shadow range. Its
guarded coherent CPU snapshot matches all 24 ordered GPU copies at
presents 3900–3923, totaling 138,412,800 bytes. The 8 MiB limit
retains the existing checks for GPU writes, aliases and copied
memory. It eliminates 2,457 size-related GPU fallbacks during the
matched run. Exact repeated-word elimination retains all candidates
when its bounded table fills.

| 2,929-program room benchmark | Mean FPS | Mean frame time | p95 frame time | Within 33.33 ms |
| --- | ---: | ---: | ---: | ---: |
| 1 MiB CPU read limit | 11.60 | 86.21 ms | 129.90 ms | 0 of 2,100 |
| 8 MiB CPU read limit | 19.41 | 51.52 ms | 66.56 ms | 40 of 2,100 |
| 8 MiB and exact repeated-word elimination | 21.36 | 46.81 ms | 64.10 ms | 69 of 2,100 |

All three arms keep the same host, bundle, cache and input route.
The last arm reduces cumulative expression evaluations from about
225 million to 15.85 million in the observed windows. Its two audit
screenshots have no newly aligned dark streaks. Whole-route and
outdoor visual coverage remain open. See
`leaf-reuse-20261122/wide-shadow-timing.json`.

Seven normal gameplay captures with the 2,929-program bundle,
the wider exact snapshots and the submitted-fence option pass the
room comparison. They cover the initial room, camera turn and walk.
At least 76 more 854×480 draw combinations appear with missing
stages in the room inventory. See
`leaf-reuse-20261122/indexed-room-normal-combined/scene-coverage.json`.

#### First outdoor route and memory census (Adreno 840)

Input from a cloned Link save opens the exit and reaches the Kokiri
Forest flyover and outdoor dialogue. The flyover shows stretched
triangles and the later dialogue image is very dark. The exterior
inventory reports 155 distinct missing draw combinations at 854×480
and 57 at 427×240. The three diagnostic runs stop cleanly at the
512 MiB available-memory guard. A smaller 1,024 MiB image-cache
target still stops during the transition. The deferred-pool and
file-backing trial continues through the dialogue.

The Vulkan census reports over 5 GiB of imported game memory pools.
The raw guest-address table materializes every GPU-accessible pool
so an indirect shader access can reach its original address. That
path accounts for most of the explicit allocation bytes at the
outdoor load. The image budget accounts for resident images
separately. See `leaf-reuse-20261122/exterior-route-findings.json`
and `leaf-reuse-20261122/exterior-route-comparison.png`.
The cutscene timing is diagnostic and does not establish outdoor
gameplay throughput.

#### Indexed texture lookup and exterior translations (Adreno 840)

Four compact fragment pools keep their existing descriptor slots
and use a bounded hash lookup for the per-invocation handle. The
host-side test agrees with the ordered lookup on 6,081,500 queries.
All four recorded Vulkan states prewarm successfully, and five
matched room views pass the visual comparison. Quiet timing on the
same host and seed cache measures 21.29 FPS and 63.02 ms p95 with
the hash lookup, versus 21.10 FPS and 64.48 ms p95 with the ordered
lookup. This pair includes 2,100 frame intervals per arm. See
`leaf-reuse-20261122/indexed-hashed-shadow-timing.json`.

The exterior capture identifies 189 missing stages from the original
packages at gameplay and reduced-resolution targets. Seventy-one
match a complete live shader capture byte for byte. All 189
translated modules pass SPIR-V validation. The final fourteen
shaders use compact pools with typed ordinary 2D, depth-comparison
and layered texture views. The array path uses a separate
sampled-image binding at the same compact slot index. The renderer's
scalar evaluator matches the original packed texture and sampler
handles on 639,444 test evaluations. These are translation and
reflection checks. The new outdoor frames still require verification.

#### Outdoor indirect mesh diagnosis (Adreno 840)

The flyover's stretched canopy persists after more than 3,600
retired command-pool replacements. Temporarily omitting all mesh
draws removes the stretches and legitimate foreground detail.
Omitting only indirect mesh draws clears the canopy while retaining
direct meshes and the foreground. These omission runs are
diagnostic controls. See
`leaf-reuse-20261122/outdoor-direct-retained-4500.png`.

At present 4499 the ordered GPU audit checks 33 complete indirect
records. All converted group counts and the shader's argument
snapshots match their original guest words. The same flyover
capture still shows stretched geometry. The audit results are in
`leaf-reuse-20261122/exterior-material-mesh-arg-audit/scene-coverage.json`.

The program-registration capture recovered the original task stage
`99280b7b8aae78df` for the two previously rejected foliage draws.
Its Vulkan translation uses one member of the eight-byte push
constant range. Declaring the unused count member at offset four
makes the indirect shader variant valid without changing the
original function instructions. Both recorded pipelines compile in
isolation with Vulkan validation and run with the warmed cache.

Across 600 matched presents ending at 4,800, both arms receive
20,999 indirect draw calls. The restoration changes 1,200 rejected
calls into GPU draws. The median frame time in the final three
300-present windows is 114–121 ms with the restored task and
47–55 ms in the control. The cloned save, controller inputs, host
and starting cache match. The restored task remains a diagnostic
candidate. See `leaf-reuse-20261122/native-foliage-task-comparison.json`.

Eight additional depth-mesh families record into dedicated Vulkan
primary command buffers while keeping the original geometry,
arguments and materials. The stretched canopy clears at presents
4,500 and 4,700, and the original foreground leaves remain visible.
The trace reports 3,840 selected, issued and isolated draws through
present 4,700, with zero misses. The run later reaches the memory
guard. Scene coverage beyond the flyover and the cost of using
dedicated command buffers throughout gameplay remain open. See
`leaf-reuse-20261122/outdoor-dedicated-depth-comparison.png`.

#### Reuse exact texture lookup inputs

The indexed-material path now has a private candidate that collects
the distinct 32-bit input words once per bound storage range and
reuses their order across the draw's texture expressions. It includes
the robust zero value and falls back to the existing scan when the
bounded collection cannot represent the full set. All five matched
room captures pass, with a median aligned RGB error of one level and
zero new aligned linear streak pixels.

| 2,929-program room benchmark | Mean FPS | Mean frame time | p95 frame time | Within 33.33 ms |
| --- | ---: | ---: | ---: | ---: |
| Original per-expression scan | 21.37 | 46.80 ms | 62.51 ms | 81 of 2,100 |
| Shared input scan | 23.55 | 42.46 ms | 58.14 ms | 131 of 2,100 |

The same host, bundle, starting cache, cloned save and controller
inputs are used in both arms. The stationary window improves from
21.29 to 23.90 FPS. The camera-and-walk window measures 20.88 FPS in
the control and 20.85 FPS with sharing. See
`leaf-reuse-20261122/indexed-share-words-timing.json` and
`leaf-reuse-20261122/indexed-share-words-visual.json`.

The vectorized repeated-word scan matches the reference on
32.9 million words and passes all five room captures. On the
capture-free route it falls to 22.02 FPS from the 23.75 FPS
control, with 61.72 ms versus 59.27 ms at p95. The turn and
walk measure 18.32 versus 21.37 FPS. The room build keeps the
scalar scan and the verified sharing of lookup inputs.
See `leaf-reuse-20261122/indexed-shared-vector-timing.json`.

#### Room profiling and outdoor image memory

The shared-lookup room build records four replay CPU sampling windows
and Vulkan timestamps for the active passes. The 128×128 model passes
beginning with mesh `65d281ec666939bc` total 9.67–9.99 ms of queried
GPU time per frame across three 600-present windows. The CPU sampler
repeatedly finds the legacy render-condition report lookup scanning
its 4,096-entry table. The profile is in
`leaf-reuse-20261122/indexed-room-replay-cpu-profile/profile.json`.

A separate sparse draw trace records 3,140 issued 128×128
draws across twenty program combinations. The mesh that starts
the costly passes appears in 61 sampled draws. Four ordinary
fragment programs cover 2,113 draws. In-pass timestamp pairs
cluster around 0.35–0.42 microseconds across these programs
and do not account for the whole-pass GPU cost. The trace
supports a draw count by program and leaves per-program GPU
cost open. See
`leaf-reuse-20261122/indexed-room-targeted-draw-profile/findings.json`.

The trial builds smaller bodies for those four fragment
programs and preserves their shader interfaces. All six
recorded pipeline states validate and the five room captures
pass. Capture-free timing measures 23.84 FPS for the candidate
and 23.69 FPS for the control across 2,100 intervals each.
Their p95 times are 57.20 and 57.45 ms. A single comparison at
this scale leaves a repeatable gain unverified. See
`leaf-reuse-20261122/indexed-frequent-fragment-ssa-timing.json`.

The single-scan counter trial reuses the result of the first
legacy address lookup when GPU occlusion queries are off.
All 655,360 portable condition checks agree with the reference,
and all five matched captures pass. The first capture-free
pair measures 24.21 versus 23.62 FPS overall and 22.10 versus
21.41 FPS during the turn and walk. Overall p95 is 57.31
versus 57.03 ms. The candidate meets 33.33 ms on 186 of 2,100
intervals versus 111 in the control. See
`leaf-reuse-20261122/indexed-counter-single-scan-timing.json`.

A private image allocator places small optimal-tiling images in
contiguous 4 KiB ranges of shared Vulkan memory. Its portable
allocation test matches the reference across 250,000 operations.
The outdoor trial reaches present 4,320 with the 2,997-program bundle.
At its final census the shared blocks reserve 432.00 MiB and occupy
419.68 MiB. The initial allocator build stalled at startup and the
rerun uses the corrected lock order. The corrected build still reaches
the memory guard before the flyover.

The recipe-only run records 37 Vulkan pipeline states covering
38 of the 68 selected outdoor shader keys. All 37 compile in
isolated batches with Vulkan validation. The warmed gameplay
run reaches present 4,320 and stops at the memory guard, too.
The final allocation census records 5,323.05 MiB in imported guest
pools and 6.38 MiB of unused space in the shared image blocks.
Outdoor texture and gameplay validation remain open. See
`leaf-reuse-20261122/outdoor-late-prewarm/ready.json` and
`leaf-reuse-20261122/exterior-material-clean-window-late-warmed/scene-coverage.json`.

The three recorded model fragments read the same twelve of twenty
vertex varying components. Packing these into three vectors preserves
all live components and passes the five room image comparisons.
The quiet run averages 23.62 FPS with packing and 23.74 FPS with
the original interface. Its p95 rises from 57.30 to 58.56 ms. The
camera-and-walk window falls from 21.06 to 20.35 FPS. The packed
interface remains an experiment. See
`leaf-reuse-20261122/indexed-packed-model-probe-timing.json`.

The replacement render-condition report lookup preserves every
observed membership result in 1,310,720 live comparisons. It
also matches the portable saturated-table test. One of the five
captured room views exceeds the streak threshold by 20 pixels,
then the clean repeat exceeds the threshold at presents 4,200 and
4,300. This copy of the trial uses the existing membership receipt
and disables the extra comparisons during gameplay. Both trials
stop before quiet timing. See
`leaf-reuse-20261122/indexed-counter-map-visual.json` and
`leaf-reuse-20261122/indexed-counter-map-visual-clean.json`.

A separate model task payload candidate proves that the producer
and six mesh consumers access only the first 68 unsigned words.
The trial declares 272 bytes instead of 4 KiB and preserves the
original function instructions. Vulkan validation prewarms all
eleven recorded states and all five normal room comparisons pass.
The quiet route measures 23.71 FPS with the smaller allocation and
23.86 FPS with the original declaration. Movement averages 20.14
and 22.19 FPS respectively. See
`leaf-reuse-20261122/indexed-model-task-payload-timing.json`.

#### Later forest staging (Adreno 840)

A 1,280 MiB lossless image-cache target still reaches the memory
guard before present 4,500 with all 68 selected outdoor stages.
Residency is still about 1,481 MiB at the last save because the
age and transfer limits delay eviction.

A second bundle adds 54 original stages first used deeper in
the route, including their paired stages. It contains 2,983
programs. All 54 appear in 45 recorded live pipeline states.
The cloned save now reaches the flyover and the dialogue, with
nine captures through present 5,900. The canopy remains clear
at 4,500, 4,700 and 5,000 and the foreground leaves still draw.
Link and the fairy are visible in the outdoor close-ups.
Large black surfaces remain around them.

The dedicated depth trace records 16,440 issued draws with
zero missed selections through present 6,167. The run stops
cleanly at the memory guard before the later walk capture.
The diagnostic window ending at 6,000 has a 32.84 ms median
and 46.28 ms p95. Continued outdoor gameplay and a quiet outdoor
benchmark remain open. See `leaf-reuse-20261122/forest-late-route.png`
and `leaf-reuse-20261122/exterior-material-clean-window-late4500/scene-coverage.json`.

The room lookup also tested reusing the ordered handle list after a
whole-buffer byte comparison. The 5,767,200-byte input stayed equal
in 1,799 logged reuses, and all five room image comparisons pass.
Across 2,100 intervals per arm, the quiet video-frame rate averages
22.77 FPS with the cache and 23.52 FPS with the existing shared
lookup. The p95 rises from 58.46 to 59.09 ms. Copying the snapshot
and then comparing it leaves the whole-buffer cache slower on this
route. See `leaf-reuse-20261122/indexed-exact-cache-visual.json` and
`leaf-reuse-20261122/indexed-exact-cache-timing.json`.

A one-frame pixel trace at present 5,654 records 225 draw
events at eight points. Three points that remain nearly black
in the following screenshot receive D32 depth from terrain
vertex shader `ab00a7150d4383ac`. The main color target stays
zero at those points through the depth-equal color passes.
A later overlay is the first to write color there and contributes
less than 0.002 in each linear RGB channel.

Four indexed color fragments skipped in that frame have now
been matched byte-for-byte to the game package and their live
captures. Their Vulkan modules pass offline validation. A separate
2,987-program bundle adds just those four fragments to test
whether their restored draws fill the affected surfaces. The
one-frame trace introduces GPU waits and gives no timing result.
See `leaf-reuse-20261122/exterior-material-clean-window-late4500-pixel/pixel-history.tsv`.

The separate 2,995-program extension records all twelve added
stages across ten prospective pipeline states. All ten pass
Vulkan validation in isolated preparation. The warmed normal
run creates two states using the added stages and reaches
present 4,584. Its fourth and final screenshot is at 4,500.
The tablet reports 503.87 MiB available at the memory guard.
The later dialogue remains unverified for this bundle. See
`leaf-reuse-20261122/outdoor-dialogue-prewarm/ready.json` and
`leaf-reuse-20261122/exterior-material-clean-window-dialogue-warmed/scene-coverage.json`.

The four-fragment trial records all four stages in nine
prospective states, all of which pass isolated Vulkan validation.
Eight states using the added fragments are created in the warmed
normal run. Its last isolation record is at present 4,527 and the
memory guard samples 486.71 MiB available. The later dark surfaces
remain unverified. See `leaf-reuse-20261122/outdoor-ground-prewarm/ready.json`
and `leaf-reuse-20261122/exterior-material-clean-window-ground-warmed/scene-coverage.json`.

The format-listed color attachment trial creates fifteen
logged targets without substituting any requested view format.
Four of five matched room views pass. At present 4,300 the
trial adds 94 aligned dark-line pixels, above the threshold of
64. The two ordinary-format runs with the same effective
inputs add zero at that frame. The trial stops at the visual
comparison and supplies no quiet gameplay FPS result. See
`leaf-reuse-20261122/indexed-ubwc-color-visual.json`.

#### Forest ground restored on the private memory-budget trial

A derived host reports and enforces an 11.5 GiB guest application
pool through the normal SVC allocation and query paths. The guest
opens 512 MiB less heap than in the earlier 12 GiB diagnostic.
The run logs no refused physical mappings. The Android memory
guard remains at 512 MiB.

The 2,987-program bundle creates all nine recorded states for
the four restored fragments. It captures seven views through
present 6,200 and completes through 6,600, after applying all
ten input steps. The minimum available Android memory is
541.97 MiB. At present 5,655 textured ground and stepping stones
cover the large black areas in the earlier capture. Only two
of 24,614 pixels across four checked regions stay near black
in the new image, compared with 24,415 in the earlier image.
The camera pose varies and this first comparison uses a different
host and pipeline seed. The earlier bundle also ran with the
same 11.5 GiB budget, host and seed. It reached the memory guard
at present 5,246, after the three flyover captures. The
matched run supplies no dialogue image for comparison.

The diagnostic frame-time window ending at 6,000 records a
33.64 ms median and 45.30 ms p95. The window ending at 6,600
records a 100.56 ms median and 139.31 ms p95. The input log
confirms the walk command was applied, with its resulting
player position still to be verified in a screenshot.
See `leaf-reuse-20261122/exterior-material-clean-window-ground-guest-11776/scene-coverage.json`.

The direct coherent snapshot trial compares the same 5,767,200-byte
range in place. Its ordered bytes and handle list match in all
24 live audits. The copy-avoidance counter reaches 2,100 hits and
12,111,120,000 bytes. The capture at present 4,199 has 156 new
aligned dark-line pixels and fails visual acceptance. The
trial ends before quiet timing. See
`leaf-reuse-20261122/indexed-direct-cache-visual.json`.

A separate mesh replay trials scalar component stores for the
three indices of each triangle. Both original controls execute
successfully with identical 854×480 depth output in direct and
indirect mode. Both scalar variants exit 139 before submitting
the draw, although the SPIR-V passes offline validation.
See `leaf-reuse-20261122/outdoor-index-scalar-proof/failure-receipt.json`.

The combined 2,999-program forest bundle preserves the four ground
fragments and adds the twelve separately validated stages. On the
11.25 GiB guest budget it reaches the memory guard after three
flyover captures. Thirteen of the sixteen added stages appear
in sixteen successful normal-play pipeline states. The 2,987-program
run remains the verified route for the restored stone path.

The four-shader isolation trial uses the same host, bundle,
pipeline seed and inputs as the eight-shader restoration run.
It keeps the four most frequent selected foliage draws and the
existing indoor foliage split. At present 4,500 a portion of the
canopy gains 50,866 nearly black pixels out of 54,000 measured.
The same region has zero in the eight-shader capture. Both
runs issue all selected draws, and the four-shader trial also
retains the restored path in the dialogue. Keep all eight
selected foliage shaders in the current forest build. See
`leaf-reuse-20261122/forest-ground-isolation-compare.json`.

During the forest flyover, the trace logs 213 image saves
between the timing reports at 4,500 and 4,800. The median save
takes 34.79 ms. Between 6,300 and 6,600 it logs 138 saves with
a 50.81 ms median. Each ordinary save waits for its copy on
the graphics queue. The timings include queued GPU work, so
adding them does not give a separable frame-time saving.

The command-buffer continuation trial starts each selected
foliage draw in a fresh primary as before. It then appends
regular work to that primary after ending the foliage pass.
Eighty-seven recorder and submission checks pass. All 9,000
selected draws issue, but visible streaks return in the three
flyover captures. The trial reaches the memory guard at 507.61
MiB after present 5,275. The image comparison uses the same
material bundle, seed and inputs and the earlier separate
renderer build as reference. Keep the complete isolation in
the verified forest build. See
`leaf-reuse-20261122/forest-suffix-preview.png`.

The capture-free benchmark on the restored 2,987-program route
averages 9.91 FPS across 600 flyover intervals and 26.15 FPS
across 500 dialogue intervals. Their p95 frame times are 165.91
and 59.23 ms, respectively. The dialogue meets the 33.33 ms
budget on 184 of 500 intervals. The run exits cleanly at the
memory guard with 486.79 MiB available before it completes the
post-walk window. See
`leaf-reuse-20261122/timing-outdoor-forest-ground-current/findings.json`.

The first asynchronous image-save audit matches more than
1.74 billion source bytes before detecting a difference and
aborting. A restore reads file bytes into the shared staging
buffer before the transfer helper collects the pending save.
The portable ordering test reproduces that overwrite in 128
cases. Collecting the pending copy before any restore reads
preserves the exact save and restore data in each tested case.
The corrected renderer completes the flyover audit through
present 5,100. It records 585 published saves matching
1,787,272,676 source bytes and 55 canceled saves. The three
flyover captures preserve the canopy. This establishes image
copy correctness on the audited route. Capture-free performance
requires a separate comparison. See
`leaf-reuse-20261122/exterior-material-clean-window-ground-guest-asyncorderedaudit11776/scene-coverage.json`.

The matched capture-free runs use one corrected renderer,
one bundle, one starting cache and the same cloned save and
inputs. Both complete through present 6,600 and apply all ten
input steps. Available memory bottoms out at 547.98 MiB
with synchronous saves and 719.43 MiB with asynchronous saves.

| Forest window | Synchronous FPS / p95 | Asynchronous FPS / p95 |
| --- | ---: | ---: |
| Flyover, 600 intervals | 9.78 / 166.52 ms | 11.64 / 138.15 ms |
| Dialogue, 500 intervals | 26.98 / 57.66 ms | 29.14 / 47.05 ms |
| After the walk input, 300 intervals | 8.71 / 143.30 ms | 10.17 / 117.00 ms |

During the dialogue, 250 of 500 asynchronous intervals meet
the 33.33 ms target. The first three flyover captures pass
inspection with auditing enabled and disabled. The capture run
without auditing reaches the memory guard before dialogue and
has no post-walk images. See
`leaf-reuse-20261122/forest-ground-async-timing.json` and
`leaf-reuse-20261122/forest-ordered-async-functional.png`.

With the same restored bundle and asynchronous saves, an
11.25 GiB guest application pool completes the screenshot run
through present 6,600. It opens 256 MiB less guest heap than
the prior 11.5 GiB run, with no logged mapping refusals and
529.09 MiB minimum available Android memory. All ten input
steps apply. The seven captures preserve Link and the textured
path in the dialogue and show the HUD after control returns.
The player and much of the foreground are very dark in the
later images, so the route still needs material investigation.
These images use the smaller guest pool. The matched speed
comparison above uses 11.5 GiB. See
`leaf-reuse-20261122/forest-post-walk-11520.png`.

A separate 11 GiB diagnostic reaches present 6,600 and
records 1,024 events at eight positions on present 6,499.
The main 854×480 color target returns zero in all 6,760
valid samples. The first depth attachment records 24 distinct
D32 values. The later depth-equal draws use another attachment,
which returns 1.0 in every valid sample. The trace records 108
skipped color commands across 26 shader combinations in that
later phase. The trace reaches its event limit. A separate
attachment and transfer trace will identify how the later
depth image gets its contents. See
`leaf-reuse-20261122/forest-post-walk-depth-11264.json`.

The earlier dialogue history preserves all eight D32 words
across its attachment change. The later gameplay history
preserves zero of eight. A separate dialogue run records the
normal sequence without per-draw readbacks. The new D32
attachment is cleared to 1.0, then receives an explicit
854×480 image copy from the depth prepass. The two images
occupy different ranges in the same guest pool. See
`leaf-reuse-20261122/forest-dialogue-depth-5654.json` and
`leaf-reuse-20261122/exterior-material-clean-window-ground-guest-asyncordereddepthdialogue11264/depth-path.json`.

The normal gameplay trace at present 6,499 also records a
full 854×480 D32 copy from the working depth prepass into a
separate attachment. After that copy, three explicit depth
clear operations set the destination back to 1.0. The final
clear comes immediately before the depth-equal pass on the
main color target. The dialogue trace records zero clears of
its copy destination after the transfer. The diagnostic reaches
present 6,600 at a 10.5 GiB guest pool and keeps the 512 MiB
Android guard. See
`leaf-reuse-20261122/exterior-material-clean-window-ground-guest-asyncordereddepth10752/depth-path.json`.

The same uninstrumented draw sequence identifies 108 missing
stage keys at 854×480. The earlier translation library contains
76. The remaining 32 reproduce their original program identities
from the shipped packages or verified runtime captures, and all
32 translated modules pass Vulkan 1.2 SPIR-V validation. Separate
bundles add seven programs for ten missed depth-prepass draws,
or 60 programs for 49 logged depth-equal draws on the primary
HDR target. Each bundle preserves the existing 2,987 stages.
Pipeline validation and gameplay image comparisons are pending.
See
`leaf-reuse-20261122/reproduction/shadow-snapshot/forest-gameplay-materials/translation-proof.json`.

A second trace reaches present 6,600 at a 10 GiB guest pool.
Each of the destination's four full depth clears, including
the initial clear before the copy, runs under the same
render-if-not-equal condition. The renderer reads known counter
words 1 and 0 for each clear. This identifies the predicate
behind the clears and leaves open where its values came from
in GPU command order. See
`leaf-reuse-20261122/forest-gameplay-conditions.json`.

The expandable report table keeps the latest pending report
for each address in the current submission. An extracted
test of the Android predicate code reproduces the stale 1
once 256 earlier reports fill the original table. The
expandable table retains the timestamp across all 1,025
tested report loads. The underlying map passes 524,672
ordered insert, replace, lookup and reset checks under
address and undefined-behavior sanitizers.

The first tablet run with the expandable table reaches
present 6,600 with a 10 GiB guest pool, 1,024 MiB image budget
and 605.75 MiB minimum available Android memory. It executes
the first depth clear and records the full D32 copy. An
earlier TIMESTAMP_TOP report in the same submission gives
the remaining predicates 0/0. All three later clears are
skipped and the main color pass loads the copied depth.
The frame shows Link, the pattern on his cap, grass and
the patterned platform. Several surrounding surfaces remain
black. The image uses a smaller image budget than the earlier
trace, so the same-configuration control is needed to isolate
the live change. See
`leaf-reuse-20261122/forest-pending-map-first-trace.json` and
`leaf-reuse-20261122/forest-pending-map-first-comparison.png`.

The matched tablet control confirms the table overflow. Both
runs reach present 6,600 with identical renderer binary,
material bundle, starting cache, memory budgets, save and
input sequence. The 256-entry table drops four timestamp
reports at the affected predicate address in one submission.
It clears the copied depth image three more times. The
expandable table retains those reports and skips all three
later clears. The control image shows the dark foreground
again. The corrected image shows Link and his cap pattern.
The two captures have small camera differences. See
`leaf-reuse-20261122/forest-pending-map-matched.json` and
`leaf-reuse-20261122/forest-pending-map-matched.png`.

The corrected frame also narrows the next material tests.
Three original programs cover three missed depth prepass
draws. A separate bundle adds 34 programs for 26 missed
draws in the main depth-equal color pass. These two narrower
bundles use the corrected frame's actual attachment sequence.
They still require driver and gameplay validation.

The paired single-frame diagnostics record a late window
p50 of 97.06 ms with the original table and 78.19 ms with
the expandable table. Their p95 values are 112.61 and
87.02 ms. These runs include tracing and one capture.

The capture-free run with the corrected table completes the
route. It averages 11.95 FPS across the 600 flyover intervals,
28.54 across 500 dialogue intervals and 12.43 across 300
intervals after the walk input. Their p95 frame times are
126.49, 50.72 and 90.57 ms. The original-table control
completes the first two windows at 11.47 and 29.32 FPS,
then hits the 512 MiB Android guard before it completes the
late window. The corrected route still exceeds the 33.33 ms
budget in all 300 late intervals. See
`leaf-reuse-20261122/forest-ground-pending-timing.json`.

The 34-stage color bundle records 41 prospective pipeline
states across all 34 selected stages. All 41 compile on the
tablet under Vulkan validation. With the stages enabled in
the game, the first run stops at the Android memory guard
with 452.97 MiB available before the late screenshot. It
records no pipeline creation errors. See
`leaf-reuse-20261122/outdoor-gameplay-ordered-color-prewarm/ready.json`
and
`leaf-reuse-20261122/exterior-material-clean-window-ground-guest-asyncordereddepthpendingcolorvisual10240/scene-coverage.json`.

With the faster report lookup and a 9.75 GiB guest pool,
the full color bundle completes the route to present 6,600.
The Android memory guard stays at 512 MiB, with a sampled
minimum of 536.14 MiB and no guest mapping refusals. All
34 stages appear in 41 successful pipeline states. The
present 6,500 capture shows restored floorboards, railings,
and the wood around Link. A few distant surfaces remain
visibly washed out. The comparison uses the same save and
inputs, with different shader sets, pipeline caches, guest
pool limits, and camera pose. The last walking window
reports 125.45 ms median and 148.51 ms p95 frame time in
this diagnostic run. See
`leaf-reuse-20261122/forest-full-color-headroom.png` and
`leaf-reuse-20261122/forest-full-color-headroom.json`.

The later capture-free run with all 3,021 stages and a
9.5 GiB guest pool averages 21.52 FPS on the indoor
approach, 10.19 FPS at the transition, 12.56 FPS through
the flyover, and 29.45 FPS during dialogue. The flyover
p95 is 123.78 ms, and none of its 600 intervals meet the
33.33 ms budget. Dialogue p95 is 48.66 ms, with 279 of
500 intervals within budget. The Android memory guard
ends the run at 506.99 MiB before the measured walking
window. See
`leaf-reuse-20261122/timing-outdoor-forest-ground-color-headroom-9728/findings.json`.
The diagnostic route retains its earlier intro-movie
compute skip list. The skipped-dispatch total is stable
from present 3,600 through 6,600 in the completed
foreground capture, which bounds those skips to the
startup portion of this route.

Two additional bundles isolate the missing programs on the
128×128 target and the 427×240 / 1920×1080 targets. They add
14 and four programs respectively. Fourteen previously
untranslated programs reproduce their original package or
capture identities and pass SPIR-V validation. Gameplay
validation for both groups remains open.

The later 3,021-stage capture identifies six missing
program combinations on the 427×240 and 1920×1080
targets. Eight available original stages cover them.
A 9.5 GiB guest-pool trial records all six pipeline
states through present 6,600, with a sampled Android
memory minimum of 524.56 MiB and no guest mapping refusals.
All six states compile with the Vulkan validation layer
active and zero reported errors. A 3,029-stage gameplay run
with a process-local allocator then uses all eight added
stages across six normal pipelines and captures the dialogue.
The Android memory guard stops it after present 6,336 at
480.69 MiB, before the final walking capture. Whether the
allocator improves memory headroom remains unverified.
See `leaf-reuse-20261122/outdoor-gameplay-restored-final-prewarm/ready.json`
and `leaf-reuse-20261122/exterior-material-clean-window-ground-guest-asyncordereddepthpendinghistoryrestoredfinalvisual9728-mimalloc/scene-coverage.json`.

With the same allocator and three in-flight submissions,
the 3,029-stage build reaches present 6,600 with all eight
added stages across six normal pipelines, no pipeline or
guest mapping errors, and a sampled Android minimum of
726.90 MiB. Present 6,500 shows the patterned cap from
behind, timber flooring, and railings. The distant scene
still appears overexposed. The last 300 presents measure
122.23 ms p50 and 141.20 ms p95 in this capture run. The
comparison uses the same save and command sequence, with
different poses and settings. See
`leaf-reuse-20261122/forest-restored-final-comparison.json`
and its paired image.

The capture-free run for this 3,029-stage build and
three-slot configuration also completes through present
6,600. It averages 9.73 FPS on the flyover, 18.34 FPS
during dialogue, and 8.44 FPS in the late walking window.
The p95 frame times are 139.49, 80.77, and 138.99 ms.
Zero of 600 flyover frames and zero of 300 walking
frames meet the 33.33 ms budget. See
`leaf-reuse-20261122/timing-outdoor-forest-ground-final-headroom-9728-slots3/findings.json`.

A six-slot control keeps the same host, shader bundle,
allocator, starting cache, save, and inputs. The flyover
averages 12.72 FPS at 115.55 ms p95, and the indoor
approach averages 21.25 FPS at 66.23 ms p95. Zero of 600
flyover intervals meet 33.33 ms in either run. The
six-slot run reaches the memory guard at 494.90 MiB after
the complete flyover window. The three-slot run completes
the walk with a 938.07 MiB sampled minimum. See
`leaf-reuse-20261122/forest-display-submission-slots-timing.json`.

Four slots retain 12.59 FPS on the flyover and reach
29.36 FPS during dialogue. The p95 values are 118.61
and 48.80 ms. This run reaches farther than the six-slot
run and still crosses the memory guard at 493.23 MiB
before a complete walking window.

The same capture records 33 remaining program combinations
on the 128×128 target and 55 on the 854×480 target. The
prepared bundles cover those combinations with 38 and 68
original stages respectively. The 38 include 24 new
translations matched against the package or runtime capture.
The groups retain all 3,021 earlier stages and pass SPIR-V
validation. Two small-target recipe runs recorded 46
distinct pipeline states for 27 of the 33 combinations,
using 32 of the 38 stages. Both stopped at the memory
guard during startup. All 46 states subsequently compile
with Vulkan validation active and no errors. The warmed
gameplay run uses 28 of the added stages in 44 pipelines
before another memory spike near present 3,500. The
diagnostic runner checks the same 512 MiB guard on the
tablet every 250 ms, in addition to checking it from the
host.

An isolation trial adds only fragment `89b5b90d99c93d09`
to the 3,021-stage bundle. Both of its recorded pipeline
states execute, and the run reaches present 3,900 with
1,509.77 MiB available at its lowest sample. The other 37
stages together reach the memory guard near present 3,527
with 27 added stages in 42 normal pipelines. The startup
spike persists with that fragment absent. See the
`restoredsmallprobeonly` and `restoredsmallprobewithout`
receipts in `leaf-reuse-20261122/shadow-snapshot-CHECKPOINT.json`.

A smaller increment keeps the verified 3,029-stage walk
bundle and adds 14 original stages. Normal gameplay uses
five of those stages across six successful pipelines, plus
all eight previously verified display stages. All six
pipeline combinations disappear from the previous
128×128 missing-draw list and have successful pipeline
records. The walk reaches present 6,600 with a sampled
minimum of 567.87 MiB. See
`leaf-reuse-20261122/forest-restored-small-increment-comparison.json`.

The completed 3,043-stage walk records 21 remaining
combinations on the 854×480 scene target. All 31
required original stages appear in 30 recorded pipeline
states. All 30 validate on the tablet and all 31 stages
enter successful pipelines in normal replay. That run
reaches the memory guard near present 4,096, before the
first flyover image. A smaller candidate covers 15 of the
21 combinations without adding any new typed texture-pool
stages. See `leaf-reuse-20261122/outdoor-gameplay-restored-walk-main-prewarm/ready.json`.

That 3,068-stage candidate reaches present 6,600 with
all 25 added stages across 23 successful pipelines. It
retains the five previously verified small-target stages
and all eight display stages. Fifteen previous 854×480
failures have successful pipeline receipts. Nine missing
combinations remain in this capture, including three that
did not appear in the prior capture. The patterned cap
and foreground remain visible, and the distant scene still
appears overexposed. The run samples at least 779.65 MiB
available and records 121.50 ms p50 and 146.44 ms p95
in the last 300 presents with diagnostics active. See
`leaf-reuse-20261122/forest-walk-main-ordinary-comparison.json`.

The capture-free 3,068-stage run with three slots completes
the same route with a 615.05 MiB sampled minimum. It averages
9.25 FPS on the flyover, 14.69 FPS in dialogue, and 8.13 FPS
in the late walk. The p95 values are 148.72, 101.52 and
148.27 ms respectively. Zero of the 600 flyover intervals
and 300 walking intervals meet the 33.33 ms budget. See
`leaf-reuse-20261122/timing-outdoor-forest-ground-walk-main-9728-slots3/findings.json`.

The same 3,068-stage build with four slots averages
11.82 FPS on the flyover and 28.09 FPS in dialogue, with
p95 frame times of 127.39 and 52.59 ms. It records zero
of 600 flyover intervals and 257 of 500 dialogue intervals
within 33.33 ms. The allocator, host, starting cache,
save, and inputs match. The four-slot run reaches the
memory guard at 510.87 MiB with no complete late walking
window. See
`leaf-reuse-20261122/timing-outdoor-forest-ground-walk-main-9728-slots4/findings.json`.

The four-slot pipeline-retirement trial releases 246
idle graphics pipelines by present 4,560. The run still
reaches the memory guard near present 4,594 at 511.29 MiB.
It captures the flyover and exits cleanly. The trial shows
that retirement ran, with no verified improvement in
walkthrough headroom. See `forest_walk_main_four_slot_retirement`
in `leaf-reuse-20261122/shadow-snapshot-CHECKPOINT.json`.

The same walkthrough logs one missing vertex and fragment
pair on a draw whose recorded color and depth formats are
109 and 124. Both original package records match the live
keys. The fragment also matches its runtime-captured code
and control bytes. Both translations pass SPIR-V validation
and are ready for a device check. The draw's reported
dimensions are zero, so its actual target is still open.

One separate 128×128 draw matched the original tessellated
mesh `ca5e29acf2872384` and fragment `d2e3a471b2a33958`.
The fragment's 2D and 2D array texture pools translate
through the typed descriptor path. The tablet rejects the
mesh's 40,960-byte output allocation against its 32,768-byte
limit. Packing all 19 fragment-consumed values into five
vectors reduces the allocation to 24,576 bytes and retains
the original mesh position and index stores. Its recorded
state passes Vulkan validation and executes in normal
gameplay. Both runs reach present 4,200. Three matched
room views have median RGB-channel error one. Thin dark
lines vary across the pairs, including 82 newly dark line
pixels at present 3,900, so visual parity remains open.
See `leaf-reuse-20261122/forest-tessellated-model-comparison.json`
and `leaf-reuse-20261122/reproduction/shadow-snapshot/forest-tessellated-model/ready.json`.

The color bundle's replay profile collects 30,045 CPU
instruction samples. The fixed historical occlusion-address
lookup accounts for 5,679 of them. This is separate from the
expandable table for reports in the current submission.
A hash lookup retains the original table's first 4,096
accepted addresses and matches 4,800,512 audited lookups
through present 6,600. The audited image retains Link and
his cap pattern, and the main color pass still loads the
copied depth. See
`leaf-reuse-20261122/exterior-material-clean-window-ground-guest-asyncordereddepthpendingprofilecolor10240/cpu-replay-samples.json`
and `leaf-reuse-20261122/forest-history-audit.png`.

A capture-free comparison keeps both arms on the same host
binary, materials, pipeline cache, save, and input sequence.
The timestamp correction is active in both arms.

| Route segment | Original lookup FPS / p95 | Hash lookup FPS / p95 |
| --- | ---: | ---: |
| Indoor approach | 22.03 / 66.10 ms | 24.56 / 55.86 ms |
| Forest transition | 10.73 / 115.86 ms | 14.72 / 84.49 ms |
| Flyover | 12.30 / 120.69 ms | 16.14 / 87.11 ms |
| Dialogue | 29.60 / 46.58 ms | 29.63 / 46.85 ms |
| Walking | 13.78 / 107.49 ms | Memory guard |

The hash lookup reduces mean flyover frame time by 19.37 ms
in this pair. It reaches the memory guard before the walking
window, leaving that segment without a matched measurement.
Raw intervals and inputs are indexed in
`leaf-reuse-20261122/forest-ground-history-timing.json`.
The standalone and combined report-map patches both pass
`git apply --check` on the working renderer. See
`leaf-reuse-20261122/reproduction/shadow-snapshot/gameplay-counter-history/historical-report-integration.json`.

The added color stages account for 121,777 profiled stage
appearances across the transition and flyover. Two pixel
programs account for 63,773 of those appearances. The
narrower color bundle isolates those two for separate study
and adds 32 original stages covering the other 24 of the
26 traced draws. The counts measure stage use. The GPU cost
of each stage still requires a controlled comparison.

The early-depth trial adds only the SPIR-V
`EarlyFragmentTests` mode to the two frequently used
pixel stages. Seven recorded pipeline states use single
sampling, read-only D32 depth equality, and no stencil.
All seven validate on the tablet. The three normal
flyover screenshots show zero new dark lines in the
aligned regions, with median RGB-channel error of one.
On the matched capture-free flyover, the original
shaders average 12.32 FPS and 121.94 ms p95. Early depth
testing averages 12.58 FPS and 120.61 ms p95, saving
1.66 ms per frame on average. Both runs record zero of
600 intervals within the 33.33 ms budget. See
`leaf-reuse-20261122/forest-early-fragment-comparison.png`
and `leaf-reuse-20261122/forest-restored-early-timing-image896.json`.

An expanded trial applies the same single execution mode
to 13 fragments that meet the recorded state and shader
checks. All 25 matching pipeline states validate and run
in normal gameplay. Paired flyover captures at 4,500,
4,700 and 5,000 show zero new dark lines in 23, 12 and
nine aligned tiles, with median channel errors of one,
one and zero. See
`leaf-reuse-20261122/forest-expanded-early-comparison.json`.

The capture-free pair averages 12.25 FPS with the expanded
set and 12.44 FPS with the original shaders. The p95 is
125.36 versus 122.94 ms. The expanded set remains
experimental. See
`leaf-reuse-20261122/forest-restored-expanded-early-timing-image896.json`.

#### Host waits with the restored forest materials

The 3,021-stage profile attributes nearly all synchronous
host-fence time to the publication point for the foliage
compute's GPU writes. During presents 4,500–4,799 it records
one such wait per frame, averaging 22.21 ms. The duration
includes earlier work on the same GPU queue. Sparse GPU
timestamps show about 28.88 ms of 854×480 graphics work per
sampled frame in the flyover report. The sampled executions
of foliage culling shader `5a2e37058f21c8a5` itself averaged
0.12 ms. The replay's shadow texture word collection
accounts for 2,251 of 22,121 CPU instruction samples.
The Android memory guard stops the profile before the
final walking window. See
`leaf-reuse-20261122/exterior-material-clean-window-ground-guest-asyncordereddepthpendinghistorywaitcolor9984/wait-breakdown.json`
and the adjoining CPU and GPU sample reports.

The outdoor texture-input reuse trial keeps the existing
indoor code path through present 4,369. It matches 24
direct byte and ordered-list checks. By present 6,559 it
logs 2,700 reuses and 15.57 GB of intermediate copies
avoided, and it reaches present 6,600 with five captures.
The control reaches the memory guard after the first two
captures. In the matching flyover view at 4,500, 25
aligned tiles have median channel error one and zero new
dark line pixels. Later views still need a matching
control. See `leaf-reuse-20261122/forest-direct-exterior-comparison.json`.

In the capture-free comparison, reuse averages 11.61 FPS
on the flyover against 12.40 FPS for the original path.
The p95 rises from 122.81 to 127.01 ms. Each arm records
zero of 600 intervals within 33.33 ms. Reuse reaches the
late walking window at 8.26 FPS, where the control reaches
the memory guard before a complete comparison window.
The trial stays experimental. See
`leaf-reuse-20261122/forest-restored-direct-exterior-timing-image896.json`.

#### Foliage draw recorded in a secondary command buffer

At present 4,199, a captured leaf draw writes 42,258 depth
pixels when recorded inline in the affected primary. Its
depth image differs from the clean primary at 45,212 pixels.
An inherited secondary executed from that same affected
primary writes the clean 28,224 pixels and matches all
409,920 `D32` words. A fresh primary executing the
secondary produces the same depth image. Recording the
original inline draw again still produces the original
corruption. See
`leaf-reuse-20261122/leaf-secondary-captured-draw/secondary-findings.json`.

The tablet advertises `VK_KHR_maintenance7`. A private
runtime build enables its mixed inline and secondary feature
for the observed 854×480 depth pass. The first flyover run
records 4,890 selected draws in secondaries through the
last printed receipt. Thirty selected draws use the
dedicated-primary path outside the mixed pass.
Three screenshots complete with zero missed draws. The
Android validation layer was unavailable in that run.
The same-host visual control completes to present 6,600.
The mixed run reaches the memory guard at 449.05 MiB after
the 4,200 and 4,500 screenshots. The first pair has a
median channel error of zero across 37 aligned tiles, with
50 new dark line pixels. The flyover pair has a median
channel error of one and zero new dark line pixels across
20 aligned tiles. The indoor line difference leaves the
full-route mixed variant unverified. An exterior-only
variant retains dedicated recording before present 4,370.
See `leaf-reuse-20261122/forest-mixed-secondary.json`.

#### Forest replay memory census

The 3,068-stage route with four submission slots and the
same 64,201,599-byte Vulkan seed reaches present 4,324 in
the memory census. The guard stops it at 509.50 MiB.
Android reports 443 MiB of GPU memory for the replay at
present 3,273 and 8,149 MiB at present 3,606. Process PSS
over those samples changes from 2,852 to 2,885 MiB.

The replay builds its first raw address table for 3,750
GPU-accessible guest-pool ranges. The table construction
calls `pool_use_locked` for each range to get its Vulkan
device address. This materializes lazy pools as imported
zero-copy buffers even if a particular shader never accesses
their bytes. The subsequent census records 4,899 MiB of
pool buffers against 253 MiB of dedicated and suballocated
images, out of 5,208 MiB of explicit Vulkan memory.
After present 4,200 the census records 5,323 MiB of pool
buffers and 1,788 MiB of image memory. The latter includes
496 MiB reserved for image slabs, 334 MiB occupied.
The Vulkan and Android graphics totals overlap. Attribution
of the remaining difference requires driver accounting.

The first census attempt accidentally put the seed at the
pipeline recipe filename. It loaded zero bytes of Vulkan
cache and stopped near present 3,565. The warm census
verified the intended seed in the renderer's startup log.
Its extra logging and memory sampling can change pacing
and guard timing. See
`renderer-headroom-20261122/four-warm-census/findings.json`.

A capture-free replay lowers the image budget from 1,024
to 896 MiB. It keeps four slots, the same executable,
3,068 shader stages, Vulkan seed, application pool and
scripted inputs. It plays all ten inputs and passes present
6,600 before a graceful exit. The lowest observed Android
MemAvailable is 583.21 MiB. The budget sets the target for
lossless eviction of eligible inactive images. Images still
in use can keep residency above it.

The flyover averages 17.08 FPS with a 74.91 ms p95, the
dialogue averages 29.71 FPS with a 47.76 ms p95, and the
late walk averages 13.13 FPS with an 86.42 ms p95. Zero of
600 flyover intervals and zero of 300 walking intervals
meet 33.33 ms. The 1,024 MiB four-slot archive ends before
a complete walking sample. It averages 11.82 FPS through
the flyover and 28.09 during dialogue. The new replay
starts at 30.9 degrees C, versus 32.9 in the older run,
and the game records different cumulative draw counts.
Repeat the capture-free pair to isolate the timing effect
of the budget. See
`renderer-headroom-20261122/four-budget896/findings.json`.

The keyed GPU profile with three slots reaches present
6,250 before the Android guard at 491.39 MiB. In the
600-present window ending at 4,800, the 24 reported pass
identities account for 16.25 ms per present at 854×480 and
5.18 ms at 128×128. The 854×480 passes whose first shaders
are `02f3286e93dfbe3b` and `774e502511a61a9c` account for
8.42 ms per present within that report. The top-24 reports
give partial totals. The timer samples one CPU thread and
the trace ends before the late-walk window. See
`renderer-headroom-20261122/three-pass-color-profile/findings.json`.

The exterior-only secondary command buffer trial runs the
same 3,068 stages at four slots and the 896 MiB image budget.
Its last reported counter shows 1,309 foliage draws recorded
in secondaries with zero misses across the selected draws.
The present 4,500 image has median channel error one and
zero new dark line pixels in 30 trusted tiles against
the earlier original-path capture. Those captures use
different slot settings and different poses. The guard
stops the variant after present 4,519 at 446.75 MiB, before
it produces a complete flyover timing sample. Keep the
dedicated primary recording for this route. See
`renderer-headroom-20261122/four-mixed-exterior-visual/comparison.json`.

The color capture completes through present 6,600 using two
slots, a 9,472 MiB guest application pool, and a 640 MiB
image-cache target. It records 42 intermediate 854×480
images at present 6,499 and the final viewport at 6,500.
Android MemAvailable stays at or above 854.64 MiB in the
samples. These settings are for diagnostics.

Intermediate capture 40 shows the HDR scene with a finite
maximum of 8.75. Capture 41 bounds that target's values to
0–1 and lifts the shadows across the scene. The final
viewport lifts them further. In the same normalized
distant-path region, median PPM luma is 134 in capture 40,
179 in capture 41, and 217 in the final viewport. The HDR
PPM writer clamps the source values for inspection. The
visual change locates the washed-out appearance before
the final present, during the late scene-color passes.
The shader or input responsible for the excessive
brightening still needs verification. See
`renderer-headroom-20261122/two-9472-alternate-color/scene-color-comparison.png`
and `renderer-headroom-20261122/two-9472-alternate-color/pass-color.json`.

The two recovered stages pass SPIR-V validation. The
3,070-stage alternate bundle preserves the existing 3,068
entries byte for byte. Both stages are absent from successful
pipeline records in the completed color capture. The
previous 0×0 missing-draw entry does not recur in this
run, which uses a different guest pool and slot count.
The completed capture has 27 missing combinations on
128×128 targets and two on 854×480 targets. Confirm the
alternate pair on a replay that exercises its target. See
`renderer-headroom-20261122/two-9472-alternate-color/coverage.json`.

The late CPU and GPU profile completes at the same
two-slot diagnostic settings. The top 24 keyed passes
reported over the 600 presents ending at 6,600 account for
14.41 ms per present on 854×480 targets and 10.86 ms on
128×128 targets. The largest family opens with
`566c7e0c6e8c5dc5` and `e0eb0a0126fac432`, accounting for
6.90 ms per present in that report. A late replay-thread
sample attributes 899 of 5,475 samples to
`shadow_collect_words`. The timestamp sums cover the
reported pass identities and the CPU samples cover one
thread. Both are diagnostic measurements.

The shader trace at the prior color pass's ordinal lands
on a 240×135 attachment at a later present. The pass
ordinal varies with the draw stream. Match the target
image and the ordered shader sequence to identify the
854×480 color operation. See
`renderer-headroom-20261122/two-9472-late-profile/late-profile-summary.json`.

#### Live raw address footprint

Warm pipeline tracing places the first full address
table bind immediately before compute shader
`3a26262eee1427c9` runs with 169 workgroups. The
diagnostic instruments each translated 32-bit physical
load, store, and atomic to mark the selected table
entry. Vulkan readback confirms that the table's
bounds, address deltas and existing flags are unchanged.

The opening dispatch at present 3,500 reads seven of
3,749 advertised ranges, covering 24.55 of 4,898.04 MiB
of addressable pool storage. The later foliage compute
`5a2e37058f21c8a5` touches 13 of 4,535 advertised ranges
at present 4,500, covering 24.71 of 5,323.05 MiB. Seven
ranges are read and six receive stores and atomics.
A second capture at present 4,420 observes the same
range counts and sizes. All 26 raw compute modules
seen in the opening route pass static validation with
the marker transform. Two have live address audits.
See `raw-address-footprint-20261122/CHECKPOINT.json`.

The opening shader has 51 raw helper call sites. A
conservative dependency walk finds that 27 can use
values from an earlier raw load as address inputs.
The runtime must establish that the corresponding
pointer chains stay in scope before it can omit backing
for other ranges.

The isolated compute replay guard now checks
`OpAtomicIAdd` and `OpAtomicUMax` alongside 32-bit
physical loads and stores. It retains each atomic's
scope, memory semantics and return value. On Adreno
840, a fixture updates the final aligned word of a
captured buffer and returns both original values with
zero byte differences. The uncaptured and misaligned
fixtures each report two faults and exit with code 6.
Both live foliage modules also validate with the
guard applied.

Two live attempts to save all backing pools for a
compact replay reach the capture tool's bounded-pool
limit before writing a complete fixture. The capture
collects whole pools from the compute bindings in
addition to the requested observed ranges. A bounded
capture of the used slices, preserving descriptor
aliases, is needed for the byte-for-byte game replay.
The normal renderer still uses the full table. This
work measures addresses and checks replay behavior.

#### Bounded foliage capture and replay

Version 3 of the compute capture rounds requested
buffer slices to descriptor alignment, merges them
within each backing pool, and records the descriptor
aliases against the merged slices. The isolated replay
splits the original raw address ranges at slice
boundaries. Omitted portions remain addressable in the
guest lookup and map outside the replay buffers, so an
unexpected physical access reaches the guard.

The opening foliage dispatch at present 3,501 uses
169 workgroups. Its capture needs 13 slices totaling
24.71 MiB, including eight descriptor aliases. The
original shader replays against these slices on the
tablet with zero byte differences. The address-marking
variant reproduces the exact seven raw-read ranges.
Removing one of those ranges produces 23,040 guard
faults and exit 6. The live opening dispatch changes
no ordinary storage bytes. A separate synthetic
fixture verifies a write through a raw atomic and a
descriptor that shares its backing, with zero byte
differences across both output slices.

The raw address layout kept the same relative offsets
and sizes in both opening captures while its table
indices changed. The capture uses a unique layout
match with a size check for each range. The sliced
replay is a diagnostic and does not change live
allocation or frame timing. See
`bounded-foliage-replay-20261122/CHECKPOINT.json`.

The movement dispatch at present 4,500 captures 20
slices totaling 24.89 MiB and nine descriptor aliases.
Both independent guarded replays complete with zero
address faults. Their exact byte order differs in ten
atomic append queues. Comparing each queue separately
reproduces all 5,466 records across 11 queues, including
the full 48-byte instance records and their
multiplicities. All other output bytes match. A
one-byte mutation inside an instance record fails the
comparison.

A uniform-only slice changed between the live pre- and
post-dispatch readbacks. Its two aliases are uniform
descriptors, the physical-access audit reports no use
of that range, and both replays preserve its exact
input bytes. Version 3 now records these slices as
inputs and checks the replay against their pre-dispatch
bytes. Slices selected for raw access or shared with a
storage descriptor retain output checks.

#### Discovering foliage backing on replay

Starting with descriptor aliases alone, the opening
capture reports two waves of missing reads before
reaching byte-exact output with 24.71 MiB of backing.
The movement capture reports three waves, including
six write and atomic ranges, before reaching 24.89 MiB.
Faulting attempts publish no output, and each retry
starts from the original inputs. The movement result
matches all 5,466 records across 11 queues.

The seven opening read ranges have a unique match by
relative offset and size in the movement capture's
full address table. Seeding that match reduces the
movement discovery from four dispatches to two. The
first dispatch reports the six write ranges and the
second completes without address faults. An independent
replay with row marking removed verifies the result.
See `guarded-backing-retry-20261122/CHECKPOINT.json`.

In two warmed opening runs, marking only missing rows
using an immutable flag takes 0.216–0.221 ms of GPU time
per dispatch. Marking every accessed row takes
0.411–0.416 ms. The guard without row marking takes
0.159–0.161 ms. These timings cover one isolated
dispatch and its completion barrier. Live use would
require isolating writable outputs through validation
and handling the other raw-memory programs on the route.

#### GPU publication of staged foliage writes

The movement replay stages ten writable ranges totaling
316 KiB. The other captured pools remain shared for
reads. The GPU uses a sticky fault flag to decide
whether to copy the staged bytes into the canonical
buffers. A later command reads those destinations in
the same submission.

With one raw-write range withheld, the dispatch reports
316 faults and changes six private ranges. The consumer
sees the original bytes in all canonical destinations.
With the range restored, retry from the same canonical
buffers matches all 5,466 records across the 11 queues.
The Android hardware-buffer test also suppresses
publication when a write permission is revoked. A
write to an actual shared read-only range rejects the
whole dispatch and emits no result files.

Over 45 warmed samples per allocation path, median
staging takes about 0.028 ms and GPU publication takes
about 0.012 ms. The guarded shader takes about 0.56 ms.
The capture includes buffer descriptors only. These
measurements cover the isolated dispatch without host
waits or downstream rendering. See
`foliage-gpu-publication-20261122/CHECKPOINT.json`.

#### Live raw-memory costs on the saved route

The instrumented benchmark build reaches present 6,616
with the original shader bundle and saved route. It
records 67,913 raw compute dispatches across 26 shader
keys. The two keys with bounded replays account for
3,015 dispatches. Raw descriptors also occur in vertex,
fragment and mesh stages. Reducing residency across the
route therefore requires broader coverage.

The movement key `5a2e37058f21c8a5` triggers 3,002 of
3,021 raw-write synchronization calls. Every measured
raw-write synchronization has a coherent map. In the
300 late-walk frames, this key triggers one host wait
per frame averaging 23.41 ms. The wait includes queued
GPU work. Measuring the overlap requires tracking when
the next CPU consumer reads the output. Late-walk map
generation stays the same across 599 of 600 address
table rebuilds, which average 1.18 ms per frame in total.

The replay probe can now reuse sampled image inputs
across attempts. A tablet fixture with a real sampled
image verifies rejection and byte-exact publication on
retry. The other two raw-write shader keys on the route,
`9bdbca01d3ee6022` and `a039399e6336de1b`, use sampled
images and pass static guard validation. Their gameplay
dispatches still need live captures.
`live-raw-profile-20261122/CHECKPOINT.json` records the
route, profiler timings and fixture results.

#### Moving the live foliage wait past its barrier

The movement dispatch records a GPU barrier followed by
a program bind on every observed flyover frame. The bind
can access guest memory during shader key resolution.
The private trial moves the existing wait past the barrier
and completes it before that bind.

The matched three-slot, 768 MiB image-budget runs record
600 movement waits each. The candidate logs 532 explicit
deferrals in the flyover before its buffered trace ends.
Across 589 timed flyover presents, the control averages
8.71 FPS and the candidate averages 8.70 FPS. The two
paired scenes retain the same main composition, with
different moving leaves and mean absolute RGB-channel
errors of 2.40 and 2.50. The control crosses the unchanged
memory guard after the flyover. The original wait remains
in use. See `foliage-wait-boundary-20261123/CHECKPOINT.json`.

#### Late-walk scene cost and shadow texture scan

A fresh capture-free run with four frames in flight and
an 896 MiB image budget averages 10.68 FPS over presents
6,300–6,599. The 95th percentile frame time is 115.20 ms.
The earlier 13.13 FPS result did not repeat with the same
host, shader bundle, cache seed and input sequence. Both
four-slot profiling trials reached the memory guard
before the late walk.

With two frames in flight and a 640 MiB image budget,
recorded GPU pass and compute intervals total 47.12 ms
per frame. The 854×480 graphics passes account for
22.12 ms, including 8.79 ms in the largest pass family,
identified by vertex shader `02f3286e93dfbe3b` and
fragment shader `774e502511a61a9c`. Shadow texture word
collection accounts for 863 of 7,238 replay-thread CPU
samples in the control profile.

The first SIMD trial falls back to the original scan on
all 2,000 logged calls. The streaming trial skips adjacent
repeats in place and handles all 2,000 logged calls, with
48 exact ordered-output checks on the device after the
timing window. The matched profiled run averages 8.14 FPS
against 7.92 FPS for the original scan. The 95th percentile
frame time drops from 157.13 to 151.67 ms. Two paired
screenshots retain the visible scene and show animation
differences. The trial remains separate from the default
renderer. See `late-scene-cost-20261123/CHECKPOINT.json`.

## Follow-up 2026-11-23: the private benchmark host's fixes in the repo

The benchmark host `9263d059` was a private build: its leaf isolation, report maps, image pages, image retirement, host-sync fence,
CPU shadow snapshot, typed shadow pools and memory budget lived only in the external work folder. All of them are now in the core
(quick tasks 261123-1x3 and 261123-f8s); this profile carries the game's part:
- `android.tsv`: `DM_VK_ISOLATE_MESH` (the leaf prepass `d98076e4…/31939e82…` and eight forest meshes) and `DM_APP_POOL_MIB=9728`;
- `game.tsv`: `mem_map_limit on`.

On the TB323FU, with the same save route, keys, bundle `06217fe1` and seed cache, at 3 slots and 768 MiB images:
- A repo-built host now draws the forest as the private host does. The frame-difference mean is 1.7-2.0 against 1.5-1.8 between two
  private runs, with the same foliage-edge and falling-leaf differences. Before, it drew black silhouettes and streaks.
- Frame rates match the adjacent private run within its own spread:

  | Segment | Repo host (fps) | Private host (fps) |
  |---|---|---|
  | Indoor approach | 13.2 / 13.8 | 14.1 (16.3 in another run) |
  | Transition | 7.8 / 7.8 | 7.8 |
  | Flyover | 9.1 / 9.0 | 9.0 |
  | Dialogue | 14.8 | 14.8 |
  | Late walk | 9.0 | 8.2 |

  The second repo run met the guard at present 5387, as back-to-back private runs did earlier in the day.

- Without `mem_map_limit` the repo host held 300-480 MiB more and met the 512 MiB guard at present 4634.

The outdoor isolation now applies from the start, not from present 4370; those meshes are first drawn around present 4500. Still not
in the repo: the benchmark's `DM_VK_CSKIP` list (ten compute programs skipped since 2026-11-14) and its mimalloc preload. Evidence:
`replay-cost-20261123/CHECKPOINT.json` in the game work folder.

## Follow-up 2026-11-23: gameplay benchmark, GPU step costs, black bands in the forest

Evidence: `gpu-bench-20261123/CHECKPOINT.json` in the game work folder (`bench.sh`: the app route, then a stick-and-camera roam
over presents 6700-9000; `report.py`, `black.py`). Test app `test-20261123` on the TB323FU, six slots unless noted.

- **The forest is GPU-bound at 12-14 fps.** The GPU timestamp span equals the frame time (67-83 ms); the replay thread uses about a
  quarter of one prime core. Route segments repeat within 2% run to run; the roam's path differs, its whole-run fps by up to 8%.
- **GPU time per roam frame** (`DM_VK_PASS_TIMES=1 DM_VK_PASS_KEYS=600`, 50-54 ms in timed steps of a 65-73 ms span):
  854x480 passes 26-29 ms (37 passes; one full-screen draw `fed302d791a4ba43/0fb4823639295a2d` alone 10-12 ms), 128x128 passes
  11 ms (2.7 passes of about 29 draws, 4.3 ms each), about 108 compute dispatches 10 ms, everything else about 3 ms.
- **No gain beyond noise** from `DM_VK_ISOLATE_MESH` unset or `DM_VK_MESH_INDIRECT_BATCH=1` (both within 2%).
- **Black bands and wedges** (the player's "black elongated triangles every second or two"): a frame shot every 12 presents of the
  roam, counted as frames with 2% or more near-black, leaving out the presents that are dark in every run (6820, 7720, 7732,
  7972, 8140, 8152: see the last point). A pass dump of one (present 7292) shows a sloped triangle written across the
  band into the scene depth (0.77-0.98 over a scene at 0.98) by the pass that goes on after the isolated mesh draws, and no colour
  there afterwards. That pass draws 48 foliage strips (indexed strips with restart, 16-bit indices; vertex shaders
  `77911cd343997d74`, `2c6f87fe1ff4e3a6`, `fb4e8ec76e926560`, `ba8b45a066298f0e`; fragment `e55bcc53f003046a`, `18cd84a43a27b8b0`).

  | Run | Frames with random bands |
  |---|---|
  | Profile settings, six slots | 9 of 192 |
  | All twelve mesh shaders isolated | 8 of 166 |
  | Leaf prepass mesh draw skipped | 14 of 192 |
  | Eight forest mesh draws skipped | 10 of 144 |
  | The four strip vertex shaders skipped | 0 of 192 |
  | Five slots | 5 of 157 |
  | Four slots | 12 of 147 |
  | Three slots | 0 of 192 |

  `android.tsv` now sets `DM_VK_INFLIGHT=3` (about 10% slower: roam 13.3 -> 11.6 fps, late walk 13.0 -> 11.6). What the strips read
  that changes while the CPU is a frame ahead is open; a cure that keeps six slots would win that 10% back.
  `DM_NVN_ACQ_NOW=1` is not one: the game stayed in its menus with it.
- **Still wrong at three slots:** whole leaves drawn black at the same places in every run (presents 7720, 7972, 8140 of the
  roam), leaf-shaped, not triangles. Not traced; each run logs 256 shaders missing from the bundle (the logger's limit) and skips
  136-176 draws a frame for them, and one mesh draw a frame (`65a079a285d693a0`) is rejected.

## Follow-up 2026-11-23: why six slots draw the black bands

Looking for a cure that keeps six slots (quick task 261123-oum). None found; three slots stay. Evidence in the same
`gpu-bench-20261123/CHECKPOINT.json`.

- **The strips are terrain patches.** A static grid (8-byte vertices, two index sets of 2,814 and 702 with restart) whose vertex
  shader places each patch from per-draw constants and lifts it by a 260x260 R32F height texture. Index data, vertex data and the
  height textures did not change over 84 logged frames (`DM_VK_UBO_LOG`).
- **The game rewrites what queued draws read.** `DM_VK_X_RACEWATCH=1` (new) hashes each range a draw reads in place at replay, at
  the commit and when the GPU has finished: at six slots 20,574 of 1,119,301 constant ranges and 3,105 of 177,575 storage ranges
  changed, 18,935 and 3,055 of them while the submit call was still being replayed; no vertex stream or index data changed.
- **The game's own frame order.** `DM_NVN_SEQ`: each frame one thread submits the scene while another waits for the previous
  frame's end-of-frame fence and then updates in place. With six slots the scene of frame N is replayed and queued while the GPU
  is still on frame N-1, so the update lands between passes of frame N; a terrain patch's depth pre-pass and colour pass then
  disagree about its placement, and the depth stays without colour. With three slots the scene submit waits for all of frame N-1.
- **Tried at six slots, bands still there:**

  | Run | Frames with random bands |
  |---|---|
  | `DM_VK_UBO_SNAP=1`, constant buffers copied at replay (slow first version, 10% fewer fps) | 6 and 3 of 192 |
  | `DM_VK_UBO_SNAP=1`, constant and read-only storage buffers, cheap (fps as without) | 15 of 192 |
  | `DM_VK_B2T_SNAP=1` | 12 of 192 |
  | No image budget (memory guard at present 7774) | 2 of 93 |
  | Validation layer to present 6916 | no lifetime or synchronization message |

  The first snapshot build's lower counts came with its slower replay, not from the copies: the cheap build has the full rate.
  `DM_NVN_ACQ_NOW=1` left the game in its menus.
- **Open:** a pipeline that replays a whole frame from copies before the game's update thread is let go would keep six slots'
  overlap; it needs more than six slots and the copies above. Until then three slots are the game's own order, at about 10%.

## Internal render scale on 1.1.1

Rebuild the host and rewrite `main` to use `DM_RENDER_SCALE` (`0.5` to `1.0`, default `1.0`). On Android, set it in the
app's external `files/env.txt` and restart the app. The Apple launcher offers **Render scale** for a rewritten build.
`main+0x31d3ff0` multiplies the game's scene scale after it has selected and clamped it, before rounding the view dimensions.
The game still chooses its base scene scale and sizes its targets. The setting applies to the 3D scene before compositing the HUD
and the game keeps its own frame pacing.

The November 25 Android runs used the same test app, rewritten `main`, seed cache, save, input script and three submission
slots on the Lenovo TB323FU. All four completed the 2,300-frame forest roam with a 1920×1080 game output crop.

| Render scale | Scene target | Mean FPS | p95 frame time | Mean GPU time | Battery at start |
| --- | --- | --- | --- | --- | --- |
| `1.0` (first control) | 854×480 | 11.48 | 125.7 ms | 79.6 ms | 29.3 °C |
| `1.0` (repeat control) | 854×480 | 11.42 | 125.5 ms | 79.4 ms | 31.9 °C |
| `0.75` | 640×360 | 11.72 | 124.6 ms | 77.8 ms | 25.1 °C |
| `0.50` | 640×360 | 11.82 | 123.5 ms | 77.1 ms | 33.1 °C |

Both reduced settings reached the same scene size on this route, about 44% fewer pixels than the controls. The 50% run gained
0.40 FPS over the warmer control. The foliage pass took 9.5 ms per frame in both runs and the timed 128×128 passes took
11.9 ms per frame. Five paired captures for each reduced setting retained the forest scene and HUD. Timings, logs and the
capture comparisons are in `render-scale-20261125/` in the game work folder.

## Foliage and 128×128 pass profiling

On November 25 a temporary headless Vulkan host replayed the saved route on the TB323FU, then held the forest camera
still from present 6,650. Three rounds alternated 60-present controls with diagnostic scissor and draw-omission windows.
The timing comparison uses the last 50 presents of each window and brackets each variant with normal rendering. A
1×1 scissor limits raster coverage while keeping the original draw, program, attachments and bindings. The omission
variants keep pass setup and omit only the selected Vulkan draw commands.

| Diagnostic change | Targeted GPU time per frame | Change in whole frame time |
| --- | --- | --- |
| Foliage draw with a 1×1 scissor | 7.37 → 7.35 ms | +1.63 ms |
| Foliage draw omitted | 7.40 → <0.01 ms | −3.64 ms |
| 128×128 draws with a 1×1 scissor | 9.67 → 0.62 ms | +8.26 ms |
| Two 128×128 mesh programs omitted | 9.65 → 6.42 ms | +0.43 ms |
| All 128×128 draws omitted | 9.56 → 0.01 ms | +6.55 ms |

The foliage pass is one indirect mesh draw (`fed302d791a4ba43` / `0fb4823639295a2d`) with no task shader. Its time follows
the draw even when the scissor eliminates almost all visible coverage. The 128×128 passes are sensitive to coverage,
and the two mesh programs that open their expensive groups account for only part of their time. Of 289 recorded
128×128 draw submissions across four control frames, 11 were mesh draws. Scissoring or omitting the 128×128 draws also
increased time elsewhere in the frame. Timings, shader identities, the temporary patch and captures are in
`pass-work-20261125/` in the game work folder.

### Foliage workgroups and the gap after the 128×128 passes

A second stationary replay used three rounds of bracketed 60-present windows. A private indirect converter left the
game's count and first-group snapshot intact and capped only the count submitted to Vulkan. All 1,140 recorded
draw counts matched the scheduled ratio, rounded up. The table reports the median of the three bracketed comparisons.

| Foliage workgroups | Submitted groups | GPU time per timed draw | Whole-frame change |
| --- | --- | --- | --- |
| 100% control | 491 | 8.1 ms | — |
| 50% cap | 246 | 3.89 ms | −2.43 ms |
| 25% cap | 123 | 2.17 ms | −4.55 ms |

The draw's GPU time scales with the workgroup count. Both caps leave visibly dark patches where foliage coverage is
missing, so the counts serve as diagnostic controls. The full-count control after the sweep renders the foliage again.

The 128×128 scissor repeated the earlier result. Targeted GPU time fell from 9.17 to 0.56 ms per frame while the
whole frame took 7.19 ms longer. In a separate timestamp sample of frames containing the costly model passes, the
intervals between timed steps within submissions grew by 8.89 ms. The largest increase was 7.32 ms between a
1000×1000 foliage pass (`fed013936b4efa76` / `6b46e9cf38759e1c`) and a zero-draw 854×480 pass in the same submission.
Later timed graphics work grew by 2.11 ms and replay-thread waits for reusable submission slots grew by 1.77 ms.
Waits and GPU intervals can overlap. See `pass-sweep-20261125/` in the game work folder for the trace, report and
captures, and the next section for the command boundary.

### Early Vulkan submissions and the gap between passes

On November 26 the same stationary route alternated four cases across 60-present blocks. It kept ordinary command
buffer cuts in all cases, and varied whether the renderer sent the finished parts early or held them for the final
submit. Each schedule was tested with normal rendering and with the 128×128 scissor. Foliage used the full count.

All 72 traced transitions from the last 1000×1000 foliage pass to the zero-draw 854×480 pass crossed a command
buffer cut. In this replay the last foliage pass had 135 draws and began with `e7088344596a80aa` /
`b2bc05744cbb9550`. With ordinary parts sent early, the gap averaged 6.79 ms at full coverage and 13.95 ms with
the 1×1 scissor. The timestamps immediately around the cut account for nearly the entire interval. With the parts
submitted together, that gap averaged about 0.009 ms in both cases. It includes the interval between separate
Vulkan submissions in the early mode, so attributing it to GPU work inside either render pass would overstate
their cost.

Holding the parts increased whole-frame time with normal rendering from 75.4 to 87.5 ms in the first run and
from 76.8 to 92.2 ms in the traced repeat, despite shortening the timed GPU span. These are means across the
matching blocks, excluding the first 10 presents and the screenshot windows. The trace and frame results support
keeping early submission for this route. See `pass-boundary-20261126/trace/boundary-report.json` in the game work
folder. The first run retained frame timings and screenshots but ended before the diagnostic timestamp dump.

### Conservative foliage clip test

Two existing 103-workgroup captures were checked against the four homogeneous viewport side planes. The isolated
native color replay has 6,520 triangles, of which 113 lie wholly outside. The live depth export from present 4,199
has 6,521 triangles, of which 110 lie wholly outside. Every workgroup in both captures has at least one triangle
that survives side-plane clipping.

The full-count color draw at present 7,195 submitted 491 groups. A guarded compute replay of the same translated
mesh body identified out-of-range input reads in 26 groups. The other 465 groups produced 19,804 triangles with
finite referenced positions and valid indices. Of those triangles, 173 lie wholly outside, and every verified
group has at least 18 triangles that survive side-plane clipping. Even if all 26 unresolved groups lie outside,
side-plane culling can remove at most 5.3% of the workgroups in this draw. Depth, face culling, alpha and occlusion
can still affect coverage. The captures and replay are in `pass-boundary-20261126/` in the game work folder, with
per-group evidence in `nxhost-oot-foliage-frustum.json`.

## Hexagon NPU reconstruction experiment (2026-12-18)

The [cross-game upscaling pipeline](../../../docs/UPSCALING_PIPELINE.md) uses this experiment as its reference for Switch and Switch 2 discovery, compatibility, backend selection and validation.

The Legion Y700 TB323FU (SM8850P, Adreno 840, Hexagon V81, Android 16)
ran a standalone Vulkan and QNN/HTP reconstruction probe using the
captured 854×480 RGB9E5 input of NDSR shader `7c511cc23ff85d14`.
QuickSRNetSmall's 2× model produces a 1708×960 perceptual image, which
a Vulkan compute pass resizes to 1920×1080 and squares before storing
packed linear R11G11B10. ORT 1.29.0 and QNN 2.51.0 select the HTP
backend with CPU fallback disabled. Warm measurements take ten warmups
and 60 iterations on each captured frame.

| Forest reconstruction | Median duration | Boundary |
| --- | ---: | --- |
| Original NDSR | 6.06 ms | GPU dispatch, December 10 |
| FSR 1 FP16 EASU + RCAS | 0.68 ms | GPU dispatch, December 10 |
| QuickSRNetSmall QAT uint8 NHWC, staged | 2.29 ms | GPU–NPU–GPU, copies and fences |
| QuickSRNetSmall QAT uint8 NHWC, direct DMA-BUF | 1.71 ms | GPU–NPU–GPU, shared tensors and fences |
| QuickSRNetSmall float32 NHWC, staged | 4.09 ms | GPU–NPU–GPU, copies and fences |

With the quantized model, the native NHWC shared-memory allocator
measured 0.734 ms median inference alone over 500 samples. Vulkan's
storage buffer memory requirements initially exceeded the size of
QNN's RPCMEM allocations. Adding 64 KiB of backing storage to each
allocation without changing the tensor shape allowed the renderer to
import duplicated DMA-BUF fds with the compatible device-local memory
type. Explicit external queue ownership transfers and completion fences
order Vulkan and HTP accesses. In the same session the staged path
took 2.059 ms p50 / 2.528 ms p95 and the direct path took 1.707 ms
p50 / 1.871 ms p95. The input tensor matched the CPU reference byte for
byte, and the direct neural output matched the staged control after
poisoning the allocations and across seven alternating forest and
house captures. The final packed forest image was byte-identical to
the earlier staged result.

Image quality is measured against the original NDSR output using
mean absolute RGB channel error on an 8-bit sRGB scale.

| Replacement | Forest | Link's house |
| --- | ---: | ---: |
| FSR 1 FP16 EASU + RCAS | 0.995 | 0.031 |
| QuickSRNetSmall QAT uint8 | 1.244 | 0.191 |
| QuickSRNetSmall float32, HTP FP16 execution | 1.052 | 0.033 |

The floating-point model preserves substantially more dark-room detail.
The original NDSR shader also has a recoverable neural weight block:
24 FP16 16×16 matrices (6,144 coefficients), used in six groups of
32 HMMA calls. The spatial tap mapping, intermediate FP16 rounding
and final learned residual need to be recovered and verified before
offloading the original reconstruction faithfully.

All measurements are isolated saved-frame experiments. Gameplay frame
rate, memory contention and power with the NPU active remain open.
The probe sources, model conversion scripts, profile logs, comparison
images and direct-import verification are in
`npu-sr-20261218/` in the game work folder. Probe APKs and app-private
data were verified on the adopted microSD volume, and all model inputs,
outputs and logs were on the portable microSD volume.

### Live Vulkan/NPU dispatch and forest A/B/C (2026-12-18)

The Android host now offers the experimental environment setting
`DM_OOT_UPSCALE=ndsr|npu|fsr|cycle`. The alternate dispatch checks the
original NDSR shader key, 43×24×1 grid, descriptor ABI and actual
single-level packed image views before it selects a replacement.
The NPU backend imports shared DMA-BUF tensors and supports the
tested uint8 and float32 NHWC 2× models. It uses an optional
`libdmnpu.so` runtime (`DM_VK_NPU_LIB`, `DM_VK_NPU_LIBDIR`,
`DM_VK_NPU_MODEL`). A failed initialization or infer leaves the original
dispatch available. `DM_VK_NPU_ASYNC_PACK=1` orders output packing
with the remaining guest commands; `DM_VK_NPU_COPY=1` uses staging.
The FSR test supplies the validated SPIR-V override through
`DM_VK_SPV_DIR`. The regular Android build has no QNN dependency.

A first live run exposed a vendor FastRPC abort: its pipe was opened
after 16,904 descriptors had accumulated, outside Android's 1,024
descriptor `FD_SET` range. The stack ends at
`__FD_SET_chk` → `libcdsprpc.so+0x8443c`; the vendor library creates
the pipe at offset 0x8425c and starts a listener which calls
`select()`. The renderer now prewarms the runtime and model before
guest GPU allocations and declines late initialization. In the
successful replay the prewarm began with nine FDs and ended with
36 (RPC tensor FDs 29 and 31).

The same-session headless gameplay replay `forest-early03` on the
TB323FU reached present 8054 and exited with status 0. After the known
forest route it held Link and the camera still. Four rounds of
120-present NDSR/NPU/FSR blocks over presents 6600–8039 all logged
120 actual selected calls per block. The middle 90 frames per block
give 360 measured frames for each mode.

| Mode | Mean rendered FPS | Frame p50 | Frame p95 | Mean GPU timestamp span |
| --- | ---: | ---: | ---: | ---: |
| NDSR | 15.98 | 56.62 ms | 65.09 ms | 56.79 ms |
| NPU uint8 NHWC, direct DMA-BUF | 16.50 | 53.51 ms | 61.48 ms | 52.48 ms |
| FSR 1 FP16 EASU + RCAS | 19.39 | 51.19 ms | 60.22 ms | 50.89 ms |

The four sampled forest NPU inferences take 0.981–1.034 ms. The input
fence's median wait is 38.48 ms across those samples, including
prior guest GPU work, so a faster reconstruction alone yields a modest
whole-frame gain. The four paired scene images for each mode retain
Link, the forest and the HUD. The replay logs 1,384 actual NPU
dispatches and the battery temperature during the stationary range is
37.5–38.1 °C. The headless test measures rendered cadence; display
presentation, sustained power and live camera-motion comparisons
remain open.

The separate headless executable in the test APK uses a disposable
portable save directory because exFAT lacks the atomic save exchange
needed by the normal app. The test-only save commit change lives in
the external test-source clone. The installed executable and runtime
were verified on adopted microSD; all headless game data and logs are
on the portable microSD. Reproducible sources, test APK, per-frame
timings, mode logs and comparisons are in `npu-live-20261218/` in the
game work folder.

### Interactive launch retry (2026-12-18)

After Stellar Blade was closed, the installed November 23 APK exited with
status 134 while trying to open `mods/main.fixups.tsv` under the primary
external directory. That APK predates the December 4 portable-volume
discovery change (`3126378d`). Both microSD volumes were mounted and the
complete portable data pack was present. The December 18 production
`libdmhost.so` from the live experiment was repackaged under the existing
`org.nx2a.ocarinaoftime` identity and signing key, version code 2, then
updated in place on the adopted volume with `adb install -r --force-uuid`.
The launch log confirms the portable `RomFS.img`, shader bundle and
adopted private save path. Cold startup spent nearly two minutes loading
and preparing file-backed CPU pools. The opening scene then advanced
past 600 presents with audio and the controller overlay. The frame-600
window measured approximately 80.4 ms median rendered frame time; this
was the normal original reconstruction path. The game remained open after
verification. APK, launch logs and screen captures are in
`interactive-retry-20261218/` in the game work folder.

### Interactive NPU comparison and Kokiri Forest save (2026-12-18)

The original interactive process finished decoding the 9,254-picture
intro, reached the vicinity of present 14,400, then aborted with a
Scudo internal mapping failure while Adreno compiled mesh shader
`73dc0b90c4082e43`. The private save log only showed one commit before
the failure. The legitimate archived Link's house checkpoint from the
earlier gameplay replay was therefore used to seed the isolated
`org.nx2a.ocarinaoftime.nputest/.NpuActivity`. The four seed-file SHA-256
hashes matched the host archive. The test app cloned that seed into
`files/save-live1218a` on adopted microSD. The 26.31 GB RomFS image,
288.52 MB shader bundle, model, cache and captures are on portable
microSD. The original app's data and save remain separate.

The interactive Activity prewarmed QNN with 147 open descriptors and
completed with 172 (tensor fds 165 and 167). The direct DMA-BUF path
initialized successfully. The route reloaded the save, exited Link's
house, and reached the stationary Kokiri Forest walkway past present
6600. Two rounds of 20-second SurfaceFlinger timestamp windows, in
NDSR/NPU/FSR and FSR/NPU/NDSR order, measured the same view on the
120 Hz display with `DM_VK_INFLIGHT=3` and 128 draws per command buffer.
All six windows have complete actual-dispatch coverage and zero
fallbacks.

| Reconstruction | Displayed FPS | Rendered FPS | Display p50 | Display p95 | Display p99 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Original NDSR | 12.20 | 12.22 | 75.00 ms | 108.34 ms | 141.67 ms |
| Snapdragon NPU, direct DMA-BUF | 13.61 | 13.61 | 66.67 ms | 100.01 ms | 125.01 ms |
| FSR 1 FP16 EASU + RCAS | 14.02 | 14.01 | 66.67 ms | 108.34 ms | 158.34 ms |

The NPU increased displayed FPS by 11.6% and FSR by 14.9% in this
interactive comparison. The NPU had the shortest measured p95 and p99
display intervals. The matched screenshots retain Link, scene composition
and HUD, with animation differences and the existing bright lighting
defect shared by all three modes. These are visual scene checks, without
a pixel-identical live quality or sustained power comparison. The battery
was full and USB-connected, so its current readings do not establish
device power. Battery temperature rose from 32.1 to 33.7 °C across the
measured session.

The early-submit tuning trial used `DM_VK_CB_DRAWS=64,128,256,128` with
NPU output packing already ordered asynchronously. The respective
20-second displayed FPS values were 13.30, 12.88, 13.08 and 14.22.
Short per-dispatch diagnostic windows measured input-wait medians of
47.92, 48.66 and 45.84 ms for 64, 128 and 256 draws. Corresponding
inference medians were 0.993, 0.989 and 1.001 ms. The whole-frame results
do not establish a repeatable gain from changing 128. Retain that
setting and three inflight slots for this title. This experiment also
shows why reducing a fence timing in isolation is insufficient; the
input wait includes work that ordinary NVN synchronization would
otherwise wait for later. The headless comparison had median ordinary
`@sync_ms` of 39.62 ms (NDSR) and 2.67 ms (NPU).

After the comparison, the game was saved through its System → Save
screen at Kokiri Forest. Two additional atomic save commits (#2 and
#3) succeeded in the adopted `files/save-live1218a` slot. This is a
new interactive checkpoint, independent of the archived Link's house
seed. To reuse it, launch the test Activity with the same slot name:

```sh
adb shell am start -n org.nx2a.ocarinaoftime.nputest/.NpuActivity --es bench_slot live1218a
```

The test app's installed `env.txt` now selects NPU and manual input.
The original matched route configuration, test scripts, SurfaceFlinger
timestamps, renderer TSV, actual dispatch logs, save confirmations,
analysis and comparison images are archived under
`interactive-npu-20261218/` in the game work folder. The corresponding
device captures are in portable `Documents/nxhost/Ocarina-NPU-interactive-2026-12-18/`.

### Automatic reconstruction selection and next GPU bottlenecks (2026-12-18)

An offline hybrid experiment reused the actual saved 1708×960 neural
tensors and packed FSR/NDSR image captures. RCAS sharpened the bilinearly
resized perceptual neural output before squaring into linear color. The
CPU reference used explicit division and clamped boundaries. All four
nonzero sharpening strengths increased sRGB mean absolute error against
NDSR in both captured scenes and both tensor precisions. Blending 25%,
50% and 75% FSR EASU with the neural reconstruction also failed to beat
EASU alone on either capture. At 75% FSR and 25% float-model output the
forest MAE was 0.843 and the house MAE 0.0297, compared with 0.796 and
0.0291 for the actual EASU GPU outputs. The synthetic comparisons
do not measure GPU latency. The current pair of complete upscalers
therefore has no measured reason to reconstruct the same frame twice.

The renderer now supports `DM_OOT_UPSCALE=auto` and
`DM_OOT_UPSCALE_PREFER=fsr|npu`. The default preference is FSR. The
ordered plan tries the preferred alternative, the other alternative,
and the original shader, in that order, after the existing exact
dispatch and image-view guard. Explicit modes and the three-way
diagnostic cycle retain their behavior. Pipeline variants use distinct
cache keys. Actual mode selection and completed calls remain logged.
An unavailable NPU model intentionally tested with NPU preferred
produced at least 360 consecutive FSR dispatches. With an intentionally
absent FSR override and FSR preferred, the NPU produced at least 240
successful dispatches. The latter initially used staged tensors because
the new `auto` mode had been omitted from Vulkan's external-memory
extension selection. A shared `vk_npu_mode_requested()` condition now
drives extension enablement and early FastRPC prewarm; the corrected
APK verified direct DMA-BUF import again. All fallback tests were run
with separate adopted save slots.

The updated test app uses the previously validated unsharpened FP16
FSR EASU override (`fsr-easu/7c511cc23ff85d14.spv`, SHA-256
`e3170d0dc0519c3b3770924d560513f39d8c31a5f64ed5f1ec13f1be3faa7128`).
In one stationary forest run, live `auto` preference changes selected
FSR at 14.32 displayed FPS and direct NPU at 14.61 FPS in adjacent
20-second windows. Both delivered 100.01 ms p95 displayed intervals.
These short windows are not an independent repeat of the earlier
two-round FSR+RCAS baseline. They validate selectable auto preferences
and the EASU path. The Vulkan host and signed SDK package were rebuilt;
the host tests passed 38 of 46, with eight offline-translator skips.

With `DM_VK_PASS_TIMES=1 DM_VK_PASS_KEYS=60 DM_VK_PASS_STRIDE=4`,
the house report ending at frame 4800 sampled 34,400 of 137,612
steps. The summed positional timing averages were 39.48 ms. In the
stationary forest, the two complete 600-present reports ending at
9600 and 10200 sampled approximately one quarter of steps. Multiplying
the sampled identity totals by four and dividing by 600 gives these
approximate per-frame contributions. Query intervals may include
dependencies and must not be added to independent host wait timings.

| Forest pass family | Estimated GPU ms/frame, two windows |
| --- | ---: |
| 854×480 model pass `ab5204b877414894/a1a56cf6d62ae798` (about 439 draws) | 17.37 / 17.78 |
| 854×480 foliage mesh pair `fed302d791a4ba43/0fb4823639295a2d` | 11.86 / 10.28 |
| 128×128 graphics (principally environment faces) | 10.98 / 12.50 |
| Forest leaf-effect compute `50d3050cfa7cded5` | 5.02 / 5.26 |
| Compute `9e6b00b050e30801` | 2.29 / 2.11 |
| FSR EASU reconstruction `7c511cc23ff85d14` | about 0.56 per dispatch |

The model pass is now a major optimization target. A one-frame
geometry census in a second forest
view captured 2,022 of 2,098 replay draws, across 161 passes, without
truncation or GPU readback. Pass 119 starts with the same model shader
pair and has 674 direct indexed draws, 68 shader pairs and 685,002
indices. It is a different shader sequence from the 439-draw timing
window (`544fd3b403edd829` versus `ffd91346676b8305`). This is a
separate material/geometry inventory for future draw and binding
analysis, with 158 draws using `9b1e86f3733415da/1e4d2630d24846d0`.

The existing GPU image file cache caused occasional long stalls. The
new opt-in `DM_VK_IMAGE_RESTORE_TRACE=1` logs per-image allocation,
pending snapshot, read and GPU transfer/fence intervals. In the
768 MiB image-budget default run, 12 stationary forest restores had
31.00 ms median `pread`, and one 772.51 ms restore spent 757.11 ms
reading. `DM_VK_IMAGE_FILE_KEEP_CACHE=1` suppresses only the advisory
`POSIX_FADV_DONTNEED` after a completed image snapshot. In a second
run with that flag, the two house reads took 0.42 ms median compared
with 20.06 ms for five control reads. At its stationary forest view,
23 restores spent 1.16 ms median reading, with maximum 1.43 ms;
the total restore median was 24.71 ms and maximum 45.44 ms. Transfer
and fence waiting then accounted for most of the restore latency.
The second run's final camera view differed (the model pass and shadow
image sizes changed), and memory availability was sometimes lower.
The read timing is encouraging, but these runs do not establish a
matched whole-frame FPS improvement. The retention flag remains
opt-in pending a same-view repeat and memory-pressure validation.

The test package is `npu-auto-profile-dma`, version code 4, installed
on adopted microSD with the game data and diagnostic outputs on
portable microSD. Its manual launch environment selects `auto` with
NPU preferred, using the already committed `live1218a` Kokiri Forest
save. The current benchmark instance is separate. Archive
`hybrid-upscale-20261218/` contains the offline comparison script,
APK sources, fallback logs, two profile runs, restore breakdown,
display timestamps, screenshots and geometry census. On-device
test logs and screenshots are under portable
`Documents/nxhost/Ocarina-Hybrid-2026-12-18/`.

### Model pass raster and geometry attribution (2026-12-18)

The second stationary forest view has 674 indexed draws across 68
contiguous shader-pair groups in the main 854×480 model pass. The
captured index count is 685,002 (228,334 triangles). Every draw uses
triangle-list topology, 16-bit indices, one instance and read-only
equal-depth testing, with primitive restart disabled. The capture
records 391 consecutive transitions with different guest index
addresses and the same index type, and 282 with identical addresses.
Of the 391, 130 addresses share an aligned 64 KiB region. These figures
estimate the rebind opportunity. Pool chunks and sparse staging can
change the underlying Vulkan buffer, so actual binding-call counts
are required.

To distinguish fragment cost from the rest of the pass, live
`DM_VK_X_PASS_SCISSOR=854x480:ab5204b877414894:a1a56cf6d62ae798:8`
temporarily reduced the draw scissor to approximately 1/64 of its
original area. This is an intentionally incorrect-picture diagnostic.
The stationary 676-draw pass with sequence `87dbedcb30910936`
averaged 26.73 and 26.70 ms in the baseline reports ending at presents
19200 and 19800. The reduced-scissor samples in the report ending at
20400 averaged 24.38 ms across 148 calls; nine normal-scissor calls
in the transition averaged 28.99 ms. Frame p50/p95 shifted from
77.95/90.94 ms to 76.06/88.99 ms. The original scissor was restored
immediately after the capture. Most of the measured pass cost persists
when its raster coverage is greatly reduced. The timing includes
pipeline dependencies and does not distinguish vertex processing,
primitive setup, memory access or driver overhead individually.

The first semantics-preserving experiment uses the general Vulkan
binding cache. `DM_VK_INDEX_REBASE=1` binds a direct pool-backed index
buffer at byte offset zero and supplies the original pool-relative byte
offset divided by index width as `firstIndex`. Alignment is verified
as before, and the sum of first index and index count must fit in 32
bits. Index values, vertex offset, instance parameters, primitive
topology and ordering are preserved; sparse index bindings, indirect
draws and generated quad index buffers retain their existing paths.
`DM_VK_INDEX_BIND_STATS=1` reports requests, actual recorded binds
and rebased nonzero-offset requests per metrics interval. Both switches
are live and opt-in.

The version-5 test APK ran the archived house seed into a stationary
forest view with sequence `ffd91346676b8305` (about 437 draws in the
model pass). It used auto reconstruction with FSR preferred, identical
pass sampling and consecutive 600-present report windows. Each
displayed-FPS sample lasted 20 seconds after the live switch settled.

| Index rebase mode | Off A | On | Off B |
| --- | ---: | ---: | ---: |
| Report ending at present | 9000 | 9600 | 10200 |
| Index bind requests | 977,058 | 978,363 | 976,558 |
| Actual recorded binds | 562,294 | 361,971 | 540,329 |
| Rebasing requests | 0 | 727,533 | 76,323 |
| Replay ms/frame | 66.79 | 62.99 | 67.54 |
| GPU timestamp span ms/frame | 69.46 | 71.85 | 69.42 |
| Model pass mean ms per sampled call | 16.33 | 16.81 | 16.45 |
| Displayed FPS | 12.99 | 12.85 | 12.27 |
| Display interval p95 ms | 100.01 | 141.67 | 100.01 |

The on and second off report windows contain 76 and 54 presents,
respectively, before their live switches. The mixed-window on count
was already 35.6% below the initial control count. The whole-frame
GPU span and p95 display pacing worsened, despite less replay time.
Scene screenshots retain the same camera, model geometry and HUD,
with expected animation variation and the existing bright lighting
defect. These measurements do not establish a displayed-FPS gain,
so rebasing remains off by default. The following census in this
view captured 1,543 indexed draws in 148 passes, without truncation.
Both vertex shader candidates below occur in its model pass (12 and
6 draws respectively).

The scissor control, geometry census and measurements are retained in
the game work folder under `model-pass-20261218/` and
`hybrid-upscale-20261218/`. Device evidence is kept on the portable
card under `Documents/nxhost/Ocarina-ModelPass-2026-12-18/`.

The geometry inventory also identifies two expensive color vertex
programs. The following counts are measured from the exact bundle
after the Android loader's stage-specific preparation.

| Vertex program | Draws | Submitted indices | Prepared SPIR-V instructions | Strict SSA instructions |
| --- | ---: | ---: | ---: | ---: |
| `b1f06157308e3b22` | 18 | 152,451 | 9,842 | 5,579 |
| `f8ead72a83b146b7` | 6 | 19,344 | 9,914 | 5,643 |

These two programs account for approximately 25% of submitted indices
and 72% of the index-weighted static instruction estimate across the 42
vertex keys in the capture. Post-transform reuse and executed
control flow determine actual vertex invocations and instruction
counts. The strict SSA transformations eliminate Function-storage
loads and stores while preserving numeric instruction opcode counts,
input/output and buffer access counts, bindings, varying locations
and the Invariant Position decoration. The optimizer deliberately
omits arithmetic simplification, which otherwise changes twelve
floating negation/add sequences to subtraction in each program.
Both color modules validate for Vulkan 1.2.

All 24 color-candidate draws have matching geometry in the camera
depth pass using vertex keys `ab00a7150d4383ac` and
`18bb69fe162feca9`. Its 854×480 depth image is distinct from the
color pass's depth image. The depth keys also serve other passes, so
their separately prepared SSA alternatives are available for later
paired tests if depth equality fails. The initial trial targets only
the two color keys and checks scene parity.

The new live selector `DM_VK_SPV_ALT_VS` limits alternative code to
explicit vertex keys with eligible ordinary graphics pipelines.
It keeps unrelated pipelines and fragment modules on their normal
paths. The candidate modules, prepared controls, source-bundle and
reflection hashes, optimizer recipe, validator output checks and
reproduction script are in `model-pass-20261218/vertex-ssa/`.

Further shader inspection found a more direct way to reduce memory
work. Both color programs call the same read-only raw-pointer helper
253 times. It searches the 8,192-entry pool map through 13 binary
search steps and converts the result to a Vulkan physical-storage
address. The 253 calls form 69 consecutive guest address-base groups.
Of these, 184 adjacent calls reuse the same base with offsets within
24 bytes. A previous range often covers those addresses, although the
runtime must always check both bounds.

The existing [raw pool lookup cache](../../../docs/engine/reference/shaders.md#repeated-raw-pointer-accesses-search-every-pool-again)
can recognize this exact read-only wide helper. The cache-only
variants are built from the loader-prepared original modules with
`cache_lookup(map_binding=3, require_mixed=False, map_log2=13)`.
The invocation-private index starts at the empty map entry, tests
the current guest address against the cached range, and retains the
original search on a miss. The table is a submission-scratch snapshot
with overlapping address ranges explicitly rejected. The physical
memory read, range-end checks, relocation and miss-zero return are
unchanged. The shader's main function is byte-identical. Both
transformed modules pass Vulkan 1.2 SPIR-V validation, preserving
bindings, varyings, Position invariance and external load/store
semantics. The static address grouping makes a high cache hit rate
plausible, but the actual guest ranges determine hits.

Because this removes actual repeated lookup work, the scoped
version-6 test prioritizes the cache-only modules. The SSA alternatives
remain separately archived for measured comparison. The raw lookup
variants, build script, manifests and prepared baseline hashes are
in `model-pass-20261218/vertex-gmem/`.

Version code 6 (`npu-vertex-ssa-test`) executed the cache-only
variants in the same stationary route. The logs confirm both
alternative module paths and six additional pipelines; all other
shader stages retain their normal modules. The 600-present report
ending at 9000 was reserved for switching and compilation warmup.
The complete warmed comparison uses auto with FSR preferred,
stride-four GPU pass timestamps, rebasing disabled and the same
model-pass sequence `ffd91346676b8305`.

| Raw range caching | Off A | On (warm) | Off B |
| --- | ---: | ---: | ---: |
| Report ending at present | 8400 | 9600 | 10200 |
| Mean model pass GPU ms per sampled call | 16.44 | 7.85 | 15.41 |
| Draws per sampled model pass | 437.08 | 437.71 | 437.04 |
| GPU timestamp span ms/frame | 69.44 | 60.64 | 72.87 |
| Replay ms/frame | 66.57 | 56.84 | 70.73 |
| Displayed FPS, 20 s | 14.32 | 15.78 | 12.47 |
| Median displayed interval ms | 66.67 | 58.34 | 66.67 |
| p95 displayed interval ms | 108.34 | 100.01 | 100.01 |
| Battery sensor °C | 41.5 | 41.3 | 40.9 |

The warmed shader variant reduces the model-pass cost by 52.2%
against the initial control and 49.0% against the return control
(which contains 60 enabled frames before its switch). Displayed
FPS improves 10.2% against the initial control. The final control
has a longer stall, so its FPS difference is less representative
of the steady-state gain. The full replay and GPU spans both
improve by approximately 9 ms against the initial control. The
whole-frame submission timing p95 fluctuates across the samples.

The matched screenshots show the same Link, forest geometry, HUD
and existing bright lighting defect. Across a central scene crop
excluding most overlay controls, the 8-bit RGB mean absolute
differences are 5.37 (first off versus on), 4.34 (second off versus
on), and 6.59 (off versus off). The images include independent
animation phases, and these comparisons establish visual
consistency within the scene's normal variation. Exact draw output
equivalence and additional camera/scene validation remain open.

The method uses the existing wide raw-pointer shader translator
helpers and snapshot table. The live selector remains key-scoped and
experimental. A future generic shader-build extension can admit
read-only vertex helpers after proving the recognized search,
map immutability, nonoverlapping ranges, complete address bounds
and compatible stage interface. The current implementation is an
opt-in module overlay.

With the two cached vertex modules enabled and GPU pass sampling
disabled, two adjacent 20-second live auto-preference windows
executed FSR EASU at 15.03 displayed FPS and direct NPU at 16.54
displayed FPS. Both had a median displayed interval of 58.34 ms
and p95 of 91.67 ms. The FSR window included a 967 ms stall.
The NPU logs verify actual `direct=1 async_pack=1` runs, including
0.97–1.04 ms inference samples. These windows establish that
the vertex optimization works with either reconstruction backend;
the relative backend ranking still needs repeated matched windows.

The test app is installed on adopted microSD
`f43b0e4e-65c4-46b7-8e22-daa0544332ff` with its adopted private save
slots intact. RomFS, shader bundles, all variant files and evidence
are on portable microSD `6B7F-DD29`. The live benchmark save is
`save-vertexssa1218`; the independently committed interactive
`save-live1218a` is available for future launches. The game was left
running with the cached vertex shaders and auto NPU preference.
The manual launch environment in the test package now sets:

```sh
DM_OOT_UPSCALE=auto
DM_OOT_UPSCALE_PREFER=npu
DM_VK_SPV_DIR=/storage/6B7F-DD29/Android/data/org.nx2a.ocarinaoftime.nputest/files/vertex-gmem
DM_VK_SPV_ALT=0
DM_VK_SPV_ALT_VS=b1f06157308e3b22,f8ead72a83b146b7
DM_VK_INDEX_REBASE=0
```

No automatic input route is configured for manual launches. Set
`DM_VK_SPV_ALT_VS=0` to compare the ordinary vertex modules.
The prior FSR EASU override in the alternate directory has the
same verified SHA-256. The version-6 APK and host hashes, all
baseline and optimized timings, raw SurfaceFlinger timestamps,
control files, screenshots, variant manifests and reproduction
scripts are archived in `model-pass-20261218/`, with on-device
captures in portable `Documents/nxhost/Ocarina-ModelPass-2026-12-18/`.
The Android host rebuilt all 268 sources successfully. The Vulkan
host suite passed 38 tests with eight skips, and the raw compute
capture/lookup suite passed 11 tests with one skip.

### Live post-Saria gameplay and visual defect attribution (2026-12-18)

The user played through the Saria dialogue with the NPU-preferred
auto reconstruction and cached vertex shaders active. A screen
recording captured the dialogue, camera changes and exterior
lighting. The 1280×800 H.264 clip lasts 163.55 seconds and contains
2,059 video frames. Recording stopped shortly before the planned
180 seconds when system available memory temporarily fell below
300 MiB. The app continued running. The renderer trace covers
presents 19206–21270 with mean frame time 79.22 ms, frame p50
61.75 ms, p95 147.11 ms and maximum 1526.07 ms. GPU duration p50
is 60.66 ms and p95 84.84 ms. The route includes dialogue, motion
and screen encoding, so these results describe the recorded
gameplay rather than the earlier stationary microbenchmark.

The video confirms very bright lighting, including nearly white
outdoor views during the later dialogue camera. The user also
reported frequent texture popping. The earlier HDR pass capture
already localized the severe brightening to scene-color processing
before the final display. The exact tonemap pair is now identified as
`861d8656dee0f5e8/99d1ecbf2947464b`, sequence
`43c1e89374143faa`, a single indexed 854×480 fullscreen draw.
Its binding 1 samples the 240×135 HDR bloom image and binding 2
samples the 854×480 HDR scene, both Vulkan format 122
(B10G11R11_UFLOAT_PACK32). Binding 3 is the 256-byte guest stage-1
c0 uniform buffer. The disassembled shader applies an affine RGB
matrix to scene color, adds powered bloom, scales the combined
linear color, then applies the ACES filmic polynomial fit.

The live UBO trace at presents 20951–20958 shows a near-identity
matrix with zero bias, bloom exponent 1.5 and exposure multiplier
1.0 in every sampled draw. The final sRGB attachment and
texture-sample-only presentation shader are consistent with
ordinary linear-to-sRGB encoding. The next diagnostic needs the
same-frame raw HDR scene, bloom and tonemap output to isolate
their contributions and compare the output with the actual shader
formula. The earlier clamped PPM images cannot retain values above
one for this numerical comparison.

The latter portion of the recording enabled
`DM_VK_IMAGE_RESTORE_TRACE=1`. Five repeated restores of a single
32 MiB 4096×4096 D16 depth image at pool `0x5fdf167060`, offset 0,
took 236–389 ms each. The bulk of each stall is backing-file
`pread` (225–384 ms). Three additional restores took 71–190 ms.
A later menu transition saved 304.55 MiB of GPU images in 7.27 s
and took 7.32 s wall time, while the reported GPU time was 9.6 ms.
These observations establish image residency and storage stalls.
The cache restores every subresource before GPU use, so the
observed visual pops still need independent attribution.

The bounded 150-line texture-fill trace shows CPU-backed compressed
texture uploads with nonzero source and block hashes. Every
sampled no-layout image is subsequently written by a GPU draw,
clear or copy. The loader's 256-key missing-shader log reaches
its cap, including 11 newly logged Model.Product programs
whose original controls and code were checked against the
package's canonical key. A separate 17-combination draw census
after recording identifies 27 shader keys, all recovered to
specific source records, on menu, shadow and post-processing
targets. None of the captured combinations uses the normal
854×480 forest scene target. The menu combinations provide
material-coverage work while the outdoor popping still needs
a matched visible-scene capture.

Artifacts are in `gameplay-20261218/` in the game work folder
and portable `Documents/nxhost/Ocarina-Gameplay-2026-12-18/`:
the MP4, contact sheet, renderer TSV, UBO values, restore trace,
missing draw census and `gameplay-analysis.json`. The user
committed a fresh post-Saria save in the adopted
`save-vertexssa1218` slot, verified through successful atomic
commit #5. This is the gameplay checkpoint for the next
diagnostic passes.

The v7 diagnostic Activity can clone an explicitly selected adopted
committed save into a new adopted benchmark slot. It validates both
slot names, requires a new destination, copies to a temporary
directory and atomically renames the clone. The original committed
post-Saria progress was copied from `vertexssa1218` to
`postSariaHdr1218`; the launch log confirms both adopted paths.
The checkpoint loads directly into the forest beyond the Saria
dialogue, reproducing the severe exterior brightness without the
opening route. The raw capture uses the original 3,068-entry
shader bundle and the two previously validated vertex-cache modules.

At present 3946, the one-frame raw pass capture retains 39 packed
HDR color targets alongside ordinary PPM images and a 146-pass
geometry census. Actual descriptor sampling records match the
tonemap shader's bloom and scene inputs to their preceding producers:

| Role | Dump | Dimensions | Producer shader pair |
| --- | ---: | --- | --- |
| HDR scene input | 39 | 854×480 | `8df66d8dac9b30cd/73db1e8004573a9f` (first of 19 draws) |
| Final bloom input | 43 | 240×135 | `f5a252aaf00d9524/84bd08d09dbc0c40` |
| Tone-mapped output | 44 | 854×480 | `861d8656dee0f5e8/99d1ecbf2947464b` |

The same-frame controls again have exposure multiplier 1 and bloom
exponent 1.5. A CPU implementation of the captured matrix, bloom
sampling and ACES fit reproduces the decoded GPU output with linear
RGB mean absolute error 0.00403 and p95 0.01165. The input HDR scene
has finite maximum 39.0, median luma 0.721 and p95 8.455. The
powered bloom contribution has median luma 0.462. The final
tone-mapped output has median luma 0.841 and p95 1.0. The shader
formula is consistent with the supplied input images.

Among the preceding passes, the single-draw sky fill
`7386d44e546d2274/943d8c0ece545cc8` initializes the scene's
background. After material rendering, 15.14% of pixels remain
bit-identical to that original fill. Of these, 90.16% have
tone-mapped luma at least 0.98. The depth-dependent atmospheric
pass `1ad4919991742d32/888c1068ac8f7043` raises the scene median
from 0.3061 to 0.7199 while reducing its mean and brightest values.
The final bloom accumulation raises bloom median from 0.1223 to
0.5928. Some untouched sky is expected; the visible bright holes
and missing scene draws motivate testing restored geometry and
depth coverage before modifying atmospheric arithmetic. The
atmospheric shader consumes a copied D32 depth image, full-size and
half-size R32F depth-like inputs, scattering lookup textures, and
the scene itself. Exact sampled depth values remain a subsequent
diagnostic if the material coverage experiment leaves severe haze.

See `gameplay-20261218/hdr-baseline/` for raw bytes and per-image
metadata, actual binding and uniform records, and
`hdr-analysis/` for the CPU reconstruction and pass statistics.

The new host reads `DM_VK_IMAGE_FILE_KEEP_CACHE` at snapshot
completion so the advisory policy can be compared in one continuous
gameplay view. The post-Saria save remained stationary, with NPU
reconstruction and the cached vertex shaders active. After each
live change, the measurement waited at least 90 presents and
recorded a 600-present window.

| Cache retention | Off A | On | Off B |
| --- | ---: | ---: | ---: |
| Detailed restores | 10 | 19 | 11 |
| Median backing-file read ms | 9.13 | 0.25 | 17.69 |
| Median total restore ms | 27.16 | 11.94 | 29.39 |
| Maximum backing-file read ms | 41.03 | 858.56 | 57.42 |
| Displayed FPS (20 s) | 15.59 | 15.77 | 16.92 |
| Display interval p95 ms | 91.67 | 91.67 | 91.67 |
| Available memory at interval end (MiB) | 884 | 890 | 853 |

The three long reads during retention were images last used
264, 2329 and 2612 presents earlier. They may have been evicted
from the kernel cache before the switch, so live retention
cannot recover previously discarded pages. Ordinary reads again
become sub-millisecond, with no established whole-frame benefit
in this comparison. The setting remains experimental and the
ordinary advisory policy was restored after the test. The
intervals, per-image details and display timestamps are in
`gameplay-20261218/keepcache-analysis.json`.

Material recovery first translated ten of eleven model programs
newly logged during the preceding user route; the separate
3,078-entry candidate preserves all 3,068 original SPIR-V and
reflection payloads. A compact multisampled/non-2D depth-pool
case (`541013ded6e3a659`) fails the current safe translation
guard. None of these ten additions occurs in the missing-draw
census of the saved post-Saria position. The exact scene census
instead identifies 22 read-only equal-depth 854×480 HDR draw
combinations requiring 23 additional model shaders. All 23
translate and validate against the current chain, with original
source keys, compatible reflected bindings, matching varying
interfaces and complete observed producer/fragment combinations.
The separate 3,091-entry candidate adds only these programs,
leaving all original entries byte-identical. Its SHA-256 is
`d6d63dfd6aecaec8bc6591e56391fae72ca47f318d17d5b90a3e1d4f2ed9deef`.
Candidate bundles, selected draws, original-source and reflection
receipts, validators and manifests are in
`gameplay-20261218/material-recovery/`.

The equal-depth candidate was launched from a second clone of
the original post-Saria checkpoint, `postSariaEqual1218`. It loaded
3,091 shader entries and executed the new materials in the same
stationary scene. Its capture at present 3971 records 1,852 direct
indexed draws across 147 passes, compared with 1,741 across 146
passes at baseline 3946. All 22 targeted missing equal-depth
combinations disappear from the skip log; total unique missing
draw combinations fall from 73 to 49. No pipeline or target skips
are reported at the 4,200-present report.

| Matched scene statistic | Original bundle | Equal-depth candidate |
| --- | ---: | ---: |
| Pre-atmosphere pixels identical to initial sky fill | 15.14% | 5.77% |
| Pre-atmosphere luma p95 | 10.69 | 6.15 |
| Post-atmosphere median luma | 0.720 | 0.722 |
| Post-atmosphere luma p95 | 8.50 | 5.29 |
| Bloom median luma | 0.593 | 0.542 |
| Bloom luma p95 | 3.08 | 2.14 |
| Tone-mapped pixels with all channels ≥0.98 | 11.43% | 3.79% |

The restored materials fill in previously bright gaps in houses
and foliage, reducing sky leakage and bloom. The captured
atmospheric median is still high, and the screenshot retains
broad bright haze. The 25-present offset between captures gives
independent animation phases; the sky fill itself has identical
median and p95 values. A 20-second ordinary NPU window on the
candidate produces 16.71 displayed FPS with p95 91.67 ms, comparable
to the earlier post-Saria controls, with about 725 MiB of available
memory at sample start. This is an initial visual and execution
qualification of the 23 additions at the saved view. Further
moving-camera and memory-pressure testing is needed for production
enablement.

The next scoped candidate adds seven exact depth-writing programs
to complete six observed depth-writing combinations in the same
854×480 target family. The 3,098-entry bundle preserves every
3,091-entry payload and adds only the seven validated modules,
including two compact shadow-pool modules. SHA-256
`20493450bb192e05d12769f272ef37f56401484d83af96536b05991a4bc516c7`.
The independent candidates allow the added depth-write contribution
to be measured separately.

The depth-write candidate loaded 3,098 entries from
`postSariaDepth1218`, another clone of the original checkpoint.
The captured scene at present 3953 has zero remaining targeted
equal or depth-write skip combinations; the total unique skipped
draw combinations are 46 (compared with 73 originally and 49
with the equal-only candidate). It executes 1,740 indexed draws
across 160 passes. The same sky fill and camera remain visible.
Its untouched-sky fraction is 5.80%, close to the equal-only
5.77%; tone output pixels with all channels ≥0.98 are 3.91%
versus 3.79%. The atmospheric median remains high at 0.740.
The ordinary NPU window yields 16.72 displayed FPS and 91.67 ms
p95, with about 662 MiB available at the start of sampling.
These additional depth draws do not establish a further visual
or performance improvement in this view. They complete the
targeted scene-depth coverage for the next atmospheric-input
diagnostic.

The raw main color-pass images also expose a localized material
regression in both expanded bundles. The original scene's maximum
HDR channel is 43.5; the equal and equal-plus-depth variants reach
3040 and 2880, respectively, with approximately 2,000 pixels above
100. The repaired house surfaces visibly take on intense yellow
highlights. For example, at source coordinates `(316,177)`, the
original scene has RGB (10.625, 12.625, 14), while the equal
candidate has (952, 204, 15.5) and the depth candidate
(992, 212, 16). Nearby 7×7 neighborhoods reproduce the effect.
This is a separate visual defect from the broad atmospheric haze.
The materials remain experimental while the responsible shader
and its input values are identified. Exact target coordinates,
marked capture and filtered history analyzer are in
`gameplay-20261218/hdr-analysis/`.

The selected-material pixel history at present 4585 records 69
draw events using 18 declared shader keys and three fixed points.
At event 10, the draw with vertex
`32b1a0c48d42e143` and fragment `d46980760138add4` raises
`(316,177)` from RGB (9.5, 11.75, 13.75) to (608, 130, 10.5)
and `(408,177)` from (9.25, 11.5, 13.75) to (222, 51, 4.625).
The filtered sequence omits intervening unselected draws;
this establishes the first hot sampled material and directs
the next binding/translation inspection. The current capture
includes actual bound texture identities and the material's
UBO data at present 5224. See `house-history/` and
`house-material/` beside the HDR captures.

The first v8 sampled-input trace for atmosphere at present 3956
resolves all four requested depth/light views and records their
matching UBOs. The raw-image safety check declines the copies
because ordinary feedback preparation of scene-color binding 5
splits the logical render pass between descriptor resolution
and the issued draw. The observed descriptor views for bindings
1–4 survive that split. The capture needs to verify those final
descriptor views and bind them to the actual issued pass before
performing its post-pass readback. This is a diagnostic-lifetime
issue; the ordinary gameplay draw still executes.

An expanded filtered capture shows that the high values precede
`d46980760138add4`. The trace at present 7074 retains seven
selected fragment identities in their original order. Event 4,
`4671e5e647fc5455/9676e0e11d36ace4`, is the first hot sample in
that filtered sequence:
RGB (9.5, 11.75, 13.75) becomes (600, 128, 10.25) at
`(316,177)`, and (9.25, 11.5, 13.75) becomes (220, 50.5, 4.625)
at `(408,177)`. This fragment module was already present in the
original 3,068-entry bundle and its draw order is preserved.
Restoring material coverage makes additional depth-equal surfaces
visible. The unfiltered capture below identifies the intervening
native mesh draws responsible for the spike. The
separately constructed 3,097-entry exclusion candidate is an
untested hypothesis.

The actual `9676e0e11d36ace4` input trace at present 7421
identifies a light-volume term with an authored scale of 150,000
multiplied by an A2B10G10R10_UNORM 3D texture sample at binding 14.
The captured format, 3D view, linear filtering, component mapping
and level zero agree with the original descriptor. This term is
gated by a 213×120 RGBA32F volume-state image at binding 7.
Other final output terms include direct/local diffuse,
environment diffuse, specular plus volume, and environment
specular. All four terms contribute additively. Their individual
output probes have been prepared and validated in
`hdr-analysis/9676-probes/` for a subsequent key-scoped
fragment diagnostic. The offending term still needs a measured
pixel-output comparison.

The v9 capture revalidates the actual bound sampled image
descriptors and disjoint attachment ranges at the issued draw,
preserving present, submission and fence identity across the
feedback split. In the new post-Saria clone
`postSariaFogR1218`, all four sampled inputs successfully copy
after the solitary atmosphere draw. The sidecars identify
descriptor pass 108 and actual draw pass 109 at present 3955.
They preserve the exact 854×480 D32 and R32F samples, 427×240
R32F input and 213×120 RGBA32F volume-state input.

CPU reconstruction of the shader's ordered depth comparisons
finds valid geometry in 99.30% of pixels. The depth-dependent
comparison is true for 99.15% of pixels and the main atmospheric
branch is taken for 98.44%. The separate D32 input is exactly
clear depth 1.0 across 69.89% of the image, including 68.72%
of pixels changed from the initial sky. The scene-depth scalar
is finite in those occupied regions and decodes to distances
of approximately 2.0–294.5. The selective D32 texture could be
an intentional surface/volume depth. In the preceding capture
generation, its pool offset matches a selective depth pass with
six draws of `0ae367c6d9c92dbe/8c6967c47a332a0b` and one
read-only draw of `760adedc4b85b3d3/08ee11876b849d5a`.
This makes extensive clear-depth regions structurally plausible;
the comparison statistics do not establish a bad opaque-depth
copy.

At the two overbright house pixels, the sampled 213×120
volume-state input is the sentinel (50000, 50000, 0, 0) at all
four bilinear taps, and the reconstructed scene distances are
about 39.4. The same-format/pool-offset input was observed
as binding 7 of the material shader in a different frame.
If its contents are unchanged between those draws, the material
volume-emission branch is inactive at those pixels. This
weakens the 150,000-scale-volume hypothesis and motivates the
per-term output probes. The atmosphere actually reduces HDR
luminance at the two extreme house pixels while raising broad
midtone haze elsewhere. The remaining lighting defect requires
the atmosphere's intended selective-depth producer and the
material contribution to be checked separately.

Raw files, metadata, exact UBO bytes, branch masks, numerical
analysis and scripts are archived in `fog-revalidated/` and
`hdr-analysis/fog-revalidated-analysis/`. All capture runs
and material variants used clones of the actual post-Saria save.

After the diagnostics, version code 9 was retained on adopted
microSD and the original user save `vertexssa1218` was relaunched.
The portable manual environment selects the original 3,068-entry
bundle, direct-NPU-preferred auto reconstruction and the two
validated vertex range-cache modules. All temporary capture and
cache-retention settings are disabled, and the saved launch
environment has no scripted input. The application was verified
rendering the post-Saria forest checkpoint with the actual NPU
backend active. The separate material bundles remain available
on portable storage for controlled comparisons; the prepared
experimental environment is archived with the evidence. Each
diagnostic APK built all 268 sources, and the Vulkan host suite
passed 38 tests with eight skips. The raw readback and
descriptor-revalidation probes passed their compiled positive and
negative checks.

#### Unfiltered mesh-material attribution (2026-12-18)

The v10 diagnostic host adds a numbered fragment selector to the
existing scoped vertex alternatives. The test package uses adopted
microSD and the cloned checkpoint `postSariaLighting1219`; the
3,098-entry equal-depth bundle and NPU settings are unchanged.
Eleven material probes, a full-sum control and a packed classification
probe for `9676e0e11d36ace4` were prepared with the original
descriptor interface. The first run used the original shader,
the normalized full-sum module, packed diagnostics and four
separate contribution modules. The exact pipeline compiled with
each selected alternative, but all recorded hot RGB values followed
the same scene evolution. Skipping its vertex shader globally for
the diagnostic frame also left the hot values intact.

The unfiltered history at present 5182 samples every 854×480 draw
for 1,024 events. Events 847–849 retain low HDR values. Events
850–851 declare unavailable mesh stages and have invalid captures.
Event 852, native mesh `f81c2abf8d1249a9`, fragment
`0ea778b936ef88f5`, task `a5288d0a6c4971fd`, dispatches two mesh
groups and produces RGB (600, 128, 10.25) at `(316,177)` and
(220, 50.5, 4.625) at `(408,177)`. Event 853 repeats this pair
with one group and produces (87, 20.5, 2.25) at `(378,148)`.
The earlier filtered hypotheses omitted these mesh draws.
The mesh and task modules are byte-identical in both shader bundles.
The actual fragment module is one of the 23 recovered modules in
the 3,091-entry equal-depth candidate, absent from the original
3,068-entry bundle. Its provenance is pixel record 11148 of
`Model.Product.110.product.Nin_Ounce_NVN2.bfsha.zs`, BNSH
offset `0x11543000`, variant 144. The recovered material requires
correctness qualification before the expanded bundle is promoted.

The targeted skip/return control at presents 5842, 5882 and 5926
holds the saved scene at identical camera depth. With the mesh
program temporarily skipped, the later indexed draw records
(9.5, 11.75, 13.75) at `(316,177)` instead of
(600, 128, 10.25), with the same D32 word `3f7f59b5`.
Restoring the mesh program restores the spike. The skip applies
to every use of that mesh program during the diagnostic interval.
This verifies the earliest sampled producer and its mesh dependency;
the omission is unsuitable as a visual fix because it drops geometry.

A trace at present 6555 confirms the actual fragment stage has
an unblended B10G11R11 HDR attachment, depth EQUAL, no depth
write or fragment-depth variant, a compatible per-vertex interface,
and a zero mesh per-primitive output mask. The exact 3,098-entry
bundle supplies the mesh, task and fragment programs. The fragment
has the four previously identified material lighting contributions
and a gated fifth red/green addition. Its recorded c6[68] is
(1, 1, 0, 0), making that scalar addition zero; the volume gain
c6[76] is (150000, 150000, 150000, 1). The volume-state input
at binding 3 has the same pool offset 9224192 as the atmosphere
trace. The captured 3D volume at binding 15 and cubemap at
binding 14, and the light storage buffers at bindings 18–19,
are recorded with their actual descriptor identities. Four UBO
sets were dumped at presents 7422–7423.

Evidence is under `gameplay-20261218/lighting-probes-20261219/` in
the title work directory, including the original filtered histories,
`unfiltered.tsv`, the mesh skip/return histories, exact UBO dumps,
candidate hashes, build logs and `v10-final.log`. The candidate
shader files and provenance remain under `hdr-analysis/9676-probes/`.
The additional fragment probes for the actual mesh material are
in `0ea-probes/`. All eleven pass Vulkan 1.2 SPIR-V validation.
The v11 host extends the scoped fragment selector to mesh pipelines
whose per-primitive input mask needs no rewrite.

#### Recovered environment lighting and array-layer correction

The v11 package uses a second adopted-volume save clone,
`postSariaMeshLight1219`. On the actual mesh material, the normalized
full-sum control produces the same evolving HDR values. A constant
control writes the exact (1, 2, 3) at all three target pixels within
the two mesh draws at present 4262. This verifies that numbered
scoped alternatives execute on the actual mesh pipeline. The
five-contribution classifier at present 4316 identifies contribution
2, environment diffuse, at all three points. Red contributions are
656, 110 and 240, while the respective positive runner-ups are
0.129, 0.984 and 1.375. Separate term probes confirm that the
direct diffuse, direct specular plus volume, environment specular
and gated extra scalar are small or zero in these samples.

At the settled `(316,177)` point the environment-diffuse factors
are material red 0.1875, pre-material ambient gain 3200, and
attenuation 1. The ambient coefficient is 4800, multiplied by
0.65625, with a base interpolation of 0.026855. This reconstructs
the observed environment diffuse term within packed HDR rounding.
The upstream probe yields constant SH red 6784, base contribution
0.6953125 and layer-2 weight 76.00. The actual guest uniforms
give c6[34].x=0.75 and c6[5].x=101.70883 (product 76.2816), so
the high contribution follows the wrong texture sample amplified
by the intended light weight.

The responsible resource is B24, the 1536×524, three-layer unsigned
BC6H texture expression. It matches the original extracted
`Tex/RBake_Scene_KokiriForest_Child_G_4_4_d1_shgi0_uf3.bntx.zs`
asset's format, dimensions, layer count and image bytes. The GPU
decoded all three array slices independently at present 6594;
their PPM hashes differ. Layer 2 has a substantially darker range
than layer 0. The original shader's layer-0 and layer-2 samples
nevertheless agree at each hot pixel. The direct array-query
probe at present 6926 reports all three layers, and direct LOD-0
samples yield the following red values:

| Source pixel | Original layer-2 sample | Explicit layer 0 | Explicit layer 2 |
| --- | ---: | ---: | ---: |
| (316,177) | 89 | 89 | 0.148438 |
| (378,148) | 18.25 | 18.25 | 0.21875 |
| (408,177) | 52 | 52 | 0.191406 |

The translated shader carries raw integer bit patterns 1 and 2
through floating-point Phi values `%8460` and `%8528`, then performs
`OpBitcast` to integer and `OpConvertSToF` for the array coordinate.
The float carriers are subnormal. On this Adreno path, the translated
coordinate selects layer 0. The original control predicates prove
the intended integer literal at each of the four affected sample
sites (B24 and B25, layers 1 and 2). The corrected full-output
module replaces the four conversions' sources with integer
constants 1 and 2 and removes the corresponding now-unused
bitcasts. It preserves the original numeric float Phi consumers,
lighting arithmetic, UVs, descriptor ABI, and all color/alpha
stores. The module passes SPIR-V validation, with SHA-256
`5d26512287f164a7774fa13f8dc53b624f8146c9e8f6932c11bda01aeb89cf0e`.

On the tablet, the corrected module is selected with the live
fragment scope and unnumbered alternative file. The pre/post
captures are from the same settled scene, with matching depth
words for each compared pixel:

| Source pixel | Uncorrected RGB | Corrected RGB |
| --- | --- | --- |
| (316,177) | (600, 128, 10.25) | (0.976563, 0.5625, 0.210938) |
| (378,148) | (87, 20.5, 2.1875) | (2.46875, 1.53125, 0.6875) |
| (408,177) | (220, 50.5, 4.625) | (2.78125, 1.734375, 0.828125) |

Raw whole-frame captures before and after the corrected module
show that color pass 101 (presents 7542 and 7978) falls from a
maximum channel value of 2944 to 43. The number of HDR pixels above
100 drops from 2024 to zero, with no nonfinite pixels in either
capture. Subsequent scene pass 112 falls from a maximum of 2240
to 39. Pass 117 still has one pixel above 100, and broad atmospheric
haze remains visible in the settled screenshots. The localized
house lighting spike is resolved in this diagnostic scene; the
atmosphere, remaining material coverage, texture popping and
ordinary frame pacing still require qualification.

The working directory contains the raw captures, comparison
metrics, per-draw histories, screenshots, texture layer images,
variant manifests and the full-output corrected module. The
bundle-wide read-only scan found the same candidate float-Phi
array-index sequence in 34 fragment modules, four sites per
module. This family-wide pattern motivates a proof-gated reusable
repair and a separate candidate bundle for gameplay validation.

Five affected fragment identities occur in the initial unfiltered
gameplay history. The four additional corrected modules and the
confirmed `0ea778b936ef88f5` module load simultaneously through
the live stage scope, with successful pipeline creation for
`4c9c14434643847c`, `d46980760138add4`, `e49b1d302b2d7664`
and `dcbd3a48715040c6`. The matched-depth material samples at
present 10593 retain the corrected HDR values. Ordinary gameplay
remains visible with atmospheric haze across the scene. A separate
300-present window following the single-module correction and
outside capture activity (8100–8399) averages 61.83 ms per present
or 16.17 presents per second. This is an observed frame interval,
with no controlled performance comparison against the unmodified
bundle.

The reusable `phi_layer_spv.py` repair proves all 136 sites in the
34 affected material fragments. Its candidate contains all 3,098
shader identities and preserves original payload lengths, flags,
binding reflection and all non-target SPIR-V bytes. The output
bundle SHA-256 is
`ad08347ad2199fdc11c174d10cb695e0a29b2e92d838aaf5bd68f464957f329c`.
All changed modules pass Vulkan 1.2 validation. The candidate and
its per-module proof manifest are archived in
`hdr-analysis/9676-probes/0ea-probes/` and the bundle is staged at
`shaders-post-saria-layer-index.dmsv` on the portable microSD.

The full repaired bundle boots on v11 from another adopted-save
clone, `postSariaLayerFix1219`, via the ordinary module loader with
the scoped fragment selector disabled. At present 4152 the original
hot draw writes (0.90625, 0.523438, 0.195313),
(1.96875, 1.15625, 0.484375), and (2.46875, 1.5, 0.671875)
at the three respective pixels. The scene is still evolving toward
its settled camera position. This establishes the correction in
the complete updated bundle, independent of diagnostic substitution.

The normal NPU path remains active. Outside capture activity,
presents 4425–4724 yield 16.15 presents per second and 75.00 ms
p95 frame interval. The full-bundle raw HDR capture at present 4785
has a maximum of 43.5 in pass 101, 39 in passes 112 and 117,
zero pixels above 100 in those passes and no nonfinite pixels.
The atmosphere remains visibly washed out, so validation of the
entire exterior and a moving gameplay route remains open before
defaulting to this recovered-material bundle. The normal player
configuration retains the previous 3,068-entry bundle.

Both revised APKs compile all 268 Android host sources. The
Vulkan host suite passes 38 tests with eight skips, and the three
new proof-transform tests pass. The independent bundle audit
reconstructs all 136 operand changes from the original payloads
and verifies all 3,098 reflection records, lengths, offsets and
flags. The symptom index is regenerated. The wider documentation
suite reports the existing missing game note, Skyrim note links
and debugging-guide length issues outside this change.

After qualification, the v11 package remains installed on adopted
microSD and the original user save `vertexssa1218` is running at
the post-Saria gameplay checkpoint. The restored portable `env.txt`
matches `post-saria-play-manual-env.txt` by SHA-256, with the normal
3,068-entry shader bundle, NPU-preferred auto backend, existing
two vertex alternatives and no scripted input for subsequent boots.
Present 4113 and the original-save screenshot confirm the NPU game
view is active. The full repaired bundle and independent save clone
remain available for the next atmosphere and motion test.

### Corrected-scene performance and atmosphere attribution

The next stationary post-Saria run uses the complete repaired
3,098-entry shader bundle, adopted save clone `postSariaPerf1219`,
three inflight submission slots and the two previously verified
vertex range-cache modules. Both NPU and FP16 FSR EASU use the
existing guarded auto reconstruction path. Four successive
20-second displayed-frame windows alternate NPU, FSR, FSR, NPU
after at least 75 presents of warmup. The same camera is held
throughout. The 120 Hz SurfaceFlinger timestamps are independent
of the host replay timing. Telemetry captures are disabled.

| Backend | Displayed FPS A/B | Combined displayed FPS | Display interval p95 A/B | Max gap A/B |
| --- | --- | ---: | --- | --- |
| Direct NPU | 15.26 / 15.47 | 15.37 | 91.67 / 91.67 ms | 625 / 1000 ms |
| FSR EASU | 16.23 / 16.18 | 16.20 | 91.67 / 91.67 ms | 133 / 150 ms |

FSR leads by approximately 5.5% in these matched samples, with
58.34 ms median displayed intervals versus 66.67 ms for NPU.
The observed tails vary because the renderer still restores
textures. The NPU remains useful for device-specific selection;
its measured inference is approximately 1 ms. The reported
input-wait time includes older graphics work on the queue, so
improving the preceding shaders also improves the NPU path.

Atmosphere probes replace only the output RGB of shader
`888c1068ac8f7043` with the original scene sample, the intermediate
pre- and post-3D-LUT scene, both auxiliary fog-buffer samples,
or their packed alpha and branch flag. All seven candidates pass
Vulkan SPIR-V validation and are checked with the existing live
fragment scope against a normalized full-output control. In the
dark canopy `(300,120)`, input and pre-LUT RGB are about
(0.184, 0.152, 0.031–0.034); the post-LUT output is
(0.922, 0.766, 0.531). Both auxiliary buffers contribute zero RGB
and unit alpha at all six sampled points. The same depth branch
is active at these locations. The broad washout arises within the
3D lookup stage; the pre-LUT scene pass-through screenshot retains
much more background detail but also changes legitimate atmosphere
and sky effects, so it is a diagnostic only. The shader lookup
inputs and their generators still require direct qualification.

The v12 host extends the existing stage-specific shader alternatives
to ordinary compute dispatches, enabling the following controlled
performance experiments. Candidate generation reuses the verified
raw-range cache transformation. Two active compute programs
`50d3050cfa7cded5` and `9e6b00b050e30801` have 253 and 208 static
raw helper calls respectively, with a recognized 13-bit mapping
search, read-only physical access and unchanged physical read
suffixes. The rest of their program bodies, local sizes, descriptor
reflection and stage flags are identical. The 3,098-entry candidate
bundle changes only those two modules; SHA-256
`a708dd61689641e31627e834c481fa7787d3adfd6ba84bc8feb4898db95dda61`.
Five additional vertex candidates and one environment fragment
candidate are separately prepared and validated. The live scope
preserves the original EASU file and the two existing vertex
control modules. Actual device benefit and compute output
qualification are separate from static validation.

Evidence and scripts for this session are archived under
`perf-corrected-20261219/` in the game work directory. The seven
atmosphere probe modules and their detailed algebra are in
`gameplay-20261218/perf-corrected-20261219/haze-probes/`.

Version code 12 runs the same repaired bundle on the separate
adopted save `postSariaPerf2C1219`. Repeated 20-second SurfaceFlinger
windows with FSR preferred compare the original two verified
vertex alternatives against the compute pair, then the added vertex
set. Every timed compute window verifies `actual=alternate` for
both programs. Frame instrumentation is disabled in these windows.

| Live configuration | Displayed FPS samples | Mean displayed FPS |
| --- | --- | ---: |
| Original two vertex alternatives | 16.86, 16.71, 17.01 | 16.86 |
| Plus two compute range-cache alternatives | 16.86, 17.18 | 17.02 |
| Expanded compute/vertex range-cache selection | 17.73, 17.96, 17.92 | 17.87 |
| Expanded selection, NPU preferred | 17.33 | 17.33 |

The expanded FSR selection gains about 6.0% against the three
same-run controls. The expanded NPU observation remains a single
window. Four of the five additional vertex modules load in the
fixed scene (`1d70ec9618fda007`, `1e85a147a97f7ebd`,
`86c334c437f15552`, `fe056d180ca08cc1`). The additional
`4671e5e647fc5455` vertex and `36a7367fe0cdcd6d` fragment
modules do not have an actual-alternative load in these windows.
The selected performance preset therefore uses the two original
vertex modules, the four additionally observed vertex modules,
and the two verified compute alternatives. The original EASU
reconstruction module remains byte-identical to its deployed
control.

Separate stride-four GPU timestamp reports ending at presents
4800 (control) and 10200 (expanded) cover 39,395/39,434 sampled
steps out of 157,571/157,681. The model render pass sequence and
draw counts per call match across the reports. These are GPU
intervals that may include resource dependencies, so they should
not be summed with the host's NPU fence wait.

| GPU interval | Control ms/call | Expanded ms/call |
| --- | ---: | ---: |
| Leaf-effect compute `50d3050cfa7cded5` (2×1×1) | 0.89644 | 0.29893 |
| Volume compute `9e6b00b050e30801` (5×5×7) | 2.30652 | 0.99921 |
| Main model pass `de5aede9dff0aeb5` | 7.02163 | 5.24886 |
| Foliage mesh pass `1f7ffb43b60aeb75` | 7.38817 | 7.47974 |
| Full GPU timestamp span per frame | 59.15 | 55.37 |

The two compute steps save about 66.7% and 56.7% of their
respective average GPU intervals. The model pass saves 25.2%.
The foliage remains expensive. The full measured GPU span falls
by 3.78 ms per frame. The existing exact compute capture accepts
single-layer 2D images only, while these shaders use sampled
array and/or 3D images. Runtime visual checks and shader-helper
equivalence support the experimental performance profile; exact
same-input output comparison remains a qualification task.

The used-binding descriptor memo and driver C2 cache pass a
60-present exhaustive descriptor verification (zero mismatches)
but deliver 17.76 FPS, so they remain disabled. A first extra
fragment experiment inherited a previous numbered diagnostic
and reported missing variant 9 files. That window is excluded.
Resetting the selector to zero compiles both `eac11c8140d0b809`
and `5ad65c0eefd09c7f` and produces 17.91 FPS, without a repeated
mean gain over the expanded control. They remain experimental.

The additional atmosphere diagnostics confirm that both shader-
visible LUTs have shape 128×72×96. At `(300,120)` the actual
lookup coordinate is approximately (0.1758, 0.125, 0.2891)
with reconstructed distance 39.5 and lookup weight 1. The
weighted additive RGB is (0.75, 0.625, 0.5) and the multiplicative
transmittance is (0.844, 0.820, 0.797), accounting for the broad
washout. A direct B11 sample at Z=0 gives red 0.00192, while
the actual Z sample gives 0.8125. The sampled shape, coordinate
formula and explicit LOD sampling agree.

The compute resource traces identify the exact producer chain.
`9e6b00b050e30801` produces coarse color and mask; `739ed28066f58ca3`
filters the mask; `9ed48d1011f1b48b` generates scatter, optical
depth and a scalar volume with previous LUT feedback;
`5b2bb0924ecc403b` integrates those volumes into the sampled
atmosphere inputs B10/B11/B8. The actual texture serial mapping
is `5559/5555/5563` into the integrator and `5557/5553/5561` out.
The producer's near/far/exponent `(1,500,1)` and dimension scale
`(.5,.5,.5)` match the atmosphere consumer. No descriptor or
size mismatch is established, and the known skipped and missing
dispatches do not establish a gap in this chain.

A targeted `9ed48d1011f1b48b` candidate changes exactly three
conditional zero-clear Z-coordinate operands from float-Phi
bitcasts to the proved integer global Z. The module validates,
and the live compute selector confirms execution at present 10887.
The canopy red value with the correction is 0.961 versus 0.859
before and 0.945 after restoring the original, with scene
animation between captures. The additive and transmittance terms
remain broadly comparable. This intervention does not establish
a haze improvement and remains disabled. The next diagnostic is
to capture the integrator's actual 3D coefficient and cumulative
volumes and reproduce its per-slice integration on the CPU,
then compare against the original shader output and native
reference before modifying the atmosphere's authored parameters.

The compact performance preset was exercised on the diagnostic
clone with both compute keys, the original two and four additionally
observed vertex keys, fragment alternatives disabled, and FSR
preferred. A 15-second interval includes scripted camera-right,
camera-left, forward and backward movement. It yields 16.64
displayed FPS, 116.67 ms p95, and 183.34 ms maximum gap; the
gameplay screenshot and HUD remain intact. This is a motion smoke
test, not a paired moving-route performance comparison. In this
interval, repeated image restores include 854×480 depth/color,
960×540 color, and ~520² D32 targets with 16–32 ms measured
restore time; a 720×405 D32 restore spends 45.59 ms including
the pending snapshot. These observations direct further texture-
residency and frame-pacing work, independent of the shader math.

The manual FSR and NPU performance presets are archived in
`perf-corrected-20261219/player-perf-{fsr,npu}-env.txt` and staged
under the portable app files with verified hashes. Both use the
repaired 3,098-entry shader bundle and the two verified compute
and six vertex alternatives from `perf-probes/`. The prior manual
player environment is preserved as `player-previous-env.txt` on
portable microSD. The selected player preset prefers FSR because
the matched game-scene results were faster, and retains direct NPU
as the alternate auto backend. No atmospheric bypass or upstream
coordinate candidate is enabled. The signed v12 package compiles
all 268 Android sources and remains on adopted microSD; the host
suite passes 39 tests with eight skips and the targeted compute
capture suite passes eleven with one skip using Python 3.12 with
NumPy. The code and performance-evidence changes remain separate
from the user's adopted save slot.

The v12 app is left running the original user save `vertexssa1218`
with the faster FSR-preferred manual performance preset. The
launch log confirms the repaired shader bundle, both actual compute
alternatives (presents 3772 and 3792), the four extra vertex
modules, and FSR execution by present 4042. The gameplay screenshot
after present 4050 shows the familiar post-Saria checkpoint at
17.8 FPS. The portable manual `env.txt` is hash-verified against
the selected preset and omits scripted input on later launches.
The earlier player environment and the NPU-preferred variant
remain available for an immediate configuration rollback or live
backend preference change. The atmospheric washout and intermittent
texture streaming stalls remain open.

### Scene-authored foliage quality and mesh work (2026-12-19)

The next performance experiment uses the actual post-Saria Kokiri Forest
checkpoint and retains the v12 FSR-preferred reconstruction profile, the
six vertex alternatives, two compute alternatives and the corrected
3,098-entry shader bundle. Triforce's [foliage setting documentation](https://git.triforceproject.com/triforce/source)
describes a reduced mode with thinner grass and selected secondary vegetation
layers disabled while retaining trees. Ocarina's own scene resource offers
independent grass density and undergrowth distances, so the first experiment
uses the guest's existing foliage generation path.

The child Kokiri Forest scene resource at
`Foliage/ResFoliageScene/KokiriForest_Child.game__foliage__ResFoliageScene.bgyml`
is a 620-byte, little-endian BYML v7 dictionary. The extracted original
matches the bytes in the portable RomFS image (SHA-256
`183d344395e04409e7d5a6d276d384855766922fe2d33435a9192350ed5f48b7`).
The explicit `TurfDensity` float behaves as a divisor in the turf shader,
and `TurfMinBlades` is a minimum count. In the reduced candidate the
divisor increases from 150 to 300, the blade floor decreases from 16 to 8,
and `LodSetting_hh.Dist_Undergrowth0` and `Dist_Undergrowth1` decrease
from 20 and 40 to 15 and 30. The candidate retains the original resource
length, all tree fields, layer-enable flags and unrelated bytes. Its SHA-256
is `91ebf1f34d1f3055cef386359e8886b2ba87e245b08c4d2f96c530f611bee9da`.

The typed overlay generator can reproduce the artifact from the extracted
scene directory. From `nxnative` run:

```sh
python3 engine/android/tools/foliage_quality.py \
  --source-root "$ROMFS/Foliage/ResFoliageScene" \
  --output-root "$WORK/foliage-reduced" \
  --scene KokiriForest_Child --quality reduced > "$WORK/foliage-reduced.json"
```

Select the generated root with `DM_ROMFS_OVERLAY` at launch. The tool also
supports the full/control and mild presets. The 43 extracted scene resources
round-trip through this typed reader unchanged in the full preset, and the
28 with explicitly authored quality fields support generation of reduced
overlays. Actual quality and performance for other scenes remain unmeasured.
The independently imported full and sparse candidates produce the guest
read hashes `95a19a7b45c05598` and `2b6d84bea3aae015` respectively for the
complete 620-byte asset. Both load from the portable microSD overlay path.
The Activity uses separate adopted-microSD clones seeded from the same
committed post-Saria diagnostic slot. The user's committed save is preserved.

The stationary control and reduced runs use the same frame-scheduled input
to load the gameplay checkpoint. GPU timings sample every fourth step
between presents 4800 and 5400. Displayed timing uses two consecutive
20-second SurfaceFlinger windows after pass profiling has stopped, with
indirect argument readback performed afterwards. The control and reduced
test battery temperatures at the end of the windows are both about 35°C.

| Measurement | Full | Reduced |
| --- | ---: | ---: |
| Displayed FPS, window 1 | 17.28 | 18.73 |
| Displayed FPS, window 2 | 17.66 | 18.88 |
| Mean displayed FPS | 17.47 | 18.81 |
| Displayed p95 gap, both windows (ms) | 91.67 | 83.34 |
| Mean GPU frame span (ms) | 55.60 | 52.22 |
| Foliage color pass `fed302d791a4ba43/0fb4823639295a2d` (ms) | 7.410 | 5.218 |
| Paired depth pass `d98076e4148db34f/31939e82a58a9fbc` (ms) | 0.219 | 0.172 |
| Indirect mesh groups, eight readbacks | 341 | 251–252 |
| Model color pass (ms) | 5.264 | 5.230 |

The 7.7% displayed-FPS improvement accompanies a 26% decrease in the
guest-generated mesh groups and 29.6% shorter time in the expensive foliage
pass. The model pass stays approximately constant. The matched screenshots
show the same checkpoint, trees, nearby floor cover and HUD. The pre-existing
atmospheric washout limits inspection of finer detail. This comparison
qualifies the combined turf and distance preset in this scene. The separate
contribution of each authored field remains unmeasured.

An earlier stationary mesh-stage capture had 465 complete groups out of
491. In those complete groups all 19,804 valid triangles sample ground
plant material layers. The exact texture-array mapping identifies Ramie
(layer 64, 5,978 triangles), WoodSorrel (71, 2,804), Violet (69, 2,532),
Fern (58, 2,502), Savatieri (68, 2,281), Mugwort (62, 1,754), Sanicula
(65, 1,096), Hylomecon (60, 462), Ivy (48, 222), Hydrocotyle (59, 119)
and LampPlant (61, 54). Some named plants have grass-cut behavior authored
and Ivy has an `OnWall` setting. The separate `IsEnableUndergrowth4` flag
is true in this scene. A layer-off diagnostic can measure the effect of
disabling that authored category, with possible appearance and interaction
changes. The measured reduced preset retains that flag and all tree flags.

The independent 15-second movement smoke test on the reduced clone uses
right-stick turns in both directions followed by forward and backward
movement. It records 16.98 displayed FPS, a 91.67 ms p95 gap and a
150.01 ms maximum. The resulting screenshot retains the gameplay HUD and
position in the same area. A matched moving full-quality run and interactive
grass-cut quality comparison remain open. The reduced profile is appropriate
for a trial on this tablet, with full quality immediately available through
the original resource image.

The stronger layer experiment adds `--disable-undergrowth4` to the same
reduced preset. Its 620-byte resource SHA-256 is
`be1b403a588d5e3d47e39614423671bc9a9adf1a2689015de9460e2cb3e87fa2`.
The actual guest read reports FNV-1a `705bc90730fe1000`. Both stationary
windows and the scripted movement complete with the original corrected
shader bundle. The two stationary windows measure 19.16 and 19.21
displayed FPS (mean 19.19) and p95 gaps of 83.34 ms. The foliage color
pass falls to 1.193 ms, the paired depth pass to 0.055 ms, and all eight
indirect records contain 51 groups. The mean GPU frame span is 50.55 ms.
This confirms that the independent authored category accounts for most of
the remaining hot mesh work. The 15-second movement window measures
17.06 FPS, with a 91.67 ms p95 and 183.34 ms maximum displayed gap.

The layer-off view visibly loses ground plants on the left of the path
and around the staircase. The captured HDR target at present 6430 after
the foliage color pass (`foliage-sparse-layer-off-pass/pass_30.ppm`)
shows the same loss before the atmosphere pass. Tree canopies and large
ornament plants remain visible. Interactive plant behavior remains open.
The additional 0.38 stationary FPS over reduced and comparable movement
cadence favor reduced as the current Adreno 840 trial profile. The
layer-off variant is available as a lower-quality diagnostic option.

Two further mesh candidates were prepared offline from the corrected bundle.
The compact-output pair changes only the depth and color mesh modules. The
existing subgroup quad and triangle counts produce an actual vertex count
of `4*quads + 3*triangles`; the captured complete workgroups allocated or
exported 59,520 vertices for 49,518 distinct referenced vertices. Using the
compact count in the existing mesh-output operation and vertex export loop
would reduce those exports by 16.8% for that capture. The second family
uniformly suppresses every fourth or every second absolute workgroup in
both paired shaders, retaining the original indirect arguments. All raw and
production indirect-transformed candidates pass Vulkan 1.2 SPIR-V validation
with unchanged reflection and 3,096 untouched shader payloads. A distributed
group gate can change visible leaf identity as guest visibility compaction
reorders the list.

The compact-only candidate (bundle SHA-256
`9fde97cf12f6f61301d4fdf2a45bee09d9ab2cc386208247b2ebec6ae072cfb5`)
was tested on a separate clone using the already measured reduced overlay.
At the first exterior material compilation near present 3753, the Android
process aborted after preparing the `fed302d791a4ba43` variant. The host
stack reached `malloc`, `_Znwm` and `libllvm-qgl.so`; the logged Vulkan
allocation peak was 5760 MiB. This is consistent with earlier native compiler
allocation failures in this route. The experiment provides no gameplay or
FPS result for the variant and leaves the shader candidates disabled. The
corrected original bundle is restored for the layer-quality comparisons.
The offline build, validation and bundle manifests are in
`perf-corrected-20261219/foliage-compact-vertices/` and
`foliage-quality-20261219/mesh-density/`. The additional authored prototype
audit in `foliage-quality-20261219/authored-layers/` has candidate leaf-count
edits for four original prototype resources with no explicitly enabled cut,
wall or flower fields. Their inherited behavior, runtime count semantics and
globally shared resource scope need qualification before use.

The selected manual profile is `player-foliage-reduced-env.txt`, SHA-256
`ddd783f44707ad573066eb4582ba1e8ac2450ff6805c60583f2f923ce9d032f6`.
It uses the original corrected 3,098-entry shader bundle, the six vertex
and two compute alternatives and FSR-preferred auto reconstruction,
with `DM_ROMFS_OVERLAY` pointing to `foliage-overlays/sparse-reduced`.
The full fallback `player-foliage-full-env.txt` is byte-identical to the
previous manual FSR performance profile. The lower layer-off trial is
archived separately as `player-foliage-layer-off-experimental-env.txt`.
All three configuration files are hash-verified on the portable microSD
app files directory. The quality selection applies to child Kokiri Forest
only. Automatic selection for other GPUs and other scenes is pending
measurements and title-specific asset qualification.

All diagnostic saves remain in separate adopted-microSD slots. The signed
v12 app and original `vertexssa1218` slot retain their adopted paths.
The portable `env.txt` is restored to the manual reduced preset after
one-time menu input on boot. The original slot successfully commits and
reaches the same playable forest checkpoint. The first 20-second window
at presents 4244–4606 on the player's slot measures 17.94 displayed FPS,
with an 83.34 ms p95 gap and actual FSR reconstruction confirmed in the log.
The subsequent warmed window at presents 5552–5909 measures 17.69 FPS
with a 91.67 ms p95 gap. Eight indirect readbacks in the player's running
scene each show 252 groups, confirming that the reduced resource is active.
Despite that verified reduction, this session's full-frame cadence remains
near the earlier original-slot observations. Mean GPU frame span during
presents 5550–5900 is 54.87 ms versus 52.18 ms on the reduced diagnostic
clone, and mean replay CPU time is 22.80 versus 21.42 ms. Further matched
original-slot runs are needed to attribute that session-to-session variation.
The 7.7% gain above is the controlled clone comparison. The player is left
running the selected profile at the original gameplay checkpoint.
The eight new synthetic overlay tests pass, as does the broader Android
tool suite (62 passed, 23 skipped). The generated symptom index is current;
the general link check reports existing missing game and Skyrim documents.
See `foliage-quality-20261219/REPORT.md` in the game work folder for the
reproduction scripts and capture inventory. On-device captures and test
manifests are in the portable app files `foliage-quality-evidence/` directory.

### Streaming, frame pacing and volumetric lighting checks (2026-12-19)

The retained Reduced foliage overlay, corrected 3,098-stage bundle, six
vertex and two compute alternatives, and FSR-preferred auto backend remain
the baseline. The player's stationary long-running post-Saria save provides
four 30-second live cache-policy windows. Both microSD volumes are verified.

| Cache retention | Off A | On A | On B | Off B |
| --- | ---: | ---: | ---: | ---: |
| Displayed FPS | 18.18 | 17.74 | 18.00 | 17.61 |
| Restore samples | 12 | 12 | 11 | 23 |
| Median backing read (ms) | 8.751 | 0.307 | 0.238 | 0.841 |
| Median CPU restore time (ms) | 16.122 | 6.922 | 8.125 | 18.571 |
| Longest displayed gap (ms) | 116.67 | 916.72 | 341.69 | 166.68 |

The 836 ms file read during On A is a previously discarded or reclaimed
range. Retention improves ordinary reads without establishing an average-FPS
gain, and the policy is restored afterwards. Repeated storage-offset
`0x10e8600` D32 images of roughly 512–534 pixels square account for many
restores. The long-lived cache expiration leaves their GPU work coupled to
a CPU wait for the snapshot or restore fence.

The v13 test package adds opt-in queued restoration and 3D compute capture.
Four same-run 25-second windows on an independent committed post-Saria
clone use one common retained-file-cache policy and alternate synchronous
and queued restores. The new ring's GPU submission remains independent of
any later refused main command buffer.

| Restore mode | Sync A | Queued A | Queued B | Sync B |
| --- | ---: | ---: | ---: | ---: |
| Displayed FPS | 18.15 | 18.17 | 18.13 | 18.25 |
| Actual restore count | 11 | 6 | 13 | 11 |
| Median CPU restore (ms) | 13.847 | 0.537 | 0.665 | 7.582 |
| Median CPU copy/fence wait (ms) | 6.410 | 0 | 0 | 7.190 |
| Median queued submission overhead (ms) | — | 0.088 | 0.077 | — |

The queue submission eliminates most measured restore-thread wait but
retains GPU transfer work. All 19 candidate-window restores use the ring,
with zero ring wait in the measured traces. The two modes have similar
stationary throughput. The diagnostic images remain visually consistent.
Further movement, byte-level and clear-overwrite validation is required
before selecting a new default.

The excessive outdoor brightness is independently measurable in the
corrected shader bundle. Two controlled fragment alternatives reduce
the 3D atmosphere contribution using a pre/post-LUT blend, leaving the
downstream auxiliary contribution and alpha, and scale the tone mapper's
powered bloom input while leaving its scene matrix and ACES formula.
Variants 15 and 16 implement atmosphere mix 0.50/0.25 and bloom scale
0.35/0.20 respectively under the existing per-key live selector. The
original control, individual previews, and combined previews all execute
in a single stationary view. The 0.25/0.20 pair improves canopy and path
visibility, although the brightest background and foreground remain
overexposed. A separate compute experiment scales the integrator's exact
positive exponential slice delta, using factors 0.25 and 0.08, and leaves
the uniform data, output storage, coordinates and reflection unchanged.
Triforce's archived opt-in atmosphere workaround uses the same kind of
slice-delta adjustment. Its source comments link earlier fog defects to
incorrect upstream GPU work or raw reads. The workaround's existence
does not establish the cause of this port's defect.

The v13 volume capture of `5b2bb0924ecc403b` at present 4349 includes
all six actual 128×72×96 images, two 32-bit packed-RGB sampled inputs and
one R16F sampled input, matching storage outputs, actual samplers, two
constant buffers and push data. The independent FP32 recurrence and packed
texel reconstruction match all 65×37×49 written voxels as follows:

| Output | Within 1 packed ULP | Within 2 packed ULP |
| --- | ---: | ---: |
| B4 extinction | 99.9989% | 100% |
| B5 scatter | 99.9963% | 100% |
| B6 scalar | 91.08% | 99.9745% |

No texels change outside the expected output extent. At the dark canopy
lookup the predicted scatter RGB is (.6361,.5297,.4337), versus the
actual (.6323,.5262,.4290). The integrator and the supplied coefficients
reproduce the excessive additive term. The independent capture and CPU
reference for coarse mask filter `739ed28066f58ca3` at present 7619 also
match all 15,675 written RG texels byte for byte, with unchanged padding.
The remaining upstream contributor is `9ed48d1011f1b48b`, which generates
coefficients and blends previous integrated history under a guest-authored
temporal flag. The 3D capture and mask evidence narrow the diagnosis;
they do not independently establish incorrect history or raw light-probe
data. Keep quality attenuation optional while investigating the upstream
inputs. See `visual-quality-20261219/` and `streaming-pacing-20261219/`
for capture manifests, CPU scripts, previews, shader hashes and timing logs.

The v14 package independently verifies four real queued restore transfers
byte for byte, covering 11,519,440 D32 bytes at 522², 524² and 1440×810.
The proof-only `DM_VK_IMAGE_CLEAR_PAGED=1` trace identifies 35 whole-depth
clear opportunities before the timed trials, including the recurring
shadow-map family at offset 17729024. The fully guarded mode `2` performs
the guest's full-depth overwrite in an independently submitted clear,
without loading previous pixels, and retains the normal folded clear.

Four 15-second windows keep queued restore enabled and cache retention
off, comparing proof-only and actual elision. The movement smoke test
uses active elision and queued restoration.

| Measurement | Proof A | Clear A | Clear B | Proof B | Clear motion |
| --- | ---: | ---: | ---: | ---: | ---: |
| Displayed FPS | 18.64 | 17.79 | 17.77 | 18.30 | 17.49 |
| Ordinary restore calls | 8 | 0 | 0 | 8 | 3 |
| Skipped restore calls | 0 | 8 | 7 | 0 | 1 |
| Skipped bytes | 0 | 8,782,316 | 7,658,860 | 0 | 1,052,676 |
| Median CPU restore or clear (ms) | 9.222 | .162 | .175 | 18.151 | .184 clear |

All 24 successful elisions in the complete test omit 26,225,976 backing
bytes with no observed visual coverage regression in the stationary
screenshots and scripted movement. The two clear-window samples contain
989.7 and 912.1 ms long frames at presents 5893 and
6325. Both report approximately 31 ms of frame work and no restore at
those presents. The precise cause of the remaining stall is open, so
the observed skipped transfers establish a local improvement without
establishing a whole-frame FPS gain. Enable only as a trial behind the
explicit quality/performance environment. The queued/clear and capture
diagnostic changes remain optional; all existing texture storage and
full-capture fallbacks are available.

The two additional read-only fragment range-cache candidates
`d3bcaa28dad87c2b` and `9e0fe6dcac81a741` target 13 draws each in a
previously captured 128×128 environment-face pass. The original corrected
bundle and prepared control modules are hash-verified, and both
alternatives pass Vulkan 1.2 validation with the non-helper code, physical
read path and reflection unchanged. Both alternatives load on v13. An
isolated pass-profile comparison ending at presents 10200 and 11400 shows
shorter matching GPU intervals for the expensive 128×128 face sequences:

| Draws per face | Original (ms/call) | Candidate (ms/call) |
| ---: | ---: | ---: |
| 145 | 25.867 | 22.804 |
| 124 | 22.867 | 20.543 |
| 152 | 21.344 | 18.891 |
| 100 | 14.645 | 13.624 |
| 102 | 4.718 | 4.662 |

The sampled occurrence counts vary across the two profiles, so the
per-call values are the direct comparison. Displayed FPS during the
instrumented windows improves from 17.67 to 18.06 (p95 100.01 to
83.34 ms). In four quiet 15-second windows with profiling disabled, the
candidate displays 18.43 and 18.30 FPS around controls of 16.84 and 16.82.
Both controls include approximately one-second display gaps, so the
whole-frame difference cannot be attributed solely to shader throughput.
The local GPU interval evidence supports continuing the scoped shader
trial. The exact bundles and interface proofs remain available in
`cubemap-model-opt-20261219/`, with live evidence in
`streaming-pacing-20261219/model-*`.

The v14 partial capture of `9ed48d1011f1b48b` at present 4352 selects
17 of 22 reflected descriptors, preserving the actual mask, coarse
scatter, noise, previous coefficient volumes, three generated volumes,
and selected buffers. The mask proof identifies 49,249 masked voxels,
all with zeroed output, and no changed output padding. The actual previous
history samples B16/B17/B18 have the scale of the previous **coefficient**
scatter, scalar and extinction outputs, respectively, and match the
corresponding new coefficients closely. They have a distinct scale from
the output target's previous integrated contents, confirming the
intentional ping-pong relationship. Conflating image identities across
frames would give a misleading integrated-history hypothesis.

An opt-in one-word compute branch probe forces the existing direct
no-history path without changing its direct coefficient writes or mask.
The actual alternative runs at present 4595. Downstream integrator
captures at 4507 (original) and 4816 (no-history) show shared nonzero
coefficient means increasing by 4.31% for extinction, 16.53% for
scatter, and 1.79% for the scalar. The zero occupancy agreement between
the two scatter/extinction captures is 99.80%. Integrated canopy
scatter changes from (.7308,.6038,.4943) to (.6459,.5375,.4495), but
overall scatter increases. The integrator remains numerically accurate
for both captures, and disabling history leaves the pronounced visual
washout. Retain the authored history. The unresolved source is upstream
local scattering inputs, scene lighting or light-probe production.

The provisional outdoor lighting preset combines the 0.08 integrator
slice scale, 0.20 powered bloom and 0.65 multiplier on the original
exposure product. These shader edits preserve the input and output
interfaces, actual uniform values, ACES arithmetic and HUD composition.
In the v13 exterior clone, the dark-canopy screenshot-region median
display luma drops from .937 to .490 and the path region from .917 to
.734. The 0.75 exposure alternative gives .535 and .768 respectively.
These measurements describe display-encoded screenshot regions with
scene animation present. Bright sky leakage and material highlights
remain visible.

An independent starter-house clone on v14 checks both exposure variants
with actual integrator and tone-map alternatives confirmed. The character,
room details and gameplay instructions remain visible in all three
screenshots. The 0.65 version has a darker wall-region median display
luma (.169 versus .270 original and .193 at 0.75). Select the 0.65 trial
for the current user's overbright forest view and retain 0.75 and original
lighting as explicit alternatives for darker scenes. Camera movement and
other environments still require visual qualification. See the previews,
exact region coordinates, alternate-module source and hash manifest in
`visual-quality-20261219/`. The broad lighting workaround is separate
from the corrected integer-layer shader bundle and can be removed without
restoring any broken material shader.

The scene-quality inventory and device qualification proposal in
`foliage-coverage-20261219/` verify 43 extracted scene files, with six
additional isolated candidate overlays. Only three scene resources
explicitly author both undergrowth distances. Seven scenes have low
authored divisor or blade-floor values requiring special review, and 15
inherit all quality fields. Do not apply a blanket foliage reduction.
The exact GPU/driver and title/build fingerprint proposal leaves automatic
selection disabled until further qualification. The device's existing
startup mounts RomFS before Vulkan initialization, which the future
selection mechanism must account for.

The selected player environment is `player-v14-visual-65-env.txt`, with
SHA-256 `4157e9461bf4e245916367d8ba05f3e6a2272a24de284498f629b6064b69bdfd`.
It combines the child Kokiri Reduced overlay, the prior FSR-preferred
reconstruction profile and original corrected bundle, the additional
two environment-fragment range-cache candidates and the provisional
0.08 integration, 0.20 powered bloom, 0.65 exposure control. The
variant-13 model files are byte-identical to their validated unnumbered
versions. Queued restores are enabled for the validated data-lifetime
path. Complete-depth-clear elision remains disabled in the selected
profile after its variable whole-frame measurements; the stronger clear
trial and the 0.75/original-lighting alternatives are archived separately.

Both new packages compile all 268 host sources. The targeted host tests
pass for queued restore, full depth clear, partial binding validation and
legacy capture parser rejection (seven checks). The broader Android tool
suite passes 62 with 23 skips; the existing compute-capture suite passes
11 with one skip. The documentation symptom index is regenerated.
Version 14 is installed on the mounted adopted volume, and `env.txt`, the
shader alternatives, captures and logs are on the mounted portable volume.
The original adopted `vertexssa1218` save slot is used for the final
playable check, with the one-time menu inputs stripped from the persistent
manual environment after startup. See `streaming-pacing-20261219/REPORT.md`
and `visual-quality-20261219/REPORT.md` for detailed evidence.

The original player's slot reaches the familiar post-Saria forest view
with the 0.08 integrator, exposure/bloom variant 13, both model fragment
variants and actual FSR all confirmed in the startup/replay log. The
20-second window at presents 5032–5401 measures 18.33 displayed FPS,
83.34 ms p95 and one 850 ms maximum gap. The final screenshot reports
19.3 FPS on the short-term HUD and shows restored scene detail around
the trees, path, water and character. Bright sky gaps and the strong
left-side highlight remain visible. The earlier original-slot windows
were 17.94/17.69 FPS under a different session and build. This is an
observed current-player result, with a controlled cross-build gain still
to be established. The game is left running with the manual v14 preset.

### Mesh shader lookup cache in the bundle build (2026-12-19)

A fully sampled pass report at the post-Saria forest checkpoint (v14,
FSR, reduced foliage overlay, the six vertex, two compute and two
fragment lookup-cache alternatives) puts eight native mesh shaders at
13.55 ms of GPU time a frame, all single-draw 854×480 passes:
`fed302d791a4ba43` 5.52, `604134a5262ff670` 2.05, `edeefae4c37b0257`
1.73, `73dc0b90c4082e43` 1.20, `17c8ab6419068d4b` 1.12,
`3fa631a86435d3e8` 0.69, `eed1add7c89f5d34` 0.64 and
`4c7d6be5a7717c8d` 0.60. Each holds 253 to 506 raw guest-memory reads.

`cache_lookup` refused all 27 mesh shaders of the bundle that have a
pool map. Their helper is the same 13-step search over the 8,192-row
table, but glslang compiled each 64-bit compare with short-circuit
branches, and the recognizer accepted a straight-line search only. It
now accepts a closed branching search, and the bundle build applies it
to native mesh programs. See
[the general finding](../../../docs/engine/reference/shaders.md#repeated-raw-pointer-accesses-search-every-pool-again).

| Same night, same clone of the seed save, same settings | Original bundle | Cached mesh modules |
| --- | ---: | ---: |
| Displayed fps, two quiet 20-second windows | 19.16, 19.12 | 22.68, 22.84 |
| Frame time p50 (presents 7200 to 7500) | 49.7 ms | 42.3 ms |
| GPU p50 | 50.2 ms | 42.1 ms |
| Eight mesh shaders, GPU ms a frame | 13.55 | 5.22 |
| Other keyed steps, GPU ms a frame | 32.62 | 33.60 |

Each of the eight costs 46% to 65% less a call. The screenshots show the
same scene with all geometry present; they are not frame-matched, so the
exactness evidence is the fixture: the short-circuit form of the two-pool
proof passes on the Adreno 840 with ordinary and imported pools, and
fails (128 changed bytes) when its hit test is changed from AND to OR.
The build's output for the 27 modules is byte-identical to the modules
measured, and for the 105 modules the earlier recognizer accepted it is
byte-identical to the earlier output.

The first run with only the bundle swapped aborted at the outdoor load:
`malloc` under `operator new` in `libllvm-qgl.so`, straight after the
variant line of `73dc0b90c4082e43`, Vulkan allocation peak 5760 MiB.
A changed mesh module misses the pipeline cache and compiles cold in
the game, which is the
[allocator mapping limit](../../../docs/engine/reference/shaders.md#native-compiler-exceeds-the-allocator-mapping-budget)
already recorded above. The eight pipelines the checkpoint records were
compiled outside the game (`vknvn2_replay --prewarm-recorded` linked
against the installed app's host objects, mimalloc v3.6.1 preloaded,
the app stopped): 8 of 8 created in 255 s, 9 to 57 s each, sampled peak
8,470 MiB and at most 2,100 mappings. With that cache the game loads
the scene with 709 confirmed cache hits. The other 19 changed mesh
shaders have never been recorded by the app, so a scene that uses one
compiles it cold. Not run under the validation layer.

Still large in the same report: the 128×128 environment cube faces
(about 16 ms a face, 0.7 faces a frame, 10.9 ms a frame, unchanged by
this; the next section cuts them), the 598-draw model pass (about 5 ms)
and about 58 compute dispatches (about 10 ms). Evidence is in
`mesh-lookup-cache-20261219/REPORT.md`.

### Vertex and pixel shader lookup cache in the bundle build (2026-12-19)

The 128×128 environment cube faces are mesh passes (mesh
`65d281ec666939bc`, task `a5288d0a6c4971fd`, neither with a pool map),
and their cost is in the pixel shaders: `36a7367fe0cdcd6d`,
`eac11c8140d0b809`, `239076f65dfbeb66`, `d3bcaa28dad87c2b` and
`9e0fe6dcac81a741` each make 253 raw lookups a fragment in one basic
block, through 69 different base pointers. The bundle has 20 pixel and
16 vertex shaders with a pool map, all with the translator's
straight-line read-only helper. The bundle build now caches them with
the same rule as the mesh programs. See
[the general finding](../../../docs/engine/reference/shaders.md#repeated-raw-pointer-accesses-search-every-pool-again).

| Same night, clones of the seed save, pass timing on | Mesh modules cached | Vertex and pixel modules cached too |
| --- | ---: | ---: |
| One environment face, GPU ms | 15.87 | 6.44 |
| Environment faces, GPU ms a frame | 9.94 | 3.99 |
| Other keyed steps, GPU ms a frame | 19.87 | 19.88 |
| GPU p50 (presents 6900 to 7800) | 41.7 to 42.1 ms | 37.5 to 37.6 ms |
| GPU p95 | 52.4 to 53.5 ms | 40.5 to 42.1 ms |
| Frame time p50 | 40.6 to 41.1 ms | 38.0 to 38.4 ms |

The second run took a screenshot every five seconds; its displayed rate
was not measured. The ground in front of Link reads 210 to 212 (red) in
all 20 screenshots from present 3,915 to 8,070, as in the control.

43 of the 1,032 recorded graphics pipelines hold a changed module (41
unique). `vknvn2_replay --prewarm-recorded` compiled them outside the
game in 17.9 s (11 fresh at 1.3 to 1.9 s each, 30 cache hits, peak
481 MiB), so the game loaded them from the pipeline cache. A build that
changes these modules needs that step on this GPU, as for the mesh
modules.

Compute stays as it was. 69 compute shaders have a read-only helper the
tool can cache; 11 of them run in the timed frame. Cached alone they
changed no frame-level number (GPU p50 41.3 ms against 41.7). With every
stage cached, three boots of five drew the forest without direct
sunlight for the whole session: the ground reads 100 to 108 instead of
210, Link casts no shadow, and the shadow mask pass still shows the
ground as lit. Two of those three boots compiled 20 changed compute
pipelines inside the game; the third loaded all of them from the cache.
No boot with only the compute group or only the vertex and pixel group
cached did this (two each, one with and one without pass timing).
Swapping the 11 cached compute shaders back to their originals in a
dark session, live through `DM_VK_SPV_ALT_CS`, did not bring the
sunlight back, and the logs of dark and bright sessions show no
different line. The cause is not traced, so a run that changes shaders
needs its ground brightness checked, not only its timings.

The cache is private to an invocation and starts empty. A face fragment
therefore still makes one full 13-step search for each of the 69
buffers it reads: this game holds about 4,100 memory pools at a time
(4,514 made in one run, 3,452 of them under 64 KiB), so nearly every
buffer is a pool of its own. Evidence is
in `face-lookup-cache-20261219/`.

### Frame order, command-buffer cuts and one-frame missing objects (2026-12-19)

Measured on the Y700 in clone-save sessions of the test app (version 14,
three slots, the bundle with the mesh, vertex and pixel lookup caches unless
noted). Evidence is in `cutany-20261219/`.

**How a frame is spent.** `DM_NVN_SEQ`, `DM_VK_FENCE_TRACE=1` and
`DM_VK_SUBMIT_HITCH_MS=4` give the same order every frame. The main thread
acquires, submits one handle, queues two fences and waits for the
end-of-frame fence of the frame before. The presentation thread submits
eight handles (about 104 compute dispatches, the first of them
`5a2e37058f21c8a5`), one small handle, and one handle with the whole scene
(23.6 ms of replay), then queues the fence and presents. The eight-handle
submission is committed 0.4 ms after it begins, at the host sync that follows
the raw writer, and then waits about 17 ms for the GPU to finish the frame
before; its log of written pages was empty at every sample. So a frame is the
GPU's tail after the last submit plus the scene's replay, 42 ms here. Of 599
traced frames, 16 began 24 to 35 ms late because the main thread was not
ready (frames of 51 to 63 ms): the game's own long frames.

**Command-buffer cuts.** `DM_VK_X_CUTANY=1` (a cut before any pass, live)
took a session without the raw writer from 39.3 to 32.2-33.5 ms a frame and
its recording from 24.6 to 30.05 frames a second. `DM_VK_CB_DRAWS` from 128
down to 32 made no difference with it and 16 uses up the 15 parts early
(42.7 ms). `DM_VK_PASS_SPLIT=64` with `DM_VK_PASS_SPLIT_DEPTH=1` was slower
(45.4 ms). Not in the profile: see the next finding first.

**Objects missing for one frame.** Recordings show the big tree and cliff
gone to bright sky for one frame, a rock drawn out of place, or a white
column over the scene, often again two frames later at half the size.
Counted as frames unlike both neighbours in 25 s recordings: 12 to 14 of
about 445 with the player's own bundle and settings, 34 to 41 of about 550
with the faster bundle, 1 of about 600 with `5a2e37058f21c8a5` skipped.
`DM_VK_X_CUTANY=1` does not change the rate. Not the cause, each checked:
`DM_VK_SUBMIT_SPLIT=0` and `DM_VK_UBO_SNAP=1` (rate unchanged); the game's
late frames (their times do not line up with the bad frames); the render
conditions (120 sampled frames decide the same 18 drawn and 16 skipped known
blocks; the other 700 are unknown and draw); the completion thread's report
writes (see below). Pass dumps of the last passes never caught a bad frame.

`DM_VK_INFLIGHT=2` gave 0 bad frames in 866, and with
`DM_VK_X_NOPRERESET=1` (the slot waits for the GPU only, not for the
completion thread) 0 in 949 (five frames in a row were flagged for a small
thing moving down the left edge), at 58 and 54 ms a frame. With two slots the
eight-handle submission is not replayed before the GPU has finished the
frame before; the extra time comes from the scene's submission waiting for
the eight-handle one. What goes wrong when the first 0.4 ms of that
submission is replayed and committed early is not known.

Holding only that submission is not the cure. `DM_TEST_PRESENT_LAG=1,20`
(20 ms slept before every present, so the GPU is idle when the next frame
starts and the eight-handle submission takes under 4 ms) still gave 46 bad
frames in 989. What two slots add is the other wait: the scene's submission
is replayed after the GPU has finished the eight-handle one.

More checks at three slots, none of which found the cause:

- `DM_VK_X_RACEWATCH=1` for 75 to 90 s. Three slots: 1,590 of 2,021,005
  constant ranges changed between their draw's replay and the end of its
  submission (most often the 13,568-byte block that the mesh, vertex, pixel
  and compute stages bind at register 0, which alternates between two
  addresses), and 1,189 of 288,559 storage ranges (vertex stage register 0:
  1,005 of 3,982; register 11: 83 of 27,146). Two slots: 0 of 2,062,564
  constant ranges and 239 of 299,719 storage ranges (64-byte ranges of
  `801831711ec757f4`, and the 16 KB block that the pixel stage of
  `fb1ed54be1baced1` reads at one address, every 8 to 24 frames). The watch
  cannot say who wrote a range.
- `DM_VK_SHADOW_SNAPSHOT=audit`: 0 of 20,480 handle reads from memory differ
  from the GPU's copy, and 10 of 662 frames were still bad (72 ms a frame).
- The race watch itself on and off in one session: 11 of 681 against 21 of
  1,103 (it slows the frame to 72 ms; the main thread still resumes as the
  scene's replay starts).

Two explanations fit every run: the scene's replay reads on the CPU
something the frame's compute has not written yet, or a game thread changes
something in its first 9 ms after the end-of-frame fence that the replay
reads later than the console would. `DM_VK_X_PRESENT_SERIAL` (live, off by
default, `gfx_vk_core.c`) separates them: 1 holds the presenting thread's
first submission after a present until the GPU has finished the frame before
(the run above says this is not enough), 2 makes each of that thread's
submissions wait for its last one, 4 holds every other thread's fence wait
until the frame being replayed is presented. Measured with test app
versions 16 and 17: see the next section. 4 deadlocks the game and is not a
valid test.

### Slot counts, the GPU limit and the tablet's clock caps (2026-12-19)

Test app versions 16 and 17 on the Y700, clone-save sessions, the bundle with
the lookup caches, the same still view in Kokiri Forest unless noted. A frame
is counted when 16-pixel blocks differ from both neighbouring frames outside
the blocks that animate. Evidence is in `cutany-20261219/` (`s2t/`, `s4t/`,
`s8t/`, `pd8/`, `s12t/`, `v17a/`, `v17t/`, `v17m/`).

**Slot count decides the missing objects.** A frame has four submissions, so
with N slots the scene's submission gets its slot back after N / gcd(4, N)
frames.

| `DM_VK_INFLIGHT` | Scene's slot comes back after | Frames with objects missing or moved | Frames a second |
| ---: | --- | --- | ---: |
| 2 | 1 frame (half a frame of submissions) | 1 of 1,768 | 17 to 18 |
| 3 | 3 frames (each slot takes every kind) | about 3.4% | about 24 |
| 4 | 1 frame | 43 of 4,412 | about 25 |
| 4, `DM_VK_X_PRESENT_SERIAL=2` | 1 frame | 0 of 997 | about 20 |
| 8 | 2 frames | nearly every frame (424 of 464, 426 of 465) | about 25 |
| 12 | 3 frames | 0 of 6,176 (2 flagged: a character walking in) | 24.0 to 25.1 |

At twelve slots a 30-second recording while turning the camera and moving
shows the scene complete in the 16 consecutive frames looked at; the counter
cannot judge frames in motion. Twelve slots leave 0.43 to 0.72 GiB of system
memory available against 1.27 GiB at four, so the count is not in the
profile yet.

**Eight slots are a different fault, not more of the same.** Whole objects
and terrain are missing or displaced in almost every frame, and
`DM_VK_X_PRESENT_SERIAL=2` does not help (435 of 465). A one-frame pass dump
(`pd8/`, `DM_VK_PASSDUMP_DEPTH=1`) shows the terrain depth pre-pass (pass 31,
854×480, twelve strip draws of 2,814 indices, vertex shader
`5ccdd001a21f5594`, one 260×260 R32F height tile a draw) writing a false near
polygon as a vertical band; the passes before it are right. Skipping that
shader leaves other large objects missing (227 of 241). Its constants as the
replay reads them are the same in 64 presents: the game keeps two address
sets that alternate by frame (register c4 at `0x5fe94a1600` and
`0x5fe9411600`, c0 and c3 likewise), and only the time rows change. So a slot
that comes back two frames later meets the same parity of the game's double
buffers; what goes stale there is not found. Rates unchanged at eight slots
with `DM_VK_LRZ_TOUCH=0`, `DM_VK_RD_TOUCH=0`, `DM_VK_X_NOKEEP=1`,
`DM_VK_X_LANDCUT=1` and `DM_VK_X_CUTANY=1`. Also ruled out: the render
conditions (a scene has 678; 644 unknown and drawn, 18 known drawn, 16 known
skipped, the same in 7 traced frames: a once-a-frame guard), copied pools
(every pool is zero-copy), the query pools (sized by slot count), dedicated
primaries (recorded again at each use) and the lookup cache's private
variable (it has a zero initializer). 5, 6, 7 and 16 slots are not measured.

**The raw writer's wait is not the limit.** `5a2e37058f21c8a5` stores 10
pages a frame, two sets within `0x5ffbdd2000` to `0x5ffbefa000` that
alternate by frame (`DM_VK_X_GMEM_PAGES=1`), and the host waits 11.4 ms a
frame for it in `vk_gmem_finish`. With `DM_VK_X_GMEM_NOWAIT=1` the frame's
work falls from 37 to 29 ms and the rate stays: 25.4 to 25.8 against 24.0 to
25.1 frames a second. The wait moves to the next place that needs the GPU.

**The frame is GPU-bound.** At twelve slots `gpubusy` reads 82 to 91%; the
presenting thread uses 51 to 65% of one core and the game's main thread 6 to
7%. A pass report at stride 3 (276 steps a frame, 35.4 ms summed) gives, in
ms a frame: compute 10.5 (61 dispatches), the 854×480 passes of many draws
8.7 (the model pass `ab5204b877414894/a1a56cf6d62ae798` 5.0), the single-draw
854×480 mesh passes 5.8, the environment cube faces 4.0 (0.63 faces a frame),
427×240 passes 1.5, 1000×1000 shadow passes 1.2. Dropping every pass's depth
and colour loads and stores (`DM_VK_X_DEPTH=1`, `DM_VK_X_COLOR=1`) gives
27.2, 27.0 and 27.9 (both) against 27.1 frames a second, so the cost is the
game's shading. After those two switches the picture stayed white with them
off again; restart the session after using them.

| Twelve slots | Frames a second |
| --- | ---: |
| Still view | 24.0 to 25.1 |
| Still view, `DM_VK_X_CUTANY=1` | 26.3 to 27.1 (0 of 2,269 frames flagged); 25.2 in a second view |
| Still view, `DM_VK_X_CUTANY=1` and `DM_VK_X_GMEM_NOWAIT=1` | 26.0 to 26.6 |
| Turning the camera, `DM_VK_X_CUTANY=1` | 18.7 (frame p50 46 to 48 ms, p95 73 to 81; GPU p50 40 ms) |

**The tablet caps its clocks by policy.** With thermal status 0 and no CPU or
GPU cooling device active (GPU 54 to 57 °C), `scaling_max_freq` is 1,996,800
of 3,628,800 kHz on cores 0 to 5 and 2,438,400 of 4,396,800 on cores 6 and 7,
and the cores run at those caps. The GPU clock cannot be read (`gpuclk`,
`devfreq` and the rest are refused; only `gpubusy` is readable). The settings
show Lenovo's game mode on (`zui_playing_mode=GameMode`,
`key_game_assistant_game_mode=1`); which performance level that is was not
found. 30 frames a second is not reached: it needs about 30 ms of GPU work a
frame where the still view takes about 34 and a turning camera 40.

**With the tablet's performance level (same day, evidence `cutany-20261219/pm1/`, `pm4/`).** Lenovo's game assistant
keeps the level per game. `game_helper_game_mode` reads 1 (balanced) or 2 (performance) for the game in front, and
writing 2 with `settings put global` applies it at once (caps 2,496,000 and 4,608,000 kHz) until the app is started
again. Still view, clone-save sessions of test app version 17:

| Slots, performance level | Frames a second (recorded) | Frames with objects missing | Memory available |
| --- | ---: | --- | ---: |
| 12 | 29.1 to 29.5 (frame p50 32.5 ms, GPU p50 32.5 ms) | 0 of 2,199 (2 flagged: falling leaves) | 0.26 to 0.56 GiB |
| 12, balanced level, same session | 24.4 to 26.2 | 0 of 1,913 | |
| 4 | 28.4 to 29.2 | 7 of 711, 7 of 729 (trees gone to sky, a white band) | 1.25 to 1.36 GiB |
| 4, `DM_VK_X_CUTANY=1` | 29.0 | 19 of 724 | |
| 4, `DM_VK_X_PRESENT_SERIAL=2` | 25.3 | 0 of 633 | |

`DM_VK_X_CUTANY=1` no longer changes the rate at twelve slots (29.1 and 29.3 against 29.5). Turning the camera at
twelve slots gives 23.1 frames a second with the picture complete in 16 sampled frames; the long frames there are GPU
time (41 to 65 ms). The twelve-slot session had 5 frames of 500 ms or more in about 15,900 (three of about 1 s, the
time spent outside submission and present) while the app was paging from swap; the four-slot session had none in about
6,900. Whether memory causes them is not shown. Vulkan allocations differ by only 90 MiB between the two (6,962 against
6,872 MiB live), so the missing 0.8 GiB at twelve slots is not in the host's own allocations.


### The missing objects were terrain tiles that were never uploaded (2026-12-20)

**Cause.** The game fills its terrain tiles on the CPU, straight in pool memory after `nvnTextureInitialize` and with no
NVN flush: per terrain patch a 260×260 R32F height tile, 260×260 material tiles (format 0x25, one or two layers) and a
260×260 RG8 texture with nine levels that the game bakes once from the height tile at scene start (pass 5 of present
3743, shaders `4311a2c62dbc4e67` / `0dde66011176ee8e`). The profile did not declare CPU-filled textures, so the Android
host resolved the height and material tiles as textures nothing fills and never wrote their images. They held whatever
memory the driver gave them. The terrain's vertex shader (`5ccdd001a21f5594`) displaces by the height tile, so garbage
there raised the ground into the vertical bands, hid or moved what stands on it and showed other textures' texels where
the material tiles are read.

The number of submission slots never decided a race. It decided which freed memory (scratch blocks, older images) the
driver handed to these images when the scene loaded: zeros at twelve slots, garbage at eight in 9 of 10 boots, sometimes
at three and four. That is also why the state was entered at scene start and no live switch healed it.

**The twelve-slot picture was not correct either.** With the tiles at zero the ground is flat: white strips along the
path and the fence and open water at the lower left of the still view in Kokiri Forest, where the real tiles raise
grass-covered ground. Nothing flickered, so the frame counter and I passed it. Compare
`cutany-20261219/ring-at/rp12.mp4` (before) with `ct8b.mp4` (after).

**Evidence** (`cutany-20261219/ring-at/`, test app version 20, twelve slots with `DM_VK_X_RING=8` as the reproducer):

- `DM_VK_TEXLOG=all` (`tl8-log.txt`): 20 R32F height tiles and 28 material tiles logged as `no-layout` with distinct
  non-zero storage hashes, `flushed 0`, and no `wrote-` line for any of them; the 19 baked RG8 textures are
  `wrote-attach`. `packaged textures: first uploads 0` in every clean and broken log.
- `DM_VK_B2TLOG=1` (`bt8-log.txt`): 6,117 buffer-to-texture copies at boot and scene start, none into a 260×260 texture.
- `DM_VK_TRACE_PASS=31` in a broken session (`ps8-trace31.txt`): each of the twelve terrain draws samples one height
  tile and one material tile of the same pool.

**Fix.** `game.tsv`: `tex_flush_upload on` and `tex_dirty_upload on`, the keys Mario Kart World's profile
(`0400C3F00006E000`) sets for the same tiles and Tears of the Kingdom's for its streamed textures. No core change.
The tiles now log as `pkg-block` uploads (19 height, 41 material in `ct8a-log.txt`).

**Result** (test app version 21 `npu-cpu-tiles`, the bundle with the lookup caches, still view, clone-save sessions):

| Session | Frames with objects missing or moved | Frames a second |
| --- | --- | ---: |
| Twelve slots, ring 8, balanced level, three boots (`ct8a`, `ct8b`, `ct8c`) | 0 of 303, 0 of 308, 0 of 298 (broken in 9 of 10 boots before) | about 25 |
| Four slots, performance level (`ct4a`, `ct4-perf/`) | 0 of 5,204 (2 flagged: a falling leaf); 43 of 4,412 before | 29.4, 29.0, 28.4 (frame p50 32.0 to 32.7 ms, p95 about 42) |
| Three slots, performance level (`ct3a`, `ct3-perf/`) | 0 of 3,484 (6 flagged in a row: one falling leaf); about 3.4% before | 29.1, 29.0 (frame p50 33.3 to 34.4 ms) |
| Six slots, performance level (`ct6a`, `ct6-perf/`) | 0 of 3,446 (13 flagged: falling leaves, single blocks moving down) | 28.6, 28.9 (frame p50 32.3 to 32.6 ms) |
| Four slots, performance level, turning the camera for 30 s (`ct4-turn/`) | scene complete in the 9 frames looked at; the counter cannot judge motion | 21.3 (frame p50 39 to 49 ms) |

So the slot count no longer decides the picture, and it does not decide the rate either: the frame is GPU-bound at about
29 a second in the still view at 3, 4, 6 and 12 slots. Four slots left 1.36 GiB of system memory available; the three- and
six-slot sessions that followed read 0.60 to 0.69 GiB, which is the tablet's state after several sessions and not a slot
effect that was measured. The write-protection of the registered textures costs 608
faults in the whole session, nearly all before the scene.

**Leads that this closes** (none of them was the cause): the timing of the replay's CPU reads (race watch: 0 of
2,360,913 words changed), stale mapped scratch (`DM_VK_X_POISON`, removed again), a lazy pool's swap losing writes
(`DM_VK_X_POOLSWAP`: 0 of about 4,400 spans, removed again), buffer-to-texture sources read late (`DM_VK_B2T_SNAP=1`),
the image file cache, linear texture refresh, occlusion queries, render conditions, the per-slot global-memory map and
the presenting thread's waits (`DM_VK_X_PRESENT_SERIAL`). The 3.4% at three slots has the same look and is
taken to be the same fault; three slots and the black bands at six slots (2026-11-23) are not measured again with the
fix. `DM_VK_X_RING` and `DM_VK_X_RACEWATCH=2` stay as measurements.


### The one-second stalls are microSD reads and writes of the GPU image file cache (2026-12-20)

With the picture correct, the still view at four slots (performance level, test app v21, session `ct4d`) ran at about 29
frames a second and stopped for 0.5 to 1.05 s six times in 36,000 presents (20 minutes). The same stalls are in the
2026-12-18 session log. They are not the recorder (they happen with no recording), not a submit or fence wait
(`DM_VK_SUBMIT_HITCH_MS=400`: none), not the present ticket's wait (`@pq_wait_ms` about 0) and not a graphics suspend
(no such log line).

**Where the time goes.** `DM_HITCH_DUMP=500:200` shows the game's main thread waiting on a condition variable and its
'Presentation Thread' inside a host graphics call. Sampling that thread's `/proc/<pid>/task/<tid>/stat` eight times a
second shows it in state D (uninterruptible, in the kernel) for 4.5% of 2,156 samples, and for 0.36 to 0.86 s at each
stall. With `DM_VK_IMAGE_RESTORE_TRACE=1` (live) the stalls are of two kinds:

- **A read.** Three stalls of 755 to 854 ms are each one image read back from the cache's backing file: 1 to 4.6 MiB,
  saved 1,972 to 6,892 presents before. Reads of images saved a few seconds before take 17.6 ms a mebibyte (median of
  47).
- **A save.** The 479 ms stall at frame 30315 has a 0.4 ms restore beside it: a 523x523 depth image became old enough to
  save at that present, was saved, and was read back three presents later from the kernel's cache. A save is a `pwrite`
  and then `posix_fadvise(POSIX_FADV_DONTNEED)`, which makes the calling thread start the write to the card; which of the
  two calls waited was not measured.

**The cause is the card going to sleep.** The backing file is in the app's private folder, which is on the adopted
microSD (f2fs) when the app is installed there. A 1 MiB read at a random offset of a file on that card, from the shell
(`dd`; a 515 MiB file on the card and a 288 MiB one on internal storage, so the kernel's cache rarely answers):

| Idle before the read | microSD | Internal storage |
| --- | ---: | ---: |
| 0 to 2 s | 28 to 34 ms | 13 to 22 ms |
| 4 s | 804 ms | 13 ms |
| 6 s | 719 ms | 24 ms |
| 15 s | 959 ms | 29 ms |
| 20 s | 896 ms | 16 ms |

(One 10 s gap read 28 ms on the card: something else had just used it. The times include starting `dd`, about 9 ms.)
So the card, or its controller, sleeps after about 3 s without I/O and takes 0.7 to 1.0 s to wake, whatever the size of
the read. Any access from the thread that replays the frame after a quiet spell is one stalled frame of that length.

**Why there is so much traffic.** The scene holds about 1,460 MiB of GPU images against the profile's
`DM_VK_IMAGE_BUDGET_MB=768`, so the budget is never met and every sweep saves whatever has been idle for 60 presents:
46.9 saves and 26.6 restores per 1,000 presents. Of 54 restores in one minute, 45 were a single square D32F target at one
pool offset whose side steps between 514 and 526 texels: each size is an image of its own, used for a while, saved two
seconds later and read back when its size returns (median 84 presents after its last use). 47 of the 54 read the card.

`DM_RENDER_SCALE` does nothing for this title: the profile has no render-state page, so the host never applies it (no
"3D views rendered at" line in the log). The 0.75 run of 2026-12-20 measured nothing, and the preset's `1.0` is a no-op.

**What was tried** (test app, four slots, performance level, the same still view; "stalls" are frames over 300 ms after
the scene is up, "slow reads" are backing-file reads over 5 ms):

| Session | Saves / restores per 1,000 presents | Slow reads | Restores over 100 ms | Stalls | Frames over 42 ms | Frames a second |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| v21, cache on the card (`ct4d`) | 46.9 / 26.6 | 153 of 307 | 3 | 6 in 36,000 presents | 6.5% | 29.0 |
| v22, saves backed off (`ct4e`) | 30.5 / 14.8 | 42 of 62 | 3 | 5 in 4,200, then hung (see below) | - | - |
| v23, saves backed off, `DM_VK_IMAGE_FILE_KEEP_CACHE=1` (`ct4f`) | 31.7 / 11.2 | 17 of 141 | 7 | 7 in 12,600 | 2.9% | 29.4 |
| v23, saves backed off, backing files on internal storage (`ct4k`) | 22.7 / 11.3 | 25 of 180 (worst 28.7 ms) | 0 | 2 in 15,900 | 2.8% | 29.9 |

- **Backing off the saves** (core, quick 261220-2az): an image that came back after a save waits four times as long
  before the next one (60, 240, 960, 3840 presents). Saves and restores halve and the frames that took an extra vsync
  halve (6.5% to 2.9%, p95 45.8 to 39.6 ms). On the card it makes the stalls more frequent, because the traffic it
  removes was what kept the card awake.
- **Keeping the saved pages** (`DM_VK_IMAGE_FILE_KEEP_CACHE=1`) makes reads of recent saves free (median 0.24 ms), but
  an image that returns after minutes is read from the card all the same (its pages were evidently dropped by then, with
  1.3 GiB of memory available): 7 restores of 606 to 998 ms, ages 2,878 to 11,307 presents. A live flip
  in v21 cut the thread's kernel waits from 4.5% to 1.7% of samples. It is not in the profile: it does not remove the
  stalls.
- **Backing files on internal storage** (`DM_TEMP=/storage/emulated/0/Android/data/<package>/files/temp` in the test
  preset; internal storage in use grew by 236 MB): no restore took longer than 28.7 ms. Two stalls of 0.9 and 1.1 s
  remain in nine minutes, one with the replay thread 0.88 s in state D. The cache did not read then; the log and the
  per-frame table are still written to the card and are the likely cause, which was not measured. The recording's
  flagged frames are a falling leaf.

The test app itself was not run from internal storage: its launcher refuses a private folder outside `/mnt/expand/`
("Benchmark private files must be on adopted microSD"), a rule of the earlier benchmark setup that was left in place.

**The hang in `ct4e` was the stall dump tool.** With `DM_HITCH_DUMP=500:200` on, the session stopped presenting right
after dump 4, every thread asleep, the 'Presentation Thread' with the same frames in dump 4 and dump 5. The Android
`thread_suspend`/`thread_resume` (`engine/android/compat/darwin_compat.c`) use one park slot for every thread of a
dump and wake one waiter: a handler that has not yet seen its release can read the next thread's "parked" state, sleep
again and lose its wake. `ct4f` and `ct4k`, without the tool, took stalls of up to 1.14 s and did not hang. Not fixed.


### Where the camera looks decides the frame rate (2026-12-20)

Test app version 23 (24 for the barrier test), four slots, the tablet's performance level, the image cache's backing
files on internal storage. Evidence: `cutany-20261219/ring-at/tn4b*` to `tn4f*` in the work folder.

**Turning the camera.** One session, 30 s clips and the frame table:

| Window | Frames a second | Frame p95 | Over 42 ms | GPU mean |
| --- | ---: | ---: | ---: | ---: |
| Still view | 29.98 | 38.5 ms | 0.7% | 31.8 ms |
| Turning (`RLeft~36`) | 26.0 (v21: 22.2) | 51.2 ms | 10.6% | 37.6 ms (v21: 38.3) |
| Still, after the turn | 28.8 | 40.6 ms | 2.3% | 33.8 ms |

Version 21 lost about 7 ms a frame outside the GPU while turning (frame 45.0 ms, GPU 38.3); version 23 does not
(38.4 against 37.6). What is left is GPU work.

**Not the image cache.** While turning the cache still writes about 414 images and drops 341 CPU-filled copies per 1,000
presents, and the resident images pass 1.9 GiB for a moment (one frame of 308 ms had a GPU span of 332 ms just then,
with nothing compiled or uploaded). A boot with `DM_VK_IMAGE_BUDGET_MB=1536` changed nothing: turning 26.1 frames a
second, GPU 37.5 ms; resident images reached 2,164 MiB, so a turn walks through more than 2 GiB of images whatever the
budget. Memory available fell from 1.25-1.53 to 1.15-1.22 GiB. The profile keeps 768.

**Not the barriers.** Every compute dispatch sits between two full `ALL_COMMANDS` memory barriers
(`vk_img_barrier_all` in `gfx_vk_exec.c`), and dispatches of a few groups time at 0.1 to 0.8 ms each. A measurement
switch in test app 24 dropped the barrier before, after, or on both sides of every dispatch, live in one still view:
GPU mean 31.2 to 31.8 ms against 31.4 to 31.6 ms in the base windows between; `DM_VK_X_NOBAR=1` (render passes) 31.5.
No one-frame spikes in the 6 s clips either way. The barriers cost nothing measurable here; the compute time is the
shaders' own work (indirect dispatches show as 0x0 groups). The switch was removed from the source again.

**Twelve headings, standing still** (timed boot `DM_VK_PASS_TIMES`, about 0.3 ms dearer than a plain one; 42 s at each,
turned by `RLeft~0.8` between; ms a frame from each heading's pass report):

| Heading | GPU mean | 854x480 many draws | 854x480 one draw | Compute | Cube faces | Other |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 0 (the still view of the tables above) | 31.9 | 8.4 | 5.8 | 6.6 | 4.0 | 3.0 |
| 1 | 36.7 | 11.9 | 5.0 | 6.8 | 4.2 | 3.3 |
| 2 | 35.4 | 10.7 | 4.8 | 6.5 | 4.1 | 3.1 |
| 3 | 33.0 | 8.3 | 4.8 | 6.6 | 4.1 | 3.0 |
| 4 | 32.5 | 7.7 | 4.8 | 6.8 | 4.3 | 2.6 |
| 5 | 34.0 | 7.6 | 4.6 | 6.8 | 4.2 | 2.8 |
| 6 | 33.0 | 8.0 | 4.8 | 6.9 | 4.1 | 2.7 |
| 7 | 38.0 | 8.8 | 5.2 | 7.4 | 4.2 | 3.0 |
| 8 | 36.5 | 7.5 | 5.9 | 7.5 | 4.2 | 2.8 |
| 9 | 38.6 | 8.3 | 6.8 | 7.9 | 4.1 | 2.7 |
| 10 | 35.6 | 8.8 | 6.6 | 7.3 | 4.2 | 2.7 |
| 11 | 34.5 | | | | | |

Four headings of twelve fit in 33.3 ms; the mean is 35.0 ms, about 28.5 frames a second. The still view measured all
along is the lightest one. From heading 0 to heading 9 the growth is spread out: the foliage mesh pass
`fed302d791a4ba43` 2.0 to 3.0 ms, a many-draw pass `83c0e6f360288b46` 0 to 1.1 ms, compute 6.6 to 7.9 ms over
several small programs; heading 1 adds 3.5 ms in the many-draw scene passes. The cube faces stay at about 4 ms
everywhere. Thirty frames a second in every direction needs about 15% less GPU work in the heavier views; no single
pass holds it, and the levers left either lower image quality or are shader-by-shader work.

Booting the test bundle after a hand-back needs the warmed pipeline cache copied back first
(`vk_pipeline_cache.allstage-warm-20261219.bin`): with the player's cache in place the outdoor load compiled cold and
the Adreno compiler died in `malloc` (session `tn4a`).

### Picture-quality trades, measured live (2026-12-20)

Test app version 25 adds `DM_VK_X_EVERY=N/<key>,...` (live; see `switches.md`): a pass whose first draw has a listed vertex
or mesh shader, or a listed compute program, runs in 1 frame of N and keeps its last picture in the others. Session
`tn5a`: four slots, performance level, the current foliage overlay (`sparse-reduced`), cache files on internal storage,
standing still after nine 0.8 s turns. That landed on a light view, not on heading 9 of the scan above (base GPU 31.0 to
31.3 ms). Windows of 20 s with base windows between, a screenshot and a 6 s clip each: `cutany-20261219/ring-at/tn5a-ab/`,
comparison sheets in `quality-trades-20261220/`.

| Setting | GPU mean | GPU p50 | Picture in a still view |
| --- | ---: | ---: | --- |
| Base (4 windows) | 31.0 to 31.3 | 30.6 to 31.1 | two base shots differ in about 3% of pixels (animation) |
| Cube faces `65d281ec666939bc` every 2nd frame | 30.0 | 28.5 | no change beyond that |
| Cube faces every 3rd frame | 29.3 | 28.4 | no change |
| Leaf compute `50d3050cfa7cded5` every 2nd frame | 30.7 | 30.2 | no change |
| 427x240 pass `066f5daf12e43c71` left out | 30.8 | 30.2 | no change seen in this view |
| 427x240 pass `3500af98dd8372cb` left out | 30.9 | 30.3 | ground darker; the plants' shadows beside the path go soft |
| Atmosphere chain every 2nd frame (`9e6b00b050e30801`, `739ed28066f58ca3`, `9ed48d1011f1b48b`, `5b2bb0924ecc403b`) | 30.9 | 30.8 | flickers (19 one-frame spikes in 6 s, 0 to 2 in the others); sky haze brighter |
| Cube faces and atmosphere every 2nd frame | 29.8 | 28.7 | flickers (35 spikes) |

Only the cube faces buy a useful amount: 1.9 ms a frame at every 3rd frame, nothing seen in a still view. A slower
refresh can only show while the camera or the time of day moves, which this session could not measure (below). The
atmosphere's flicker suggests its volumes alternate by frame, so a skipped frame shows an older one; not traced.

The second half of the session does not count. Another project's instrumentation tests (`dev.seven.coverageprobe`)
opened activities over the game at 10:19, 10:20, 10:21 and 10:24. Each focus loss (`oe focus state → 3` in the log) put
the tablet back into game mode at level 1 (`game_helper_game_mode`), and GPU time rose from 31 to 37 ms with every switch
off; turning then ran at 22.9 to 23.6 frames a second. Before trusting a session, check `logcat | grep 'finished inst'`
and the performance level at its end.

### The trades while turning, and thinner undergrowth (2026-12-20)

Three sessions back to back, the tablet to itself (no other project's runs, performance level 2 at the end of each, no
focus changes). All three ran test app v25 with four slots and cache files on internal storage. Each started in the same
light view and had 20 s windows: still, then a continuous right-stick turn (`RLeft~25`). "Every 3rd" is
`DM_VK_X_EVERY=3/65d281ec666939bc,50d3050cfa7cded5` (cube faces and leaf compute). Logs, frame tables and clips are in
`cutany-20261219/ring-at/tn6{a,b,c}*`; sheets are in `quality-trades-20261220/tn6*`.

| Session | Foliage overlay | GPU °C | Still: base → every 3rd (GPU ms) | Turning base: fps (GPU ms) | Turning every 3rd: fps (GPU ms) |
| --- | --- | --- | --- | --- | --- |
| `tn6a` | `sparse-reduced` (current) | cool start | 31.5, 31.3 → 29.1 | 27.95 (35.1), 28.84 (34.0) | 29.81 (32.4), 29.66 (32.5) |
| `tn6b` | `sparse-layer-off` | second run | 31.1, 31.0 → 31.2 | 25.22 (38.3), 27.38 (35.9) | 26.19 (37.5), 26.13 (37.6) |
| `tn6c` | `sparse-reduced` (current) | 54 → 67 | 31.3, 31.5 → 29.7 | 27.75 (35.4), 26.93 (36.4) | 27.70 (35.4), 27.96 (35.1) |

- Every 3rd frame saves 1.7 to 2.4 ms in the still view in three sessions of four (`tn5a` with the cube faces alone,
  `tn6a`, `tn6c`); `tn6b` showed no saving. A still screenshot differs from the base no more than two base shots differ from
  each other (7.4% of pixels against a 5.9 to 7.4% floor of animated grass and water). While turning it saved 2 ms in
  the cool session and 0 to 1.3 ms in the warm one. No reflection lag was seen in the turning clips; the one clip with
  many one-frame spikes (37) is Navi flying across close to the camera.
- The undergrowth layer off (`sparse-layer-off`) bought nothing measurable: still GPU 31.1 ms, turning slower than the
  warm current-preset run. It visibly strips the ground plants (clover round the ferns, the bushes by the path). Dropped.
- Heat costs about 1 frame a second while turning: the third session in a row (GPU 54 to 67 °C) turned at 26.9 to 28.0
  fps against 28.0 to 28.8 cool. Real play is the warm case.
- Thin white dotted edges along tree trunks while turning are there with every switch off (`tn6a-turns.png`): not a
  trade.
- No setting reaches a steady 30 while turning. The best window (cool, every 3rd) ran at 29.8 fps with GPU p90 at
  36.2 ms. A steady 30 needs the turning GPU p90 (38 to 41 ms with the current preset) under 33 ms, about 15% less GPU work, which the picture
  trades left (cube faces, leaf, undergrowth) cannot buy.

The user chose the every-3rd trade: `android.tsv` carries `env DM_VK_X_EVERY=3/65d281ec666939bc,50d3050cfa7cded5`.

### The translator's indexed pool lookup does not help (2026-12-20)

Raw-memory compute shaders have no per-invocation lookup cache, so each raw access runs the 13-step binary search over
the pool table. The translator already has a faster path, `shader_vk.py --indexed-gmem-map`: before the search it tries
one of 1,024 hashed 2 MiB address buckets, which the host fills only for the sparse table (`gmem_index_buckets`).

Test (quick 261220-nw6, work folder `pool-lookup-20261220/`). Built from current source, the translator reproduced
`bisect.dmsv`'s code for all 73 raw compute shaders byte for byte. 69 of them took the indexed code; the 4 mixed
read/write ones kept their lookup cache, which the indexed search, a loop, no longer gets. Test app v26 added a live host
switch that filled the buckets for the plain table. Session `tn7a`, with the tablet to itself and four slots: 30 s
windows alternating the switch, still and turning, then four more with pass sampling (`DM_VK_PASS_STRIDE=1`, which the
boot sets to 0).

- The buckets named 27 of 4,511 ranges and reached 2,031 of 5,320 MiB in one step: each bucket keeps the largest range
  of the pages hashed to it, so the few large pools take nearly all of them.
- Changed compute, per frame: 5.97 ms with the buckets off, 6.26 ms with them on. Every program was equal or slower;
  the two that run as the test app's FP64-free alternates were unchanged.
- Frame GPU: still 31.5 to 31.9 ms off against 31.8 to 31.9 on; turning 34.9 to 36.4 off against 35.1 on. The indexed
  bundle with the buckets off is about 0.3 ms over the original bundle's sessions (`tn6a`, `tn6c`), within the noise.
- The picture is unchanged (sunlit ground 183 to 190 red in every still window, as before; the dark-ground fault reads
  about 105).

The switch was removed again. A gain would need an exact page index (every range reachable in one step), and the
ceiling is small: the raw compute outside the alternates is about 2.6 ms a frame, and the vertex and pixel hints of
2026-12-19 took a reflection face only from 6.44 to 5.99 ms.

### Cuts before any pass take turning to 98% of frames on time (2026-12-20)

Where a turning frame's time goes (session `tn8b`, `DM_VK_FENCE_TRACE=1`, `DM_VK_SUBMIT_HITCH_MS=1`, `DM_NVN_SEQ`):
the presenting thread's first raw compute writer waits about 13 ms on the host for the frame before (`vk_gmem_finish`).
The scene's replay then stays ahead of the GPU. The GPU has nothing queued for only about 0.9 ms a frame, right after that
wait. The kgsl busy reading (83 to 88% while turning) is idle inside the GPU's own work, not gaps between submissions.
`@gpu_ms` counts submission spans, so it reads close to the frame time whatever the GPU does inside them.

The cut rule waits for a pass with a new depth buffer, so the scene's first part reaches the GPU about 3 ms into its replay.
`DM_VK_X_CUTANY=1` cuts before any pass after 128 draws. Passes that go on with an earlier depth buffer still get their
LRZ touch (`LRZ_CUT`). Session `tn8c`: test app v26, four slots, performance level 2 written before the windows, the
`sparse-reduced` foliage overlay and the every-3rd trade. It used 20 s windows alternating the switch, a continuous
right-stick turn, and no other project's runs. The 120 Hz panel shows a frame that misses its 33.3 ms slot for 41.7 ms.

| Window | fps | Frames on screen at 33 ms | GPU p90 (ms) | kgsl busy |
| --- | ---: | ---: | ---: | ---: |
| Still, base | 30.00 | 100% | 33.9 | 84.5% |
| Still, cut before any pass | 30.00 | 100% | 34.6 | 84.7% |
| Turning, base (first turn, cool caches) | 26.29 | 83.6% | 39.2 | 83.2% |
| Turning, cut before any pass | 29.97 | 98.3% | 36.0 | 88.2% |
| Turning, base | 29.29 | 91.0% | 37.5 | 86.6% |
| Turning, cut before any pass | 29.90 | 98.5% | 36.0 | 87.7% |
| Turning, base | 29.43 | 92.2% | 37.3 | 86.4% |
| Turning, cut before any pass | 28.58 | 97.6% | 36.4 | 87.4% |

The last window's lower rate is one stall of 0.85 s (one frame's GPU span 872 ms), the kind the microSD cache file
causes (above). Without it, that window runs at about 30 fps. `tn8a` agrees: turning with the switch 29.96 fps and 98.5% on time, base
29.35 to 29.45 fps and 91.0 to 91.6%. `DM_VK_X_GMEM_NOWAIT=1` reached 96.1%, but no check covers its CPU reads after the
writer, so it stays off.

Picture: still clips have 0 one-frame changes in 181 frames with either setting. In turning clips, the one-frame block
changes not near Navi number 231 to 526 per window for base and 306 to 494 with the switch, from motion. Navi flying close to the
camera accounts for most of the rest. The earlier "19 of 724 frames with objects missing" with the switch (2026-12-19)
was the terrain tiles that were never uploaded, fixed since.

`android.tsv` now carries `env DM_VK_X_CUTANY=1`. Evidence: `cutany-20261219/ring-at/tn8{a,b,c}*`.

### The remaining stalls were the microSD dozing; the cold first turn is swap-ins (2026-12-20)

**Stalls.** The stalls of 0.8 to 1 s left in play (one to three a session, 805 to 960 ms, almost no CPU time,
the presenting thread in state D, the GPU idle) are the microSD waking. A 4 KB read of `RomFS.img` from adb took
19 to 60 ms after 2 s or less of idle and 656 to 818 ms after 3 s or more. The data pack (`RomFS.img`, 26 GB), the shader
bundle (292 MB, mapped from the card) and the adopted app's private files are all on it. The lines logged before
the stalls name bundle lookups, missing-shader checks against `captured_shaders/` and alternative shader files. Stalls
spent outside the replay fit the game's own `RomFS.img` reads.

The Android front end now keeps removable storage awake (quick 261220-so8, uncommitted, test app v27). While the
game is in front it reads 4 KB of `RomFS.img` every 1.5 s, with the page dropped first; `DM_STORAGE_KEEPAWAKE=0`
turns it off live. Inside the running game (session `tn9b`), probe reads took 12 to 15 ms with it and 694 to 805 ms
with it off (three of five; the other two found the card already awake). Over about 10 minutes of play with it on, the
one stall was 468 ms, outside the replay, during the largest swap-in burst of the session: not a card wake.

**The cold first turn.** The first turn after boot takes about 3,600 to 7,600 major faults on the presenting thread;
later turns take 1 to 210. System-wide, major faults match swap-ins (`pswpin` 14,000 against `pgmajfault` 14,200 in
`tn9a`'s first turn): the game's memory comes back from swap (12 GB on this tablet, with zram writeback). Card
reads are not the cause, and the keep-awake does not change the turn. With command-buffer cuts before any pass,
the first turn holds almost all of its frames anyway.

| Session, window | Keep-awake | fps | Frames on screen at 33 ms | Presenting-thread major faults |
| --- | --- | ---: | ---: | ---: |
| `tn8c`, first turn (no cuts before any pass) | off | 26.29 | 83.6% | 3,931 |
| `tn9a`, first turn | off | 28.96 | 96.1% | 3,641 |
| `tn9b`, first turn | on | 29.48 | 96.3% | 7,635 |
| `tn9a`, second turn | off | 29.88 | 98.5% | 118 |
| `tn9b`, eight 30 s turns | off / on alternating | 29.90 to 30.06 | 98.0 to 99.8% | 1 to 20 |

Both sessions ran test app v27 with four slots, performance level 2, `DM_TEMP` on internal storage, the
`sparse-reduced` foliage overlay, the every-3rd trade and `DM_VK_X_CUTANY=1` from boot. Evidence: `cutany-20261219/ring-at/tn9{a,b}*`.

The user's preset now sets `DM_TEMP` on internal storage too (`streaming-pacing-20261219/player-v14-visual-65-env.txt`).

### Where the memory goes, and why the first turn swaps (2026-12-20)

Memory session `tn10a` (test app v27, `DM_VK_MEMORY_CENSUS=1`), after a still view and two 20 s turns:

| Where | MiB |
| --- | ---: |
| The game's NVN pools, mapped zero-copy for the GPU (not swappable) | 5,320 |
| of which textures and buffers (flags 0x24) / render targets (0xa1, 0x21) / shader code (0x64) / sparse pages (0x18c) | 3,590 / 841 / 317 / 305 |
| Vulkan images, apart from the pools (images 1,043, image pages 640) | 1,683 |
| of which GPU-written / copied from packaged textures | 664 / 678 |
| Guest memory (Android's "Unknown"): in RAM / swapped | 334 / 1,886 (2,059 / 158 before the turns) |
| Native heap: in RAM / swapped | 230 / 313 |

The largest image is a 288 MiB 12288x12288 two-byte depth target (likely the shadow map). `dumpsys meminfo` counts the
pools as "EGL mtrack" (5,382 MiB, the same before and after the turns) and appears to leave the images out.

**The first turn.** In its 20 s the GPU-written images grew from 731 to 1,339 MiB and the Vulkan total from 6.83 to
7.58 GB. With about 760 MB available the kernel swapped out 1.98 GB of the game, which then faults back in. Test app v29's
census (`tn12a`) placed the growth: 905 idle GPU-written images at the peak, 677 MiB of them in a CPU-less virtual pool
(flags 0x2a1), 676 MiB written over later by an image at another offset. The game places its per-frame targets at
shifting offsets there, each placement is an image of its own, and `evict_overlaps` keeps an overlapped one 60 presents.

**Dropping them sooner trades frame pacing for memory** (quick 261220-tjy, uncommitted, `DM_VK_IMAGE_SUPERSEDED_KEEP`,
off by default). An image that another image over its memory was written after (through the 8 overlap links) is dropped
once it has been unused for that many presents. In `tn14a` (test app v30, a cool start, the same state as `tn10a`), with 8:

| Window | Swapped out | Vulkan peak | Frames on screen at 33 ms |
| --- | ---: | ---: | ---: |
| First turn, v27 (`tn10a`) / v29 (`tn12a`) | 1,978 / 1,749 MiB | 7.58 / 7.57 GB | 94.8 / 93.0% |
| First turn, v30 with 8 (`tn14a`; `tn13a` 6.91 GB) | 14 MiB | 6.95 GB (7.56 GB in the next turn with 0) | 93.9% |
| 40 s turns, 0 / 8 alternating (`tn14a` a, b, c) | - | - | 89.0 / 86.3, 92.2 / 85.6, 88.7 / 87.3% |

The first turn's frames did not improve without the swap, so swap-ins are not what costs it. With the drop on, the
late frames were spread over the window, the GPU was no slower (median 31.6 to 31.9 ms against 32.3 to 32.7) and the
frame p90 rose 0.5 to 1 ms: the game comes back to its offsets and the images are made again (43,902 drops in ten
minutes). Off by default; on a device that runs short of memory it is the switch to try. Dropping only images written
over at the same start (v28, `tn11a`) freed little (16 to 19 MiB) but cut restores from the image file from 96 to 9 by
frame 9,000. The census lines it added stay: the idle GPU-written images by what lies over them, and by pool flags.

These memory sessions ran with the census on and their 40 s turns reached heavier views (GPU median 31.6 to 32.7 ms
against 30.1 in the 20 s turns), so their frames on time do not compare with `tn9b`'s. Evidence: `cutany-20261219/ring-at/tn1{0,1,2,3,4}a*`.

### The first turn builds its pipelines (2026-12-20)

The first camera turn after a boot was the late one (93 to 95% of frames on time against 98 to 100% in later turns). It
builds about 169 Vulkan pipelines on demand: the pipeline cache's `creation feedback` line goes from 711 to 880 during
the turn (`@pso_new` and `[longframe]` count 0 for these). The profile had `DM_VK_NOPREWARM=1` since bring-up (a2626e24),
when cold compute and mesh compiles hit Scudo mapping failures; with it off, the recorded pipelines
(`vk_pipelines.bin`, 914) are built on three background threads at boot.

Quick 261220-wph, test app v31, four slots, performance level, each session from a cool start, first 20 s turn:

| Session | Warm-up | Image drop | On time | Over 45 ms | Worst | Built in the turn | Swapped out |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| `tn15a` | on | off | 96.6% | 18 | 110 ms | 8 | 1,062 MiB |
| `tn15b` | off | off | 95.2% | 27 | 257 ms | 169 | 2,023 MiB |
| `tn15c` | on | off | 96.7% | 10 | 109 ms | 8 | 700 MiB |
| `tn16a` | on | 8 presents | 95.2% | 7 | 71 ms | 8 | 0 |

A later 30 s turn has 7 to 12 frames over 45 ms, the worst 60 to 86 ms. With the warm cache the warm-up finishes before
boot frame 300 (17 builds without a cache hit) and adds about 40 MB of native heap; later turns are unchanged. The rest of
the first turn is the swap: with both gone (`tn16a`) the first turn is like the later ones, but the image drop costs
every later turn (84 to 87% on time), so it stays off. `tn15c` and `tn16a`, the third and fourth sessions in a row, ran
the replay about 11% slower in every later frame (median 19.3 against 17.4 ms), likely heat; not verified.

`env DM_VK_NOPREWARM=1` is out of `android.tsv`. A boot of the player's preset with its own bundle and cache (`tn17a`,
`shaders-post-saria-layer-index.dmsv`) also built 17 without a cache hit and reached gameplay with no compiler abort. A
cache made invalid (a driver update, a new bundle) would have all 914 built cold at boot; that is not tested. Evidence:
`cutany-20261219/ring-at/tn15{a,b,c}*`, `tn16a*`, `cut-tn17a-env.txt`.

### Screen images sized to the picture (2026-12-21)

The game draws its scene at 854x480, FSR takes it to 1920x1080, the game composes the HUD into that 1920x1080 crop of its
2560x1440 window textures, and the app stretched the crop into 3040x1904 swapchain images. That stretch (a blit plus the
border clear) took 0.54 ms of GPU a frame (`DM_VK_PRESENT_TIMES=1`). Smaller swapchain images are scaled up by the display
hardware: SurfaceFlinger shows the layer as `DEVICE` at every size, so no GPU work moves to the compositor.

Two sessions on the player's preset (test apps v32 and v33, clone save slots, performance level 2), A-B-B-A with the live
`DM_VK_PRESENT_CONTROL` file, 30 s windows of about 900 frames:

| Size | Stretch GPU | Still: on time | Turning: on time (two windows) | Picture |
|---|---|---|---|---|
| 3040x1904 (full) | 0.54 ms | 100% | 98.6-99.3% (tn18a), 98.8-98.9% (tn19a) | |
| 1920x1203 (`fit`) | 0.31 ms | 100% | 99.6-99.7% (tn19a) | same as full |
| 1520x952 (divisor 2) | 0.23 ms | 100% | 99.7-100% (tn18a) | softer, overlay text too |

`android.tsv` now has `env DM_VK_PRESENT_DIVISOR=fit` (`fit` added in quick task 261221-2dj). Evidence:
`cutany-20261219/ring-at/tn18a*`, `tn19a*` (SurfaceFlinger dumps `*-sf-*.txt`, present timings `*-present.tsv`).

### Environment probes drawn: speculative handle reads (2026-12-22)

The stream route drew without 135 shaders in tn27b (bundle `bisect-route96.dmsv`, test app v36). 39 of them, all 25 missing
128x128 draws among them, were refused at "texture handle extraction": their pixel shaders read the material's texture handle from
storage inside a branch, or keep it as a float. `texture_expr.py` now reads such a handle speculatively (a failed read is 0, as robust
buffer access gives) and converts float indexes (`OpConvertFToS`). Of the 47 refused keys seen on the route in tn26a-tn27b, 27 cook; the
other 20 pick the texture per pixel (GLSL.std.450 math on per-pixel inputs) and need nonuniform descriptor indexing.

tn28a (test app v37, bundle `bisect-route96-tex.dmsv` = route96 plus those 27, same slot and starting cache as tn27b):

| Run | Missing draws | 128x128 | Turning minute on time (<= 50 ms) | Present p95 | GPU span |
|---|---|---|---|---|---|
| tn27b (v36) | 128 | 25 | 98.3% | 40.7 ms | 28.6-32.5 ms |
| tn28a (v37) | 105 | 1 | 97.7% | 45.2 ms | 28.6-30.9 ms |

One run each (A-B, not A-B-A): the frame-time difference is inside the 98-99.8% spread seen before. The picture changes: at the same
boot frame the ambient light is warmer and the shadows are lifted, and mid-route the stream reflects bright gold. A pass dump of
the 128x128 passes (tn28p, `DM_VK_PASSDUMP_SIZE=128x128`) shows the probe faces drawing trees, ground and sky with their own textures, then
the game's blur chain down to 1x1; the target is HDR (format 122, as the scene), so the dump clips sunlit parts to yellow. Whether the
probe's brightness matches the real game is not checked. The other 96 route gaps are shaders in the full bundle but not in route96.
Evidence: `cutany-20261219/ring-at/tn28a*`, `tn28p-pd/` (`sheet.png`), `tn28a-cmp/boot-6s.png`, `tn27b-vs-tn28a.png`.

### All route shaders present: the walk runs out of memory (2026-12-22)

Adding the 158 shaders that the stream route drew without in tn26a-tn28p and that the full cook has (61 vertex, 97 pixel, 30 MB
of SPIR-V; bundle `bisect-route96-tex-full158.dmsv`, 3,379 shaders) takes the route's missing draws from 105 to 6-17, and the ~23
draws a frame that were skipped for lack of a program now all draw. But the turning minute collapses: 8.5 fps (tn29a), 6.6 (tn29b),
6.9 (tn30b, the game killed by the system with available memory 0 and 67 MB left of 12 GB swap). tn30a, the tn28a bundle on the same
session order, holds 29.7 fps with 1.6 GB available. Not the cause: the game's own memory (5,2xx address regions, 2.6 GB mapped in
every run), the CPU image cache (1.9-2.2 GB peak in every run), heat (tn27b had the same CPU caps at 30 fps), and pipeline builds (tn29a
collapses with none in that window; its 147 builds came earlier at 30 fps). Up to frame 6000 the walk holds 30 fps with the new
shaders; past it something takes memory faster than swap can absorb. Not yet measured: which part of the process grows
(`dumpsys meminfo` during the walk). So part of the 29.6 fps of tn28a came from draws it skipped. Evidence: `ring-at/tn29a*`,
`tn29b*`, `tn30a*` (`tn30a-mem.txt`), `tn30b*`.

Measured (tn31a, the same bundle, `dumpsys meminfo` every 5 s: `ring-at/tn31a-mem.txt`; control tn30a every 10 s: `tn30a-mem.txt`).
tn31a held 29.1 fps this time, at 250 MB available at worst. The game's own total does not grow on the walk: 8.54-8.61 GB with the
158 shaders against 8.43-8.47 GB without (+90 MB native heap, +40 MB `Gfx dev`), of which 5.35 GB is GPU memory (`EGL mtrack`, flat
from the scene load on). In both runs, available memory drops 0.6-0.9 GB within seconds of the walk starting while the game's total stays
put, and the system pushes the game's pages to swap (swapped share 1.25 -> 2.5 GB). What takes that memory is outside the game's
accounting and not yet known. Before the walk, tn31a had 1.15 GB available and tn30a 1.8 GB, more than the 0.15 GB the shaders add,
so the state of the rest of the tablet decides much of whether a run thrashes. The game fits with about 1-2 GB to spare on this
16 GB tablet; the shaders take only a little of it.

Whole-tablet memory (tn32a with the 158, tn32b without; system-wide `dumpsys meminfo` and `/proc/meminfo` every ~3 s:
`ring-at/tn32a-sysmem.txt`, `tn32b-sysmem.txt`). The memory the walk takes is kernel memory charged to no process ("Lost RAM"),
where GPU driver allocations the memory tracker does not see end up. Before the walk both runs carry about the same (3.3 / 3.05 GB).
Within 8 s of the walk starting it rises to 4.9-5.4 GB with the 158 shaders, against 3.3-3.7 GB without them: the 158 shaders cost
about 1.3-1.5 GB of uncharged GPU-driver memory once they run, and no process grows (the game +63 MB, the rest shrink). Android makes
room by pushing nearly all app memory to swap (anonymous pages 2.4 -> 0.09 GB, compressed swap +1 GB); tn32a then ran at 12.2 fps
and the game was killed, tn32b held 29.6 fps. Not yet known: which of the 158 do it, and whether it is the scratch memory a shader
that runs out of registers gets from the driver (a guess that would fit: the memory appears at first use, not when the pipeline is
built, and the new pixel shaders are large, up to 0.45 MB of SPIR-V).

Optimizing the 158 does not change it (tn33a, `tn33a-sysmem.txt`). `--optimize-large` only takes modules of 256 KiB or more (2 of the
158); with every module through the same `spirv-opt -O` (a scratch copy of `shader_vk.py` with the threshold at 0; 153 smaller, the pixel
shaders 27.5 -> 16.2 MB, reflections the same bindings in another order, 5 texture recipes one step shorter) the walk still adds 1.6-2.0
GB of uncharged kernel memory (5.2-5.6 GB against 3.3-3.7 GB without the 158) and runs at 11.2 fps. SPIR-V size is not what the driver
spends it on. The Adreno driver offers `VK_KHR_pipeline_executable_properties` and `VK_EXT_device_memory_report`, and `dumpsys gpu`
lists each process's GPU memory as the kernel counts it: the tools to name the allocation.

Named: descriptor pools (tn34a, 2026-12-22, test app v38 with `DM_VK_MEMREPORT=1`, the same bundle and cache as tn32a;
`ring-at/tn34a-log.txt`, `tn34a-sysmem.txt` with `dumpsys gpu`). The driver's own report puts the walk's memory in descriptor pools:
66 MB before the walk, 3,004 MB at the end, 45 new pools of 64 MB each, none freed; device memory moves +0.2 GB, pipelines stay at
48 MB, no allocation failed. At the same moment the kernel's count of the game's GPU memory (`dumpsys gpu`) goes 8.05 -> 10.45 GB and
Lost RAM 3.46 -> 5.9 GB; the walk ran at 6.4 fps. Why the 158 do it: 64 of them are shadow texture-pool pixel shaders (17 of the
other 3,221 are), and each draw of one gets its own set of 256 sampled images and 256 samplers (`gfx_vk_shadow_pool.inc`), while a
backend pool holds 1,024 of each (`DP_CAP` in `gfx_vk_core.c`): 4 such draws fill a 64 MB pool. A submission slot keeps every pool it
has made (reset, never freed), so with 4 slots the walk's busiest submissions leave about 12 pools a slot. Not yet measured: the same
report without the 158 (control), and what a pool sized for these sets costs on Adreno.

Pools sized for those sets (tn35a, 2026-12-22, test app v39): with the backend's caps for sampled images and samplers raised from 1,024
to 16,384 (`DP_CAP` in `gfx_vk_core.c`, a pool now holds 64 shadow texture-pool sets), the same walk (same bundle, cache and switches
as tn34a) ends with 4 descriptor pools of 72 MB (298 MB, against 47 of 64 MB and 3,004 MB), the game's kernel GPU memory peaks at
8.30 GB (10.56), Lost RAM at 3.63 GB (5.79; tn32b without the 158: 3.78), and the lowest available memory is 633 MB (0; tn32b 808).
The walk runs at 29.2 fps with 96.4% of frames on time, 27 over 45 ms (tn34a: 6.4 fps, 26.3%; the walks without the 158, tn27b and
tn28a: 98.3% and 97.7%), GPU p50 28.5 ms; 1-5 draws a frame are still missing their shader. The picture is golden on both 158-bundle
walks (tn34a, tn35a) at different points of the route; whether that is the game's own light is not checked.

First play test on that default (tn36a, 2026-12-22, test app v39, 30-minute soak50 stopped at the user's request after 3 minutes):
21.6 / 29.8 / 23.7 fps with 92.9 / 98.7 / 96.9% of frames on time, but two whole-game freezes of 8.9 s (m00) and 10.7 s (m02),
cause not looked at. The user, watching the tablet: Link moves in slow motion, like 15-20 fps, while the counter shows 30, and the
colours are still far off. Neither shows in these measurements: "on time" counts how evenly frames are shown, not how fast game
time runs; the game's speed against real time and its colours against real hardware are not measured yet.
