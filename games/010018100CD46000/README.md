# Resident Evil 5

The Android profile targets the base release, 1.0.0 (`v0`). Capcom's MT Framework uses NVN and Nintendo SDK 6.5.0. The SDK and movie modules match those in Fire Emblem: Three Houses 1.2.0.

## Build for Android

Put your base 1.0.0 NSP (`v0`) in a game folder and run the porter from the repository root with your own `prod.keys`. The `civilian-checkpoint` benchmark also selects `v0` when the folder contains an update. [Repository setup](../../README.md#setup-from-the-repository)

```sh
game_dir="/path/to/Resident Evil 5"
python -m porter port "$game_dir" -k "/path/to/prod.keys" \
  --benchmark civilian-checkpoint -o "$game_dir/Android/Release"
```

The build creates `ResidentEvil5.apk` and `ResidentEvil5-data/` (19.3 GiB). The default package is `org.nx2a.residentevil5`. Updates to an installed APK use the same package name and signing key. The shader bundle contains 19,730 vertex and pixel shaders from the four MT Framework packages. The porter includes the two pipeline states when the base executable matches the seed. [Installation guide](../../packaging/INSTALL.md#4-put-it-on-the-device) · [ARC reader](../../docs/engine/reference/shaders.md#spk-shader-package-in-an-mt-framework-arc)

A clean rebuild starts in a folder containing only the base NSP. Run `shasum -a 256 RomFS.img shaders.dmsv vk_pipeline_seed.ppe cheats/*` from `ResidentEvil5-data/` to verify the reproducible data files. APK signatures depend on the signing key.

The reference rebuild on macOS with NDK 27.2.12479018 used a fresh folder, extracted the base NSP, rewrote all three modules and translated all 19,730 shaders. All five hashes matched. The tablet log reported `prewarm: 2 of 2 profile pipelines ready` on the cold-cache run.

These checksums come from a build at commit `03ca5a68` on 2027-01-01. A change to the shader tools also changes `shaders.dmsv`, so compare it at that commit.

| File | SHA-256 |
|---|---|
| `RomFS.img` | `b97c0df4bc33791b0de00bcc69ab9b00b5d6adc4c7a25f707254ff76e00577eb` |
| `shaders.dmsv` | `f9a40890a51884b479d87781e940104e47bcd0a67e72bf396c9a2161ba270e33` |
| `vk_pipeline_seed.ppe` | `e3dc93e61805c53c2d11fbf27b350a712bf7f192175a6d6833d81dc4cbf1be05` |
| `cheats/ebffdb223149a725.txt` | `b52412d1a1630c12d2d10b8c3d6a441027b7025f843ec1819f13e9be779f6571` |
| `cheats/ebffdb223149a725.meta.tsv` | `ec5491e44691ac9370fecc04e8d7fc228c56cae5c2237453101aa58745b7c631` |

## Android cheats

Open the host's **Pause → Cheats** menu with the on-screen menu button, or by holding Select and Start together (− and +) on the controller. The Mode button opens it too. The options for build `EBFFDB223149A725` are **Chris invincibility and no grabs**, **Rapid fire and reload (hold L)**, and **Mercenaries timer and combo freeze**. All start off on a fresh install. Each toggle has a guarded restore action, and releasing L restores normal firing and reload behavior. The patches use the exact 1.0.0 instruction sites published by xtatu. [Build-matched source](https://github.com/ibnux/switch-cheat/blob/14f899df1cecca3c2359125b5b4876c2deeaab20/atmosphere/titles/010018100CD46000/cheats/ebffdb223149a725.txt) · [Credits](https://www.cheatslips.com/game/resident-evil-5/ebffdb223149a725)

For a custom pack, put `cheats/ebffdb223149a725.txt` and any matching `.meta.tsv` next to your NSP and rerun the porter. The game folder pair takes precedence over the profile's built-in pair.

On the Legion Y700, the debug log confirmed the instruction writes and stock restores for invincibility and hold-L reload. In a solo Mercenaries United round, the clock held at 1:50.54 for five seconds while the freeze was enabled. It resumed and reached 1:47.57 after disabling it. The combo effect remains unmeasured.

## Optional unlock save

The save tool copies a validated Switch save and opens bonus entries for costumes, scene filters, infinite ammo, files and figures. Money and exchange points are optional edits. Export a 1.0.0 save on Android by adding `DM_ANDROID_SAVE_EXPORT=savedata.bin` to `env.txt` and launching once. Copy `save-export/savedata.bin` from the app's data folder to your computer and remove the export line. The app creates the export only when the destination does not already exist.

```sh
python devtools/re5_unlock_save.py savedata.bin edited-savedata.bin \
  --money 99999999 --points 9999999
```

Put the edited file at `save-slots/re5-unlocks/savedata.bin` in the app's data folder. With the app stopped, add these lines to `env.txt` and relaunch.

```text
DM_ANDROID_SAVE_SLOT=re5-unlocks
DM_ANDROID_SAVE_FILE=savedata.bin
```

The app imports the file once into a separate private slot. To use another edited copy, choose a new slot name. Remove the two lines and relaunch to return to the original campaign save. The tablet showed the edited costumes and filters as purchased and displayed 9,999,999 exchange points. [Android save slots](../../docs/engine/reference/services.md#android-exports-saves-and-imports-separate-slots)

For the extra episodes, notGBAtemp's completed Switch save is another option. Extract only `010018100CD46000/RE5/savedata.bin` from the download and import it as `re5-complete` using the same procedure. The `1.0.1` save loaded on the `1.0.0` build and showed **Lost in Nightmares** and **Desperate Escape** under **Extra Content**. Its `savedata.bin` SHA-256 is `0407f76ea8aa012c44eec694421d1d3309496985302c1e8242a74a3247f2f89b`. [Completed Switch save](https://www.emunations.com/gamesaves/nintendo/switch/resident-evil-5)

## Chapter 1-1 benchmark

Select **Episodes**, **Normal** difficulty and **Single Player**. Open the Civilian Checkpoint and start the sample once Chris is controllable on the street. On a continued save, choose **Ready** in the inventory screen. Skip the movies with Minus. Keep screenshots outside the timing window.

```sh
python devtools/frame_pacing.py --profile 010018100CD46000 --benchmark civilian-checkpoint \
  --samples re5-civilian-checkpoint.tsv
```

The profile starts at 1920×1080 with Vulkan replay on the prime cores and `DM_FPS_PIN=60`. For an existing install, verify Docked mode in the host's pause menu and turn the cheats off before sampling. Pass `--package` to the recorder if you built with a package override. Set `DM_FPS_PIN=30` in the app's `env.txt` and relaunch to reproduce the 30 FPS baseline. The game requests NVN interval 1 in this scene and needs no executable frame-rate patch.

The Legion Y700 TB323FU used a 120 Hz display mode for these SurfaceFlinger captures. Each run lasted 45 seconds except the 35-second repeat in the same release session.

| Chapter 1-1 run | Displayed FPS | P99 interval | Longest interval | Gaps over 50 ms |
|---|---:|---:|---:|---:|
| 30 FPS, stationary | 30.00 | 33.34 ms | 33.34 ms | 0 |
| 60 FPS, stationary | 60.00 | 16.67 ms | 16.67 ms | 0 |
| 60 FPS, walking at the checkpoint | 59.06 | 16.67 ms | 258.35 ms | 4 |
| 60 FPS, walking repeat | 60.00 | 16.67 ms | 16.67 ms | 0 |
| 60 FPS, moving and turning near the market stalls | 58.84 | 16.67 ms | 858.38 ms | 1 |
| 60 FPS, release started with empty app caches | 58.73 | 16.67 ms | 675.04 ms | 2 |
| 60 FPS, repeat in the same release session | 60.00 | 16.67 ms | 16.67 ms | 0 |

The market run's longest gap coincided with an 877 ms Vulkan submit and present span. Pipeline creation in that frame took 13.49 ms. A separate 459 ms frame coincided with a scheduled driver cache write. The release defers those writes and prewarms the two exact pipeline states first seen on the walking and market routes. The seed matches the base executable's build ID and the shader bundle's SHA-256. Vulkan prepared both states in 23.03 ms on the cold release launch. The effect of the preload on the market stall remains open.

The tablet reopened the save from adopted microSD after a cold launch. The APK and app-private directory also reside on the adopted volume. The runtime read RomFS and shaders from portable microSD and wrote its logs and captures there.

## Long frame gaps

For a fresh-process comparison, move `vk_pipelines.bin` and `vk_pipeline_cache.bin` aside while the app is stopped and run the stationary checkpoint benchmark. Set `DM_ANDROID_DEFER_REPORTS=0` for synchronous reports, or use the profile's default of `1` for deferred reports.

The 675.04 ms gap followed the frame 7200 timing report. A fresh launch with empty app pipeline caches reproduced the pattern at frame 7500 with an 841.71 ms display hold. The render thread spent 877.90 ms inside `NVN tsummary`, including 865.29 ms in uninterruptible sleep. Perfetto showed the microSD controller waking the thread during that span. [Deferred Android frame reports](../../docs/engine/reference/rendering.md#android-periodic-reports-can-wait-on-microsd)

With frame reports deferred, a fresh launch averaged **59.85 FPS** over 112 seconds at 1080p. The longest frame hold was **258.35 ms**, and it was the only gap over 50 ms. The longest of 30 render-thread summaries in the trace took 0.80 ms. The worker wrote 330 reports, with zero drops recorded.

| Cold app pipeline caches, stationary at the checkpoint | Displayed FPS | P99 interval | Longest interval | Gaps over 50 ms |
|---|---:|---:|---:|---:|
| Synchronous reports, 85 seconds | 59.03 | 16.67 ms | 841.71 ms | 3 |
| Deferred reports, first 85 seconds | 59.81 | 16.67 ms | 258.35 ms | 1 |

The packaged build reopened the save with learned pipeline states and displayed 60.00 FPS for 45 seconds. Its longest interval was 16.67 ms.

The two smaller holds in the synchronous run were 275.02 ms and 258.35 ms. An Adreno GPU span reached about 305 ms before each. The Adreno driver then woke the Vulkan completion thread, which unblocked the guest. The remaining hold with deferred logging followed the same pattern. Grouping Vulkan submissions still produced a 283.35 ms display gap in a separate 85-second run. Waiting on a per-submission binary fence left a 305.9 ms GPU span at checkpoint entry and a 266.68 ms display hold in the next 32 seconds.

## Rendering and movies

The final color pass now reads the scene's 256-texel lookup table. Before the Vulkan image fix, the gameplay picture turned black at this pass while the HUD still drew. [One-dimensional NVN textures](../../docs/engine/reference/rendering.md#one-dimensional-nvn-textures-use-one-vulkan-image-row)

The opening decoder produced H.264 video and AAC audio. Skipping a movie could send a late packet after its decoder stopped. The host now returns the SDK's stopped-state result. [Movie decoder lifecycle](../../docs/engine/reference/movies.md#flush-stop-and-start)

Chris's hair and part of Sheva's face show black polygons in the opening scene. Vulkan still skips NVN's alpha-test reference command. The connection between the skipped command and the visible artifacts remains unverified. Later chapters and co-op remain untested.
