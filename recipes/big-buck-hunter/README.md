# Big Buck Hunter: Ultimate Trophy on Android

This recipe rebuilds the Android port of version 0.1.2 (title `0100DC802164A000`, update v131072) from your own Switch dump. The normal `porter port` command builds it, so there is no script. The game is also in the recipe list of nxhost's Games tab, which builds the same files. The [profile](../../games/0100DC802164A000/README.md) has the measured speed, the cheats and the known limits.

## What you need

- the base game (v0) and the 0.1.2 update (v131072), each as an `.nsp`, together in one folder, and the `prod.keys` of your console. Decompress an `.nsz` first
- the title ID and version in brackets in both file names: `[0100DC802164A000][v0]` for the base game and `[0100DC802164A800][v131072]` for the update. Subfolders are not searched
- an Android 10 or later device with an Adreno or Xclipse GPU and about 7 GB of free space for the game, in main storage or on a microSD card. The install needs about as much again there while it runs
- a Mac. The recipe has only been run on macOS
- Python 3.14 or later, or at least 3.13.4, 3.12.11 or 3.11.13 (older ones lack a security fix and are refused), Android NDK r27c, .NET SDK 10 and Git
- about 8 GB of free space beside the dump, with the release folder on the same drive (twice that on two drives)

## Build

```sh
git clone https://github.com/NamelessSaint8/nxhost.git
cd nxhost
git checkout 1df8f290
python3 -m venv .venv
.venv/bin/python -m pip install --require-hashes -r requirements.txt
.venv/bin/python -m porter tools --download

.venv/bin/python -m porter inspect "/path/to/Big Buck Hunter Ultimate Trophy"
.venv/bin/python -m porter port "/path/to/Big Buck Hunter Ultimate Trophy" -k /path/to/prod.keys -o ../big-buck-hunter-release
```

`porter inspect` lists the base game and the update it found. If the update is missing there, fix its file name before you build.

The `git checkout` line picks the commit that the hashes below belong to. Leave it out to build the newest version; its files can then differ from the table.

On an Apple M4 Max the whole build took under 2 minutes. The slow steps:

| Step | What it does | Time |
|---|---|---|
| 2 | unpack the game and write `RomFS.img` | 28 seconds |
| 3 | rewrite the program files | 17 seconds |
| 5 | translate the shaders | 43 seconds |

The first run also builds two small tools, so it takes a little longer. The build works in a folder `0100DC802164A000_build` inside the game folder. Running the same command again reuses the finished steps. Delete that folder when you no longer need it.

The release folder then holds `BigBuckHunterUltimateTrophy.apk` and `BigBuckHunterUltimateTrophy-data/`.

## Check the result

```sh
cd ../big-buck-hunter-release/BigBuckHunterUltimateTrophy-data
shasum -a 256 RomFS.img shaders.dmsv mods/*.patched.bin cheats/* env.txt
```

| File | Bytes | SHA-256 |
|---|---|---|
| `RomFS.img` | 6,362,987,994 | `6d6e1e0f8a7e6653cf52404519ae010df91ad786fd633b0af901cb4049c01919` |
| `shaders.dmsv` | 384,058,856 | `ccea60b4bfd298b786fe445b3b247b48b26e836e3005c0d8b7726677270ffe09` |
| `mods/main.patched.bin` | 82,237,012 | `6bc574acf78fb9f6667443414e365f256510d39fdf65985c30dfa9d785e19fb1` |
| `mods/sdk.patched.bin` | 13,365,960 | `4cb871a285501d474827f856d4b42e53df1d87db8ecb8a6e510f38566aaddcbd` |
| `mods/subsdk0.patched.bin` | 7,320,196 | `46abc6f0fb6722a99f237322e10812c8e0553eb33f3e874bc88bfeb4dfe3f527` |
| `cheats/421f7cb18310390e.meta.tsv` | 1,550 | `58aefdb7fc324d0fa3ba99ce5e854cf133e583d4aa607eb167b93a5f0c27bf88` |
| `cheats/421f7cb18310390e.txt` | 2,822 | `ba5b0e7e97edd69179b169bcd455e5766c6e2268eebca014e4ed9ac3f41f1189` |
| `env.txt` | 664 | `8df3994dbaac9be395a9958cdf7d3e10142b94e103f3cf4388ecb3398ec9625f` |

These checksums come from a build at commit `1df8f290` on 2027-01-01. `shaders.dmsv` changes when the shader tools change.

| Program file | Build ID |
|---|---|
| `main` | `421f7cb18310390e1f7f31157b19f481` |
| `subsdk0` | `ca1378cdd05a63438ef12ee7fbd5ca9c` |
| `sdk` | `f118ae1c2e7728471aaf1a0d58484968` |

The shader step ends with `13,806 of 13,806 shaders`.

`env.txt` has this hash for a build in English, the default. The APK's own hash differs on every computer: it is signed with your key.

## Install

Turn on USB debugging, connect the device, and run one of these from the repository folder:

```sh
# on a microSD card
.venv/bin/python -m porter install ../big-buck-hunter-release/BigBuckHunterUltimateTrophy-data --microsd

# in the device's main storage
.venv/bin/python -m porter install ../big-buck-hunter-release/BigBuckHunterUltimateTrophy-data
```

The first install copies about 6.4 GB. Installing again skips files that are already there. With several devices connected, add `--device <serial>`; `adb devices` lists them.

`--microsd` puts the game data on the shared part of the card. If a part of the card is set up as internal storage (Android calls this adopted storage), the app and its saves go there too. Otherwise they stay in main storage. The shared part must be formatted as exFAT, because FAT32 cannot hold a file larger than 4 GB.

Always install the app and its data from the same build. After an update of the repository, build again and install again; your saves stay. Keep a copy of `~/Library/Application Support/nx2android/signing-key.json`, which the build makes. Android only updates an app signed with the same key, and removing the app to get past that deletes its saves.

## Playing

- The game runs at 60 FPS, twice the Switch's rate at the same game speed. The pause menu can hold it at 30.
- The left stick moves the crosshair, ZR fires, A reloads, ZL helps you aim and Plus pauses.
- The pause menu's **Cheats** page has 11 cheats, all off at first. The [cheat list](../../games/0100DC802164A000/README.md#cheats) says what each one does.

## Tested so far

The tests below ran with the shader file of commit `925274ea`. On 2027-01-01 the Y700 got the new `shaders.dmsv` of this page: the title screen came up as before at 60 FPS; no hunt has been played with it. Only 2 of the 13,806 shaders changed, all to correct how they read neighbouring texture points on Adreno chips.

On 2026-12-28, on macOS with an Apple M4 Max, and on the Lenovo Legion Y700 (TB323FU, Adreno 840, Android 16) in its default Balance mode:

- A fresh clone of commit `925274ea`, with a new Python environment and only the base game and the update in the folder, gave the hashes this page had then. It used the keys and tools already set up on that Mac.
- `porter port --recipe 0100DC802164A000`, the command behind the Games tab, gave the same files.
- `porter install --microsd` put the app on the card's adopted part and the data on the shared part in 8 minutes.
- That app started from the card, held 60.0 FPS on the title screen for 12 seconds and showed all cheats. The hunts were measured before that, with a test build of the same code and data.

One crash is known, and its cause is not. The [profile](../../games/0100DC802164A000/README.md#speed) says what is known about it. Two-player mode and the paid hunting pack have not been tested.
