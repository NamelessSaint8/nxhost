# Phoenix Wright: Ace Attorney Trilogy (`0100CB000A142000`)

Update 1.1.0 (`v196608`) uses Nintendo SDK 5.5.0 and Unity 2017.4.8f1 IL2CPP with FMOD. The [game profile](game.tsv) loads `main`, `subsdk0` (NintendoSDK_movie) and `sdk`. The standard 4 GiB layout for a game with no NPDM system resource fits the 3.14 GiB boot heap in its 3.25 GiB heap region. The game sets NVN near depth to zero at startup, which the profile uses for offline pipeline builds.

The existing Unity reader splits the shaders from the UnityFS bundles and the player resources under `Data/`, plus four GLSLC outputs in `main`. All 21,768 unique stages built for the Mac (12 compute, 9,726 pixel and 12,030 vertex), with zero unresolved shader bindings.

## Mac playtest

On first launch, use Down and A to select **Back** on the privacy notice, then A to dismiss the update notes. The optional **Details** link uses the host's offline web applet stub. Choose **New Game**, then **Play this game** under the first Phoenix Wright: Ace Attorney title. On the Mac keyboard, J is A and the arrow keys move the selection.

Two short development-host runs on an Apple M6 with macOS 27.2.1 (26B131) and Xcode 27.2 (27B52) covered the first-run notices, trilogy and game selection menus, and the opening dialogue of the first case. The game rendered at 1920 × 1080, with a median frame time of 16.67 ms in the opening-case run. Stereo output contained non-silent 48 kHz PCM. The host committed the scratch system save and reopened it on the second run. Both runs ended cleanly with zero `[RED]` lines.

## Open

The base version and later gameplay remain untested. Final macOS and iOS builds and iOS device testing were skipped.

## Build and install on Android

Use the base NSP and the 1.1.0 update in one folder. The `first-turnabout` benchmark selects update `v196608` (main build `C5B5D28842207C47BD0FC97137E5E75F`). The port selects Resolution mode and follows the game's own 60 Hz cadence. The build uses Android NDK r27c (`27.2.12479018`) and translates 21,768 shaders to Vulkan.

```sh
game_dir="/absolute/path/to/Phoenix Wright Ace Attorney Trilogy"
keys="/absolute/path/to/prod.keys"
release="$game_dir/Android/Release"

python -m porter port "$game_dir" -k "$keys" --benchmark first-turnabout -o "$release"
```

For the dual-volume microSD layout, run `adb shell sm list-volumes all` and substitute the UUIDs of the mounted adopted and portable volumes. If more than one device is connected, add `-s <serial>` to the ADB commands and `--device <serial>` to the capture command.

```sh
adopted_uuid="<adopted UUID>"
portable_uuid="<portable UUID>"
package="org.nx2a.t0100cb000a142000"
files="/storage/$portable_uuid/Android/data/$package/files"
pack="$release/PhoenixWrightAceAttorneyTrilogy-data"

adb install --streaming -r --force-uuid "$adopted_uuid" "$release/PhoenixWrightAceAttorneyTrilogy.apk"
adb shell pm path "$package"
adb shell dumpsys package "$package" | grep -E 'versionCode=|dataDir='
adb shell am start -W -n "$package/android.app.NativeActivity"
adb shell am force-stop "$package"
adb shell "mkdir -p '$files/captures'"
adb push "$pack/." "$files/"
adb shell am start -W -n "$package/android.app.NativeActivity"
adb shell "grep -m 1 'NX2A host on Android:' '$files/log.txt'"
```

The install should report version code `196609`. The APK, private directory and save path should start with `/mnt/expand/<adopted UUID>/`. The startup log should report the portable volume for `files`. Back up an existing install's settings before replacing its data pack. [Android storage and gameplay benchmark recipe](../../docs/ANDROID_PORT_RECIPE.md)

### Reproduce the defendant lobby benchmark

1. Leave both cheats off and use **Resolution** mode. On the first launch, select **Back** on the privacy notice and dismiss the update notes.
2. Select **New Game**, then **Episode Selection** under the original **Phoenix Wright: Ace Attorney**. Under **The First Turnabout**, select **First Day in Court** and confirm **Yes**. Run this route once to warm the pipeline cache, then repeat it.
3. Let the scene reach Mia's first line in the defendant lobby. Start the 45-second capture and turn on **Auto-play** with Minus. Copy the result and timestamps to the portable volume.

```sh
python devtools/frame_pacing.py --profile 0100CB000A142000 --benchmark first-turnabout \
  --samples "$release/first-turnabout-presents.tsv" > "$release/first-turnabout.json"
adb push "$release/first-turnabout-presents.tsv" "$release/first-turnabout.json" "$files/captures/"
```

### Controller and cheats

Use the D-pad to move, the right face button to confirm and the bottom face button to go back. The game shows the Switch A and B labels. Open the host pause menu by holding Select and Start together (− and +) on the controller, with the on-screen menu button or with the Android Back action, and select **Cheats**. Both switches start off.

- **No penalties** uses the game's built-in damage-prevention branches for the first game's strikes and the later games' life gauge.
- **Fast dialogue text** halves the game's per-character wait in both text layout paths. Page advance still uses the game's usual controls and Auto-play settings.

The cheat file checks each instruction before applying an edit and restores the original instructions when switched off. [Build-specific cheat file](cheats/c5b5d28842207c47.txt)

### Tablet verification

The Lenovo Legion Y700 TB323FU ran Android 16 with Adreno 840, Vulkan 1.4 driver `0x8034a01f` and a 120 Hz display. It used adopted microSD for the APK and save files, and portable microSD for the game data, logs and captures. The opening dialogue and a stationary cross-examination showed **60.00 displayed FPS** in separate 45-second captures at 1920×1080. The p99 and longest frame intervals were 16.67 ms in both captures.

An Android virtual gamepad exercised D-pad navigation, confirm, back, Court Record and presenting evidence. Presenting the Attorney's Badge during **The Time of Discovery** left the gauge full with **No penalties** enabled. A second incorrect presentation removed one strike after the switch was turned off. In the same cross-examination, a testimony line finished drawing in about 1.3 seconds with **Fast dialogue text**, compared with 2.6 seconds at stock speed. The tablet log confirmed all four instruction edits and all four restores. Physical controller pairing, the life-gauge penalty in the second and third games, and later gameplay remain untested.
