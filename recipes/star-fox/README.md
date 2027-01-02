# Star Fox on Android

This recipe rebuilds the Android port of update v131072 (title `0400E88025B1A000`, Switch 2) from your own unpacked dump and nothing else. `porter port` does not read Switch 2 dumps, so the recipe has its own script. The [profile](../../games/0400E88025B1A000/README.md) has the measured speed and the known limits.

## What you need

- a dump folder with `updates/131072/exefs/` and `updates/131072/romfs/`, about 16 GB. The update is a complete build, so the `base/` folder beside it is not read. The dump is already decrypted, so the script asks for no keys
- the tools listed in the [MOUSE: P.I. For Hire recipe](../mouse-pi/README.md#what-you-need), which builds the same way
- about 17 GB of free space, with the work and release folders on the same drive

## Build

```sh
python3 -m venv .venv
.venv/bin/python -m pip install --require-hashes -r requirements.txt
.venv/bin/python -m porter tools --download
brew install glslang spirv-tools

bash recipes/star-fox/build.sh "/path/to/Star Fox" ../star-fox-work ../star-fox-release cover.png
```

The dump holds no icon, so name a square picture of the game as the fourth argument (`cover.png` above). Without one the build stops: a finished app carries its game's icon ([PORT_STANDARDS.md](../../docs/PORT_STANDARDS.md)).

The shader step ends with `2853 of 2856 shaders`. The other three belong to views for the game's developers. If the build stops after that step, run the same command again: it keeps the finished `shaders.dmsv` in the work folder. Delete that file after an update of the repository.

The release folder then holds `StarFox.apk` and `StarFox-data/`. Install them as in the [MOUSE: P.I. For Hire recipe](../mouse-pi/README.md#install).

## Check the result

```sh
cd ../star-fox-release/StarFox-data
shasum -a 256 RomFS.img shaders.dmsv vk_pipeline_seed.ppe mods/*.patched.bin env.txt
```

| File | Bytes | SHA-256 |
|---|---|---|
| `RomFS.img` | 15,611,573,596 | `15c56210418b8eeaa5f65edb747c7f4fd7b8813eaab5eb0e4ebb95171638e1e2` |
| `shaders.dmsv` | 229,954,528 | `e9cd22dc852f33d6b51602d486695eb897b8828f17ffefdb71eec535f2eb297f` |
| `vk_pipeline_seed.ppe` | 101,608 | `170995e2d0cf8c04f26a6876768c497ea5005a6c27ca178bb5525215a5bb2b39` |
| `mods/main.patched.bin` | 222,232,576 | `8ee31a326a334aa65b8967c9406cc5e1c5a5048a7cef1230b958475fd995e7bf` |
| `mods/sdk.patched.bin` | 18,329,944 | `ef87c7745b501f733fa5a8fa25a185b1c835b7ed4f2d13816f92c99a7603ee15` |
| `mods/subsdk0.patched.bin` | 978,440 | `e8596fdae6435dfd12ddd0df5d037ce934f299c09ce03fc77b5305bbb71dbe41` |
| `mods/subsdk3.patched.bin` | 197,488 | `8e6bf96faa1626d40df36bdc27ad4d275d8afe818438bba80b22f6bcd7e98962` |
| `env.txt` | 618 | `2b6295cbb16ac769f411e013c1e6f0d4ad26011e626dadd78dc7bf36beeee40b` |

These checksums come from a build at commit `1df8f290` on 2027-01-01. `shaders.dmsv` changes when the shader tools change. The app itself also differs on every computer: it is signed with your key and holds the paths of your folders.

## Tested so far

On 2026-12-31, on macOS with an Apple M4 Max, `RomFS.img`, all rewritten program files, the fonts, the stored pipeline list and the settings came out the same as in the port installed on the Lenovo Legion Y700. The port installed then had the `shaders.dmsv` of the shader tools of 2026-12-10 (commit `f78e3958`), and those tools still make that exact file from this dump. On 2027-01-01 the rebuilt file replaced it. The game reaches its title screen with all 100 stored pipelines, at the same 30 pictures a second and with the same picture as before; nothing past the title has been played with it.
