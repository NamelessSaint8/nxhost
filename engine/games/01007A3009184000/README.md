# Princess Peach: Showtime!

The Android profile targets the base cartridge, version 1.0.0 (`v0`), title ID `01007A3009184000`. It uses native AArch64, Nintendo SDK 15.3.2, Unreal Engine 4, NVN, and Wwise. The Android package is `org.nx2a.princesspeachshowtime`.

## Build and install

Run the porter from the repository root with the folder containing your cartridge dump.

```sh
python -m porter port "/path/to/Princess Peach Showtime" --benchmark sparkle-lobby
```

The output contains `PrincessPeachShowtime.apk` and `PrincessPeachShowtime-data/`. The profile starts in handheld mode with a 60 FPS target. The build-specific frame-rate table adjusts Unreal's dynamic resolution budget, frame limiter, and VSync setting. [FPSLocker config](https://github.com/masagrator/FPSLocker-Warehouse/blob/575eef0824e3519e6567c3fdb27707136448923a/SaltySD/plugins/FPSLocker/patches/01007A3009184000/928EFE2954F68055.yaml)

For a split microSD installation, use `adb shell sm list-volumes all` to find the mounted private and public volume IDs. Install with `adb install -r --force-uuid <private UUID> PrincessPeachShowtime.apk`. Copy the data pack into `/storage/<public ID>/Android/data/org.nx2a.princesspeachshowtime/files`, with `nx2a-data.json` copied last. Check `pm path` and `dumpsys package` for the adopted-volume APK and private data directory. The first line of `log.txt` reports the data and save paths used at launch.

## Gameplay cheats

For 1.0.0, put the Atmosphère file at `cheats/928EFE2954F68055.txt` beside the cartridge dump before building. The porter copies it into the data pack. For an installed copy, put it in the `cheats` folder under the same portable microSD directory as `RomFS.img`, then relaunch the game. The menu is **Pause → Cheats**. [ZiT gameplay codes, public transcription](https://psxtools.de/forum/index.php?postID=939966&thread/85871-cheats/=)

Moon Jump activates while holding A. The tablet ran Moon Jump, Speed Up and Invincibility in Sparkle Theater. Infinite Life remains unverified in combat. Turn Speed Up off and relaunch to reset the movement speed. The 60 FPS profile works with gameplay cheats off.

## Sparkle Theater benchmark

Load the Sparkle Theater 1F save, advance Toad's dialogue, and wait until Peach can walk freely. Walk across the entrance carpet once to warm the pipeline cache. For the moving sample, walk back and forth across the carpet during the capture.

```sh
python devtools/frame_pacing.py --profile 01007A3009184000 \
  --benchmark sparkle-lobby --samples sparkle-lobby.tsv
```

### Tablet results

The Lenovo Legion Y700 TB323FU ran Android 16 with the system Adreno 840 Vulkan driver and a 120 Hz display. SurfaceFlinger measured 59.996 displayed FPS over a warm 45-second walk through Sparkle Theater 1F on the handheld release APK. The longest interval was 16.668 ms. The stock docked configuration averaged 29.973 FPS during a 30-second sample of the lobby dialogue.

The same 45-second walk averaged 59.996 displayed FPS in docked mode with `DM_VK_UBWC=1` on the Adreno 840. Its longest interval was 16.670 ms. A stationary handheld repeat averaged 59.963 FPS with one 41.670 ms gap.

The 60 FPS profile keeps the replay thread on the prime CPU cores, uses dynamic rendering, and defers pipeline-cache writes and diagnostic reports during play. The tablet played the opening movie, reloaded the lobby autosave, and restored the lobby's 3D colors. The renderer reports one unbacked RGBA32F buffer texture at startup. Later stages and other Android GPUs remain unverified.

## Found on this game

- The global and material archives hold 56,874 LZ4 shader entries. The split yields 56,594 unique shaders, all translated for Vulkan. [Unreal shader code archives](../../../docs/engine/reference/shaders.md#android-prepares-unreal-shader-code-archives)
- The startup allocator expects large backing blocks on 64 KiB boundaries. [Large Unreal backing blocks](../../../docs/engine/reference/memory.md#large-unreal-backing-blocks-need-span-alignment)
- The depth query and sample of one 3D texture can select different samplers. [Texture query dimensions](../../../docs/engine/reference/shaders.md#texture-queries-inherit-the-shape-of-the-texture-they-read)
- The Sparkle Theater uses a 32-plane LUT. The Android profile carries the layer index through the vertex, geometry, and both fragment variants. [Vulkan color-grading LUTs](../../../docs/engine/reference/rendering.md#vulkan-colour-grading-luts-need-every-depth-plane)
