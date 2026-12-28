# L.A. Noire

The Android build uses update 1.2 (`v131072`) with Nintendo SDK 1.3.1 and NVN graphics. Tablet testing reached controllable driving in **Upon Reflection** and resumed the case from an autosave after reinstalling the APK.

## Build and run on Android

Put the base NSP and update NSP for `0100830004FB6800` in the same directory. Build on an Apple silicon Mac with Xcode so the porter can run the game's GLSLC compiler once while preparing the Vulkan shader library. The regular Android build uses a build-specific FPSLocker configuration to adjust the game's timing and request a 60 FPS presentation cadence. [FPSLocker configuration for 1.2](https://raw.githubusercontent.com/masagrator/FPSLocker-Warehouse/575eef0824e3519e6567c3fdb27707136448923a/SaltySD/plugins/FPSLocker/patches/0100830004FB6000/40F973CE3B5EC8D7.yaml)

```sh
python -m porter port "$nsp_folder" --benchmark patrol-intersection --fps60 -o "$output"
```

The tablet test installed `org.nx2a.lanoire` and stored its saves on adopted microSD. The data pack, including the 20.4 GiB RomFS image, went under `Android/data/org.nx2a.lanoire/files` on portable microSD. A second launch opened that same pack and loaded the private save.

## Tablet verification

The Lenovo Legion Y700 TB323FU ran Android 16 and used its Adreno 840 GPU at 120 Hz. The measurements use SurfaceFlinger presentation timestamps. Run the checkpoint benchmark after the introductory scene hands you control of the patrol car.

```sh
python devtools/frame_pacing.py --profile 0100830004FB6000 --benchmark patrol-intersection
```

| Test | Duration | Displayed FPS | p99 gap | Longest gap | Gaps over 50 ms |
|---|---:|---:|---:|---:|---:|
| Opening sequence | 20 s | 57.49 | 16.67 ms | 750.04 ms | 2 |
| Stationary patrol car, development baseline | 45 s | 59.54 | 16.67 ms | 75.00 ms | 5 |
| Stationary patrol car, optimized docked trial | 45 s | 58.81 | 16.67 ms | 858.38 ms | 1 |
| First block, docked drive and stop | 45 s | 59.63 | 16.67 ms | 66.67 ms | 3 |
| Stationary patrol car, handheld trial | 45 s | 59.84 | 16.67 ms | 75.00 ms | 2 |
| First block, handheld drive and stop | 45 s | 59.94 | 16.67 ms | 33.34 ms | 0 |
| First block, final build after a foreground round trip | 45 s | 59.00 | 16.67 ms | 100.01 ms | 10 |
| Next block, final build with warmed caches | 45 s | 59.79 | 16.67 ms | 108.34 ms | 3 |

Handheld mode is the default for new installs. Both modes presented a 1920×1080 guest swapchain. Handheld mode allocated smaller internal targets. Prime-core Vulkan replay, format-listed color images and deferred cache and counter writes brought typical docked GPU p95 windows from about 21 to 22 ms down to 17 to 19 ms. The longest stall occurred during graphics submission with zero new graphics pipelines. The profile uses classic Vulkan render passes. A focus interruption prevented a comparable dynamic-rendering sample.

The pack preloads 256 graphics pipeline recipes from the opening and first driving route when the exact executable and shader bundle hashes match. Selection prioritizes shader pairs that took over 50 ms to compile, recipes from the first handheld drive and early boot states. With the two application cache files moved aside, the release build prepared all 256 pipelines in 2.11 seconds. The preloaded recipes contain Vulkan state and shader keys.

The opening produced nonzero 48 kHz stereo PCM from the game's FMOD output. The Android audio logs recorded no underruns in the sampled output windows.

The release returned from Android Home during startup in the same process, showed the title screen and accepted input. It also returned to the in-game pause menu after a later app switch and could resume driving. Before the focus fix, switching apps twice left the game on a black screen. The longest stalls during the final drive were in Vulkan submission with no new pipelines.

The porter suite passed 556 tests. Focused WAD shader, HIPC, IR memory, focus and audio renderer checks passed. The Mac regression run could not find builds for the five selected titles. The broader SVC memory suite hit the same host-page alignment assertion on the base revision and on the new build. The docs suite still reports missing notes and links for other titles and an oversized debugging guide on both revisions.

## Found on this game

- The SDK probes an infrared camera at boot. [Missing infrared camera reported through the IR service](../../../docs/engine/reference/services.md#missing-infrared-camera-reported-through-the-ir-service)
- Android needs to restore the SDK's foreground focus state after an app switch. [Android resumes with the game in focus](../../../docs/engine/reference/services.md#android-resumes-with-the-game-in-focus)
- Early Nintendo audio clients submit voice and mix updates over HIPC. [Audio renderer updates through the DSP service](../../../docs/engine/reference/audio.md#audio-renderer-updates-through-the-dsp-service)
- The shader bundle covers 8,968 keys, including 29 captured during boot. [Split GLSLC arrays in RAGE WAD archives](../../../docs/engine/reference/shaders.md#split-glslc-arrays-in-rage-wad-archives), [Built-in shaders compiled with the game's own GLSLC](../../../docs/engine/reference/shaders.md#built-in-shaders-compiled-with-the-games-own-glslc)

## Open

- Vulkan logs an unimplemented alpha-test reference command and an unresolved `nvnDeviceWaitForError` lookup. The opening scenes render and need broader visual checks.
- Later cases and sustained driving and thermal behavior remain unverified. The recorded gameplay includes frame gaps above the 16.67 ms budget.
- The base-only build and the Mac and iOS ports have no gameplay verification here.
