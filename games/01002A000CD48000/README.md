# Resident Evil 6

The Android profile uses the Switch 1.0.2 update (`v131072`, main build `061D2A06CD700785`). Capcom's MT Framework uses NVN and Nintendo SDK 6.5.0. The SDK and movie module match Resident Evil 5's base release.

## Build for Android

Put the base NSP (`01002A000CD48000`, `v0`) and the update NSP (`01002A000CD48800`, `v131072`) in one game folder. Use your own `prod.keys` and the Android toolchain from the repository setup. [Repository setup](../../README.md#setup-from-the-repository)

```sh
game_dir="/path/to/Resident Evil 6"
release="$game_dir/Android/Release"
python -m porter port "$game_dir" -k "/path/to/prod.keys" --benchmark prelude-look -o "$release"
```

The profile supplies the 60 FPS target and the engine's build-specific frame cap. The engine still advances the simulation by elapsed time. The NVN shader data comes from the MT Framework SPK archives in RomFS. [60 FPS reference code](https://github.com/ChanseyIsTheBest/NX-60FPS-RES-GFX-Cheats/blob/main/titles/01002A000CD48000/cheats/061D2A06CD700785.txt)

The build produces `ResidentEvil6.apk` and the 19.3 GiB `ResidentEvil6-data/`. The reference pack translated all 80,274 shaders with NDK 27.2.12479018 and .NET SDK 10 on macOS arm64.

These checksums come from a build at commit `03ca5a68` on 2027-01-01. A change to the shader tools also changes `shaders.dmsv`, so compare it at that commit.

| Data pack file | SHA-256 |
|---|---|
| `RomFS.img` | `b6df8ec0b0868e9e32ed23799ca2124242e5696dacb8e5989fa159cf904579e8` |
| `shaders.dmsv` | `f56bd0798322491201b2f8ec5c95beeda4a6657c426e9d9a71337662aa6ab897` |
| `fpslock.tsv` | `674728033daf5c8bc0178efadb832336c0034f2c85e3b4d6de05fe76c8ec1969` |
| `cheats/061d2a06cd700785.txt` | `7c76c7d81626f40966ddc3e4d29bc42b580d90e2ed3b9e4a57b4a558399b44db` |
| `cheats/061d2a06cd700785.meta.tsv` | `91af0113fead765725bcba7dcbb56eb40c9deffca081d7098cc194fe2e698ead` |

## Install on microSD

Confirm that `adb shell sm list-volumes all` shows both microSD volumes mounted. The adopted volume holds the APK and private saves. The portable volume holds the game data, logs and captures. Allow at least 20 GiB free on the portable volume and use a filesystem that can hold the 17.4 GiB `RomFS.img`. If you have more than one Android device connected, pass `-s <serial>` to each `adb` command.

```sh
adopted_uuid="<mounted adopted UUID>"
portable_uuid="<mounted portable UUID>"
package="org.nx2a.t01002a000cd48000"
files="/storage/$portable_uuid/Android/data/$package/files"
pack="$release/ResidentEvil6-data"

adb install --streaming -r --force-uuid "$adopted_uuid" "$release/ResidentEvil6.apk"
adb shell pm path "$package"
adb shell dumpsys package "$package" | grep -E 'versionCode=|dataDir='
adb shell am force-stop "$package"
adb shell "mkdir -p '$files/captures'"
adb push "$pack/." "$files/"
adb shell am start -W -n "$package/android.app.NativeActivity"
adb shell "grep -m 1 'NX2A host on Android:' '$files/log.txt'"
```

The expected version code is `131073`. The APK and private path should start with `/mnt/expand/<adopted UUID>/`. The startup line should give the portable `files` path and the adopted save path. For very large USB transfers you can use the chunked copy procedure. [Dual-volume install procedure](../../docs/ANDROID_PORT_RECIPE.md#install-and-check-the-profile)

## Controller and cheats

Use the D-pad to navigate, the right face button to confirm, and the bottom face button to go back. Use the left stick to move and the right stick to aim. Hold Select and Start together (− and +), or press the Mode button, to open the host pause menu. Open **Cheats** to toggle **Rapid fire**, **Prevent enemy grabs**, **Infinite health** or **Infinite stamina**. All four start off on a fresh install.

Rapid fire and Prevent enemy grabs check the stock instruction before applying their edits and restore it when disabled. The original Switch codes target the base executable. The two equivalent sites in 1.0.2 were checked against the extracted NSO. [Base build cheat archive](https://github.com/ibnux/switch-cheat/blob/master/atmosphere/titles/01002A000CD48000/cheats/2a797a895c35383b.txt) · [1.0.2 site reference](https://github.com/MithrandirTheBrave/re6-recomp/blob/da47b88a1e888812c3f7d62d2d16d8343b8bb24f/runtime/src/nnsdk/re6_version.h)

Infinite health restores living player characters to their current maximum health. Infinite stamina refills their stamina to 800 when it falls below that level. The codes use the current `sUnit` instance at `main+0x2a60780` and visit up to 32 units on line 6, where the Prelude put Leon and Helena. Each unit is checked against the player vtable range and shared `uPlayer` damage method. Health is two 16-bit values at `+0x1368` and stamina is a float at `+0x2f38`. The community file's heap-relative player pointer was empty during the tablet test. Ammo, items, score and unlock codes remain unverified. [1.0.2 cheat archive](https://github.com/ibnux/switch-cheat/blob/master/atmosphere/titles/01002A000CD48000/cheats/061d2a06cd700785.txt) · [Player field reference](https://github.com/MithrandirTheBrave/re6-recomp/blob/da47b88a1e888812c3f7d62d2d16d8343b8bb24f/runtime/src/nnsdk/re6_cheats.cpp)

## Prelude benchmark

1. In the host pause menu, select **Performance** and **60 FPS** and leave the cheats off. On a fresh game, create the initial save, choose **No** on the privacy-page prompt and confirm the brightness setting.
2. Wait through the Prelude credits. Start when **Look around** appears along with the **B** prompt. Leave the controller still for the stationary run and keep the prompt open.
3. For the camera run, sweep the right stick left and right at roughly 60% deflection, alternating direction about once per second.
4. For the alley run, press **B** repeatedly to help Helena. Advance to the first narrow passage with corrugated walls, then alternate forward and back with the left stick while carrying her.

```sh
python devtools/frame_pacing.py --profile 01002A000CD48000 --benchmark prelude-look \
  --samples "$release/prelude-still.tsv" > "$release/prelude-still.json"
adb push "$release/prelude-still.tsv" "$release/prelude-still.json" "$files/captures/"
```

Use a different output basename for each run. For a 1080p sample, select **Resolution** and **60 FPS** in the host pause menu, resume, and check `WindowCrop 0,0 1920x1080` in the device log. Use `--now` to sample the current game scene after the mode switch. Pass `--device <serial>` to the recorder if multiple ADB devices are connected.

### Tablet verification

The Lenovo Legion Y700 TB323FU ran Android 16 and Vulkan 1.4 on Adreno 840 with driver `0x8034a01f`. The display ran at 120 Hz. The release reopened the save created on adopted microSD. Its startup log showed the game data and shader bundle on portable microSD.

| 30-second Prelude run | Game output | Displayed FPS | P99 interval | Longest interval | Gaps over 50 ms |
|---|---|---:|---:|---:|---:|
| Stationary at the Look around prompt | 1280×720 | 60.00 | 16.67 ms | 16.67 ms | 0 |
| Right-stick camera sweeps at the same prompt | 1280×720 | 60.00 | 16.67 ms | 16.67 ms | 0 |
| Walking in the first alley while carrying Helena | 1280×720 | 60.00 | 16.67 ms | 16.67 ms | 0 |
| Stationary in the first alley | 1920×1080 | 59.83 | 16.67 ms | 25.00 ms | 0 |
| Walking in the first alley while carrying Helena | 1920×1080 | 59.83 | 16.67 ms | 25.00 ms | 0 |

An Android virtual Xbox-style gamepad verified D-pad, confirm, back, Mode, left-stick movement and right-stick camera control. Android recorded presses and releases from both triggers. Rapid fire and Prevent enemy grabs applied and restored their expected instructions. In the 1080p Prelude, controlled one-point reductions to Leon's health and stamina restored to 900 and 800 with the community toggles enabled. Physical controller pairing, aim and fire in combat, and the cheats' effects during combat remain untested.

The startup log reports an unimplemented NVN alpha-reference command and a buffer range spanning two chunks of a Vulkan pool. The opening prompt and camera sweeps rendered during testing. Later scenes and co-op remain untested.

### 1080p tuning

On the same Y700 at 120 Hz, six 30-second captures compared the same stationary Prelude alley view in Resolution mode. The game output was 1920×1080, the target was 60 FPS, and the learned pipeline states had finished warming. Each GPU column is the median of the corresponding 300-frame timing windows reported by the host.

| Vulkan color images | Displayed FPS | GPU p50 | GPU p95 | Longest display interval |
|---|---:|---:|---:|---:|
| Default format handling | 60.00 | 12.67 ms | 13.41 ms | 16.67 ms |
| Format lists for color compression (`DM_VK_UBWC=1`) | 60.00 | 12.30 ms | 13.61 ms | 16.79 ms |

The port uses the default format handling. Color compression reduced median GPU time by 0.37 ms and raised GPU p95 by 0.20 ms in this scene. Both settings showed a regular display cadence in all three stationary runs. A 30-second walking check with compression averaged 59.98 FPS, with a longest display interval of 25.00 ms. The timing samples are under `Android/records/1080p-optimization/` beside the release.

## Found on this game

- The rewriter now handles the four-way MT Framework dispatch at `main+0x7a352c`. [Offset jump tables with instructions scheduled around the guard](../../docs/engine/reference/rewriter.md#offset-jump-tables-with-instructions-scheduled-around-the-guard)
- The rewritten modules occupy 74 MiB. The default 64 MiB used-memory value made startup request a heap larger than the remaining pool. Reporting 78 MiB leaves room for the modules and lets the SDK set its 3.13 GiB heap. [Heap sized from the application pool less used memory](../../docs/engine/reference/memory.md#heap-sized-from-the-application-pool-less-used-memory)
