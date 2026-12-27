# Luigi’s Mansion 2 HD

## Android 1.0.0

The v0 profile runs the original AArch32 guest through Dynarmic on an arm64 Android device. The host replays its NVN commands through Vulkan. The profile verifies all five original executable module IDs and follows the game's present interval of two 60 Hz ticks.

On the Legion Y700 TB323FU, the translated build rendered Gloomy Manor A-1 Front Yard at 1920×1080 and accepted movement input. SurfaceFlinger measured 30.00 displayed FPS over 45 seconds in both the stationary test and the movement repeat. An earlier movement run averaged 29.51 FPS with one 758 ms gap. Stereo output and save creation and reload were verified. Later missions remain unverified. [Benchmark details](../../../../.planning/workstreams/aarch32-android/phases/04-frame-pacing/04-01-PLAN.md)

**Recheck, 2026-12-27:** with the 32-bit host as of [Valkyria Chronicles](../0100CAF00B744000/README.md), the opening, its dialogue and the Front Yard draw as before. The 45-second movement run held 30.00 displayed FPS in Balance mode: all 1,349 frame gaps at 33.3 ms, no sound gaps.

### Build from local game data

Use an extraction of the base dump with `ExeFS`, `control.nacp` and a DMROMFS1 `RomFS.img`. The `nx_extract` tool produces this layout with `--romfs-image`. The Vulkan bundle for this build contains 985 material stages from `materials/material_new.dict` and three movie shader stages from the SDK compiler capture. Use the bundle produced by `shader_vk.py` from the local split and capture. Keep those inputs in the game's work folder.

From the NXhost root, set `NDK` to the Android NDK, `WORK` to a directory on the game drive, `EXTRACT` to the extraction and `SHADERS` to that build's Vulkan bundle.

```sh
python nxnative/dm/android/tools/build_dynarmic.py --ndk "$NDK" --out "$WORK/dynarmic"
python devtools/aarch32_boot.py "$EXTRACT" --ndk "$NDK" \
  --dynarmic "$WORK/dynarmic/prefix" --out "$WORK/luigi2" \
  --romfs-image "$EXTRACT/RomFS.img" --shaders "$SHADERS"
```

The builder selects this profile, emits the SDK hooks and writes the APK and its separate data pack under `$WORK/luigi2/artifacts`. Install the APK and keep app-private files on the tablet's adopted microSD volume. Stage the contents of `AArch32Boot-data` in the package-specific files directory on the portable microSD volume. Verify both mounts and the package paths before launching.

### Measure Front Yard pacing

Enter A-1 from File 1 and wait for the Front Yard HUD and movement control.

```sh
python devtools/frame_pacing.py --profile 010048701995E000 --benchmark front-yard
```
