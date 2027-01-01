# Valkyria Chronicles on Android

This recipe rebuilds the Android port of version 1.0.1 (title `0100CAF00B744000`, update v65536) from your own Switch dump. It is a 32-bit game, which `porter port` does not take, so the recipe has its own script. The [profile](../../games/0100CAF00B744000/README.md) has the measured speed, the cheats and the known limits.

## What you need

- the base game (v0) and the 1.0.1 update (v65536), each as an `.nsp`, and the `prod.keys` of your console. Decompress an `.nsz` first
- an Android 10 or later device with an Adreno or Xclipse GPU and about 8.5 GB of free space, in main storage or on a microSD card
- a Mac. The recipe has only been run on macOS
- Python 3.14 or later, or at least 3.13.4, 3.12.11 or 3.11.13 (older ones lack a security fix and are refused), Android NDK r27c, .NET SDK 10, Git, and `cmake` and `ninja` from Homebrew
- a network connection: step 4 fetches the source of two libraries from GitHub, each at a fixed commit
- about 9 GB of free space, with the work and release folders on the same drive (twice that on two drives)

## Build

```sh
git clone https://github.com/NamelessSaint8/nxhost.git
cd nxhost
git checkout 1df8f290
python3 -m venv .venv
.venv/bin/python -m pip install --require-hashes -r requirements.txt
.venv/bin/python -m porter tools --download
brew install cmake ninja

bash recipes/valkyria-chronicles/build.sh /path/to/prod.keys \
  "/path/to/Valkyria Chronicles [0100CAF00B744000][v0].nsp" \
  "/path/to/Valkyria Chronicles [0100CAF00B744800][v65536].nsp" \
  ../valkyria-chronicles-work ../valkyria-chronicles-release
```

The `git checkout` line picks the commit that the hashes below belong to. Leave it out to build the newest version; its files can then differ from the table.

The work and release folders must be two different, new folders outside the repository. On an Apple M4 Max the whole build took 45 seconds:

| Step | What it does | Time |
|---|---|---|
| 1 | unpack the base game with the update, check the program files, write `RomFS.img` | 16 seconds |
| 2 | split the shaders and check the tables | 6 seconds |
| 3 | translate the shaders | 2 seconds |
| 4 | build Dynarmic, which translates the game's 32-bit code while it runs | 17 seconds |
| 5 | build the app and its data pack | 4 seconds |

The first run also builds two small tools, so it takes a little longer. If a step stops, it prints the last lines of its log, and the whole log is in `logs/` in the work folder. To go on, run the same command again: it starts from the beginning and reuses the libraries of step 4.

The release folder then holds `ValkyriaChronicles.apk`, `ValkyriaChronicles-data/`, and `dynarmic-notices/` with the licenses of the libraries inside the app. The work folder is not needed any more.

## Check the result

```sh
cd ../valkyria-chronicles-release/ValkyriaChronicles-data
shasum -a 256 RomFS.img shaders.dmsv mods/* cheats/* env.txt
```

| File | Bytes | SHA-256 |
|---|---|---|
| `RomFS.img` | 7,973,467,574 | `750a97ab26f8eb52c72211ac358b897443e2c52f20e9baedfb69ad833524a511` |
| `shaders.dmsv` | 17,905,920 | `e47301bf21618ef34408c3e02974ab763cf38e068269bb1e88a0a4bc397fbea1` |
| `mods/aarch32.dma` | 25,458,828 | `57fd2cb2cfd2e7f0e56ae59f5fe9a816669611c38114b7ae0d01d1a55ef628bd` |
| `mods/aarch32-hooks.tsv` | 10,405 | `49db280c86d9f6c87cf9558a43a04dc68acf72bf43a16148c1529e9e8e786f77` |
| `cheats/fe77ffb8cbfb3a5c.txt` | 845 | `de936fa6349c963313ec8b11d532d0bfae166036ea8130dd72b5ee78a81f58ce` |
| `env.txt` | 230 | `23565d3255a0c6a9ff669958ea9ae125d82d3a1e825f2e765a489d64375e4c90` |

These checksums come from a build at commit `1df8f290` on 2027-01-01. `shaders.dmsv` changes when the shader tools change.

| Program file | Build ID |
|---|---|
| `main` | `fe77ffb8cbfb3a5c60f19bb727f958fd` |
| `rtld` | `c54f087518ed4afc42f8bfe4270c7f69` |
| `subsdk0` | `57e6128a17cdb42da7cfdd549e406ea5` |
| `sdk` | `252a07685d03ad38a482608c766881bb` |

The shader step ends with `762 of 762 shaders`. The script stops if one is missing, if the program files are from another version, or if the shader tables it reads from your dump differ from the profile's.

The APK's own hash differs on every computer: it is signed with your key and holds the paths of your folders.

## Install

Turn on USB debugging, connect the device, and run one of these from the repository folder:

```sh
# on a microSD card
.venv/bin/python -m porter install ../valkyria-chronicles-release/ValkyriaChronicles-data --microsd

# in the device's main storage
.venv/bin/python -m porter install ../valkyria-chronicles-release/ValkyriaChronicles-data
```

The first install copies about 8 GB, which takes several minutes on a card. It can stay at 99 % for about four of them while the device joins the parts of the big file. Installing again skips files that are already there.

With several devices connected, add `--device <serial>`; `adb devices` lists them.

`--microsd` puts the 8 GB of game data on the shared part of the card. If a part of the card is set up as internal storage (Android calls this adopted storage), the app and its saves go there too. Otherwise they stay in main storage. The shared part must be formatted as exFAT, because FAT32 cannot hold a file larger than 4 GB.

Always install the app and its data from the same build. After an update of the repository, build again and install again; your saves stay. Keep a copy of `~/Library/Application Support/nx2android/signing-key.json`, which the build makes. Android only updates an app signed with the same key, and removing the app to get past that deletes its saves.

## Playing

- The game runs at 30 FPS, its own speed on the Switch. There is no 60 FPS setting: the game moves one fixed step per picture, so a faster rate plays it too fast.
- The pause menu's **Cheats** page has five cheats, all off at first. The [cheat list](../../games/0100CAF00B744000/README.md#cheats) says which ones are proven.
- The first time something happens after a start, such as the first shot, a few frames come late. The second time is smooth.

## Tested so far

The tests below ran with the shader file of commit `180ee3fa`. On 2027-01-01 the Y700 got the new `shaders.dmsv` of this page: the opening scene ran as before at 30 FPS; no battle has been played with it. 131 of the 762 shaders changed, all to correct how they read neighbouring texture points on Adreno chips.

On 2026-12-27, on macOS with an Apple M4 Max, and on the Lenovo Legion Y700 (TB323FU, Adreno 840, Android 16):

- The six data files came out with the same hashes in every build. One of them was a fresh checkout with empty settings, a new Python environment and the commands of this page.
- `porter install --microsd` put the app on the card's adopted part and the data on the shared part.
- That app started from the card and loaded a save made with an earlier build. The first battle ran at 30.00 FPS for 30 seconds of running, turning and aiming: 900 frames, longest gap 33.3 ms, no sound gaps.

No later mission and no long session has been played.
