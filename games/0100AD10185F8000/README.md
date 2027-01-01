# Nintendo World Championships: NES Edition

The Android profile uses update 1.1.0 (`v65536`) for title `0100AD10185F8000`, with main build `b9beab0b3adc694d3e58a4b91cdb37dd`. The game uses NintendoWare Bezel Engine 1.59.0 and Nintendo SDK 15.3.4 on NVN.

## Build on Android

Use an XCI with the embedded 1.1.0 patch, or put a base dump and a separate 1.1.0 update dump in the same folder. The build finds the base and patch in the cartridge's content metadata. Nintendo lists 1.1.1 as the latest release. Tablet testing and the coin cheat use 1.1.0. [Nintendo update history](https://en-americas-support.nintendo.com/app/answers/detail/a_id/65604/~/how-to-update-nintendo-world-championships%3A-nes-edition)

On macOS arm64, the reference build used Android NDK 27.2.12479018 and .NET SDK 10. [Repository setup](../../README.md#setup-from-the-repository)

```sh
game_dir="/path/to/Nintendo World Championships NES Edition"
release="$game_dir/Android/Release"
python -m porter port "$game_dir" -k "/path/to/prod.keys" --benchmark mushzoom -o "$release"
```

The build produces `NintendoWorldChampionshipsNesEdition.apk` and its matching `NintendoWorldChampionshipsNesEdition-data/` pack. The shader split finds 2,648 shaders in the Bezel archives. Android translates 2,608. The other 40 hit pooled texture binding limits in the Vulkan translator.

These checksums come from a build at commit `03ca5a68` on 2027-01-01. A change to the shader tools also changes `shaders.dmsv`, so compare it at that commit.

| Reference data pack file | SHA-256 |
|---|---|
| `RomFS.img` | `2b38acb495714e08870903ac3f54f4a2f01e6d27fcd3f9153c5d90fc8757fdb7` |
| `shaders.dmsv` | `603bab24430ddd55a2f558c1bdcef7e1614f88b57c56988b05a1a93ca254b2bd` |
| `cheats/b9beab0b3adc694d.txt` | `5dc2846dc74c72565a51a1897a219e7293e7a6394e75f98fc19498f418d6fdb5` |
| `cheats/b9beab0b3adc694d.meta.tsv` | `fc0e407216e3ed21194a86a61ea02ec85d0ed35f8b1751d8c7f530690e46b7b3` |

## Install on microSD

Run `adb shell sm list-volumes all` and confirm that the card's adopted `private:<id>` and portable `public:<id>` volumes both show `mounted`. Fill in their UUIDs below. Use `adb -s <serial>` with each command if multiple devices are connected.

```sh
adopted_uuid="<adopted UUID>"
portable_uuid="<portable UUID>"
package=org.nx2a.t0100ad10185f8000
files="/storage/$portable_uuid/Android/data/$package/files"
stem=NintendoWorldChampionshipsNesEdition

adb install --streaming -r --force-uuid "$adopted_uuid" "$release/$stem.apk"
adb shell pm path "$package"
adb shell dumpsys package "$package" | grep -E 'versionCode=|dataDir='
```

Check that the APK and `dataDir` both start with `/mnt/expand/<adopted UUID>/` and that `versionCode=65537`. These copy commands assume a fresh data pack. If you are updating an existing install, back up customized `settings.txt` before copying and restore it before launching.

```sh
adb shell am force-stop "$package"
adb shell "mkdir -p '$files/captures'"
adb push "$release/$stem-data/." "$files/"
adb shell am start -W -n "$package/android.app.NativeActivity"
adb shell "grep -m 1 'NX2A host on Android:' '$files/log.txt'"
adb shell "grep -m 1 'fs RomFS image' '$files/log.txt'"
```

The startup log should show the RomFS and game data under the portable `files` path and saves under `/mnt/expand/<adopted UUID>/`.

## Controller and coin cheat

Use the D-pad to navigate and move in the Super Mario Bros. challenge. On an Xbox-layout controller, use the right face button for Switch A (confirm and jump) and the bottom face button for Switch B (back and dash). Hold both triggers to quit a run. Hold Select and Start together (− and +), or press the Mode button, to open the host's pause menu. A virtual Android HID controller verified navigation, movement, and exiting the run. Physical pairing remains untested.

Open **Pause → Cheats** and press Down to select **Show 1,000 coins**, then confirm. The cheat starts off. Return to Speedrun Mode and open a challenge to refresh the balance. Disabling the cheat restores the stock instruction and the next challenge screen shows the saved balance. The test went from zero to 1,000 and back to zero without a purchase. Use the cheat offline. [Original coin code](https://github.com/HamletDuFromage/switch-cheats-db/releases/tag/2026-11-22) · [Code author’s thread](https://gbatemp.net/threads/nintendo-world-championships-nes-edition-1-1-0-tid-0100ad10185f8000-bid-b9beab0b3adc694d.658468/)

## Mushzoom benchmark

1. Complete the first-run player setup with online features off. Select **One Player → Speedrun Mode → Super Mario Bros. → Mushzoom**. Start and exit one run to warm the scene.
2. Set the host to **Performance** mode, which uses a 1280×720 crop within the 1920×1080 guest swapchain. Leave the coin cheat off.
3. Start a new run and press Enter in the recorder when the countdown ends and the timer starts. Move Mario left and right near the starting point for 30 seconds without picking up the mushroom.

```sh
records="$game_dir/Android/records"
mkdir -p "$records"
python devtools/frame_pacing.py --profile 0100AD10185F8000 --benchmark mushzoom \
  --samples "$records/mushzoom-presents.tsv" > "$records/mushzoom.json"
adb push "$records/mushzoom-presents.tsv" "$records/mushzoom.json" "$files/captures/"
```

### Tablet verification

The Lenovo Legion Y700 TB323FU ran Android 16 with an Adreno 840, Vulkan 1.4, driver `0x8034a01f`, and a 120 Hz display. The packaged release held **60.00 displayed FPS** throughout the 30-second warm Mushzoom run with D-pad movement and the cheat off. The p99 interval and the longest gap were both **16.67 ms**. The tablet reopened the player profile saved on adopted microSD.

The game uses present interval 1. The profile targets 60 FPS at the game's cadence, pins the Vulkan replay thread to the tablet's prime CPU cores, and uses 24 Vulkan submission slots. The six-slot handheld probe averaged 39.05 FPS during active Mushzoom gameplay. [Vulkan submission slots](../../docs/engine/reference/rendering.md#vulkan-submission-slots-fill-during-short-nvn-submissions)

The verified route covers offline Speedrun Mode. Party Mode, online features, and later challenges remain untested.
