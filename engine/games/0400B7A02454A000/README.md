# Fallout 4 Anniversary Edition

[Reproduce the Android build](../../../recipes/fallout4/README.md). The console entry points and inventory structures are specific to main build `310e4d1bee72165b607bb49b8a43630f`. The Switch command table's AddItem entry returns immediately. The Android command bridge keeps the game's Scaleform Console and command parser, and applies `player.additem` to individual inventory forms via the engine's inventory routine.

The Switch 2 snapshot contains 1.11.290.0 in a single NUP package, with the expansions and Creation Club files in its RomFS. The main build is `310e4d1bee72165b607bb49b8a43630f`. The Android build needs the extracted `main`, `sdk`, RomFS and `Data/Fallout4 - Shaders.ba2`. The NUP emits ExeFS and RomFS directly, so the NSP-based `porter port` entry point needs a separate snapshot extraction step.

## Android bring-up

The Creation Engine reserves 16 GiB of virtual space during initialization, then adds further reservations. The Android profile provides a 64 GiB alias range for these reservations. Backed memory and virtual reservations are accounted for separately. The controller path needs the SDK's no-device response for `nn::hid` Nmouse state and type queries.

Shader splitting reads the NVN2 GLSLC outputs in the executable and the NVN FXP packages in the BA2 shader archive. All 2,064 unique shaders translate and pass SPIR-V validation for Vulkan 1.2. The final 13 needed the Ampere clip-guard forms and gradient sampling with a register-supplied texture handle.

The game owns frame-rate selection through **Settings → Display → Frame Rate Target**. On the Lenovo Legion Y700 TB323FU, the repaired handheld build averaged 59.95 displayed FPS over a 30-second Sanctuary Hills nursery walk with adaptive pacing. The 99th-percentile frame interval was 16.67 ms and the longest interval was 33.34 ms. The virtual Xbox-style controller navigated the game and host menus, moved the character and turned the camera. The tablet reopened the Sanctuary Hills save after a cold launch. The physical GameSir still needs verification.

New Game streams normal block-compressed textures and copies buffers through sparse NVN mappings. The Vulkan path resolves the copies to physical runs and gathers ordinary BC texture storage before upload. The Sanctuary Hills save had missing geometry even when the draw log reported zero skipped programs. The pre-war bathroom's walls, ceiling and fixtures returned after Vulkan replay adopted [the NVN uniform-buffer range](../../../docs/engine/reference/rendering.md#uniform-buffer-bindings-use-256-byte-units).

The remaining white flashes originated in the half-resolution tessellated god-rays pass. Excluding its draw removed the flashes in a fixed-camera A/B capture. The Android recipe sets `bNVGodraysEnable=0` in a RomFS overlay. The bathroom-to-nursery test then showed stable surfaces and textures during camera motion.

The Android DLSS fallback uses a single-frame blit and leaves the jitter from the game’s render pass visible. Setting `bDlssEnabled=0` in the recipe selects the native anti-aliasing and scaler. Static indoor captures measured 1.07 pixels of median frame-to-frame scene movement with the fallback and 0.031 pixels with the native scaler. The camera angles differed. A 30-second indoor walk and camera-turn sample with the native scaler averaged 59.08 displayed FPS with a 25.00 ms p99.

The kitchen glass showed rainbow corruption because its 128×128 reflection cubemap was sampled before its CPU-written bytes reached Vulkan. All six base-level faces decoded correctly from the guest pool. The patched build uploaded the same texture and rendered clean glass. The [first-use upload rule](../../../docs/engine/reference/rendering.md#vulkan-uploads-cpu-written-rgba8-mip-chains-at-first-sampling) also covers mipmapped RGBA8 cubes. A separate stretched cabinet is visible in the geometry pass, and the player reported occasional floor popping.

A rainbow patch on the Sanctuary Hills house floor comes from draws using fragment shader `0355f763415b41e8`. Its 64×64 BGRA8 sRGB gradient decoded correctly from the CPU-uncached guest pool. The Vulkan copy showed unrelated color blocks because the first-sample upload excluded that format. The updated build uploaded all seven mips and cleared the patch after a cold reload of the house checkpoint.

The 640×384 save preview uses a texture copy into CPU-visible linear storage. Vulkan had updated the image while the game read stale bytes from its pool. [Linear texture writeback](../../../docs/engine/reference/rendering.md#writeback-for-cpu-visible-linear-render-targets) restored the preview in a new Vault 111 save, including after relaunch. Older saves still contain their original preview pixels.

Two stretched Vault 111 stairwell meshes write the incorrect triangles in the depth pass. The consecutive 16-bit indices preceding the final one match the archived meshes, and the final index is zero at runtime in both cases. One mesh is duplicated and rebased during play, carrying the same bad index into the second copy. A diagnostic substitution of those three indices restored the stairwell at the same camera angle. The corridor mesh `V111HallWinLongEx01.nif` shows the same pattern. Its first 260 indices match the archive and its final index reads as the copy's base vertex in the CPU-side draw buffer. The write that loses the index remains open.

The title music runs through a game-driven CPU audio renderer and a circular-buffer sink. Keeping the renderer on the game's clock eliminated 5 ms silent blocks from a 12.8-second music capture. The audio test listener confirmed the title sounded clean.

The two build-scoped cheat switches set fall damage multiplier to zero and base carry weight to 1,000. The host menu toggles applied and restored both runtime values on the tablet.

## Diamond City performance

The fixed daytime market overlook averages about 22 displayed FPS on the Lenovo tablet at a 40 FPS target. Keeping depth and stencil live while deferring the unused color attachments to a second Vulkan subpass reduced the opening pass from 3.12–3.16 ms to 3.05 ms. Displayed pacing stayed within the control runs, so the experiment was removed. A separate indexed-draw census found about 30% of draw transitions shared their pipeline and descriptor set handles but needed different dynamic offsets. Descriptor sets or layout changed in another 44%.

A constant-buffer experiment skipped unchanged direct bindings on descriptor memo hits. It skipped 46.5% of binding resolutions in sampled refreshes and cut the time per sampled refresh by 21%. Displayed performance stayed near 22 FPS at the overlook, so the standard renderer was restored. The captures and patch are archived under `optimization/dense-scene-validation/diamond-city-uniform-slot-memo` in the Fallout 4 Android records.

The fixed Diamond City overlook submits 14 Vulkan batches per frame. With six submission slots, the trace found about 12.7 ms per frame inside slot reuse waits at both the overlook and the healed clinic. On the Lenovo tablet, `DM_VK_INFLIGHT=12` removed the median wait and raised the traced overlook from 22.28 to 29.03 displayed FPS. The healed clinic rose from 24.60 to 36.91 FPS. The larger queue needs validation on other devices before it can become a general profile setting. The matched captures are in `optimization/dense-scene-validation/diamond-city-present-timeline` in the Fallout 4 Android records.

With 12 slots, the shorter presentation reset reduced the matched overlook's p95 and p99 frame intervals from 58.34 to 50.00 ms at about 30 displayed FPS. The regular reset showed more 25 ms intervals. Both modes reached 40 FPS in the later healed clinic samples. The shorter mode remains a live trial. The capture results are in `optimization/dense-scene-validation/diamond-city-short-resync-12-slots` in the Fallout 4 Android records.

The 12-slot GPU reprofile measured 8.70 ms in the main material pass, 2.45 ms in the depth prepass, and 3.53 and 1.70 ms in the two shadow passes. Host fence timings put a median 3.63 ms between the first completion being observed and submission of the main pass. Sending part of the main pass earlier at 1,300 draws stayed within control variance at 30.5 FPS. Cutting the large passes at 800 draws was slightly slower. Both settings were disabled after testing. The GPU and display timing records are in `optimization/dense-scene-validation/diamond-city-12-slot-gpu-pass`.
