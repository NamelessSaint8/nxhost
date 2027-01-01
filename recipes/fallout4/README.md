# Fallout 4 Anniversary Edition on Android

This recipe builds the ARM64 Android port of version 1.11.290.0, title `0400B7A02454A000`. It takes a complete, user-supplied NUP snapshot with the update and Anniversary content already applied. The repository contains the profile, build tools, cheat definitions, shader metadata, and a fixed-function Vulkan pipeline seed. Supply your own game dump.

## Build

The build was verified on Apple silicon macOS. Use Python 3.11 or newer, the .NET 10 SDK, `glslangValidator`, a JDK with `javac`, Android NDK r27c, Android platform 36, and Build Tools 36.0.0. Put `adb` on your path for the device steps. Set `ANDROID_HOME` to the Android SDK if it is installed outside the standard location. Budget about 65 GB when the work and output directories support hard links on the same filesystem, or about 125 GB across filesystems.

From the repository root, run:

```sh
python3 -m venv .venv
.venv/bin/python -m pip install -r requirements.txt
bash recipes/fallout4/build.sh /path/to/Fallout4.nup ../fallout4-work ../fallout4-release
```

The snapshot reader validates the package index and the SHA-256 of each extracted or packed file. The build extracts ExeFS, creates the RomFS image with the updated data, translates 2,064 shaders, rewrites `main` and `sdk`, and signs the APK. The [Android profile](../../games/0400B7A02454A000/android.tsv) sets 40 FPS, handheld mode, texture and shader cache options, and the frame-pacing settings. The recipe overlays `Fallout4.ini` to disable DLSS and god rays. Fallout's own scaler and anti-aliasing remain available.

The output contains `Fallout4AnniversaryEdition.apk` and `Fallout4AnniversaryEdition-data/`. Keep the local signing key for future reinstalls. To rebuild the APK against an existing data pack, use:

```sh
bash recipes/fallout4/build.sh --host-only ../fallout4-work ../fallout4-release
```

| Check | Expected |
| --- | --- |
| Main NSO build ID | `310e4d1bee72165b607bb49b8a43630f` |
| SDK NSO build ID | `32a9ac1480a6f0e9e2e8a813ae9cd731` |
| Package | `org.nx2a.fallout4.test` |
| RomFS image size | 62,948,975,526 bytes |
| RomFS image SHA-256 | `f4b0dba6ec72c6f79e87b35f265dc055fc68346adb22260a5065d9caf24e314c` |
| Shader bundle SHA-256 | `466ee11c61146dae247eb996e7af6f1122833f301111f75b13b9878ce2bb4bdf` |

These checksums come from a build at commit `1df8f290` on 2027-01-01. The shader bundle changes when the shader tools change; the port installed until then had `88b40902…`, from the tools of December 2026. With the new bundle the game reaches its title screen on the Y700 with all 133 stored pipelines and the same 40 pictures a second; nothing past the title has been played with it.

## Install and verify

Use a BC-capable Android GPU. The test device was a Lenovo Legion Y700 TB323FU. Put the APK and its private files on the adopted microSD volume and the data pack on the portable microSD volume. Start with `adb shell sm list-volumes all` and identify the mounted private and public volume UUIDs. Assign those UUIDs below. The portable volume must support files larger than 4 GB.

```sh
pkg=org.nx2a.fallout4.test
adopted=YOUR_ADOPTED_UUID
portable=YOUR_PORTABLE_UUID
release=../fallout4-release
remote="/storage/$portable/Android/data/$pkg/files"

adb install --streaming -r --force-uuid "$adopted" "$release/Fallout4AnniversaryEdition.apk"
adb shell pm path "$pkg"
adb shell dumpsys package "$pkg" | grep -E 'volumeUuid|dataDir'
adb shell mkdir -p "$remote"
adb push "$release/Fallout4AnniversaryEdition-data/." "$remote/"
adb shell ls -l "$remote/nx2a-data.json" "$remote/RomFS.img" "$remote/shaders.dmsv"
adb shell am start -n "$pkg/android.app.NativeActivity"
```

Confirm that both the package and `dataDir` begin with `/mnt/expand/<adopted UUID>/`. The data image, shaders, runtime log, and captures belong under the portable volume's `files/`. The host resolves the data pack's `/sdcard/Android/data/…` entries relative to the volume it loaded the pack from. Reinstall with the same signing key to keep app-private saves.

## Fallout 4 console

Load a save, open the on-screen **☰** menu, and choose **Console**. Fallout's console opens behind an Android text field. Type or paste one command, then tap **Send** or the keyboard's Done key. Fallout displays its command history and any output. To close the game console, open **Console** again and select **Cancel**.

```text
player.additem 0000000F 7
```

The recipe enables `player.additem <hex form ID> [count]` for individual inventory items through Fallout's inventory code. This Switch build has a smaller native command set than the PC edition, and some recognized commands have empty handlers. On the Y700, a pasted seven-cap grant raised the Pip-Boy count from 29 to 36. The **Cheats** menu also provides reversible fall-damage and carry-weight toggles.

## Controls and benchmarking

Use the touch controls or connect an Android-compatible gamepad. Movement, camera, menus, and saves were tested with an Xbox-style virtual controller. GameSir hardware still needs a physical test. A USB cable on the tablet's bottom port can disable the controller on its side port.

The 40 FPS target was measured in lighter scenes, including the healed clinic. The dense Diamond City market overlook measured about 30 displayed FPS on the Y700 with the profile's `DM_VK_INFLIGHT=12`, and market traversal reached the mid-30s. On another device, compare with the default of 6 slots first: remove that line from a copy of `env.txt`.

To measure displayed frames, open the requested checkpoint and run the benchmark. For Diamond City, it records a 120-second run with start and end screenshots.

```sh
.venv/bin/python recipes/fallout4/benchmark.py . ./diamond-city-run --route diamond-city-market
```

See the [game profile notes](../../games/0400B7A02454A000/README.md) for renderer fixes, benchmark settings, and known limits. Artifacts and uneven pacing can still appear in some scenes. A heavily built Sanctuary settlement and sustained 1080p gameplay at 60 FPS remain unverified.
