# Monster Hunter Stories

The Android profile targets update 1.2.2 (`v262144`) for title `010069301B1D4000`, with main build `df1181b06f19b049d1d7e2ec249882ff`. The game uses Capcom's MT Framework with Nintendo SDK 16.2.4 and NVN. The shader splitter reads the MT Framework shader package, and the Android build translates all 11,434 stages to Vulkan.

The profile reports 74 MiB of used application memory at startup to account for the rewritten modules. With the default 64 MiB report, the SDK asks for a heap that exceeds the application pool and stops during startup.

## Build for Android

Put the base and 1.2.2 update NSPs in the same folder. The reference build used macOS arm64, Android NDK r27c (27.2.12479018), and .NET SDK 10. [Repository setup](../../README.md#setup-from-the-repository)

```sh
game_dir="/absolute/path/to/Monster Hunter Stories"
keys="/absolute/path/to/prod.keys"
release="$game_dir/Android/Release"

python -m porter port "$game_dir" -k "$keys" --benchmark secret-path -o "$release"
```

The port produces `MonsterHunterStories.apk` and `MonsterHunterStories-data/`. The data pack includes a 10.4 GiB `RomFS.img`, so the portable volume needs a filesystem that supports a single file of that size.

These checksums come from a build at commit `03ca5a68` on 2027-01-01. A change to the shader tools also changes `shaders.dmsv`, so compare it at that commit.

| Reference data pack file | SHA-256 |
|---|---|
| `RomFS.img` | `30126e3137213a41001fe5358c524d8e33f401085554667547605d41a89a0b13` |
| `shaders.dmsv` | `07c936a5ff200cc9d4594ba5f0a11559a2ab0d0ffb53fe47aad946d02164e454` |
| `cheats/df1181b06f19b049.txt` | `cfc1c3c6efdb58b481b8ca8a2109e2a9a4ab545a0ad0f2b02bfd6853db61172c` |

## Install on microSD

Run `adb shell sm list-volumes all` and confirm the card's adopted `private:<id>` and portable `public:<id>` volumes both show `mounted`. Substitute their UUIDs below. Use `adb -s <serial>` for each command if several devices are connected.

```sh
adopted_uuid="<adopted UUID>"
portable_uuid="<portable UUID>"
package=org.nx2a.t010069301b1d4000
files="/storage/$portable_uuid/Android/data/$package/files"
pack="$release/MonsterHunterStories-data"

adb shell df -h "/storage/$portable_uuid"
adb install --streaming -r --force-uuid "$adopted_uuid" "$release/MonsterHunterStories.apk"
adb shell pm path "$package"
adb shell dumpsys package "$package" | grep -E 'versionCode=|dataDir='
```

Check that the APK and `dataDir` are under `/mnt/expand/<adopted UUID>/` and that `versionCode=262145`. These copy commands assume a fresh data directory. When updating a previous portable install, back up your customized `settings.txt` and restore it before starting the game. If you already have a primary-storage install for the same package, see the shared recipe for building under a separate package name. [Shared Android recipe](../../docs/ANDROID_PORT_RECIPE.md#install-and-check-the-profile)

```sh
adb shell am force-stop "$package"
adb shell "mkdir -p '$files/captures'"
adb push "$pack/." "$files/"
adb shell am start -W -n "$package/android.app.NativeActivity"
adb shell "grep -m 1 'NX2A host on Android:' '$files/log.txt'"
adb shell "grep -m 1 'fs RomFS image' '$files/log.txt'"
```

The startup log should show the game data and RomFS under `/storage/<portable UUID>/` and the save directory under `/mnt/expand/<adopted UUID>/`.

## Controller and cheats

Use the left stick to move and the right stick to look around. On an Xbox-layout controller, the right face button is Switch A (confirm), the bottom is Switch B (back), and the left is Switch X (Camp Menu). Open host Pause by holding Select and Start together (− and +) on the controller, with its Mode button, the on-screen menu button, or Android Back. The test used a virtual Android HID controller for first-run setup, menu navigation, both sticks, and the cheat menu. Physical pairing remains untested.

Open **Pause → Cheats** after loading into the world. The controls start off.

- **Set money to 1,000,000** sets the current zenny balance once, when gameplay resumes. Reopen the Camp Menu to refresh the counter. Saving records the changed balance.
- **Max kinship** makes two battle checks read 100 kinship. Turning the switch off restores the original instructions. The tablet log confirmed both writes and both restores. The effect in battle remains untested.

The tablet's Camp Menu went from 1,000 to 1,000,000 zenny. The test ended before saving that balance. Both cheats are tied to the 1.2.2 executable. [Adapted cheat codes and credits](https://gbatemp.net/threads/cheat-codes-ams-and-sx-os-add-and-request.520293/page-3631#post-10841610)

## Secret Path benchmark

1. In the host pause menu, set **Mode** to **Performance** for 1280×720 or **Resolution** for 1920×1080. Leave cheats off. The profile keeps the game's native NVN interval and pins Android presentation to a 60 FPS target. It also pins Vulkan replay to the fastest CPU cores and defers reports and pipeline-cache writes during gameplay.
2. From the title, select **Start** and skip the opening cinematics with Plus where prompted. Close any movement prompts. Stay in the first Secret Path clearing once the player can move and the minimap is visible.
3. Sweep the camera right and left once to warm the scene. Start the 30-second capture in the same clearing. For the controller pass, alternate short left and right steps and pan the camera. Keep screenshots and pause-menu changes outside the capture window.

```sh
records="$game_dir/Android/Captures"
label=secret-path-720p  # Set to secret-path-1080p for Resolution mode.
mkdir -p "$records"
python devtools/frame_pacing.py --profile 010069301B1D4000 --benchmark secret-path \
  --samples "$records/$label-presents.tsv" > "$records/$label.json"
adb push "$records/$label-presents.tsv" "$records/$label.json" "$files/captures/"
```

### Tablet results

The Lenovo Legion Y700 TB323FU ran Android 16 with Adreno 840, Vulkan 1.4 driver `0x8034a01f`, and its display at 120 Hz. The captures used the warmed Secret Path scene, with the APK and private files on adopted microSD and the data, logs and captures on portable microSD. The Vulkan metrics overlay confirmed a 1920×1080 source buffer and crop in Resolution mode.

| Mode | 30-second capture | Displayed FPS | p99 frame interval | Longest interval |
|---|---|---:|---:|---:|
| Performance, 1280×720 | Stationary | 60.00 | 16.67 ms | 16.67 ms |
| Performance, 1280×720 | Movement and camera | 60.00 | 16.67 ms | 16.67 ms |
| Resolution, 1920×1080 | Stationary | 60.00 | 16.67 ms | 16.67 ms |
| Resolution, 1920×1080 | Movement and camera | 60.00 | 16.67 ms | 16.67 ms |

The early playtest reached Hakum Village. In Performance mode, Secret Path showed corrupted minimap icons. In Resolution mode, forest textures stayed corrupted after the rider gained control on both checked launches, including when playing through the opening cutscene. The cause remains open. The Vulkan log also reports an unhandled NVN alpha-reference operation. The 1080p timing covers Secret Path. Later areas at 1080p and the in-battle kinship effect remain open.
