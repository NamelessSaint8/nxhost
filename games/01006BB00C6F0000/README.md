# The Legend of Zelda: Link's Awakening (`01006BB00C6F0000`)

Update 1.1.0 (v131072) over the base game, SDK 8.2.0. Grezzo's engine on NintendoWare (G3d / Ui2d / Vfx / Atk / Font), on NVN (API 53). Modules `main`, `subsdk0` (GLSLC, NVN's runtime shader compiler), `subsdk1` (NintendoSDK_movie) and `sdk`; Captain Toad: Treasure Tracker 1.4.2 runs the same `sdk` build ([01009BF0072D4000](../01009BF0072D4000/README.md)). Plays on the iPhone; gameplay at 60 fps as on the Switch, event cutscenes at 30 by the game's own choice. The README lists its IPA at about 6 GB.

## What it needs

| Setting | Where | Why |
|---|---|---|
| Physics completion task `release` → `ret` | [`patches.py`](patches.py) `CUTS`, `main` `909e904a…` at `main+0x10cd070` | a late destructor wiped the rebuilt task and crashed the physics workers; see [Physics](#physics) |
| Camera actor index guard | [`patches.py`](patches.py) `CUTS`, `main` `909e904a…` at `main+0x1c170` | the camera supplies index `0xffff`, which points past the actor table and can crash during startup |
| Float vertex inputs 1–5 for `147c829e79fb322f`, `03c43da3e3f46da8`, `079700f3577e311f`, `15c02683a10f8e9d`, `2344874045b1e758` | [`shader_facts_manual.tsv`](shader_facts_manual.tsv) | the integer-input guess declared them `uint4` while the game feeds 16-bit or 8-bit normalized formats; see [Rendering](#rendering) |
| 4 GB layout: `mem_reserve 0x100000000`, `mem_alias 0x10000000`, `mem_stack 0x10000000`, `app_pool 0xCD500000` | [`game.tsv`](game.tsv) | no system resource in the NPDM: the game uses `SetHeapSize`. 13 Sentinels' partition (256 MB in front + 256 MB alias + 256 MB stack + 3.25 GB heap), "until measured" |
| `depth_mode zero` | `game.tsv` | the game sets the near = 0 depth mode, so the pipeline bases made before it runs (the NSP script's Mac prebuild, and a [pipeline archive made offline](../../docs/engine/development.md#the-pipeline-archive-made-offline) for the iPhone when one is built with `DM_PSO_GPUS`) take its vertex shaders' `main0_z` entries (the host itself follows the mode the game sets) |

`porttools/sdk_patches.py`'s SDK-wide rules cut its `sdk` build (`3ae34e68…`): the node area and 2 MB alignment of large regions. No `pad_layout`: the virtual gamepad starts in the 2D layout.

## Rendering

Game-specific findings; the general host changes they led to are listed under [Found on this game](#found-on-this-game).

- **Current: lower-left window origin.** It never calls `nvnDeviceSetWindowOriginMode`, so it keeps NVN's default lower-left (OpenGL) origin, where NDC y = −1 lands on a render target's first memory row; the six games before it all switched to upper-left. Read as upper-left, every texture the game renders and samples came out flipped and cancelled out, but text it renders into textures for the title and the menus came out upside down, and it copies the frame with `MIRROR_Y`. The host flips the direction inside the viewport (negative viewport height), reverses the front-face winding, and flips the window image at present and in raw screenshots (`g_origin_ll` in `nvn_mtl.m`).
- **Current: depth mode near = 0.** Every vertex library has a GL entry point and a near = 0 one (`main0_z`), picked from the mode the game set. **Resolved: outdoors the whole screen was blurred (Mac and iPhone).** The depth-of-field composite (`52fcbb4ca2a78907`, `postprocess.bfsha`) blends the sharp frame with two blurred levels by a blur amount computed from the half-size depth copy: `pow(clamp((c5[2].y / (depth + c5[2].x) − c5[3].x) · c5[3].y), c5[3].z)` above a screen line, by screen position below it. With every vertex shader translated for GL, all depths sat in 0.5..1 and everything was out of focus. Found with a save from the iPhone (Mabe Village outside the house), `DM_NVN_PASSDUMP` / `DM_NVN_TEXDUMP` of that frame, and LASRecomp, which rewrites z only for the GL mode.
- **Resolved: outdoors was dim and nothing cast a sun shadow (Mac and iPhone).** The sun's shadow map (2048×2048, 32-bit float depth) was correct, but every lookup failed. The surface shaders compute the lookup from a world position the vertex shader passes in `locn24`, divided by its w; the vertex shader writes only x, y and z. The translation started that output at 0 instead of the hardware's (0, 0, 0, 1), so w was 0 and every compare value infinite. Found with `DM_NVN_TEXRAW` on the shadow map, the light matrices from `DM_NVN_CBDUMP`, and a hand-edited surface shader that wrote the compare value and the stored depth as its colour. Every vertex output now starts at (0, 0, 0, 1) (`vs_init`); 12,281 of the game's 18,410 vertex outputs never write w. Compared with forcing the compare to pass: the same brightness, plus shadows from the fences, the house and the trees.
- **Resolved: flickering hard-edged white tiles on the step of Marin and Tarin's doorway (Mac and iPhone).** The room shaders use tiled forward lighting: the fragment position picks a 64×64-pixel tile (`trunc(y / 64) × ceil(width / 64) + trunc(x / 64)`), whose light count and indices come from two storage buffers a compute shader (`light_culling_compute.bfsha`, one thread per workgroup, one workgroup per tile) fills every frame. The culling shader computes its tile index as workgroup y × `c0[0x200]` + workgroup x, reading the dispatch's workgroup count from the driver segment `c0`, which the host passed as zeros (`dmsh_build.py`'s `drv_reads` matches only fragment-shader names). Every row's workgroups wrote row 0's entries, the last writer won (a different one each frame), and the bottom tile row, where the step is, got other rows' lights. A dump of the tile lists showed only the first of 17 rows filled. A declared driver-segment binding now counts as read (`nvn_refl.m`), and compute `c0` carries the dispatch size at 0x200, the uniform buffer table at 0x210 + 16 r and the storage buffer table at 0x310 (`encode_args_`). The doorway now shows the game's soft light from outside.
- **Resolved: missing palm tree and flowers** in Marin and Tarin's house (the pipeline `147c829e79fb322f` + `0ebba5ff6a44aa52`, `shadowmap_pbr.bfsha` variant 641, failed to build). Inputs 1–5 only move bits (in a loop: x bit-cast to an integer, y copied as a float), so the translation declared them `uint4`, and the game feeds them 16-bit normalized formats (RG16 / RG16_SNORM), which Metal will not pair with an integer input. These are the foliage's shadow-map and depth pre-pass draws; the main pass shades with depth test EQUAL, so without the pre-pass the plants never appeared. Declared float, the bits match the hardware's. Four outdoor shaders with the same loop failed the same way on the iPhone in Mabe Village (Half2, RG8 / RG16 normalized) and are listed too; input 7, a bone index used as an integer, stays `uint`. The guess is not wrong in general (1,437 of the game's vertex shaders have integer-typed inputs, many of them bone indices), so overrides are added only for shaders seen failing with float formats (`failed to create render pipeline … Cannot convert attribute …`). The table is on the chain, so it changes only this profile's chain version.
- **Resolved: no ambient occlusion.** The occlusion pass (`aa05724ffa62cb82`, a 480×270 R8 target cleared to 1.0) only writes where stencil bit 1 of the quarter-size depth-stencil copy is clear; the copy left the stencil undefined (new depth-stencil textures are not zero-filled), so on the Mac the mask kept 1.0 everywhere. The copy now carries the stencil.
- **Resolved: in handheld mode the picture filled only the bottom-left two thirds of the screen (iPhone).** The game keeps its 1920x1080 window textures in handheld mode, draws 1280x720 into them and crops through `vi::SetLayerCrop` (`0,0 1280x720`), never `nvnWindowSetCrop`; the NVN present read only the window's crop and showed the whole texture, the picture in its lower-left corner by the lower-left origin. It now shows the layer crop when the window sets none ([The NVN present crops by the vi layer crop](../../docs/engine/reference/rendering.md#the-nvn-present-crops-by-the-vi-layer-crop)). Checked on an iPhone 15 Pro (iOS 26.5.2), handheld, about 11 minutes in Mabe Village: the picture fills the screen's height at 60 fps.
- **Copies a blit cannot do** (`copy_t2t_draw`): RG11B10F → RGBA16F every frame, half-size depth-stencil copies (depth and stencil written from a fragment shader, stencil through `[[stencil]]` export from an `X32_Stencil8` view), and a scaled `MIRROR_Y` copy of the frame to 1280×720 RGBA8. Each is one render pass per layer.
- Uniform updates inside a pass no longer end it: about 15% less attachment traffic on the Mac.

## Audio and movies

- **Resolved: no music and no sound effects, only the movies' sound** (the log repeated `audren: first-frame commands …` every frame and never printed `DeviceSink inputs`). SDK 8 numbers the DSP commands differently: its command list goes 4×6, 7×24, 11×2, 16×1, 21×1 where SDK 20's goes 7×6, 11×24, 15×2, 20×1, 25×1, and the output command (DeviceSink, the same 0x148-byte layout with device name `MainAudioOut`, six inputs) is 0x10, not SDK 16's 0x13. When the expected ID is missing from the first full command list, `capture` in `hle_audren.c` takes the one 0x148-byte command with 1 to 6 inputs as the sink and logs the ID it adopted.
- **Resolved: an abort with Result 0x499 in `audio::GetAudioRendererWorkBufferSize`.** SDK 8's `AudioRendererParameter` is one word longer than SDK 16's (its revision at +0x38); the host copied only 0x38 bytes before switching it to CPU rendering, so `CheckValidRevision` read garbage. It copies 0x40 now.
- **Movies:** VP9 with a 5.1 Vorbis sound track (decoder type 5, output format 1, PCM16). The host decodes the sound with stb_vorbis, which needed a local fix for type-2 residues with more than two channels ([README](../../engine/third_party/stb_vorbis/README.md)). **Resolved:** before it the opening and title movies sounded distorted and gurgling, with pops.

## Physics

- **Resolved: the physics workers crashed when a conversation or cutscene began** (`pc=main+0x10ccf28`, `lr=main+0x13c236c`; on the iPhone and in 2 of 5 Mac runs, in every Mac run under CPU load). The physics step (`main+0x15730`, main thread) rebuilds each world's PhysX completion task in place (a `PxLightCpuTask` at world+0xc8) before every `simulate`. A worker runs it (`main+0x10ccf80`: `fetchResults`, world+0x1d8 done = 1, notify, unlock) and then calls its `release` (`main+0x10cd070`), which calls the task's own destructor (vtable back to the `PxLightCpuTask` base, `mTm = 0`, `main+0x10cced0`). At 30 fps the game steps physics twice per frame (step, wait, step, wait); the unlock hands the world's mutex to the woken main thread, and when the worker is descheduled there the main thread's next step rebuilds the task before the late destructor runs, which then wipes the new one. The next simulation's `NpSceneCompletion::release` reads `mTm = 0`.
- **Current:** the release becomes a plain `ret`: the destructor only resets the vtable and `mTm` (no resources), the step rebuilds every field, and this release is used by this one vtable (`main+0x1c51308` slot 7) only.
- How it was found: 12 busy shell loops beside a scripted Mac run made the crash happen in every run (and the frame rate switch between 60 and 30 as on the phone), and observation gates (`OBS`) on the functions involved gave the order of events ([05, Racy crashes](../../docs/engine/agents/05-debugging.md#racy-crashes-load-trace-gates)).
- **Confirmed, 2026-10-26:** the recorded crash has priority-44 physics workers on cores 1 / 2 (masks 0x2 / 0x4) and a priority-44 main thread with mask 0x7. Their overlap is legal; no same-core priority handoff can protect the task. A controlled replay of the original constructor stores (`main+0x157a4` and `0x157dc`), relocated destructor vtable, release and `removeReference` reproduces the exact null load at `main+0x10ccf28` when the prior release follows reconstruction. Release-before-rebuild passes, as does the late release with the registered cut. This confirms a guest lifetime race; the earlier claim about nanosecond Switch timing was not measured and supplies no synchronization guarantee. The cut remains build-gated and justified. See [the replay command](../../docs/engine/agents/05-debugging.md#threading-cut-regressions) and [the lifetime contract](../../docs/engine/reference/threads.md#late-physx-task-destructor-after-the-unlock).

## Services and SDK 8

- **Resolved: an abort in `os::WaitSystemEvent` under `oe::PopNotificationMessage`**: the host's `oe::Initialize` now creates the notification event on its queue.
- **Resolved: SIGSEGV in `vi::SetLayerCrop`**: `SetLayerCrop` only records the crop for the present ([Rendering](#rendering)); `DestroyLayer`, `CloseDisplay` and `vi::Finalize` are host no-ops.
- **Resolved: the game never read the controller** (the title's "Press L+R" saw no press; no `GetNpadState` call): it waits for the event bound by `hid::BindNpadStyleSetUpdateEvent`, which the host now signals when bound for a connected controller and when a player's controller connects or goes away.
- `nvnWindowGetPresentInterval` and `nvnCommandBufferSetCopyImageStride` (the layer stride of texture ↔ buffer copies) implemented.
- Shared fonts: SDK 8, so the address is the plain TTF. Focus handling mode 2 (focus notifications are sent).
- Rewriter: offset jump tables in its GLSLC and movie `subsdk`s with the bounds check on another register (the index in `w0`, a copy, or a masked copy), which `jump_offsets` now follows.

## Files and shaders

- RomFS: bfres models and maps (`region_common/map`, `region_common/actor`), shaders in `region_common/shader/*.bfsha` (BNSH), particle effects in `region_common/effect/*.ptcl`, layouts in `*/ui/*.arc` (SARC).
- 9,698 shaders from the bfsha archives, effects and layouts.
- **GLSLC.** `subsdk0` is NVN's runtime GLSL compiler and `main` imports `glslcCompile*`; `game.tsv` says the `*_uber.bfsha` are compiled at run time through it, but up to the house, the beach and the menus every shader the game loaded was in the offline tables.

## Mac routes

- The title wants L+R: `DM_KEYS="f6000:L+R~0.4,f6300:A,f6500:A,f6700:Down,f6800:A"` reaches a new file's name entry (a fresh save directory via `SV=`).
- Racy crashes: run 12 busy loops beside the route (`for i in $(seq 12); do (while :; do :; done) & done`).

## Android frame rate

The target is the game's Switch cadence, with gameplay up to 60 fps, drops in heavier scenes, and the game's own 30 fps events. The benchmarks use `DM_ADAPTIVE_FPS=0` so the host follows the interval the game requests.

Build the Android app from your own base game and 1.1.0 update after following the [porter setup](../../README.md#setup-from-the-repository).

```sh
python -m porter port "/path/to/Links Awakening" -k "/path/to/prod.keys" --benchmark sword-pickup
```

The [Android profile](android.tsv) sets handheld mode on new installs. The porter attaches `vk_pipeline_seed.ppe` when the game build and shader bundle match.

### Repeat the handheld measurements

1. Use a Legion Y700 TB323FU with Adreno 840 at 120 Hz. The extended run used the device's primary shared storage for game data. Select Handheld if an existing install saved a different mode. If it saved a 60 fps frame-rate override, set `rate60=0` in `settings.txt` while the app is stopped to restore the game's interval choice. Leave audio enabled.
2. Load a pre-sword save in Marin and Tarin's house. Walk through Mabe Village to Toronbo Shores, take the sword, continue into the Mysterious Forest, and return through the village and the house. For the extended run, repeat the early forest movement and sword attacks. The timings below identify the measured segments.
3. For a cold-cache check of the shipped seed, confirm `17 of 17 profile pipelines ready` in `log.txt`. To repeat the warm pickup comparison below, keep a pre-sword save, take the sword once to train the device's caches, and relaunch with `DM_VK_PREWARM_SYNC=1` in `env.txt`. Reload the pre-sword save for the timed pickup.
4. Start the SurfaceFlinger recorder from the repository root and press Enter before taking the sword. Keep the app in the foreground and take screenshots after timing ends. Select `--benchmark early-route` from the start of gameplay for the extended run. Add `--debug` at build time if you also want to record Vulkan presentation timestamps with `DM_VK_PACE_TRACE`.

```sh
python devtools/frame_pacing.py --profile 01006BB00C6F0000 --benchmark sword-pickup > links-awakening-sword.json
```

The startup fault at `main+0x1c180` comes from `MainCamera_1P` passing actor-table index `0xffff`. The constructor reads `main+0x214c889`, which fell inside `subsdk1` in successful Android boots and outside mapped guest modules in failing boots. The 1.1.0 cut retains the initialized zero for the missing index. Instruction replay at three module bases reproduced the fault in the original, verified the guard, and checked that valid indices still load their metadata byte. The guarded Android build loaded the Mabe Village autosave under both module layouts.

On the Legion Y700 TB323FU (Adreno 840), update 1.1.0 reached playable handheld gameplay in a headless Vulkan run on 2026-11-30. The title screen produced 59.44 host frames per second. After loading the autosave in Marin and Tarin's house, the same host produced 30.00 frames per second over 330 frames with `DM_ADAPTIVE_FPS=0`. The game requested present interval 2 on 301 of those frames. The GPU timestamp span was 16.69 ms median and 19.05 ms p95, against 16.67 ms for 60 fps. The presenting thread used 11.55 ms CPU per frame at the median, including 7.44 ms for submissions. These figures come from the shell host with audio off and no Android swapchain. The GPU timestamps can include idle time between submissions.

In the pass-timestamp run, the room's 2048×2048 `shadowmap_pbr` pass averaged 5.57 ms, and the 896×504 `bezel_pbr_noncombiner` color pass averaged 3.73 ms over 600 frames. The shadow pass stayed at 2048×2048 as the game reduced the scene resolution. Use pass timestamps for attribution and measure the final frame rate with the probes off.

Standing outside the house in Mabe Village, the host produced 29.70 frames per second over 600 frames, with interval 2 on 598 frames. The GPU timestamp span was 20.34 ms median and 24.00 ms p95. The presenting thread used 24.30 ms CPU at the median, including 15.19 ms for submissions. Vulkan replay averaged 13.60 ms at about 400 draws per frame, with 4.15 ms in descriptor work. The outdoor 2048×2048 shadow pass and 896×504 color pass are the first GPU targets. CPU replay also needs to move off the presenting thread or use less time on it.

Reloading the same Mabe Village autosave with `DM_VK_UBWC=1` improved idle throughput from 22.90 to 32.08 host fps over seconds 69–83. GPU p95 fell from 23.75 to 18.38 ms and presenting-thread CPU p95 from 28.58 to 27.31 ms. The engine chose different internal resolutions during the two runs. With compression enabled, 323 of 450 frames still requested interval 2. Two control boots from a separate staging directory faulted at `main+0x1c180` before the title. The control in the original working directory loaded the same save and completed.

After the camera guard, both replay modes with color compression and prime-core affinity held about 30 host fps in Mabe Village over seconds 69–83 with per-pass probes off. Enabling `DM_NVN_ASYNC=1` changed presenting-thread CPU p95 from 14.74 to 11.13 ms and GPU p95 from 22.59 to 21.00 ms. The walking segment averaged 30.00 fps with synchronous replay and 28.71 with asynchronous replay. The later on-screen results below use asynchronous replay with depth compression and the restored depth-stencil copy.

Enabling depth compression too (`DM_VK_UBWC=3`) in the asynchronous run reduced GPU p95 to 13.70 ms over the same 14 seconds. The game requested interval 1 on 366 of 420 frames, and the host still averaged 30.00 fps. Those interval-1 frames had a median of 33.33 ms. The run predates the [blocking sync wait counter fix](../../docs/engine/reference/nvn-objects.md#nvn-frame-traces-count-blocking-sync-waits).

The NVN sequence trace matched the blocking `nvnSyncWait` to the previous frame's explicit render fence. The swapchain acquire sync was already signaled. Over seven seconds in Mabe Village, the Android scheduler trace attributed about 12.0 ms per frame of the main thread's sleep to Vulkan completion and 8.8 ms to the game's VI worker, which forwards the 60 Hz display event. The main thread also used 7.8 ms of CPU time per frame. The long VI wakes were 33.34 ms apart at the median, and the median from a long VI wake to the next long Vulkan wake was 23.51 ms. The frame path regularly runs past the next 16.67 ms refresh even with GPU timing under budget.

In a single run alternating `DM_VK_CB_DRAWS` through 128, 48, 16 and 128, median sync wait was 12.04, 10.02, 11.32 and 12.09 ms respectively. Median frame time stayed near 33.3 ms in every phase. A separate 120 Hz VI event probe halved the observed event spacing. The game then requested interval 2 on all 420 frames in the same 14-second village window and the host stayed at 30.00 fps, with a median acquire wait of 14.44 ms. Keep the original 60 Hz VI rate and the game's choice of present interval for gameplay.

The follow-up `DM_VK_FENCE_TRACE=1` run measured 417 village submissions. At the median, recording start to first Vulkan submit took 5.24 ms, first to final submit 1.60 ms, final submit to return from the Vulkan timeline wait 12.43 ms, and return to NVN fence publication 0.76 ms. The timeline wait includes queued GPU work and wake latency. Most of the elapsed time sits between submission and timeline completion.

The [Vulkan depth-stencil scale fallback](../../docs/engine/reference/rendering.md#vulkan-scales-depth-and-stencil-when-a-blit-is-unavailable) restored the 1024×576 to 512×288 postprocessing copy. In a single headless village run with the copy on, off, and on again, mean frame rates were 30.25, 29.89 and 29.58 fps. Splitting the 2048×2048 shadow pass after 96 draws moved first submit from about 5.3 to 1.6 ms after recording began. Recording to fence publication fell from 20.85 to 18.11 ms at the median, with the village still at 29.96 fps. The game chose interval 2 on 293 of 389 frames in the split phase. Keep the default pass boundaries.

With the copy restored and normal pass boundaries, a separate GPU timestamp run measured the village's 960×540 `bezel_pbr_noncombiner` color pass at 4.38 ms and its 2048×2048 `shadowmap_pbr` pass at 1.67 ms. These are render-pass measurements with probes on. The color pass is now the largest measured GPU cost in the sampled village scene.

**On-screen check, 2026-11-30.** The Y700 test app ran 1.1.0 with the camera guard, depth-stencil copy, `DM_NVN_ASYNC=1`, `DM_PIN_REPLAY=prime`, `DM_VK_UBWC=3`, and the game's present-interval choice. With audio output enabled, Vulkan display feedback measured 60.00 fps on the title, 58.78 fps standing in the village (823 frames at seconds 69–83), and 59.22 fps on the short walking route (seconds 95–104). The standing run showed 806 frames for 16.67 ms and 17 for 33.33 ms. GPU p95 in that window was 8.23 ms. The separate muted app run measured 56.92 fps standing and 58.55 fps on the walking route. The restored focus blur was visible in idle and walking captures. Use the app's display timings to judge gameplay on this device.

### Extended Android display run

The follow-up on the same Y700 used the audio-enabled test build and a separate copy of the Mabe Village save. The route crossed Toronbo Shores, continued into Mysterious Forest after collecting the sword, and returned through Marin and Tarin's house. Frame rates come from actual Vulkan presentation timestamps on the 120 Hz panel. The game chose the interval for each frame.

The first coast crossing averaged 57.76 fps at seconds 264–283, and the upper-shore return averaged 59.57 fps at seconds 748–812. At first entry, two host frames took about 134 and 200 ms during a burst of Vulkan pipeline creation. A later lower-shore combat burst included a 300 ms display hold and another group of newly built pipelines. The longest display hold in the measured gameplay window was 442 ms at the sword pickup.

The foggy forest entrance averaged 56.70 fps at seconds 995–1022, with display p95 of 33.33 ms and GPU p95 of 10.48 ms. Every frame in that window requested interval 1. The route through the Moblins averaged 59.55 fps at seconds 1140–1183. The repeated forest movement and sword loop averaged 59.95 fps over seconds 1210–1468, with display p95 of 16.67 ms and zero holds over 50 ms. Marin and Tarin's house averaged 60.01 fps over seconds 1658–1708.

Across the 30-minute window at seconds 58–1869, the app averaged 58.75 displayed fps with p95 of 16.67 ms and p99 of 33.33 ms. It stayed in the same process through the normal in-game retries and logged no `[RED]` lines. At the same village doorway, the 14-second sample averaged 59.93 fps early and 59.96 fps after about 30 minutes. Android reported thermal status 0 in all 89 live samples as its skin reading rose from 28.0 to 30.6 °C. This early-game run preceded the compile filter and shipped sword-pickup seed measured below.

### Android stutter follow-up

The TB323FU reports fixed refresh modes and no adaptive refresh support on the tested firmware. At 120 Hz, a 60 fps frame spans two refreshes and a 30 fps frame spans four.

In a cold Mabe Village replay, first-use Vulkan pipeline work inflated the GPU timestamp span to 160 ms. Two frames later, the scheduler used a 163 ms budget for a frame whose own GPU span was 9.8 ms. The display held the previous image for another 117 ms. With `DM_VK_PACE_SKIP_COMPILE=1`, the replay still hit a first-use stall, but the scheduler replaced the tagged 212 ms sample with a recent 8.9 ms sample. Playback returned to 16.67 ms intervals after one 33.34 ms interval.

Over the same 28-second route, the Vulkan refresh fix removed all 10 false schedule resets. With the compile filter also enabled, display holds over 50 ms fell from 13 to 7. Starting the patched build with the recorded Vulkan cache and `DM_VK_PREWARM_SYNC=1` prepared 207 exact graphics states. That run averaged 59.28 displayed fps, with zero holds over 50 ms and a maximum of 33.34 ms in the measured window.

The first sword pickup on the patched build reproduced the 442 ms display hold. The replay thread spent 433 ms submitting that frame, including 392 ms across 17 Vulkan graphics pipeline creations. The filtered scheduler replaced the tagged 441 ms GPU span with a recent 6.9 ms sample. The next three frames appeared 33.34, 25.00 and 16.67 ms apart. The earlier run's 355 ms wait for space in the present queue did not recur.

After synchronously prewarming 301 learned pipeline recipes and reloading the pre-sword save, the five-second pickup window averaged 58.59 displayed fps. Its longest hold fell from 441.69 to 33.34 ms. The screenshot confirmed the pickup in both runs.

The Android profile enables the compile filter and uses the game's own present interval. The porter attaches the 17 pipeline recipes when the 1.1.0 main build and shader bundle match. Separate launches with empty application caches prepared all 17 on the Y700 in 238 ms with the [rebuilt shader bundle](android-pipelines/909e904af78ac1b8deefe97ab2ccdb51/a26713e1067dfb40590417ac9ba68d069c96130621aee7111dea1d8b3c34a777.ppe) and 232 ms with the [original benchmark bundle](android-pipelines/909e904af78ac1b8deefe97ab2ccdb51/f2743d3f481a8db397ff5f428631b8e063ce614db7fd032aaac27a8056ad6f82.ppe).

## Found on this game

General host changes first needed here; each applies to every game:

- **Android display pacing:** [Vulkan keeps cadence through refresh-duration jitter](../../docs/engine/reference/frame-rate.md#vulkan-keeps-cadence-through-refresh-duration-jitter).
- **NVN per-frame fence timing:** [NVN frame traces count blocking sync waits](../../docs/engine/reference/nvn-objects.md#nvn-frame-traces-count-blocking-sync-waits).
- **Vulkan depth-stencil scaling:** [Vulkan scales depth and stencil when a blit is unavailable](../../docs/engine/reference/rendering.md#vulkan-scales-depth-and-stencil-when-a-blit-is-unavailable).
- **Lower-left window origin** (`g_origin_ll`), **copies drawn as passes** (`copy_t2t_draw`), **compute `c0` with the dispatch size** (`encode_args_`, `nvn_refl.m`), **stencil in depth-stencil copies**: [Lower-left window origin](../../docs/engine/reference/rendering.md#lower-left-window-origin), [Copies a blit cannot do, drawn](../../docs/engine/reference/rendering.md#copies-a-blit-cannot-do-drawn), [Compute `c0`: dispatch size and uniform buffer table](../../docs/engine/reference/shaders.md#compute-c0-dispatch-size-and-uniform-buffer-table), [Depth-stencil copies carry the stencil](../../docs/engine/reference/rendering.md#depth-stencil-copies-carry-the-stencil).
- **Per-depth-mode vertex entry points** (`vs_depth`, `main0_z`, `mtl_set_depth_zero`): [04, section 5](../../docs/engine/agents/04-graphics.md#5-depth-convention).
- **The NVN present crops by the vi layer crop** (`present_crop` in `hle_nvn.c`): [The NVN present crops by the vi layer crop](../../docs/engine/reference/rendering.md#the-nvn-present-crops-by-the-vi-layer-crop).
- **Vertex outputs start at (0, 0, 0, 1)** (`vs_init`): [Unwritten components of a written output start as (0, 0, 0, 1)](../../docs/engine/reference/shaders.md#unwritten-components-of-a-written-output-start-as-0-0-0-1).
- **`shader_facts_manual.tsv`** for facts the machine code cannot tell: [games/README.md](../README.md).
- **The DeviceSink found by its size** (`capture` in `hle_audren.c`), the SDK 8 parameter size, `oe` notifications, the npad style event: [SDK 8: command IDs numbered differently](../../docs/engine/reference/audio.md#sdk-8-command-ids-numbered-differently), [SDK 8's longer `AudioRendererParameter`](../../docs/engine/reference/audio.md#sdk-8s-longer-audiorendererparameter), [The oe notification event and its queue](../../docs/engine/reference/threads.md#the-oe-notification-event-and-its-queue), [Npad style set update event](../../docs/engine/reference/services.md#npad-style-set-update-event).
- **Jump tables checked on another register** (`jump_offsets`): [Offset jump tables with the bounds check on another register](../../docs/engine/reference/rewriter.md#offset-jump-tables-with-the-bounds-check-on-another-register).
- **Racy crashes under CPU load and observation gates**: [05, Racy crashes](../../docs/engine/agents/05-debugging.md#racy-crashes-load-trace-gates).

## Open

- **`SR_Y_DIRECTION`.** 2,487 of its pixel shaders read the window's Y-direction system register, which is −1 under a lower-left origin. The Ryujinx recompiler answers a constant +1 (a TODO in `InstEmitMove.cs`; LASRecomp answers −1). In the room shader the value only scales a depth slope under `abs()`; other shaders may use its sign (`dFdy`-based effects). Answering it per profile means a translator change, i.e. every game's chain.
- **Two pixel shaders do not translate** (`9d8f6b8543355374`, `9338e3f1b597fe7c`: variants 0 and 1 of one program in `postprocess.bfsha` @0x252000; SPIRV-Cross throws on a null pointer). No run so far has loaded either.
- development.md calls SDK 8.2.0 "the oldest so far"; Mario Kart 8 Deluxe (SDK 4.4.0) is older now.
- `game.tsv` still says "In bring-up" and its memory values "until measured".
