# Metal Gear Solid 4: Guns of the Patriots

## Android 1.4.1

The Japanese Master Collection update `v262144` has a work-in-progress Android profile. The collection application is `0100D0B01C4F4000`. The port runs gameplay program 2 (`0100D0B01C4F4002`) and opens the local user that the collection launcher would pass to it. The package is `org.nx2a.t0100d0b01c4f4002`.

The profile starts in Resolution mode at 30 FPS. Graphics replay runs on a separate thread on the prime CPU cores. The [frame-rate table](android-fpslock/3f3713a6149c24fa0d3c6ef3d9fc1f0b.tsv) preserves the FPSLocker settings used for RC3 and applies only to the registered main build. The pause menu selects 30 or 60 FPS. The four cheat toggles use the local `cheats/` inputs for the same build and start off on a fresh install.

## Build on Android

Keep the base NSP, v1.4.1 update and multilingual add-on NSP in the game folder. The tested local folder also has the four cheat definitions under `cheats/` and shader capture `b7e16b30e311770a.bin` under `Android/Rebuild inputs/captured_shaders/`. The capture supplies the one shader absent from the static split. It stays beside the game files.

From the nxhost checkout, run the following with the local build environment and keys.

```sh
game='/Volumes/Data/Switch/Metal Gear Solid 4'
captures="$game/0100D0B01C4F4002_build/android/captured_shaders"
mkdir -p "$captures"
cp "$game/Android/Rebuild inputs/captured_shaders/b7e16b30e311770a.bin" "$captures/"
.venv/bin/python -m porter port "$game" \
  --keys /Volumes/Data/Switch/prod.keys --out "$game/Android/Rebuilt" \
  --title-id 0100D0B01C4F4000 --program-index 2 \
  --app-name 'Metal Gear Solid 4' --benchmark red-zone-nw-sector \
  --progress lines
```

The recipe writes `MetalGearSolid4-p2.apk` and `MetalGearSolid4-p2-data` under `Android/Rebuilt`. It selects `v262144` through the benchmark profile and uses the bundled frame-rate table. A clean rebuild reproduced RC3's APK and all 986 shaders byte for byte. `Android/Release Candidate 3` holds the build used for the measurements below.

## Tablet installation

On the Lenovo Y700, `adb shell sm list-volumes all` should show adopted volume `78416e28-4857-4c38-a89f-20168dcb69e7` and portable volume `6AEF-5710` mounted before deploying. Use `adb install -r --force-uuid <adopted UUID> <apk>` with the same signing key as the installed package. Verify that `adb shell pm path <package>` and the `dataDir` in `adb shell dumpsys package <package>` both start with `/mnt/expand/<adopted UUID>/`.

The pack goes in `/storage/6AEF-5710/Android/data/org.nx2a.t0100d0b01c4f4002/files`. Copy its `RomFS.img`, `aoc/1.img`, `shaders.dmsv` and other runtime files there on a fresh deployment. For a new pack, replace the `/sdcard/Android/data/org.nx2a.t0100d0b01c4f4002/files` prefix in `env.txt` with the portable path before pushing it. RC3 includes the resulting `device-env.txt`. On an update, retain `settings.txt` on the device to preserve the player's preferences. The existing test tablet already has the game and add-on images.

## Red Zone NW Sector benchmark

Load the **MIDDLE EAST: RED ZONE NW SECTOR** save, dismiss the item prompt, and turn the camera during the sample. Leave the cheat toggles off. For 60 FPS, select **Performance** and **60 FPS** in the pause menu, fully relaunch the app, and load the same save.

```sh
.venv/bin/python devtools/frame_pacing.py \
  --profile 0100D0B01C4F4002 --benchmark red-zone-nw-sector \
  --samples "$game/Android/Test/Act 1/repeat.tsv"
```

RC3 measured 29.99 displayed FPS in Resolution mode and 60.00 in Performance mode over the 35-second camera sweeps. The 99th-percentile frame gaps were 33.34 ms and 16.67 ms respectively. Switching from Resolution 30 to Performance 60 during play averaged 42.60 FPS. Sustained combat and later acts remain unchecked. The opening Bink video runs at a separate 24 FPS cadence. The multilingual add-on was detected, and the OctoCamo prompt still appeared in Japanese.

### Found on this game

- [The PCM smoothing ring batches AudioRenderer wake-ups](../../../docs/reference/audio.md#the-pcm-smoothing-ring-batches-audiorenderer-wake-ups) describes the opening movie's stalls and the host audio fix.
- [Android returns to a black screen while the pause menu is open](../../../docs/reference/frame-rate.md#android-returns-to-a-black-screen-while-the-pause-menu-is-open) covers the fix verified on both the pause and cheats panels.
