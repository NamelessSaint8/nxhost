# Android port reproduction recipe

Find your game's tested update, device, and scene in [Android game status](PORT_STATUS.md). Use the Tomb Raider example below to verify a build and measure displayed frame pacing on your device. The [desktop GUI](../README.md#for-players-port-a-game-without-programming) can build a selected update and record a profiled scene with **Run benchmark**. The commands below reproduce the pinned build, install layout, and capture files used for the reference.

Phoenix Wright: Ace Attorney Trilogy 1.1.0 has its own recipe for the opening defendant lobby, including the dual-volume microSD install, controller layout and cheats. [Phoenix Wright Android recipe](../nxnative/dm/games/0100CB000A142000/README.md#build-and-install-on-android)

Resident Evil 6 1.0.2 has a recipe for its 60 FPS Prelude profile, dual-volume microSD installation and controller and cheat controls. [Resident Evil 6 Android recipe](../nxnative/dm/games/01002A000CD48000/README.md#build-for-android)

Nintendo World Championships: NES Edition 1.1.0 has a recipe for the Mushzoom challenge, dual-volume microSD installation, controller controls and the 1,000-coin toggle. [Nintendo World Championships Android recipe](../nxnative/dm/games/0100AD10185F8000/README.md#build-on-android)

Octopath Traveler 0 1.0.5 has a recipe for the 60 FPS build, dual-volume microSD installation, controller layout and three battle cheats. [Octopath Traveler 0 Android recipe](../nxnative/dm/games/01005270232F2000/README.md#build-on-android)

Monster Hunter Stories 1.2.2 has a Secret Path benchmark, dual-volume microSD installation, controller controls, and money and kinship cheats. [Monster Hunter Stories Android recipe](../nxnative/dm/games/010069301B1D4000/README.md#build-for-android)

Mario + Rabbids Kingdom Battle 1.9.589692 has a World 1-1 benchmark, dual-volume microSD installation, controller controls, and campaign cheats. [Kingdom Battle Android recipe](../nxnative/dm/games/010067300059A000/README.md#build-for-android)

Persona 4 Golden 1.0.1 has a from-scratch recipe with the hash of every large file. [Persona 4 Golden Android recipe](../nxnative/dm/games/010062B01525C000/README.md#build-on-android)

Persona 5 Royal 1.0.2 has a from-scratch recipe with the hash of every large file. [Persona 5 Royal Android recipe](../nxnative/dm/games/01005CA01580E000/README.md#build-on-android)

Stellar Blade Complete Edition 1.0.0, a Switch 2 game, has its own build script for a `.nup` snapshot. [Stellar Blade Android recipe](../recipes/stellar-blade/README.md)

MOUSE: P.I. For Hire 1.2.2.8822, a Switch 2 game, has its own build script for a `.nup` snapshot. [MOUSE: P.I. For Hire Android recipe](../recipes/mouse-pi/README.md)

Valkyria Chronicles 1.0.1, a 32-bit game, has its own build script for the base and update NSP, and installs on a microSD card with one command. [Valkyria Chronicles Android recipe](../recipes/valkyria-chronicles/README.md)

Valkyria Chronicles 4 1.0.0 with its DLC builds with `porter port`, and installs on a microSD card with one command. [Valkyria Chronicles 4 Android recipe](../recipes/valkyria-chronicles-4/README.md)

Ocarina of Time 1.1.1 has an experimental Hexagon reconstruction and Vulkan FSR comparison. The [cross-game upscaling pipeline](UPSCALING_PIPELINE.md) links to the reference measurements, optional NPU runtime build, and validation procedure for additional titles.

## Tomb Raider Definitive Edition 1.0.3

### Build the reference port

Use the `v0.1.2-ns.2` source tag, which includes the tested profile. Put your base NSP and 1.0.3 update NSP in a fresh folder outside the repository. Keep your `prod.keys` in its own location. The reference build used macOS arm64, Android NDK r27c (`27.2.12479018`), and .NET SDK 10. [Repository setup](../README.md#setup-from-the-repository)

```sh
git clone --depth 1 --branch v0.1.2-ns.2 https://github.com/NamelessSaint8/nxhost.git nxhost-tomb-raider
cd nxhost-tomb-raider
python -m pip install -r requirements.txt
python -m porter tools --download

game_dir="/absolute/path/to/Tomb Raider Definitive Edition"
keys="/absolute/path/to/prod.keys"
release_dir="$game_dir/Android/Release"

python -m porter port "$game_dir" -k "$keys" \
  --benchmark shipwreck --fps60 -o "$release_dir"
```

The benchmark selects Switch update `v196608` (main build ID `F5C3661E4631499D`). Expect `TombRaiderDefinitiveEdition.apk` and `TombRaiderDefinitiveEdition-data/` in the output, with all 15,957 Vulkan shaders translated. Use the three artifact hashes to check the build independently of device performance. Each player signs their own APK. [Reference hashes](../nxnative/dm/games/0100092021C80000/README.md#build-for-android)

```sh
(
  cd "$release_dir/TombRaiderDefinitiveEdition-data"
  shasum -a 256 shaders.dmsv vk_pipeline_seed.ppe cheats/f5c3661e4631499d.txt
)
```

### Install and check the profile

The reference tablet was a Lenovo Legion Y700 TB323FU running Android 16, with Adreno 840 and the display at 120 Hz. It used adopted microSD for the APK and app-private files and portable microSD for the game data and logs. The data pack's `RomFS.img` is approximately 27 GiB, so the portable volume needs enough free space and a filesystem that supports a file of that size. [Filesystem limits](https://learn.microsoft.com/en-us/windows/win32/fileio/filesystem-functionality-comparison#limits)

The GUI installer uses the primary Android storage layout. To match the tablet, enable USB debugging, put platform-tools on `PATH`, and run `adb shell sm list-volumes all`. Confirm the adopted `private:<id>` and portable `public:<id>` volumes both show `mounted`, then substitute their UUIDs below. With multiple devices connected, use `adb -s <serial>` for each ADB command. [USB setup](../packaging/INSTALL.md#4-put-it-on-the-device)

```sh
adopted_uuid="<adopted UUID>"
portable_uuid="<portable UUID>"
package="org.nx2a.t0100092021c80000"
game_files="/storage/$portable_uuid/Android/data/$package/files"
data_pack="$release_dir/TombRaiderDefinitiveEdition-data"

adb shell df -h "/storage/$portable_uuid"
adb install --streaming -r --force-uuid "$adopted_uuid" "$release_dir/TombRaiderDefinitiveEdition.apk"
adb shell pm path "$package"
adb shell dumpsys package "$package" | grep -E 'versionCode=|dataDir='
```

Both package paths should point under `/mnt/expand/<adopted-uuid>/`, with `versionCode=196609`. For a fresh install, open the app once so Android creates its folders, then stop it before copying the pack. The copy command targets a fresh data folder. For an existing install, back up `settings.txt` before replacing the pack and restore it before launch. The runtime prefers the primary directory if it finds `mods/main.fixups.tsv` there. If the same package already uses primary storage, build a separate test package with `--package` and use that package name below and in the capture commands.

```sh
adb shell am force-stop "$package"
adb shell "test -d '$game_files'" && adb push "$data_pack/." "$game_files/"
```

If the USB connection drops during the large copy, retry the same pack with `NX2A_PACKAGE="$package" python devtools/push_chunked.py "$data_pack" "$game_files"`. The chunked copy needs temporary space on the card for the full `RomFS.img` in addition to the finished file. With multiple devices connected, set `NX2A_DEVICE` to the intended serial for this command.

Open the game again, then verify the active data and save paths from the portable-volume log.

```sh
adb shell "ls -l '$game_files/RomFS.img' '$game_files/shaders.dmsv' '$game_files/nx2a-data.json'"
adb shell "grep -m 1 'NX2A host on Android:' '$game_files/log.txt'"
```

On a cold-cache launch, look in `log.txt` for `prewarm: 256 of 256 profile pipelines ready`. Other pipelines compile as the game encounters them. Use a fresh install or move both learned cache files aside while the game is stopped to repeat this check. [Cache check procedure](RELEASE_CHECK.md#reproducing-a-gameplay-benchmark)

### Reproduce the warm run

1. Leave both cheats off. Open the host pause menu and select **Resolution** and **30 FPS** for the 1920×1080 fidelity run. For the 1280×720 comparison, select **Performance** and **60 FPS**.
2. From **Continue**, select a save that plays the opening shipwreck and reaches the swing prompt in Scavenger's Den. Play to the prompt once to warm the caches, then relaunch and select the same save.
3. Start the shipwreck recorder and press Enter 24 seconds after confirming the save slot. The profile captures 34 seconds. At the swing prompt, run the cave command and press Enter for a 20-second capture.

```sh
run="resolution-30"  # use performance-60 for the second run
python devtools/frame_pacing.py --profile 0100092021C80000 --benchmark shipwreck --package "$package" \
  --samples "$release_dir/$run-shipwreck-presents.tsv" > "$release_dir/$run-shipwreck.json"
python devtools/frame_pacing.py --package "$package" --seconds 20 \
  --samples "$release_dir/$run-cave-presents.tsv" > "$release_dir/$run-cave.json"
```

With multiple ADB devices connected, add `--device <serial>` to the recorder commands. The JSON and timestamps are written to the desktop output folder. The reference 1080p run held 30.00 displayed FPS in both scenes, with a 33.34 ms longest interval. The 720p run targeted 60 FPS and the shipwreck ran below that target. Cave lighting still showed hard edges. [Full results](../nxnative/dm/games/0100092021C80000/README.md#tablet-verification)

For the GUI equivalent of the named shipwreck capture, choose the game folder, click **Run benchmark**, and pick **Shipwreck**. Click **Start capture** at the cue and **Save benchmark report** when it finishes.

### Compare a different device

Use the same build, scene, settings, and cache procedure. Record your device model, Android version, GPU and Vulkan driver from `log.txt`, display refresh rate, and storage layout. Compare displayed FPS, p99 frame interval, longest gap, and any visual or audio differences. The Y700 timings are a baseline for the listed device and settings. When sharing a result, include the capture JSON and a reviewable excerpt of the startup log. Keep keys, dumps, and extracted game files private.

## Profile template

Copy this block into the game's profile README and replace the angle-bracket placeholders. In `android.tsv`, set a `benchmark` row with a tab after the key and the value `<name> <version> <seconds> <start cue>` so both commands use the same update and timing.

````markdown
## Reproduce the Android benchmark

- **Build** `<repository tag or commit>`, title `<title ID>`, update `<v-number and display version>`, main build ID `<build ID>`.
- **Inputs** <base and update dumps, toolchain versions, clean build or reused extraction>.
- **Device** <model, GPU, Vulkan driver, Android version, refresh rate, APK and game-data volumes>.
- **Settings** <pause-menu mode, frame-rate target, cheat state, profile overrides>.
- **Replay** <save or starting point, scene, when to start the capture, duration>.
- **Cache** <cold or warm, how to warm the cache, expected prewarm log if a seed ships>.

```sh
python -m porter port "<game folder>" -k "<prod.keys path>" --benchmark "<name>" -o "<output folder>"
python devtools/frame_pacing.py --profile "<title ID>" --benchmark "<name>" --samples "<timestamps.tsv>"
```

Add any required build flags to the port command. Record the artifacts and hashes from the clean build, then record displayed FPS, p99 interval, longest gap, and visual issues from the measured scene.
````
