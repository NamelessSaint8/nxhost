# Mario & Luigi: Brothership

This profile targets the base release, 1.0.0 (`v0`), title ID `01006D0017F7A000`. Acquire's Unreal Engine 4.27.2 build uses Nintendo SDK 12.3.2, NVN, Wwise and Bink. Nintendo fixed several progression blockers in update 1.0.1. The benchmark selects `v0` even when the folder also holds an update. [Nintendo's update notes](https://en-americas-support.nintendo.com/app/answers/detail/a_id/67883/p/988/c/950)

## Build for Android

Use an Apple-silicon Mac with Xcode, the Android NDK and .NET SDK from the repository setup. The shader split calls the Oodle decoder in your copy of the game to read the inline shaders in the IoStore export bundles. Run the porter from the repository root with your own base NSP and keys. [Repository setup](../../../README.md#setup-from-the-repository) · [Original nxnative bring-up](https://github.com/seedds/nxnative/commit/18b435ac38add005e8a468e060e115a7174f4a86)

```sh
game_dir="/path/to/Mario & Luigi Brothership"
python -m porter port "$game_dir" -k "/path/to/prod.keys" \
  --benchmark conductor-beach -o "$game_dir/Android/Release"
```

The output is `MarioLuigiBrothership.apk` and `MarioLuigiBrothership-data/`. The default package is `org.nx2a.marioluigibrothership`. Updates to the APK use the same package and signing key. [Installation guide](../../../packaging/INSTALL.md#4-put-it-on-the-device)

## Use adopted and portable microSD on the same device

Read the mounted volume IDs with `adb shell sm list-volumes all`. Use the mounted private card UUID for the APK and the public card ID for the data pack. Set both variables to the IDs reported on your device. The data pack needs 11.9 GiB on the portable volume. Copy the manifest last so the host selects the portable folder only after its data is present.

```sh
adopted="PRIVATE_CARD_UUID"
portable="PUBLIC_CARD_ID"
package="org.nx2a.marioluigibrothership"
out="$game_dir/Android/Release"
data="$out/MarioLuigiBrothership-data"
remote="/storage/$portable/Android/data/$package/files"

(
  set -e
  adb install -r --force-uuid "$adopted" "$out/MarioLuigiBrothership.apk"
  adb shell am force-stop "$package"
  adb shell mkdir -p "$remote"
  adb shell "if [ -f '$remote/nx2a-data.json' ]; then
    mv '$remote/nx2a-data.json' '$remote/nx2a-data.json.previous'
  fi"
  for entry in "$data"/*; do
    case "${entry##*/}" in
      nx2a-data.json) continue ;;
      settings.txt)
        if adb shell test -f "$remote/settings.txt"; then continue; fi
        ;;
    esac
    adb push "$entry" "$remote/"
  done
  adb push "$data/nx2a-data.json" "$remote/"
  adb shell pm path "$package"
  adb shell dumpsys package "$package" | grep -E 'dataDir=|volumeUuid='
)
```

Verify that `pm path` and `dataDir` both begin with `/mnt/expand/<private card UUID>/`. After launch, `log.txt` in the portable folder identifies the files and save paths. If the package already has a primary-storage data pack, the host prefers that pack. Use a fresh package or move the existing data pack before launching.

## Beach benchmark

From a new save, acknowledge the autosave notice, watch the opening movie, start a new game and advance the dialogue until Mario can walk freely on Conductor Island. From an existing opening autosave, choose Resume at the title screen. Start the stationary capture when Mario is controllable. For the walking repeat, move left and right across the lower beach throughout the capture. [Conductor Island](https://www.mariowiki.com/Conductor_Island)

```sh
python devtools/frame_pacing.py --profile 01006D0017F7A000 \
  --benchmark conductor-beach --samples brothership-beach.tsv
```

Use a fixed 120 Hz display mode and check **Docked** in the host pause menu. Leave the caches in place and walk the beach once before recording a warm sample. The default 60 FPS target writes Unreal's `t.MaxFPS` and requests present interval 1 through `rhi.SyncInterval`. The profile also holds the host's 60 FPS pacing step, pins replay to the device's fastest cores and defers cache writes and diagnostics during gameplay. To compare at 30 FPS, add `DM_FPS_TARGET=30` and change `DM_FPS_PIN=60` to `DM_FPS_PIN=30` in the pack's `env.txt`, then relaunch. Restore the original file to return to 60 FPS. Keep screenshots outside timing windows.

For the first fight, follow the north rock wall west and jump up the round ledges. Follow the upper path east, past the ? blocks, until Mario touches a Seedle. Press A to advance the tutorial and select Jump and a target. Time A as Mario lands on the enemy or as the enemy reaches him on its charge.

## Tablet results

Measured on the Lenovo Legion Y700 TB323FU with Android 16, Adreno 840, system Vulkan driver `0x8034a01f` and a fixed 120 Hz display. The docked guest swapchain measured 1600×900.

| Warm 45-second beach capture | Target | Displayed FPS | 99th percentile | Longest gap | Gaps over 50 ms |
|---|---:|---:|---:|---:|---:|
| Stationary | 60 | 59.74 | 16.67 ms | 33.34 ms | 0 |
| Walking | 60 | 59.74 | 16.67 ms | 33.34 ms | 0 |
| Stationary | 30 | 29.89 | 33.34 ms | 83.34 ms | 2 |

An earlier 60 FPS walking run averaged 59.17 FPS and recorded a 375 ms gap. Validation covered the opening movie, title screen, new game, beach autosave reload and both Seedles in the tutorial battle. The startup log reports a zero fallback for one RGBA32F buffer texture. Later chapters and other Android GPUs remain unverified.

Two extractions of the base NSP produced identical RomFS images. Two Vulkan cooks translated all 45,824 shaders and produced a bundle with SHA-256 `881a607636785ceef78896378f8ba72b5a79360940ff60344b7470ec94e97278`. The pack includes 249 Vulkan pipeline recipes recorded from the opening through the first battle. The porter selects the recipes only when the main build ID and shader bundle hash match.

Two launches started with an empty driver cache and no learned pipeline file. They prepared all 249 profile pipelines in 6.42–7.16 seconds and loaded the beach autosave. To repeat the cold-cache check, stop the app and move `vk_pipelines.bin` and `vk_pipeline_cache.bin` out of the portable data folder. After relaunch, look for `249 of 249 profile pipelines ready` in `log.txt`.

### Docked tuning

The follow-up kept the same beach save, 60 FPS target, 1600×900 guest swapchain and 120 Hz display. Each walk ran for 45 seconds. The GPU column gives the median of the last eight 300-frame GPU p95 readings from the host log.

| Vulkan setting | Displayed FPS | GPU p95 | 33 ms gaps | Longest gap | Gaps over 50 ms |
|---|---:|---:|---:|---:|---:|
| Dynamic rendering | 59.74 | 12.38 ms | 3 | 33.34 ms | 0 |
| Classic render passes (`DM_VK_RP=1`) | 59.74 | 12.53 ms | 1 | 33.34 ms | 0 |
| Half-refresh presentation guard (`DM_VK_PACE_HALF_GUARD=1`) | 59.71 | 12.48 ms | 11 | 41.67 ms | 0 |
| Dynamic rendering with color compression (`DM_VK_UBWC=1`) | 59.46 | 10.78 ms | 3 | 116.67 ms | 4 |
| Color compression after a full warm-up walk | 59.71 | 10.92 ms | 4 | 33.34 ms | 0 |

The profile defaults to dynamic rendering with unrestricted image formats. For extra GPU headroom on the tested Adreno 840, add `DM_VK_UBWC=1` to the portable pack's `env.txt` and relaunch. Walk the beach once before timing. Color compression cut GPU time by about 12–13%. Its first capture included a first-use compute pipeline compile and two clusters of long gaps. The fully warmed repeat had no gaps over 50 ms. Remove the setting to return to the profile default.

## Found on this game

- The global shader cache lives in `Vermillion-Switch.pak`. The material shaders live in 52,123 cooked package export bundles indexed by `Vermillion-Switch.utoc`. [Inline IoStore shaders](../../../docs/engine/reference/shaders.md#unreal-engine-427-shaders-inline-in-iostore-export-bundles)
- The beach uses a 32-plane colour-grading lookup table. The Android cooker adjusts three exact shader stages from the base build, and the Vulkan renderer opens the pass with all 32 layers. [Layered Vulkan colour grading](../../../docs/engine/reference/rendering.md#vulkan-colour-grading-luts-need-every-depth-plane)
- Android's allocator tags the pointers Unreal passes as thread stacks and Vulkan pool addresses. The host uses their canonical addresses for range checks and fixed mappings while preserving the original pointers for memory access. [Thread stacks](../../../docs/engine/reference/memory.md#thread-stacks-from-the-hosts-unreal-heap) · [Vulkan pools](../../../docs/engine/reference/rendering.md#tagged-android-pool-addresses-need-canonical-mappings)
- The opening uses a 48 kHz Bink audio renderer. Unreal opens a second renderer at 32 kHz, and Wwise opens a stereo AudioOut. The tablet started both host audio outputs and the renderer reported non-silent movie frames. [Concurrent audio renderers](../../../docs/engine/reference/audio.md#every-audren-renderer-is-mixed-into-the-output)
