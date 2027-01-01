# Tomb Raider: Definitive Edition

The Android profile builds update 1.0.3 (`v196608`) from the base and update NSPs in the same folder. The Foundation Engine uses NVN for rendering, FMOD for audio, and Bink for movies.

## Build for Android

For a pinned source build and a step-by-step replay of the tablet benchmark, use the [Android reproduction recipe](../../docs/ANDROID_PORT_RECIPE.md#tomb-raider-definitive-edition-103).

Place the base NSP and the 1.0.3 update NSP in one folder. From the repository root, run the porter with your own keys. The named benchmark selects update `v196608`. [Repository setup](../../README.md#setup-from-the-repository)

```sh
game_dir="/path/to/Tomb Raider Definitive Edition"
python -m porter port "$game_dir" -k "/path/to/prod.keys" \
  --benchmark shipwreck --fps60 -o "$game_dir/Android/Release"
```

The output contains `TombRaiderDefinitiveEdition.apk` and `TombRaiderDefinitiveEdition-data/`. The package is `org.nx2a.t0100092021c80000`. Install the APK, then place the contents of the data folder under the package's external `files` directory. The tablet verification used adopted microSD for the app and portable microSD for game data. [Installation guide](../../packaging/INSTALL.md)

The `--fps60` build enables the Frame Rate control and imports the build-matched dynamic-resolution budget. In the on-screen pause menu, choose **Resolution** (docked) and **30 FPS** for the fidelity configuration, or choose **60 FPS** to switch the target. The display mode and frame-rate choices are saved separately. [FPSLocker Warehouse configuration](https://raw.githubusercontent.com/masagrator/FPSLocker-Warehouse/575eef0824e3519e6567c3fdb27707136448923a/SaltySD/plugins/FPSLocker/patches/0100092021C80000/F5C3661E4631499D.yaml)

The profile bundles the first 256 unique Vulkan pipeline recipes from the recorded opening, in first-use order. The porter adds `vk_pipeline_seed.ppe` when the main executable matches. The tablet compiles the recipes into its own driver cache. A cold-cache launch on the Y700 prepared all 256 recipes in 684 ms. From the output data directory, verify the matching build with:

```sh
shasum -a 256 shaders.dmsv vk_pipeline_seed.ppe cheats/f5c3661e4631499d.txt
```

These checksums come from a build at commit `03ca5a68` on 2027-01-01. A change to the shader tools also changes `shaders.dmsv`, so compare it at that commit.

| File | SHA-256 |
|---|---|
| `shaders.dmsv` | `33405b61112941de751d369848f48d758963efb6562016dccbb5596a4aa78376` |
| `vk_pipeline_seed.ppe` | `b0ed781ef931c6f0aa1d34eea63c2ffa2bd971a7be4e7b9881a0849b7c36d84c` |
| `cheats/f5c3661e4631499d.txt` | `3042ecb08af7c14c5252e05b6e0f2985a8d60f07551d8c14b7b553e20d5687e0` |

## Cheats

Open **Pause → Cheats** for **No ammo consumption** and **Double experience** on the 1.0.3 build `F5C3661E4631499D`. They start off. Use the same toggles to restore the original instructions. The ammo patch skips the decrement at the documented site. The experience patch doubles the award added at its documented site. Both check the expected instruction before writing. The instruction sites come from the build-matched codes credited to ranma99vn. [Code reference](https://github.com/sthetix/nx-cheats-db/blob/f8d4f3ed018971388bddda8f816166816703af4f/cheats/0100092021C80000.json) · [Credits](https://www.cheatslips.com/game/tomb-raider-definitive-edition/F5C3661E4631499D)

The tablet log confirmed each toggle applied its replacement instruction and restored the original when switched off.

## Tablet verification

The Lenovo Legion Y700 TB323FU with Adreno 840 passed the first-run license agreement and calibration, loaded the main menu, and reached the opening Scavenger's Den sequence. New installs start in docked mode (1920×1080) at 30 FPS. The profile uses asynchronous Vulkan replay on the prime cores.

SurfaceFlinger measured 60.00 displayed FPS over 30 seconds at the start of Scavenger's Den on the release APK with adaptive pacing. The capture recorded 1,800 displayed frames. The 99th-percentile interval and longest gap both rounded to 16.67 ms. The development build also reached 60.00 FPS in two captures at the opening swing sequence. The adaptive rate stepped down to 40 and 30 FPS during the opening shipwreck scene.

The release APK reopened the main menu with the accepted license and loaded the opening from save slot 3. The APK and private app directory were on adopted microSD. The game loaded its RomFS and shaders from portable microSD, where it also wrote logs and test captures.

### Shipwreck performance

The 720p runs reloaded the same opening save from Continue on the Y700 and used warm pipeline caches. To repeat the capture, replay the opening once to warm the caches, then relaunch. Select **Performance** and **60 FPS** for the 720p runs or **Resolution** and **30 FPS** for the fidelity runs. Select the opening save from Continue and start the capture 24 seconds after confirming the slot. The profile supplies the 34-second window. SurfaceFlinger recorded a 120 Hz display throughout.

```sh
python devtools/frame_pacing.py --profile 0100092021C80000 --benchmark shipwreck
```

For the cave measurement, wait at the swing prompt and run `python devtools/frame_pacing.py --package org.nx2a.t0100092021c80000 --seconds 20`.

| Configuration | Shipwreck FPS | 95th-percentile interval | 99th-percentile interval | Cave FPS |
|---|---:|---:|---:|---:|
| Original adaptive pacing | 41.49 | 25.00 ms | 33.34 ms | 60.00 |
| Format-listed colour and depth targets, adaptive pacing | 42.60 | 25.00 ms | 33.34 ms | 60.00 |
| Format-listed targets, 60 FPS target held | 54.08 | 33.34 ms | 33.34 ms | 60.00 |
| Rebuilt and reinstalled release, same settings | 54.16 | 33.34 ms | 33.34 ms | 60.00 |
| Release with the RGBA8 mip upload fix | 52.86 | 33.34 ms | 33.34 ms | 59.97 |

The Android profile uses the format-listed targets and holds the 60 FPS target. It shows about 30% more frames during the shipwreck, with more intervals near 33 ms. A separate 22-second capture at the cave's swing prompt held 60.00 FPS with a 16.67 ms 99th-percentile interval. A separate 14 ms dynamic-resolution budget test averaged 53.80 FPS in the shipwreck. The profile uses the 16.67 ms budget from FPSLocker. The explicit Vulkan format lists let the driver use format-specific optimizations such as lossless framebuffer compression. [Vulkan guide on image format lists](https://docs.vulkan.org/guide/latest/extensions/VK_KHR_image_format_list.html)

The shipwreck GPU timings put its largest passes at roughly 3 ms for a many-draw 1024×576 pass and 1–2 ms for successive post-processing and 2048×2048 passes.

### Final tablet tuning

Each run used the texture-fixed release, the same save and a warm pipeline cache. The guest presented a 1280×720 image in each run.

| Configuration | Shipwreck FPS | Shipwreck p99 | Shipwreck gaps near 33 ms | Cave FPS |
|---|---:|---:|---:|---:|
| Native output and 128-draw split threshold | 54.04 | 33.34 ms | 117 | 60.00 |
| 1520×952 output and 128-draw split threshold | 53.17 | 33.34 ms | 128 | 60.00 |
| Native output with splits disabled | 40.74 | 41.67 ms | 405 | 58.52 |
| Native output and 64-draw split threshold | 54.42 | 33.34 ms | 88 | 60.00 |
| 64-draw threshold repeat without GPU presentation timing | 53.45 | 33.34 ms | 120 | 60.00 |

Android scaled the smaller output buffer to the same window. The smaller buffer took a median 0.20 ms of host GPU presentation work during the shipwreck. Disabling the splits delayed submission to the GPU while the host recorded later passes. [Vulkan Android surface scaling](https://docs.vulkan.org/refpages/latest/refpages/source/vkCreateAndroidSurfaceKHR.html)

The release uses native output and the default 128-draw split threshold. The 64-draw test's improvement fell within the variation across replays.

### Fidelity on the tablet

Handheld mode presented a 1280×720 game image. Docked mode presented 1920×1080 to the same 3040×1904 tablet window. At a 60 FPS target, docked mode averaged 45.77 FPS in the shipwreck and 59.92 FPS in the cave window. Reyes's skin and clothing rendered correctly in docked mode.

The tablet's quality settings select Resolution and 30 FPS in the pause menu. The 30 FPS choice gives the engine its 33.33 ms dynamic-resolution budget. The heavier passes still vary in size. Sampled colour passes reached 1862×1047 in the cave, and the 1920×1080 output stayed active. The instrumented run and the subsequent clean launch both measured 30.00 FPS in the shipwreck and cave windows, with no interval over 33.34 ms in either 83-second capture.

### Texture and lighting checks

In the opening shipwreck, Reyes's face and arm rendered almost black in one run and her arm and trousers showed multicolored blocks in another. The same sequence rendered her skin and clothing correctly when the first-use upload took CPU-written RGBA8 mip chains from uncached pools. Guest memory captures decoded to a 512×512 prop texture and a 2048×2048 normal map. The patched replay uploaded both and a third 256×256 texture from the same guest bytes that had logged `no-layout`.

At the cave's swing prompt, the hard edges are visible before bloom and final colour grading. They persisted with the diagnostic staging-buffer snapshots, uniform snapshots and the depth-cache touches turned off for comparison. The cave lighting remains open.

The release with the texture fix displayed 1,320 frames at the swing prompt over a 22-second capture, averaging 60.00 FPS with a 16.67 ms 99th-percentile interval.

## Found on this game

- The game ships the Nintendo SDK in `subsdk1`. The [survey and host lookups search the numbered modules](../../docs/engine/reference/services.md#sdk-code-in-a-numbered-exefs-module).
- After calibration, profile loading opens [the offline friend service](../../docs/engine/reference/services.md#an-offline-friend-service-over-hipc).
- The split found 15,957 unique shaders and translated every one to Vulkan. The [Tiger archive reader](../../docs/engine/reference/shaders.md#foundation-engine-tiger-shader-libraries) supplied 15,846 keys. The executable supplies 98, including the five [unaligned programs](../../docs/engine/reference/shaders.md#unaligned-nvn-code-and-control-in-an-executable) exercised by the menu. The NROs supply 13.
- The menu's post-processing needs [Vulkan colour feedback snapshots](../../docs/engine/reference/rendering.md#vulkan-colour-feedback-reads-a-snapshot) and [the first upload of a CPU-written 3D colour LUT](../../docs/engine/reference/rendering.md#vulkan-uploads-cpu-written-colour-volumes-at-first-sampling).
- The opening needs [first-use uploads of CPU-written RGBA8 mip chains](../../docs/engine/reference/rendering.md#vulkan-uploads-cpu-written-rgba8-mip-chains-at-first-sampling).
