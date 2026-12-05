# Resident Evil 4

Update 1.0.2 (v131072), Nintendo SDK 5.4.0. Capcom's engine uses NVN and CRIWARE. Modules `main`, `subsdk0` (NintendoSDK_movie), and `sdk`. The shader split finds 207 shaders in `main`. All 207 translate for Vulkan.

## Build on Android

After [setting up nxhost](../../../../README.md#setup-from-the-repository), put your base game and 1.0.2 update dumps in the same folder. Run the following from the repository root.

```sh
python -m porter port "/path/to/Resident Evil 4" --benchmark village -k "/path/to/prod.keys"
```

The `village` preset selects update 1.0.2. The porter creates `ResidentEvil4.apk` and `ResidentEvil4-data/`. The profile starts new installs in docked mode with a 60 fps presentation target. The data pack includes `vk_pipeline_seed.ppe` when the executable and shader bundle match the recorded recipes. Add `--debug` to build with the same diagnostics as the benchmark APK.

### Repeat the 60 fps measurements

1. Use a Legion Y700 TB323FU with Adreno 840 and a 120 Hz display setting. Select Docked in the app's pause menu if an existing install saved a different mode. Confirm `replay thread on CPUs 6 7` and `256 of 256 profile pipelines ready` in `log.txt`.
2. Start a new game and skip the opening movie with Minus. At the first Chapter 1-1 forest checkpoint, stand still and measure for 32 seconds. For the 45-second cabin check, follow the path to the first house, enter the ground-floor hallway, and start the sample when the first encounter begins.
3. Open the scene and run the SurfaceFlinger recorder from the repository root. Press Enter at the cue. Keep the app in the foreground and take screenshots after timing ends. Select the `cabin` benchmark for the cabin encounter. Pass `--package` if you built with a package override.

```sh
python devtools/frame_pacing.py --profile 010099A00BC1E000 --benchmark forest > re4-forest.json
```

For the 20-minute `village` benchmark, follow the trail from the cabin to the village entrance. Start the capture before triggering the first fight and keep playing until the capture finishes. The village result is pending.

```sh
python devtools/frame_pacing.py --profile 010099A00BC1E000 --benchmark village --samples re4-village.tsv > re4-village.json
```

## Android baseline

The initial Android test used a 30 fps presentation pin. The game requests NVN present interval 1 and paces its own loop at 60 fps.

On the Lenovo Legion Y700 TB323FU, the game reached the title, created fresh save data, and rendered the opening movie and in-engine cutscene. Walking and turning at the start of Chapter 1-1 worked. SurfaceFlinger recorded 30.00 displayed fps over 40 seconds of early gameplay, with a 33.34 ms 99th-percentile frame interval and no gaps over 50 ms. The game rendered at 1920×1080 in docked mode. The opening included a 1.15 s frame during a scene transition.

The tablet benchmark kept the APK and saves on adopted microSD storage. It used a development host with the game data, logs, and captures on portable microSD storage. The standard installer uses Android's primary shared storage for the data pack. Storage layout affects scene-transition timings. The tablet reports fixed refresh rates.

## Android 60 fps

The Android profile holds a 60 fps presentation target with `DM_FPS_PIN=60` and keeps Vulkan replay on the fastest cores with `DM_PIN_REPLAY=prime`. The game renders at 1920×1080 in docked mode. The tablet ran the display at 120 Hz.

In the same forest checkpoint, the prime-core run averaged 59.50 displayed fps over 32 seconds. SurfaceFlinger measured a 16.67 ms 95th-percentile frame interval and a 25.00 ms longest interval. Pinning reduced 95th-percentile Vulkan submission wall time from 9.39 to 6.46 ms. A separate scheduler trace with default affinity caught the render thread waiting 98 ms to run during a 117 ms display gap.

Following the forest steps above on the same Y700, the seeded tablet build averaged 59.51 displayed fps over 32 seconds with a 25.00 ms longest interval.

The data pack includes 256 pipeline recipes matched to the exact 1.0.2 executable and Vulkan shader bundle. With empty runtime caches, all 256 recipes finished prewarming in 1.39 seconds. Between skipping the opening movie and the first movement in the forest, the number of pipeline creations taking at least 10 ms fell from 19 to one. The seed had little effect on title-screen pacing. With the seed and prime-core affinity active, a 45-second sample in the first cabin encounter averaged 59.52 displayed fps, with a 25.00 ms 99th-percentile interval and a 33.34 ms maximum.

Three Android screenshots taken during a title-screen test each caused an 817–892 ms display gap. Timing runs now take screenshots outside the sample window. A screenshot-free opening run still had a 383 ms scene-transition gap that overlapped a 117 ms read from the portable microSD card. Shortening the pacing guard left the 99th-percentile interval at 25 ms. Disabling the host pacer increased the 95th-percentile interval from 16.67 to 25.00 ms. Changing the command-buffer draw threshold gave similar results to the default.

The village fight and sustained thermal load are untested. The pause menu's Frame rate row reports the NVN interval mode and can show 30 fps while the Android presentation pin is active.

## 90 fps probe

With `DM_PRESENT_HZ=90` and `DM_ADAPTIVE_FPS=0`, the host logged a 90 fps window request. The panel stayed at 120 Hz and SurfaceFlinger measured 59.45 displayed fps at the title over 12 seconds. The guest took a median 16.83 ms between presents, with zero median NVN acquisition wait and 3.71 ms median GPU time.

The title's main thread was sampled in the guest's frame limiter. In the 1.0.2 executable, the loop at `main+0x2a1c70` reads the system tick and yields until elapsed time meets both the configured period and the 16.666668 ms minimum loaded from `main+0x6e87c8`. The rate field at `main+0xaf65a8` starts at 60. A 90 fps build would need to change both limits and verify the simulation step, which this loop derives from elapsed time. Its 11.11 ms frame budget is close to the measured GPU span in early gameplay.
