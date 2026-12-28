# Ni no Kuni II: Revenant Kingdom PRINCE’S EDITION

The profile uses the base game and the separate Switch update 1.10 (`v65536`). Level-5's engine uses NVN through Nintendo SDK 11.4.3 and CRIWARE for audio and movies. The shader splitter reads 902 GLSLC stages from `data/preload_zstd.vfs`. The game requests a present interval of 1, and the Android profile holds the host at the 60 FPS pacing step. [Upstream profile and Mac test](https://github.com/seedds/nxnative/blob/5edba6ba2a5725d85ef064999b592244b93c1867/dm/games/0100BE7013E06000/README.md)

## Build for Android

Decompress the base and update NSZ files to NSP in the same game folder. Run the porter from the repository root.

```sh
game_dir="/path/to/Ni no Kuni II Revenant Kingdom"
python -m porter port "$game_dir" -k "/path/to/prod.keys" \
  --benchmark castle-corridor -o "$game_dir/Android/Release"
```

The output includes `NiNoKuniIIRevenantKingdomPrincesEdition.apk` and a 10.7 GiB data pack. The package name is `org.nx2a.ninokuni2`.

### Install on a split microSD card

Run `adb shell sm list-volumes all` and confirm both card volumes are mounted. Use the adopted private UUID with `adb install -r --force-uuid <adopted-uuid> <apk>`. Check `adb shell pm path org.nx2a.ninokuni2` and the `dataDir` from `adb shell dumpsys package org.nx2a.ninokuni2`. Both paths should start at `/mnt/expand/<adopted-uuid>/`.

Copy the contents of the data pack into `/storage/<portable-id>/Android/data/org.nx2a.ninokuni2/files`, with `nx2a-data.json` last. After launch, check `log.txt` in that directory for the portable RomFS and shader paths and the adopted-volume save path.

## Castle corridor benchmark

Start a New Game on Normal and play through the opening until Roland is controllable in the castle at the New Horizons objective. To reproduce from the first autosave, choose **Continue → Autosave**. Use Docked mode and a fixed 120 Hz display mode. Sample displayed frames in the torch-lit corridor, then repeat while walking back and forth near the starting bend.

```sh
python devtools/frame_pacing.py --profile 0100BE7013E06000 \
  --benchmark castle-corridor --samples castle-corridor.tsv
```

## Tablet verification

The development build reached controllable gameplay and committed the first New Horizons autosave. The release APK opened that autosave after a cold launch and returned Roland to the objective. The Lenovo Legion Y700 TB323FU used Adreno 840, a 120 Hz display mode and a 1920×1080 guest swapchain in Docked mode. The APK and private save were verified on adopted microSD. The runtime read RomFS and shaders from portable microSD and wrote its log and captures there.

| 45-second release sample | Displayed FPS | 99th percentile | Longest gap | Gaps over 50 ms |
|---|---:|---:|---:|---:|
| Stationary in the castle corridor | 60.00 | 16.67 ms | 16.67 ms | 0 |
| Walking after cold relaunch | 59.00 | 16.67 ms | 733.37 ms | 1 |
| Warm walking repeat | 60.00 | 16.67 ms | 16.67 ms | 0 |

The first walking attempt stopped presenting while the Android pause overlay still responded. A state dump showed the guest main thread polling for a Level-5 job to complete while its worker threads and dispatcher waited. A cold relaunch restored the same autosave. In a separate test save, the development build completed 180 seconds of movement in the same corridor with the corrected shaders. The earlier shader bundle completed 120 seconds after a cold reload. Both runs measured 60.00 displayed FPS with a 16.67 ms longest interval. The cause of the earlier stalled job remains open.

The corrected Android shader bundle restored teal water around the castle bridge and gray cloud detail around the blue dome in the opening cutscenes. Both scenes were replayed on the tablet and compared with the previous Vulkan build, Switch footage, and a local Metal build. The host still reports that it draws unconditionally when the game requests NVN conditional rendering. [Sky on Switch](https://www.youtube.com/watch?v=mi5v5HEUouk&t=100s) · [Water on Switch](https://www.youtube.com/watch?v=dLPRe6Qn2_A&t=180s) · [NVN conditional rendering](../../../docs/engine/reference/rendering.md#conditional-rendering-evaluated-at-replay)

### First guard fight

The release build reached the hall at the bottom of the spiral staircase and defeated the first three guards on Normal with the touch controls. A 20-second SurfaceFlinger sample covering the fight and the transition afterward averaged **59.95 displayed FPS** at 1920×1080. The 99th-percentile interval was 16.67 ms, the longest gap was 33.34 ms, and there were no gaps over 50 ms.

The game committed a new **Escape from Ding Dong Dell** autosave on adopted microSD. Continue restored Roland and Evan in the rubble-filled hall after a cold launch. Manual saving was disabled from the party menu in that area.

The release candidate also restored that autosave. Its uninterrupted 45-second walking repeat averaged **60.00 displayed FPS** at 1920×1080, with a 16.67 ms longest frame interval. An earlier sample included a brief Android app switch. The game resumed on return to the foreground.

## Found on this game

- The VFS3 archive stores shader members as raw data or stripped zstd blocks. The Vulkan build translated all 902 stages. [Level-5 VFS3 shader archives](../../../docs/engine/reference/shaders.md#level-5-vfs3-shader-archives)
- Eleven of the 463 vertex shaders place c1 constants before the second vertex program. The Vulkan cooker now merges both programs for that layout, restoring the outputs used by the sky and water pixel shaders. [VertexA and VertexB](../../../docs/engine/reference/shaders.md#vertexa-and-vertexb-parts-merged-into-one-vertex-shader)
