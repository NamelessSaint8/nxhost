# Luigi’s Mansion 2 HD

## Android 1.0.0

The v0 profile runs the original AArch32 guest through Dynarmic on an arm64 Android device. The host replays its NVN commands through Vulkan. The profile verifies all five original executable module IDs and follows the game's present interval of two 60 Hz ticks.

On the Legion Y700 TB323FU, the translated build rendered Gloomy Manor A-1 Front Yard at 1920×1080 and accepted movement input. SurfaceFlinger measured 30.00 displayed FPS over 45 seconds in both the stationary test and the movement repeat. An earlier movement run averaged 29.51 FPS with one 758 ms gap. Stereo output and save creation and reload were verified. Later missions remain unverified. [Benchmark details](../../.planning/workstreams/aarch32-android/phases/04-frame-pacing/04-01-PLAN.md)

**Recheck, 2026-12-27:** with the 32-bit host as of [Valkyria Chronicles](../0100CAF00B744000/README.md), the opening, its dialogue and the Front Yard draw as before. The 45-second movement run held 30.00 displayed FPS in Balance mode: all 1,349 frame gaps at 33.3 ms, no sound gaps.

### Build from local game data

The [Luigi's Mansion 2 HD Android recipe](../../recipes/luigis-mansion-2/README.md) builds the app and its data pack from the base dump. The Vulkan bundle contains 985 material stages from `materials/material_new.dict` and three movie shader stages, which the recipe makes with the game's own compiler. Install the APK and keep app-private files on the tablet's adopted microSD volume. Stage the contents of `LuigisMansion2HD-data` in the package-specific files directory on the portable microSD volume. Verify both mounts and the package paths before launching.

### Measure Front Yard pacing

Enter A-1 from File 1 and wait for the Front Yard HUD and movement control.

```sh
python devtools/frame_pacing.py --profile 010048701995E000 --benchmark front-yard
```
