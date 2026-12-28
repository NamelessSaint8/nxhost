# Dr Kawashima’s Brain Training for Nintendo Switch (`0100ED000D390000`)

Update 1.2.0 (`v196608`), SDK 9.3.0, NintendoWare Bezel Engine 1.35.1 on NVN. The Android release was brought up on the Lenovo Legion Y700 TB323FU with Adreno 840 in handheld mode. Main build ID `2efc675e587431c1ab5b6922129999e5`.

## Build on Android

Put the base NSP and the 1.2.0 update NSP in the same folder. The base dump also contains an earlier `v65536` update. Build the registered version explicitly.

```sh
game_dir="/path/to/Dr Kawashima Brain Training"
python -m porter port "$game_dir" -p v196608 -o "$game_dir/Android/Release"
```

The output contains `DrKawashimasBrainTrainingForNintendoSwitch.apk` and its data pack. For a tablet with both SD partitions mounted, use `adb shell sm list-volumes all` to identify the adopted UUID and portable volume. Install with `adb install -r --streaming --force-uuid <adopted-uuid> <apk>` and verify the APK and `dataDir` under `/mnt/expand/<adopted-uuid>/` with `adb shell pm path org.nx2a.t0100ed000d390000` and `adb shell dumpsys package org.nx2a.t0100ed000d390000`. Copy the contents of the data pack to `/storage/<portable-volume>/Android/data/org.nx2a.t0100ed000d390000/files/`. The startup log prints the chosen data and save directories. On the test tablet, both paths resolved to the intended microSD partitions.

The available local update identifies itself as 1.2.0. Nintendo lists 1.3.0 as the latest update. A 1.3.0 NSP was unavailable for this build. [Nintendo update history](https://www.nintendo.com/en-gb/Support/Nintendo-Switch/Game-Updates/How-to-Update-Dr-Kawashima-s-Brain-Training-for-Nintendo-Switch-1706546.html)

## Controls and cheats

Hold the tablet vertically for the title screen and Daily Training. Tap to navigate and write in the answer area with touch. Hold the tablet horizontally for Quick Play when prompted. With an Xbox-style controller, use the right face button to confirm, the bottom face button to go back, and the left stick to navigate. A virtual Android HID pad verified the orientation prompt, Quick Play menu navigation, and entry to the Birdwatching instructions. A touch test reached Continuous Countdown and recorded handwritten strokes in the exercise.

Quick Brain Age Check’s Rock, Paper, Scissors Test, Finger Calculations, and Finger Drills need the original right Joy-Con infrared camera. The host reports it as disconnected. Head-to-head exercises ask for two separate Joy-Con and were checked through the Birdwatching instructions. System alarm reminders are unavailable. [Nintendo’s controller requirements](https://www.nintendo.com/en-gb/Hardware/Nintendo-Switch-2/Compatibility-with-Nintendo-Switch-games-2786092.html)

The checked databases had no codes for this title and build (`2efc675e587431c1`). [Switch cheats archive](https://github.com/HamletDuFromage/switch-cheats-db/releases/tag/2026-11-22), [FPSLocker Warehouse](https://github.com/masagrator/FPSLocker-Warehouse)

## Tablet verification

The game requests present interval 1. The Android profile keeps the game's cadence, pins Vulkan replay to the prime CPU cores, recycles command buffers on the submit thread, and writes periodic reports in the background. [Empty NVN command lists](../../../docs/engine/reference/rendering.md#empty-nvn-command-lists)

| Scene | Sample | Displayed FPS | 99th-percentile interval | Longest interval |
|---|---:|---:|---:|---:|
| Title screen | 15 s | 60.00 | 16.67 ms | 16.67 ms |
| Continuous Countdown, with handwriting input | 45 s | 59.73 | 16.67 ms | 50.00 ms |
| Continuous Countdown, warm steady-state repeat | 45 s | 60.00 | 16.67 ms | 16.67 ms |

To sample Daily Training, select **Player**, complete the introduction, start the **Continuous Countdown Test**, and begin capture when the first number appears.

```sh
python devtools/frame_pacing.py --profile 0100ED000D390000 --benchmark countdown
```

## What it needs

- **Memory** uses the profile’s 4 GB guest layout with 256 MB each for alias and stack. The NPDM requests zero system resource, and the game uses the regular heap.
- **Shaders** come primarily from Bezel Engine archives in `Archive/`. Android translates 2,080 of 2,082. The Vulkan translator rejects two depth-comparison binding variants (`78586e49e7a8332f` and `a5dc8c6ed5ede0bb`). The Android replay also logged an unhandled alpha-reference record during handwriting. The Mac built all 2,082 and reached the title screen.
- **Depth** uses `depth_mode zero`, as the game sets the near value to zero at runtime. The handheld crop is 1280×720 inside a 1600×900 guest swapchain.
- **Startup** uses the shared host's [touchscreen sensitivity call](../../../docs/engine/reference/services.md#touchscreen-sensitivity-requested-during-startup) and [application alarm notification handling](../../../docs/engine/reference/services.md#application-alarm-notifications-during-startup).
