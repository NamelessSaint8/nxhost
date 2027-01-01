# Star Fox

The experimental Android profile uses Switch 2 update `v131072` (`0400E88025B1A000`). `DM_FPS_PIN=30` sets the initial presentation target of **30 FPS**, with a 33.3 ms frame budget. Measure displayed frames over a 60-second flight on the Lenovo Legion Y700 and report the 95th and 99th percentile frame intervals along with the average. Take screenshots outside the timing window.

## Build inputs

The loose dump contains `base/` and `updates/131072/`. `pack_dump.py` packs the update's two RomFS files into `RomFS.img`. The [game profile](game.tsv) uses the module order and virtual memory reservations from the upstream Mac bring-up. The Android build rewrites `main`, `subsdk0`, `subsdk3`, and `sdk` for the Android host.

The shader splitter reads VZIP members from `data.zip`, including the Viper engine's individual NVN2 stages and the embedded NDSR upscaler kernels. The shader map has 1,483 vertex, 1,305 pixel, and 68 compute stages. The initial Vulkan bundle translated 2,853 of 2,856 stages. The three missing pixel stages are `5ace99fb44374d8b` (non-32-bit `F2I`) and `46040940ce0fd49b`, `826168691af2e211` (covered-pixel reads used by quad-efficiency views). [Shader map](shader_map.tsv) · [VZIP archives](../../docs/engine/reference/shaders.md#shader-binaries-inside-vzip-archives)

## Android deployment

The [Star Fox Android recipe](../../recipes/star-fox/README.md) runs every step below from the dump folder.

The standard `porter port` command rejects Switch 2 titles. The [Android profile](android.tsv) is for the direct developer build using `engine/android/build.py`, `shader_vk.py`, and `mkapk.py`. The package is `org.nx2a.starfox`. On the Y700, verify the APK and private data under the adopted microSD mount with `pm path` and `dumpsys package`. Place the data pack, logs, and captures under `Android/data/org.nx2a.starfox/files` on the portable microSD, with `nx2a-data.json` copied last.

## Android verification

The Y700 ran Android 16 with an Adreno 840 and a 120 Hz display. The APK and private directory were verified on adopted microSD. The runtime loaded the 15,611,573,596-byte RomFS image and the shader bundle from portable microSD, where it wrote its log and captures. All 2,853 modules in the bundle passed `spirv-val` for Vulkan 1.3.

The first cold boot stopped in SDK 21's purchase notification initialization. With that fixed, Vulkan replay reached the title's compute pass, which binds an sRGB texture as a storage image. Using its UNORM view allowed the title screen to render. Wwise opened a stereo output stream and the Android audio device serviced it. [Purchase notifications](../../docs/engine/reference/services.md#offline-purchase-notification-queue) · [Storage views](../../docs/engine/reference/rendering.md#storage-views-require-image-creation-usage) · [Output streams](../../docs/engine/reference/audio.md#sdk-21-virtual-output-streams)

At the title, a 15-second SurfaceFlinger sample recorded **30.00 displayed FPS** across 450 frames, with 33.34 ms p99 and zero intervals above 50 ms. This sample began after first-use pipeline compilation. One compute pipeline took 7.8 seconds to compile during the cold launch.

The first 30-second prologue sample recorded **24.94 displayed FPS**, with 33.34 ms median, 41.67 ms p95, and 75.01 ms p99. The longest interval was 1.15 seconds.

The same run reached the tutorial's **Collect all rings** objective. Use D-pad Down to select **No** on the Customize Controls prompt, then confirm with A. Over 60 seconds with eight left-stick inputs, SurfaceFlinger recorded **29.36 displayed FPS** across 1,762 frames. The median, p95, and p99 were all 33.34 ms. Four intervals exceeded 50 ms, with a maximum of 833.39 ms. Screenshots before and after the timing window show the flight view.

The `tutorial-flight` benchmark is available in `devtools/frame_pacing.py` through `--profile 0400E88025B1A000 --benchmark tutorial-flight`. The timing files and screenshots from the initial run are in the package's portable microSD `captures/` directory.

### Extended tutorial measurement

Two additional 120-second SurfaceFlinger windows on December 10 used the running tutorial session and the 30 FPS target. Screenshots were taken between windows. Android thermal status was 0 at the start and end of each window.

| Window | Displayed FPS | p99 | Longest gap | Gaps over 50 ms |
|---|---:|---:|---:|---:|
| First | 28.35 | 33.34 ms | 1,366.76 ms | 24 |
| Second | 29.47 | 33.34 ms | 900.06 ms | 8 |

Across 6,938 displayed intervals, the combined rate was 28.91 FPS. Twelve intervals exceeded 250 ms, and p99.9 was 575.04 ms. The runtime log records a 1.25-second Vulkan pipeline build immediately before the first window's longest reported runtime frame. Other long frames had no nearby pipeline completion in the log. Raw timestamps, screenshots, and the summary are in the portable microSD capture folder `followup-20261210-123922`.

### Corneria campaign flight

After completing training, the same session started **Corneria – Repel the Invasion** in the single-player campaign on Normal. The runtime loaded `environments/corneria/map_corneria.level.package`. The first 60-second timing window started after the flight HUD appeared and steering responded. Scripted steering and laser fire took the Arwing from the coastal approach into the canyon, and the mission counter rose from 000 to 020.

| 60-second window | Displayed FPS | Displayed frames | p95 | p99 | Longest gap | Gaps over 50 ms |
|---|---:|---:|---:|---:|---:|---:|
| First flight | 28.63 | 1,718 | 33.34 ms | 50.00 ms | 783.39 ms | 18 |
| Repeat flight with respawn | 29.22 | 1,754 | 33.34 ms | 75.01 ms | 141.68 ms | 25 |

The first window had eight Vulkan pipeline completions during the input sequence and five displayed intervals over 250 ms. The repeat began on the coastal approach in the same process and included a respawn near the end. Its input sequence had zero pipeline completions. Android thermal status was 0 at both ends of each window.

Use `devtools/frame_pacing.py --profile 0400E88025B1A000 --benchmark corneria-flight` to repeat the measurement. The raw timestamps, screenshots, log, and a 20-second clip recorded after the timing window are in the portable microSD capture folder `campaign-20261210-124450`.

### First-flight pipeline preparation

The first test used 32 complete Vulkan pipeline states recorded during the opening stretch of Corneria. The data pack selects the recipes by the main executable's build ID and the shader bundle's SHA-256. The tablet prepared all 32 states on three background threads in 4.67 seconds during startup. [Pipeline recipes](android-pipelines/a7730d0f74d168d90422354c8317f76f/2a5bfcb5e0972071395f769aba72af3cf4cdb45ec73e2c98ccc65c195675702f.ppe) · [Vulkan pipeline preparation](../../docs/engine/reference/shaders.md#recorded-vulkan-states-can-prepare-before-replay)

Both runs started with empty application Vulkan caches and used the same steering and firing sequence in the opening of the Normal campaign mission. The first 40 seconds are shown because the control run reached game over later in its 60-second capture. Android reported thermal status 0 at both ends of both captures.

| Opening flight | Displayed FPS | p99 | Longest gap | Gaps over 250 ms |
|---|---:|---:|---:|---:|
| First launch with prewarm disabled | 25.37 | 116.67 ms | 1,725.12 ms | 7 |
| First launch with 32 states prepared | 28.98 | 33.34 ms | 841.72 ms | 1 |

The run with prewarm recorded zero pipeline builds above 50 ms during the timed flight. The largest remaining displayed gap coincided with a long Vulkan submission. The comparison, raw timestamps, screenshots, and runtime logs are in the portable microSD capture folder `optimization-20261210-125453`.

#### Move first-use shader reads out of flight

A traced repeat with the 32-state list reproduced a 658 ms displayed gap. During that gap, a mapped read of the 10,420-byte fragment shader `91a4529963ac26f2` took 676.67 ms. The corresponding graphics pipeline build took 44.92 ms. The kernel trace showed microSD read-ahead around the end of the gap.

The next iteration expanded the list to 71 states. It covered all 43 first-use shader payloads in the control flight, including the slow fragment shader. The tablet prepared all states in 5.20 seconds on its background workers, compared with 4.87 seconds for the traced control. The updated run loaded that shader before flight and logged seven first-use payload reads during flight, with a maximum read time of 16.28 ms.

| First 40 seconds of Corneria on Normal | Displayed FPS | p99 | Longest gap | Gaps over 50 ms |
|---|---:|---:|---:|---:|
| 32 prewarmed states | 28.93 | 41.67 ms | 658.38 ms | 10 |
| 71 prewarmed states | 29.91 | 33.34 ms | 100.01 ms | 2 |

Both runs started with empty application Vulkan caches. The operating system page cache carried across launches. Both captures used the 30 FPS target with scripted steering and firing from the coast into the canyon. The comparison, frame timestamps, screenshots, application logs, and kernel traces are in the portable microSD capture folder `pacing-20261210-143033`.

### Vulkan color and depth compression

The Android profile uses `DM_VK_UBWC=3` to allow framebuffer compression on eligible color and depth images. The Y700 comparison used the same 71-state prewarm, 30 FPS cap, handheld setting, and 1920×1080 game output. Each setting had one 40-second gameplay capture with the same scripted input sequence. Both application Vulkan caches were empty at each launch. The system page cache carried across launches.

| Image settings | Displayed FPS | Longest displayed gap | Median GPU span | City GPU span p95 | City GPU spans over 33.33 ms |
|---|---:|---:|---:|---:|---:|
| Default formats | 29.91 | 100.01 ms | 30.88 ms | 36.23 ms | 32.7% |
| Color compression | 29.94 | 116.67 ms | 26.87 ms | 36.11 ms | 23.1% |
| Color and depth compression | 29.96 | 83.34 ms | 25.22 ms | 34.35 ms | 9.2% |

The city figures use the final 15 seconds of the capture. GPU timestamp spans include gaps between submissions. The comparison excludes GPU samples tagged as overlapping pipeline creation. The p99 displayed frame interval was 33.34 ms in all three runs. The two compression runs showed no reported view-format substitutions through the measured flight. Screenshots cover the title, coast, and city. Other GPUs and later stages remain unverified. The comparison and compression captures are in the portable microSD folder `gpu-20261210-144758`.

### Replay scheduling and mission entry

Two fresh 40-second flights used the same 71-state prewarm and color and depth compression. The city p95 GPU submission span was 35.66 ms with `DM_PIN_REPLAY=prime` and 35.67 ms with `DM_NVN_ASYNC=1`, compared with 34.35 ms in the previous synchronous control. The pinned run first encountered the city fragment shader `bd0fe3e403c94fcf`, and its graphics pipeline took 418.59 ms to build during flight.

The current profile prepares 100 states at startup. The 29 added records cover expensive mission-entry builds and the newly observed city effect. The city effect's pipeline built in 447.79 ms during background preparation. The table measures from the Corneria map load to the beginning of the flight capture, using Vulkan presentation feedback for displayed gaps.

| Mission entry | 71 states | 100 states |
|---|---:|---:|
| Background pipeline preparation | 5.32 s | 9.48 s |
| In-entry pipeline builds over 200 ms | 16 | 0 |
| Displayed gaps over one second | 3 | 1 |
| Longest displayed gap | 4.92 s | 2.38 s |

The expanded list averaged 29.89 displayed FPS in the 40-second flight, with a 33.34 ms p99 displayed frame interval and a 116.67 ms longest gap. The city p95 GPU submission span was 37.45 ms in this run. Each configuration had one run, with empty application Vulkan caches and the system page cache carried across launches. The comparison, screenshots, frame timestamps, and traces are in the portable microSD folder `replay-20261210-154406`.

### Empty-save boot abort (2026-12-21)

After the tablet recovery the save was empty, and every boot aborted about 4 seconds in, before the first frame. That happened on the merged branch, without the Mario Kart World host fixes, and in the Dec 13 build alike. The Dec 10 runs had an existing save and got through by luck.

The abort is libuv's `poll()` error check (`main+0xbe2efc4`): errno 14, EFAULT. libuv makes its wakeup pipes from a TCP pair over 127.0.0.1 (`main+0xbe32700`). The offline host refused the sockets without setting the C library's errno, so the pair "succeeded" with uninitialised descriptors, and the SDK's `poll()` refused them. The host now sets the errno and serves loopback TCP. See [Loopback TCP and the C library's errno work offline](../../docs/engine/reference/services.md#loopback-tcp-and-the-c-librarys-errno-work-offline).

On the Y700 with an empty save, the test app `org.nx2a.starfox.test` reaches the title at 30 fps and goes into the prologue after one A press, with no abort. The observation-gate runs, logs and screenshots are in `/Volumes/Data/Switch/Star Fox/0400E88025B1A000-work/switch2-perf-20261221/` (`runs/obs3-log.txt`, `runs/errno-log.txt`, `runs/loop2-log.txt`).
