# Final Fantasy X/X-2 HD Remaster Android profiling

The November 29, 2026 runs cleared the opening fights in both games. The seeded port cut the matched first Sinscale attack from 225.01 to 33.34 ms on screen. In X-2, the worst interval in the first 1,200 rendered arena intervals fell from 716.71 to 83.34 ms. The release follows the game's 30 fps timing. The separate Overpass experiment preserved movement speed at 60 presentations per second and still showed about 30 visible updates per second.

## Build and capture

The reference device was a Lenovo Legion Y700 TB323FU with Android 16 and an Adreno 840. The game rendered at 1920×1080 and presented at 3040×1904 on a 120 Hz panel. The base and both add-on images lived on microSD. Keep the display mode, game settings, storage location and foreground state consistent. Record any changes and take memory samples at the same gameplay cue in each run.

Use your own base dump, both add-ons and keys. The measured release is title `0100BC300CB48000` v0 with main build ID `1ce9f39ddb8a1a93d95309c346e66d9d` and 5,752 Vulkan shaders. The porter selects the packaged recipes by build ID and shader bundle hash. [Game profile](../../../nxnative/dm/games/0100BC300CB48000/README.md)

Run these commands from the repository root. Set `GAME_DIR` to the input directory and `FFX_WORK` to a private directory outside the repository. Use the same APK signer for in-place installs to preserve private saves. Installation replaces the device environment. Copy out any customized `env.txt` before updating an existing installation. [Setup and CLI](../../../README.md#setup-from-the-repository)

```sh
python3 -m porter port "$GAME_DIR" -p v0 --debug --progress lines -o "$FFX_WORK/build"
DATA_PACK="$FFX_WORK/build/FinalFantasyXX2HdRemaster-data"
python3 -m porter install "$DATA_PACK"
```

Cold in this runbook means the application's driver cache and learned recipes are both empty at launch. Driver and operating system state outside the application can carry across launches. Stop the game and move its existing cache files, settings and environment to a backup directory on the device before changing settings. Keep a local copy of the original environment for editing.

```sh
PKG=org.nx2a.ffx
FILES="/sdcard/Android/data/$PKG/files"
adb shell am force-stop "$PKG"
adb shell "mkdir '$FILES/ffx-profile-backup' && for f in env.txt settings.txt vk_pipeline_cache.bin vk_pipelines.bin; do
  if [ -f '$FILES'/\$f ]; then mv '$FILES'/\$f '$FILES/ffx-profile-backup'/\$f || exit 1; fi
done"
adb pull "$FILES/ffx-profile-backup/env.txt" "$FFX_WORK/porter-env.txt"
```

Copy the original porter environment to the run's `env.txt`. Set each of the following keys once. Keep the existing RomFS, add-on and font paths. Keep the three `DM_VK_PIPE_SEED` entries for the seeded run. Remove those three entries for an unseeded control. This compares seeding on one host build. The historical comparison used an earlier instrumented APK that predates sparse NRO loading.

```ini
DM_CTL=/sdcard/Android/data/org.nx2a.ffx/files/ctl.txt
DM_NVN_TSV=/sdcard/Android/data/org.nx2a.ffx/files/ffx-frames.tsv
DM_NVN_TSV_CALLS=0
DM_NVN_ASYNC=0
DM_VK_PRESENT_TIMES=1
DM_VK_PRESENT_TIMES_OUT=/sdcard/Android/data/org.nx2a.ffx/files/ffx-present.tsv
DM_VK_PIPE_TIMING=1
```

Set `RUN` to a fresh directory for each launch. For a comparison, set `BEFORE` and `AFTER` to the two capture directories. Keep the same ADB device selected throughout. Between cold launches, force-stop and move that trial's two cache files into a separate run backup. Verify the startup log reports `pipeline cache 0 bytes` and zero learned recipes. Enable the touch overlay for both builds, keep the output at native size and select 30 fps. On the reference device the bulk images were moved to microSD after installation. Set `DM_ROMFS` and `DM_AOC_DIR` to their actual paths if you relocate them.

```sh
adb push "$RUN/env.txt" "$FILES/env.txt"
printf 'overlay=1\nfps=0\nrate60=0\n' > "$RUN/settings.txt"
adb push "$RUN/settings.txt" "$FILES/settings.txt"
adb shell am start -n "$PKG/android.app.NativeActivity"

# During the measured scene.
adb shell dumpsys meminfo "$PKG" > "$RUN/meminfo.txt"

# Leave several frames after the last cue to flush asynchronous timings.
adb pull "$FILES/ffx-frames.tsv" "$RUN/frames.tsv"
adb pull "$FILES/ffx-present.tsv" "$RUN/present.tsv"
adb pull "$FILES/log.txt" "$RUN/run.log"
```

`@frame_ms` measures guest present-call cadence. `@presented_ms` measures intervals between actual display timestamps on the reference driver. Check the log for `VK_GOOGLE_display_timing` availability and returned display timestamps. Missing samples reduce coverage. `@gpu_ms` spans guest GPU commands. The separate `present.tsv` measures the Vulkan output pass, including upscale and overlay. Its clock and one-based tickets differ from the guest frame trace. Use `analyze.py --help` for scene ranges, frame percentiles and output pass timings.

After testing, force-stop again. Move the trial's settings, environment and two caches aside and restore any corresponding originals from `ffx-profile-backup`. Keep the raw traces, screenshots and saved game in the private workspace.

### Eager-loader memory control

The measured scenes require the FFX Vulkan texture and uniform-buffer fixes in the committed port. For an eager-versus-sparse comparison, build an eager variant of that port with the loader from the pre-port revision. Set `PORT_REV` to the revision containing the committed port. Build in a disposable worktree and place the resulting data pack beside the primary build.

```sh
git worktree add --detach "$FFX_WORK/eager-src" "$PORT_REV"
git -C "$FFX_WORK/eager-src" restore --source=16dc5f5f326db54fde2650eddcdf5e1a180f62f1 -- nxnative/dm/host/loader.c
(
  cd "$FFX_WORK/eager-src"
  python3 -m porter port "$GAME_DIR" -p v0 --debug --progress lines -o "$FFX_WORK/eager-build"
)
```

For an in-place comparison, sign both builds with the same key and use the same seed, application cache state and game-data paths. Sample `TOTAL PSS` from `dumpsys meminfo` at the same battle cue. Use the same porter signing configuration in both worktrees.

## FFX first Sinscale attack

1. Start a fresh Standard Sphere Grid game. Complete the autograph and naming prompts, go to the stadium, watch the opening movie and follow Auron to the first three Sinscales.
2. With Tidus's first command menu open, run `python3 docs/profiling/ffx-android/mark_scene.py "$BEFORE" ffx-battle-command`. Choose **Attack** and defeat the first two Sinscales. When Tidus's command menu returns with the last Sinscale still alive, record `ffx-battle-sinscales`. Complete the formation and reach the next encounter.
3. Pull the baseline learned recipe file with `adb pull "$FILES/vk_pipelines.bin" "$BEFORE/vk_pipelines.bin"`. Keep it with the trace and the marker screenshots. The comparator verifies that the probed fragment shader maps to exactly one recipe in that file.
4. Start the seeded build with empty caches, `DM_VK_UBO_LOG=ec85cfb63d73357c#1` and synchronous replay. Follow the same route. Use `opt-ffx-command` and `opt-ffx-last-sinscale` for the two screenshot markers. Play through the next encounter and leave the app running to the following 600-present checkpoint. Pull the trace with the candidate `env.txt`.

```sh
python3 docs/profiling/ffx-android/compare_ffx.py "$BEFORE" "$AFTER"
```

The baseline anchor is a long frame immediately preceded by successful creation of the two reference lighting pipelines. The seeded anchor is the first draw logged by the fragment constant-buffer probe. The comparator verifies the unique shader use and matches the two frame counters at a later checkpoint. It reports unmatched runs explicitly. Screenshot markers bound the battle within the time needed to take each capture.

| Matched first attack | Baseline | Seeded |
| --- | ---: | ---: |
| Display interval | 225.012 ms | 33.335 ms |
| Submission CPU time | 195.533 ms | 7.044 ms |
| Guest GPU span | 13.867 ms | 13.218 ms |

The manually played battle windows contained 1,132 and 1,044 intervals. Both yielded a 33.335 ms display p99. The longest displayed interval fell from 225.012 to 50.003 ms. PSS during the encounter fell from 5,085,599 to 3,712,256 KiB. The baseline started with 757,845 application driver-cache bytes and 116 learned recipes. It still compiled the paired lighting pipelines on first use. The candidate started with zero application cache and prepared all 62 supplied recipes in 417.54 ms on background workers.

The loader compared 2,363,007,184 bytes across 1,428 ordinary rewritten modules against full population. Four front-layout modules use a separate path. The release left 1,400.20 MiB of verified zero bytes unpopulated. Use the native NRO tests to check byte preservation when changing the loader. [NRO tests](../../../nxnative/dm/host/tests/t_nro.c)

## X-2 concert and first arena battle

From the collection choose X-2 on the third row. Select **New Game** and let the full 6,639-frame concert play. Attack through the opening arena fight and proceed until the Quick Recovery tutorial. Record concert and battle PSS once per run. Capture two fresh processes with empty application caches.

The historical comparison used zero profile recipes for the baseline and 62 for the candidate. The release ships 63. The last 1,016-byte record is the additional arena effect. To reproduce the 62-recipe queue, extract the first 63,000 bytes into a separate seed file.

```sh
head -c 63000 "$DATA_PACK/vk_pipeline_seed.ppe" > "$FFX_WORK/ffx-seed-62.ppe"
adb push "$FFX_WORK/ffx-seed-62.ppe" "$FILES/ffx-seed-62.ppe"
```

In that run's environment, set `DM_VK_PIPE_SEED` to `$FILES/ffx-seed-62.ppe` with the absolute path expanded. Set `DM_VK_PIPE_SEED_SHA256` to `f4955d863b769296de978eb51824fdd1eea75c2cbbd307bd3717615db462958b`. Leave the build ID the porter supplied. Use the original environment to resume the 63-recipe configuration.

```sh
python3 docs/profiling/ffx-android/compare_x2.py "$BEFORE" "$AFTER"
```

The script finds decoder destruction inside its adjacent log checkpoints and verifies the end of the concert's buffer pattern. It reports the shutdown, the following loading intervals, and the first 1,200 intervals of sustained arena GPU work. It compares specific first-use resource bursts when their signatures are unique.

| First 1,200 rendered arena intervals | Unseeded | 62 recipes |
| --- | ---: | ---: |
| Display intervals with timestamps | 1,192 | 1,198 |
| Display p99 | 33.336 ms | 33.335 ms |
| Longest displayed interval | 716.706 ms | 83.338 ms |
| Displayed intervals over 100 ms | 7 | 0 |
| Peak submission CPU time | 726.602 ms | 33.127 ms |
| Elapsed production | 41.676 s | 39.998 s |

A matched six-frame resource burst took up to 300.017 ms on screen before seeding and up to 33.335 ms after seeding. The movie shutdown held a frame for 641.702 ms in both launches. In the 62-recipe run, another arena effect compiled after the rendered sample in 25.82 ms. In the later zero-cache run, the release's 63rd recipe brought that shader pair (`09e667225949559b/da862f98912ef14c`) into startup, where it compiled in 6.29 ms. All 63 were ready after 382.90 ms of background work.

### Reconstruct the shipped seed from the reference recipe cache

The reference cache, saved as `x2-after-first-vk_pipelines.bin`, held 257 recipes learned across FFX and the first X-2 fight. Its SHA-256 is `54c411f1143d053858f8774040729ddda0b42e3f0672a61fae97acd02586b8e8`. From that specific PPE3 cache, take the eight-byte header and copy the 1,016-byte records in this one-based order. Fresh captures can record them in a different order.

```text
158 159 166–170 180–191 162 192–206 51 207–231 43 41
```

The 64,016-byte result has SHA-256 `fba37ddf36562a4096605d0bba54d2ae174a6278eafe63bdc85fb79114bd1ea8`. For a new capture, identify the recipes by the logged shader pair and full state, then verify a cold replay.

### Profile the movie handoff

Use the 63-recipe build and enable `DM_MEDIA_TIMING=1`. Start a 55-second Perfetto recording on the device during the final 30 seconds of the concert. The trace includes device-wide scheduling and block I/O. Retain it in the private workspace.

```sh
adb shell perfetto -t 55s -b 48mb -o /data/misc/perfetto-traces/ffx-x2-handoff.pftrace \
  sched/sched_switch sched/sched_wakeup block/block_rq_issue block/block_rq_complete
adb pull /data/misc/perfetto-traces/ffx-x2-handoff.pftrace "$RUN/"
python3 docs/profiling/ffx-android/media_timeline.py "$RUN" > "$RUN/media-timeline.json"
```

The timeline pairs guest frame `f` with Vulkan ticket `f+1` and estimates the process clock offset using the median submit time difference in the preceding movie. Check the calibration spread and use trace clock snapshots to convert its monotonic timestamps to boot time. In Perfetto, check for lost events and follow the main thread's longest sleep to its waker. Inspect the worker's uninterruptible waits and correlate block requests by device and sector against kernel events.

The reference run measured a 658.646 ms production gap, 633.368 ms on screen. Media teardown was complete within 9.453 ms of the first call. The main thread slept for 644.190 ms and its waker spent 621.930 ms in uninterruptible wait. Seven reads went to the removable SD device.

For a separate read-ahead trial, add `DM_FS_SLOW_MS=2` and `DM_READWINDOW=1048576`. Repeat the same capture. One request for 49,114 bytes in `FFX2_Data.vbf` expanded to a 1 MiB filesystem read at offset 5,896,136,382 in the DLC 1 image. That read took 716.616 ms, and the frame held on screen for 725.040 ms. Each setting had one follow-up launch. The release uses the original read policy.

## Repeat the Overpass 60 fps experiment

Use the debug app with `DM_CTL` and the exact locally generated `mods/nro484.patched.bin`. The prototype changes one FFX application callback so the legacy update runs on its 30 Hz clock during controllable field play. It preserves the render callback and checks its scope at runtime. The generator checks the input SHA-256, NRO layout and branch site before writing a separate file. It requires Clang with AArch64 assembly support.

```sh
python3 docs/profiling/ffx-android/ffx_native_step.py \
  --source "$DATA_PACK/mods/nro484.patched.bin" --out "$FFX_WORK/nro484-overpass.patched.bin"
```

The reference source SHA-256 is `b4f8f39e94e2270e2b470fd7779fda86fea883f033d6b6c0df4469ce75f7f59c`. The generated module SHA-256 is `e99bb130b913070b13977cc8ed8b322de758a029138fae5441cc11e36bbfa2c3`. Force-stop the debug app, back up the module at `$FILES/mods/nro484.patched.bin` and install the generated file at that path. Verify its digest before launching. Load the same Overpass save for each run. For a fresh save, clear the opening fights through Sinspawn Ammes and use the first Traveler's Save Sphere.

Stand on a clear stretch near the sphere with the touch overlay visible and no physical controller attached. Use the host pause menu to set 30 fps and resume before measuring. Switch it to 60 fps, return to the same spot and measure again. The sampler targets the 3040×1904 overlay. It checks actual SurfaceFlinger cadence, reads the legacy counter over roughly six seconds, then alternates four 500 ms touchscreen inputs and measures actor displacement on the ground plane.

```sh
python3 docs/profiling/ffx-android/measure_field.py --fps 30 > "$FFX_WORK/field-30.json"
python3 docs/profiling/ffx-android/measure_field.py --fps 60 > "$FFX_WORK/field-60.json"
```

| Matched field sample | 30 fps | 60 fps prototype |
| --- | ---: | ---: |
| Displayed fps | 29.998 | 59.997 |
| Display p99 | 33.335 ms | 16.668 ms |
| Legacy ticks over about 6.35 seconds | 372 | 368 |
| Mean displacement per 500 ms input | 22.965 units | 22.959 units |

With the original module, the rate toggle increased the legacy counter from 390 to 764 ticks in comparable six-second samples. The uncorrected movement test increased distance by 33.8%. In the prototype's 960×600 recording, the road and character crops each showed changes in 27 of 54 adjacent frame pairs during motion. The earlier uncorrected 60 fps control showed road changes in 89 of 89 pairs over its moving windows. Smooth 60 fps needs intermediate poses for the player, camera and animations. Battles, timed mechanics and later areas are outside this field test. Return the menu to 30 fps, force-stop the app and restore the backed-up original module.

## Controller and signed build checks

Injected Android gamepad events navigated the host pause menu and collection launcher, loaded the Overpass save, and moved Tidus 24.16 units with a half-second left-stick input. A neutral event stopped movement. The port routes one player-one gamepad stream, uses a Nintendo face layout for Nintendo devices, and maps Xbox-style confirm and cancel to the right and bottom buttons. Rumble routes through one mixed Android output. Physical pairing, right-stick input, vibration and disconnect handling remain unverified. Android gyro input is absent.

The signed release loaded the Overpass at 30 fps with profiling disabled. The installed APK digest matched the signed local build. The original NRO, cache and save hashes verified after the experiments. The retained logs record 513 passing Python tests and 110 focused native filesystem checks.

The figures above come from the local November 29 session, optimization and follow-up captures. The tables preserve the tested build distinctions. The scripts read locally recorded inputs and print their reports to standard output.
