# Mario + Rabbids Kingdom Battle (`010067300059A000`)

Update 1.9.589692 (v589824) over the supplied base game, SDK 4.4.0, Ubisoft's Snowdrop engine on NVN, with Havok and Wwise. The loaded modules are `main`, `subsdk0` (GLSLC) and `sdk`. The supplied DLC packages are indices 1–4. Brief Mac gameplay testing passed; iOS is unvalidated.

## Memory

- `nninitStartup` sets a 100 MB heap. The NPDM declares 16 MB of system resource, and Snowdrop commits its pages through virtual address memory. The profile keeps the 5 GB guest block, with a 4.375 GB alias region and 256 MB stack region.
- **Resolved: startup null write at `main+0xea25b8`.** [Separate virtual ranges in Snowdrop's page allocator](../../docs/engine/reference/memory.md#separate-virtual-ranges-in-snowdrops-page-allocator). The allocator constructor (`+0xea217c`) reserves three adjacent 4 GB ranges and does not check reservation failure. The profile's build-gated platform cuts reduce the combined reservation to 3 GB: 2 GB for large allocations, 512 MB for 512 KB pages and 512 MB for 64 KB pages. The constructor's size fields, both combined-size uses and the large allocator's independent maximum page count (`+0xea21f4`, 32768 pages) change together. Its fixed 1 MB large-allocation metadata reserve remains sufficient. The reserve wrapper (`+0xf59fc8`) discards incoming x1/x2, allowing the large-size field override before the call.
- **Resolved: SDK virtual-range overhead.** [The SDK's address-region node area](../../docs/engine/reference/memory.md#the-sdks-address-region-node-area) and [large-region alignment](../../docs/engine/reference/memory.md#1-gb-alignment-of-regions-of-1-gb-and-more). SDK build `9de92bad67c4150268943ab4843ace65` has the older VammManager constructor (`sdk+0x93dd8`): a full 1 GB node area, with its limit at `+0x93dfc` and occupied length at `+0x93e8c`. Both become 64 MB; the large-region alignment at `+0x93fe0` becomes 32 MB. These are platform-limit cuts in `sdk_patches.py`.
- **Open:** later pool capacity and the original slab-growth fallbacks need sustained gameplay validation.

## Files and shaders

- The merged RomFS contains 4,004 files, about 2.82 GB, under `moria/sdf` and `moria/sdfconfig`. Shader objects are in Snowdrop's BERG data slices.
- **Resolved: no shaders found.** [Shader records in Snowdrop SDF data slices](../../docs/engine/reference/shaders.md#shader-records-in-snowdrop-sdf-data-slices). This game uses the zlib record codec; 151 cache records are themselves wrapped in SDF zstd chunks. The section layout matches Sparks of Hope's zstd records. The nested records add 151 stages, including the two fragment programs first missed at the language screen. The controls are 0x838 bytes, and compute code has no code-area header.
- The supplied update and DLC union has 11,625 stages: 10,637 vertex, 734 fragment and 254 compute. Vertex programs use the single-stage cover pairing.
- **Resolved: empty runtime capture stopped packing.** [A GLSL language preamble is not a complete shader](../../docs/engine/reference/shaders.md#a-glsl-language-preamble-is-not-a-complete-shader). The only `#version` string is a 646-byte header with type macros and no entry point. The initial 30-second run reached its frame loop without calling GLSLC.
- **Resolved: GLSLC rewrite assertion at `subsdk0+0x7340b8`.** [Index copied before the bounds check](../../docs/engine/reference/rewriter.md#index-copied-before-the-bounds-check). The copy is 71 instructions before the dispatch, across two switches preserving the index and checked register.

## Mac testing

- **Resolved: first-level pipeline compiler abort.** [An unwritten secondary blend source](../../docs/engine/reference/rendering.md#an-unwritten-secondary-blend-source). Fragment `fd260ce50f4a5625` writes only colour 0, while the draw uses SRC_ALPHA / SRC1_ALPHA for RGB and ZERO / SRC1_ALPHA for alpha. Metal 4's blend specialization crashed in the compiler service; the MTLDevice path reported the missing secondary output. The host folds factors for an absent secondary source to its zero choice. Matching the original GPU's missing-output value remains open in the reference entry.

Game files, logs, saves and binary analysis stay beside the NSPs in `010067300059A000_build` and `010067300059A000-work`. The build script's Mac command supplies the merged RomFS image, all four DLC roots and the shader cache. Use a fresh `DM_CTL` file for each run.

Tested on 2026-10-28 with the registered update, all four DLC images and all 11,625 stamped Mac shader libraries. Language selection, title and campaign menus, File 1 creation, the opening movie, the World 1-1 introduction and pause/resume work. A one-second left-stick movement moved the party along the path and collected two coins. The final run reported no missing shaders or failed pipelines. Testing stopped after this brief exploration check, as requested; battles and sustained play remain untested. Audio was disabled in the final control check.

From a saved File 1, A passes the title, Main Story and file selection. Y skips an already-seen cutscene. Restart Chapter from the pause menu marks the chapter introduction as seen and lets Y skip its replay. Use A for the Ziggy card and Beep-0 dialogue, then the left stick to move the party. The profile's `pso_manifest.tsv` records the menus, introduction and first exploration pipelines.

## iOS build

The NSP script produces the unsigned `MarioRabbidsKingdomBattle.ipa` (about 5 GB), with the update, all four supplied DLC images and 14,143 iOS Metal libraries (11,625 stages plus variants). It has not been installed or tested on an iOS device.

## Build for Android

Put the base XCI and update NSP `v589824` (1.9.589692) in one folder. The Android build uses the main executable with build ID `3b39e0c06b8841f1baf0ea4d54286bfe`. The reference toolchain was macOS arm64, Android NDK r27c (`27.2.12479018`), and .NET SDK 10. [Repository setup](../../README.md#setup-from-the-repository)

```sh
game_dir="/absolute/path/to/Mario Rabbids Kingdom Battle"
keys="/absolute/path/to/prod.keys"
release="$game_dir/Android/Release"

python -m porter port "$game_dir" -k "$keys" --benchmark world-1-1 -o "$release"
```

The build produces `MarioRabbidsKingdomBattle.apk` and `MarioRabbidsKingdomBattle-data/`, including a 2.8 GiB RomFS image and 11,625 shaders translated for Vulkan. The profile starts in Resolution mode with a 60 FPS presentation target, prime-core replay, and Vulkan dynamic rendering. [Android profile](android.tsv)

These checksums come from a build at commit `03ca5a68` on 2027-01-01. A change to the shader tools also changes `shaders.dmsv`, so compare it at that commit.

| Data pack file | SHA-256 |
|---|---|
| `RomFS.img` | `05270add8482a1f68ff0b74f7ba49e584fce907b054c3d1e30a7e041d9690fff` |
| `shaders.dmsv` | `3b3b5ac3592d197f419b6e12e66019b4bfdaa5ab9bde617bc01df9de0ab159b9` |
| `cheats/3b39e0c06b8841f1.txt` | `3dce308419d7df4ee67b8bd63a51a64407de32e1747cebb1c158d6d43b154696` |

### Install on microSD

Run `adb shell sm list-volumes all` and confirm that both `private:<id>` and `public:<id>` for the card are mounted. Substitute their UUIDs below. If several devices are connected, add `-s <serial>` to each ADB command. Back up customized `settings.txt` before refreshing a previous install. [Shared Android storage procedure](../../docs/ANDROID_PORT_RECIPE.md#install-and-check-the-profile)

```sh
adopted="<adopted UUID>"
portable="<portable UUID>"
package=org.nx2a.t010067300059a000
files="/storage/$portable/Android/data/$package/files"
pack="$release/MarioRabbidsKingdomBattle-data"

adb install --streaming -r --force-uuid "$adopted" "$release/MarioRabbidsKingdomBattle.apk"
adb shell pm path "$package"
adb shell dumpsys package "$package" | grep -E 'versionCode=|dataDir='
```

Verify that the APK and `dataDir` both start with `/mnt/expand/<adopted UUID>/` and the version code is `589825`. Copy the manifest after the other files so the game selects the portable data directory only when the pack is ready.

```sh
adb shell am force-stop "$package"
adb shell "mkdir -p '$files/captures'"
for entry in "$pack"/*; do
    if [ "${entry##*/}" != nx2a-data.json ]; then
        adb push "$entry" "$files/" || exit 1
    fi
done
adb push "$pack/nx2a-data.json" "$files/"
adb shell am start -W -n "$package/android.app.NativeActivity"
adb shell "grep -m 1 'NX2A host on Android:' '$files/log.txt'"
adb shell "grep -m 1 'fs RomFS image' '$files/log.txt'"
```

The startup log should show the portable game data and the adopted save directory.

### Controller and cheats

Use the left stick to move, the right stick for the camera, and the D-pad for menu navigation. On an Xbox-layout controller, the right face button is Switch A (confirm), the bottom is Switch B (back), and the left is Switch Y (skip when prompted). Open the host pause menu by holding Select and Start together (− and +) on the controller, with its Mode button, or with Android Back.

Open **Pause → Cheats** after loading a campaign. The three toggles start off. On the World 1-1 path, **Mario Infinite Health** raised Mario's HP from 220 to 999, and **99999 Coins** raised the HUD balance from 1 to 99,999. The release APK reloaded the save with 220 HP and the original balance after both cheats were switched off. **Mario Max Attack** targets Mario's equipped weapon. Its effect remains unverified. [Build-matched codes by patjenova](https://gbatemp.net/threads/cheat-codes-ams-and-sx-os-add-and-request.520293/page-1293#post-9119130)

### World 1-1 benchmark

Select **Resolution** and **60 FPS** in the host pause menu. Leave cheats off. In Main Story, load File 1, advance past the first Ziggy card and Beep-0's dialogue, then walk the opening path and sweep the camera to warm the Vulkan cache. Start the recorder when the party can move on that path, before entering the first battle. For the moving run, alternate short steps and camera movements for 30 seconds.

```sh
records="$game_dir/Android/Captures"
mkdir -p "$records"
python devtools/frame_pacing.py --profile 010067300059A000 --benchmark world-1-1 \
  --samples "$records/world-1-1-presents.tsv" > "$records/world-1-1.json"
adb push "$records/world-1-1-presents.tsv" "$records/world-1-1.json" "$files/captures/"
```

### Tablet results

The Lenovo Legion Y700 TB323FU ran Android 16 with an Adreno 840, Vulkan 1.4 driver `0x8034a01f`, and a 120 Hz display. The release APK reopened the World 1-1 autosave on adopted microSD. The log and matching file hashes confirmed the RomFS image, shaders, and cheat file on portable microSD. A virtual Xbox-layout controller navigated the menus, moved the party, and completed the first battle tutorial. The game saved again as the party returned to exploration. Physical controller pairing remains open.

| Resolution-mode run | Displayed FPS | p99 interval | Longest interval |
|---|---:|---:|---:|
| Original 30-second first walk after loading the save | 58.46 | 16.67 ms | 766.72 ms |
| Updated release, 45-second warm walk and camera input | 60.00 | 16.67 ms | 16.67 ms |

Use `--seconds 45` to repeat the updated measurement. The dedicated 64 KiB texel scratch blocks reduced live Vulkan allocations in the warm scene from about 875 MiB in the first corrected build to 827 MiB in the updated release. The warm sample had no gaps above 50 ms. One fresh launch still had a 102 ms frame before the walk. Longer startup and load-time pacing remain open.

The guest presents at 1920×1080, with the tested world rendered at 1600×900 before composition. The warning screens, language selector, opening cinematic, and dialogue render. The title screen and World 1-1 show surface detail, terrain colours, and shadows after the compute storage texel fix. The original albedo pass already showed the terrain textures. Lighting went wrong when the compute shaders wrote to dummy buffers. Shader `38c757aa0b2d5dea` writes 52 R32 float texels, and `6df283f716e87420` writes two RGBA32 float texels. Both storage views can start 32 bytes past a 64-byte Vulkan alignment boundary. [Compute storage texels with a smaller NVN alignment](../../docs/engine/reference/rendering.md#compute-storage-texels-with-a-smaller-nvn-alignment)

## Found on this game

- [Texture buffers accessed through wrapped 1D fetches on Vulkan](../../docs/engine/reference/rendering.md#texture-buffers-accessed-through-wrapped-1d-fetches-on-vulkan).
- [Compute storage texels with a smaller NVN alignment](../../docs/engine/reference/rendering.md#compute-storage-texels-with-a-smaller-nvn-alignment).
- [An unwritten secondary blend source](../../docs/engine/reference/rendering.md#an-unwritten-secondary-blend-source).
- [Index copied before the bounds check](../../docs/engine/reference/rewriter.md#index-copied-before-the-bounds-check).
- [Separate virtual ranges in Snowdrop's page allocator](../../docs/engine/reference/memory.md#separate-virtual-ranges-in-snowdrops-page-allocator).
- [The SDK's address-region node area](../../docs/engine/reference/memory.md#the-sdks-address-region-node-area).
- [1 GB alignment of regions of 1 GB and more](../../docs/engine/reference/memory.md#1-gb-alignment-of-regions-of-1-gb-and-more).
- [Shader records in Snowdrop SDF data slices](../../docs/engine/reference/shaders.md#shader-records-in-snowdrop-sdf-data-slices).
- [A GLSL language preamble is not a complete shader](../../docs/engine/reference/shaders.md#a-glsl-language-preamble-is-not-a-complete-shader).

## Open

- Check later battles, the Donkey Kong DLC and sustained memory use.
- iOS testing is performed by the user.
