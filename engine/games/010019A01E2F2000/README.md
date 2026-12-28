# Metroid Prime 4: Beyond

The Android profile targets the first Switch release of Metroid Prime 4: Beyond with update 1.1.0 (`v131072`). It uses the game's native AArch64 NVN code and defaults to adaptive 60 FPS. Gameplay validation covers the UTO Research Center opening encounter on the Lenovo Legion Y700 TB323FU.

## Build on Android

Place your base game XCI and 1.1.0 update NSP in one folder. Set up the porter and your keys using the [installation guide](../../../packaging/INSTALL.md). Build from the nxhost repository root.

```sh
python -m porter port "/path/to/Metroid Prime 4 Beyond" --benchmark opening
```

The porter produces `MetroidPrime4Beyond.apk` and `MetroidPrime4Beyond-data/`. A fresh build extracts the RomFS and regenerates the Vulkan shader bundle. The Android data pack is about 39.3 GiB, including its 13.0 GiB shader bundle. Allow extra space for extraction and translation. Use a data volume that supports files over 4 GiB.

The [pipeline recipes](android-pipelines/8275fbe1ec5191c279f3a943ad8524f4/86e4d7392f6acd358e1344caa4d49e2b8f695652ffec6b8d75c2b8b13ce36358.ppe) preload 256 Vulkan pipeline states. The porter includes them when the main build ID and shader bundle SHA-256 match their directory and file names.

A clean build from the XCI and update NSP regenerated the 259,989-shader bundle and matched the tested RomFS and shader bundle byte for byte.

The default Android package is `org.nx2a.metroidprime4`. To rebuild for an existing test installation, pass `--package org.nx2a.metroidprime4.test` and use the same signing key.

## Opening encounter

Load the UTO Research Center checkpoint and start the capture before moving into the combat area. The reference device used a 120 Hz display, adopted microSD for its APK and private files, and portable microSD for the game data and captures.

```sh
python devtools/frame_pacing.py --profile 010019A01E2F2000 --benchmark opening --samples metroid-opening.tsv
```

Each 55-second sample started with empty application pipeline caches. The runs used the same checkpoint and scripted inputs. Combat timing varied, and Android driver state carried across launches.

| Run | Displayed FPS | Gaps over 50 ms | Longest gap |
|---|---:|---:|---:|
| Before preloading | 56.23 | 20 | 975.05 ms |
| Revised preload | 59.94 | 1 | 66.67 ms |

An 881 ms first-use pipeline compile stalled the baseline. An intermediate preload moved that compile into startup, and a kernel trace attributed its remaining one-second gap to microSD reinitialization during a shader read. The final recipe covers all 38 shader payloads first requested during the traced encounter. The later game remains unverified.

## Host support

- The shader extractor reads [Retro's SNVN records](../../../docs/engine/reference/shaders.md#snvn-program-records-in-retro-studios-rfrm-forms) from the SDK 19.3.15 archives.
- The [Android Vulkan shader bundle](../../../docs/engine/reference/shaders.md#large-android-vulkan-shader-bundles) uses 64-bit offsets and bounded payload reads on portable storage.
- SDK 19 queries the cache size for an [indexed RomFS mount](../../../docs/engine/reference/services.md#indexed-romfs-cache-size) and reads the [NVN texture builder's channel swizzle](../../../docs/engine/reference/rendering.md#reading-the-texture-builders-channel-swizzle).
