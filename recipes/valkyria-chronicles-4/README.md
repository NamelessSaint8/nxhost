# Valkyria Chronicles 4 on Android

This recipe rebuilds the Android port of version 1.0.0 (title `01005C600AC68000`, v0, the only version) with its DLC from your own Switch dump. The normal `porter port` command builds it, so there is no script. The [profile](../../games/01005C600AC68000/README.md) has the measured speed, the cheats and the known limits.

## What you need

- the base game (v0) and the DLC packs you own, each as an `.nsp`, together in one folder with nothing else in it, and the `prod.keys` of your console. Decompress an `.nsz` first
- the title ID and version in brackets in every file name, such as `Valkyria Chronicles 4 DLC [01005C600AC69001][v0].nsp`. A file named only `01005c600ac69001.nsp` can be left out of the build without an error. Subfolders are not searched
- an Android 10 or later device with an Adreno or Xclipse GPU and about 13 GB of free space for the game, in main storage or on a microSD card. The install needs another 11 GB there while it runs
- a Mac. The recipe has only been run on macOS
- Python 3.14 or later, or at least 3.13.4, 3.12.11 or 3.11.13 (older ones lack a security fix and are refused), Android NDK r27c, .NET SDK 10 and Git
- about 14 GB of free space beside the dump, with the release folder on the same drive (twice that on two drives)

## Build

```sh
git clone https://github.com/NamelessSaint8/nxhost.git
cd nxhost
git checkout 1df8f290
python3 -m venv .venv
.venv/bin/python -m pip install --require-hashes -r requirements.txt
.venv/bin/python -m porter tools --download

.venv/bin/python -m porter inspect "/path/to/Valkyria Chronicles 4"
.venv/bin/python -m porter port "/path/to/Valkyria Chronicles 4" -k /path/to/prod.keys -o ../valkyria-chronicles-4-release
```

`porter inspect` lists the base game and each DLC pack it found. If a pack is missing there, fix its file name before you build.

The `git checkout` line picks the commit that the hashes below belong to. Leave it out to build the newest version; its files can then differ from the table.

On an Apple M4 Max the whole build took 2 minutes 42 seconds. The slow steps:

| Step | What it does | Time |
|---|---|---|
| 2 | unpack the base game and write `RomFS.img` | 20 seconds |
| 5 | split the shaders | 1 minute 38 seconds |
| 6 | translate the shaders | 24 seconds |

The first run also builds two small tools, so it takes a little longer. The build works in a folder `01005C600AC68000_build` inside the game folder. Running the same command again reuses the finished steps. Delete that folder when you no longer need it.

The release folder then holds `ValkyriaChronicles4.apk` and `ValkyriaChronicles4-data/`.

## Check the result

```sh
cd ../valkyria-chronicles-4-release/ValkyriaChronicles4-data
shasum -a 256 RomFS.img shaders.dmsv mods/*.patched.bin cheats/* env.txt
```

| File | Bytes | SHA-256 |
|---|---|---|
| `RomFS.img` | 11,448,327,547 | `517f29a29ca76dccf5fb4ff9f9ea7ec1ea738c3614a9f8f33f56170594c9cce8` |
| `shaders.dmsv` | 206,558,568 | `b4721a6d5548618fc54d97a6be99f8be9533605cadaf1a2080aba22f6d11d48b` |
| `mods/main.patched.bin` | 30,446,336 | `0327416e24b41f86ec597856f87497910babf9e3eecf9090f99ab5d0968ce1b7` |
| `mods/sdk.patched.bin` | 11,389,184 | `2533e1c76c6af70b9ee643ebd546ca7e1e8185aa4aa191040b1a54e0951dcd06` |
| `mods/subsdk0.patched.bin` | 7,645,288 | `9a219f798ff13d9ddafe684b863d312ab2466b3f7c55de095c6dc28b99fca2f9` |
| `cheats/3758602aa47add37.meta.tsv` | 945 | `38f397f5d62134eb0285198cd79de0d4b8ba1cbea6d9ef199a04f6ed7cda8820` |
| `cheats/3758602aa47add37.txt` | 1,428 | `ad9c7b25073389f934abadf1238c1a5482a8a14566fec1a2af1bb0adf053b0db` |
| `env.txt` | 693 | `c6d95b56275403d15dfa168dfe9fe61bb170d4002801ae611e46fa138d1f071f` |

These checksums come from a build at commit `1df8f290` on 2027-01-01. `shaders.dmsv` changes when the shader tools change.

| Program file | Build ID |
|---|---|
| `main` | `3758602aa47add37a4a44b2ec770adce` |
| `subsdk0` | `73f98f5f7a34d4c520bda7c1a19cd9bd` |
| `sdk` | `d95547528dcd684e2813ec83d338a472` |

The shader step ends with `6,870 of 6,870 shaders`. With all 12 DLC packs, `aoc/` holds 12 files: `1.img` to `7.img` and `101.img` to `105.img`.

`env.txt` has this hash for a build in English, the default. The APK's own hash differs on every computer: it is signed with your key.

## Install

Turn on USB debugging, connect the device, and run one of these from the repository folder:

```sh
# on a microSD card
.venv/bin/python -m porter install ../valkyria-chronicles-4-release/ValkyriaChronicles4-data --microsd

# in the device's main storage
.venv/bin/python -m porter install ../valkyria-chronicles-4-release/ValkyriaChronicles4-data
```

The first install copies about 13 GB. On the microSD card of the test tablet it took 14 minutes. For about eight of them it stayed at 85 % while the tablet joined the parts of the big file. Installing again skips files that are already there.

With several devices connected, add `--device <serial>`; `adb devices` lists them.

`--microsd` puts the game data on the shared part of the card. If a part of the card is set up as internal storage (Android calls this adopted storage), the app and its saves go there too. Otherwise they stay in main storage. The shared part must be formatted as exFAT, because FAT32 cannot hold a file larger than 4 GB.

Always install the app and its data from the same build. After an update of the repository, build again and install again; your saves stay. Keep a copy of `~/Library/Application Support/nx2android/signing-key.json`, which the build makes. Android only updates an app signed with the same key, and removing the app to get past that deletes its saves.

## Playing

- The game runs at 60 FPS, twice the Switch's rate at the same game speed. The pause menu can hold it at 30.
- Movies and loading between scenes still have a few late frames.
- The pause menu's **Cheats** page has 16 cheats, all off at first. The [cheat list](../../games/01005C600AC68000/README.md#cheats) says which ones are proven.
- The Japanese voices of DLC pack 7 are in the title screen's options.

## Tested so far

The tests below ran with the shader file of commit `38a446fa`. On 2027-01-01 the Y700 got the new `shaders.dmsv` of this page: the opening film ran as before; no battle has been played or measured with it. 2,644 of the 6,870 shaders changed, all to correct how they read neighbouring texture points on Adreno chips.

On 2026-12-27, on macOS with an Apple M4 Max, and on the Lenovo Legion Y700 (TB323FU, Adreno 840, Android 16) in its default Balance mode:

- A build from a fresh checkout, with only the base game and the 12 DLC packs in the folder, gave the same data files as the build on the tablet. It used the tools and settings already on that Mac.
- `porter install --microsd` put the app on the card's adopted part and the data on the shared part.
- That app started from the card, mounted all 12 DLC packs and reached the first battle. It ran at 60.0 FPS for 12 seconds standing, and at 59.8 FPS for 9 seconds of running, with one frame late (42 ms).

No later mission, no DLC mission and no long session has been played.
