# Mario Tennis Aces

The Android profile targets update 3.1.1 (`v851968`). Mario Tennis Aces runs on Camelot's SSG engine with NintendoWare, NVN and SDK 4.5.0.

## Build for Android

Put the base XCI and 3.1.1 update NSP from your Switch in one folder. Set up Python and the porter tools, then run this command from the nxhost repository root with your own `prod.keys`. The `marina-singles` benchmark pins update `v851968`. [Repository setup](../../README.md#setup-from-the-repository)

```sh
game_dir="/path/to/Mario Tennis Aces"
python -m porter port "$game_dir" -k "/path/to/prod.keys" \
  --benchmark marina-singles -o "$game_dir/Android/Release"
```

The build produces `MarioTennisAces.apk` and `MarioTennisAces-data/` (about 2.7 GiB). It extracts and translates 21,703 Vulkan shaders. The default Android package is `org.nx2a.mariotennisaces`. Updates to an existing install use the same package name and signing key. [Installation guide](../../packaging/INSTALL.md#4-put-it-on-the-device)

For a clean check, build from a folder containing only the two dumps. The porter selects the 197-state pipeline preload when the main build ID matches. Check the SHA-256 hashes from `MarioTennisAces-data/` with `shasum -a 256 RomFS.img shaders.dmsv vk_pipeline_seed.ppe` or `sha256sum`.

These checksums come from a build at commit `03ca5a68` on 2027-01-01. A change to the shader tools also changes `shaders.dmsv`, so compare it at that commit.

| File | SHA-256 |
|---|---|
| `RomFS.img` | `02021426525854fd5ad1a32f4a6c942bfd2959a404cca8de719012df200d4968` |
| `shaders.dmsv` | `43d660b2e27eeae98761303bd0ff28c5e6979090e9725792e07c87338e6e7f8b` |
| `vk_pipeline_seed.ppe` | `10464f771079ffb31dd65895c1eb33e3f99baf503358ab28f630a496c3e901c7` |

The APK signature depends on your signing key. At launch, `log.txt` reports the game data and save paths, followed by `prewarm: 197 of 197 profile pipelines ready` on the reference tablet.

## Android validation

The opening VP9 movie played on the Lenovo Legion Y700 TB323FU. The tablet used adopted microSD for the APK and private app files. It read RomFS and shaders from portable microSD and wrote logs and captures there.

The Android profile enables `DM_VK_ATLAS=1` to use the Vulkan sparse-pool page table. Startup logged 75 virtual-pool remap failures on the original build and zero with the page table enabled.

After the opening movie, `nvnCommandBufferCopyCommands` exhausted a guest grant because the host's copied records needed more space. The game's callback wrapper tried to invoke an empty command-memory handler. The 3.1.1 rewrite returns from the wrapper when its selected handler is empty, allowing the host to lend a command segment. [Build-specific patch](patches.py)

The Adventure map renders after the Vulkan backend shares the matching sRGB and UNORM descriptors over the same game memory. The tablet also reopened the save after a cold launch. [Texture storage details](../../docs/engine/reference/rendering.md#linear-and-srgb-descriptors-share-texture-storage)

The full split recovers the shaders in the compressed NARC banks, raising the count from 1,388 to 21,703. [Archive reader](../../docs/engine/reference/shaders.md#compressed-shader-banks-in-loose-camelot-narc-archives) · [Upstream analysis](https://github.com/seedds/nxnative/issues/1131)

## Marina Stadium benchmark

Finish the first-run introduction. In **Free Play**, select **Single-Console Play**, one player, Standard singles and Intermediate COM. Pick Mario against Luigi on Marina Stadium's hard court. Use Docked mode on the tablet's 120 Hz display. Skip the match flyover and begin the capture at 0–0 when Mario is ready to serve. Serve after three seconds and play the opening points.

```sh
python devtools/frame_pacing.py --profile 0100BDE00862A000 --benchmark marina-hard --samples marina-hard.tsv
```

Use `marina-singles` for Peach vs. Bowser on clay and `bask-ruins` for the Dry Bones match. Pass `--package` to the recorder if the build used a package override. For the scripted opening points, begin recording at the serve cue. Wait three seconds, then tap A for 140 ms. Wait 480 ms and tap A again. After one second, send 26 more 140 ms A presses with a 930 ms pause between presses.

| 35-second run at 1920×1080 | Displayed FPS | Gaps over 50 ms | Longest gap |
|---|---:|---:|---:|
| Clay, first match on the debug build | 57.50 | 9 | 700.04 ms |
| Clay, release build with scheduled cache saves deferred | 39.44 | 6 | 158.34 ms |
| Hard, warm release before the pipeline preload | 59.33 | 4 | 175.01 ms |
| Hard, empty app caches without the preload | 48.41 | 29 | 783.38 ms |
| Hard, empty app caches with the preload | 59.74 | 1 | 58.34 ms |

The clay repeat settled at the adaptive 40 FPS tier. The first clay run's longest gap coincided with a pipeline-cache write. The Android profile defers scheduled cache writes, uses Adreno framebuffer compression and runs Vulkan replay on the prime cores.

The [pipeline preload](android-pipelines/52cc27e48904c4073907588df35c4347/3ddc46695652a19ec7be34ab116c4ef66f4d1487210a99c9637fb17cf12c1456.ppe) contains 197 graphics states from all passes. The porter includes the 195 KiB file when the main build ID matches. It preserves the 93 states from the first hard-court pass, which Vulkan prepared in 1.20 seconds on the measured cold launch.

Both cold hard-court runs started with empty app pipeline caches. They used the same release APK, match settings and timed A presses. The rallies progressed at different rates. The preload kept the opening points near 60 displayed FPS and cut the 99th-percentile frame interval from 83.34 to 16.67 ms on this tablet.

A separate warm-cache hard-court run against Donkey Kong used the packaged release settings. It averaged 53.92 displayed FPS and had one gap over 50 ms, lasting 658.37 ms. The log recorded a long Vulkan submission around that gap, with no individual pipeline compile over 50 ms in that part of the run.

## Character and court coverage

The runs opened with empty app pipeline caches and played the same three matchups in order on each launch. Each 35-second capture used timed A presses from the opening serve. The repeat also logged slow filesystem and shader payload operations. Rally outcomes varied. The second pass added 23 recipes from grass and clay. Nine came from play and 14 from late loading.

| Marina Stadium matchup | Displayed FPS, original to expanded | Gaps over 50 ms | Longest gap |
|---|---:|---:|---:|
| Mario vs. Donkey Kong, Grass | 59.01 → 60.00 | 2 → 0 | 133.34 → 16.67 ms |
| Peach vs. Bowser, Clay | 59.70 → 52.95 | 3 → 1 | 75.00 → 841.71 ms |
| Toad vs. Waluigi, Night | 58.45 → 59.88 | 3 → 0 | 808.38 → 33.34 ms |

The exact trace confirmed that the grass and clay repeats reused all nine selected gameplay states. The clay repeat started at the 40 FPS adaptive tier and hit an 842 ms gap outside Vulkan submit and present. The asynchronous portable-log trial still stuttered and was reverted. The night match was held out of recipe selection. The order of first-use pipeline builds differed in its repeat.

### Peach vs. Bowser on clay

The follow-up launched each arm with empty app pipeline caches and played clay as the first match. Both displayed-frame comparisons used the release APK, the opening serve and the same timed A presses. The 197-state preload adds 72 exact states found during the opening points of two traced cold clay runs. One selected UI pipeline had spent 767 ms loading a shader payload in the earlier trace.

| 35-second run | Displayed FPS | Gaps over 50 ms | Longest gap | Learned during capture |
|---|---:|---:|---:|---:|
| 125-state release | 58.48 | 2 | 825.05 ms | 27 |
| 197-state release | 59.91 | 1 | 66.67 ms | 9 |

The cold prewarm took 1.38 seconds with 125 states and 1.89 seconds with 197. The follow-up reproduced a long stall with the 125-state release. Its logs leave the source of the 825 ms gap open, and the two runs sampled different rallies.

### Bask Ruins

In **Adventure**, follow the Marina Stadium bridge and take the right-hand fork to **Bask Ruins**. Start **A Bone to Pick** and advance Dry Bones's dialogue to the toss prompt. Both captures used the same 35-second input sequence from that prompt. The first ran after the Marina matches. The repeat started a new process with empty app pipeline caches and the 125-state preload.

| Mario vs. Dry Bones | Displayed FPS | Gaps over 50 ms | Longest gap |
|---|---:|---:|---:|
| 116-state preload | 57.48 | 7 | 858.38 ms |
| 125-state preload | 60.00 | 0 | 16.67 ms |

The largest gap in the first run coincided with an 887 ms shader payload operation. The final preload includes that pipeline and eight other expensive graphics states from the opening points. Vulkan prepared all 125 states in 1.21 seconds on the measured cold launch. Logged graphics creation during the Bask capture fell from 539.63 to 40.46 ms.

The first-run stadium video reported a VP9 decode error and continued. Later Adventure stages and online play remain unverified.
