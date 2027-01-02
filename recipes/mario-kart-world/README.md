# Mario Kart World on Android

This recipe rebuilds the Android port of update 1.8.0 (title `0400C3F00006E000`, Switch 2) from your own unpacked dump and nothing else. `porter port` does not read Switch 2 dumps, so the recipe has its own script. The [profile](../../games/0400C3F00006E000/README.md#playable-speed-on-the-y700-2026-12-29) has the measured speed and the known faults.

## What you need

- a dump folder of update v917504 with `exefs/` and `romfs/`, about 22 GB. The dump is already decrypted, so the script asks for no keys
- a Mac: the two changed shaders need the repository's `spirv-cross`, which is a macOS program
- the tools listed in the [MOUSE: P.I. For Hire recipe](../mouse-pi/README.md#what-you-need), which builds the same way
- about 30 GB of free space, with the work and release folders on the same drive

## Build

```sh
python3 -m venv .venv
.venv/bin/python -m pip install --require-hashes -r requirements.txt
.venv/bin/python -m porter tools --download
brew install glslang spirv-tools

bash recipes/mario-kart-world/build.sh "/path/to/Mario Kart World/917504" ../mario-kart-world-work ../mario-kart-world-release cover.png
```

The dump holds no icon, so name a square picture of the game as the fourth argument (`cover.png` above). Without one the build stops: a finished app carries its game's icon ([PORT_STANDARDS.md](../../docs/PORT_STANDARDS.md)).

The shader step ends with `11603 of 11603 shaders` and `168 workgroup modules lowered`. If the build stops after that step, run the same command again: it keeps the finished `shaders.dmsv` in the work folder. Delete that file after an update of the repository.

The release folder then holds `MarioKartWorld.apk` and `MarioKartWorld-data/`. Install them as in the [MOUSE: P.I. For Hire recipe](../mouse-pi/README.md#install).

## What makes it playable

All of this is in the build. Nothing has to be set by hand.

| Part | Where it comes from |
|---|---|
| Lean lookup of the streamed textures, and marks on buffers a shader only reads | `shader_vk.py --virtual-atlas --mark-read-only` |
| Shared memory of 48 KB in 168 compute shaders, where the chip has 32 KB | `devtools/dmsv_workgroup.py` |
| FSR 1.0 in the scene's last step | `SHADER_GLSL` in the profile's `patches.py` |
| The scene at 1664x936 instead of 1248x700 | `settings_1440.py` changes one settings file of the game, read over the original |
| The next picture is prepared while the chip draws the last one | `DM_NVN_SYNC_LAG` and its copies in the profile's `android.tsv` |
| Game time follows real time | `CUTS` in the profile's `patches.py` |

## Check the result

```sh
cd ../mario-kart-world-release/MarioKartWorld-data
shasum -a 256 RomFS.img shaders.dmsv mods/*.patched.bin overlay-1440/System/GymlArchive/*
```

| File | Bytes | SHA-256 |
|---|---|---|
| `RomFS.img` | 23,512,315,104 | `15da1ed0f39ea356e0a0f68ad946f70f0e134ca1de33a722908afe7126445dcf` |
| `shaders.dmsv` | 676,785,716 | `886244c707086148d99d5ca19bb3c6cbb7168d1ec28b0f31fd0d9559ac78a82e` |
| `mods/main.patched.bin` | 60,387,560 | `114610c80467a44a0f980113bc0cd79e3af739bbf0fceaba2cf42f7320d15dd6` |
| `mods/sdk.patched.bin` | 17,938,172 | `2d46dcd4768327760bb448efdae99ea8df285b73996f1ee9837817f691cc55b6` |
| `mods/subsdk0.patched.bin` | 1,125,920 | `4b0057e474ec8ee79b4557828b8b3c5a5d84dbcfb1e1aedf0c715d05379309d3` |
| `mods/subsdk1.patched.bin` | 9,460,616 | `dfc2289788f0da48cd965f9b3d2030044ae1e42f2a11975598ac96e639bf99b7` |
| `overlay-1440/System/GymlArchive/general_format.Product_180.sarc.zs` | 1,510,869 | `bc63f2737a515f24f5b4f47c9ee00c5a2e325bc8cccfa7f715a15246686a4b00` |

These checksums come from a build at commit `1df8f290` on 2027-01-01, from a freshly unpacked dump. Every file in `romfs/` goes into `RomFS.img`, also the `.DS_Store` files that the macOS Finder leaves in folders you open. They do no harm in the game but change the checksum, so delete them before the build: `find "/path/to/Mario Kart World/917504" -name .DS_Store -delete`. The image installed on the Y700 has eleven of them.

`shaders.dmsv` changes whenever the repository's shader tools do. The APK's own hash differs on every computer: it is signed with your key and holds the paths of your folders.

## The first races stutter

The graphics driver builds each effect the first time it appears, and the app keeps the result. Measured on the Lenovo Legion Y700 on 2026-12-31, in 50 seconds of Peach Beach at a time:

| Race | Real game speed | Pictures a second |
|---|---|---|
| First, nothing built yet (two runs) | 58 % and 62 % | 16-17 |
| Second | 85 % | 26 |
| Third | 92 % | 28 |
| Fourth, with effects not met before | 83 % | 26 |
| A device that has been played on for weeks | 98 % | 30 |

The graphics chip needs the same 27 ms a picture in all of them, so only the building costs time. Leave the game through the Home button rather than by swiping it away: that is when the results are saved. Keep `vk_pipeline_cache.bin` and `vk_pipelines.bin` from the app's folder on the device with your own backup, and a new install on the same device starts without the stutter.

Do not remove `DM_VK_NOPREWARM=1` to build everything at the start: with 7,817 recorded effects the driver gave up after about five minutes and the app closed.

## Tested so far

The rebuilt shader file ran in six races in the installed app on the Y700 (Peach Beach from the start, up to the second minute): no stalls of the chip and no broken picture in a 20-second recording of 599 pictures. The rewritten program files and the changed settings file equal the installed ones byte for byte. The rebuilt APK itself was not installed.
