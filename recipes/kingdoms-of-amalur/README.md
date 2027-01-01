# Kingdoms of Amalur: Re-Reckoning on Android

This recipe rebuilds the Android port of version 1.0.7 (title `0100EF50132BE000`, update v458752) with the Fatesworn DLC from your own Switch dump. The normal `porter port` command builds it, so there is no script. The game is also in the recipe list of nxhost's Games tab, which builds the same files. The [profile](../../games/0100EF50132BE000/README.md) has the measured speed, the cheats and the known limits.

## What you need

- the base game (v0), the 1.0.7 update (v458752) and the Fatesworn DLC, each as an `.nsp`, together in one folder, and the `prod.keys` of your console. Decompress an `.nsz` first
- the title ID and version in brackets in each file name: `[0100EF50132BE000][v0]` for the base game, `[0100EF50132BE800][v458752]` for the update and `[0100EF50132BF001][v0]` for the DLC. Subfolders are not searched
- an Android 10 or later device with an Adreno or Xclipse GPU and about 17 GB of free space for the game, in main storage or on a microSD card. The install needs about as much again there while it runs
- a Mac. The recipe has only been run on macOS
- Python 3.14 or later, or at least 3.13.4, 3.12.11 or 3.11.13 (older ones lack a security fix and are refused), Android NDK r27c, .NET SDK 10 and Git
- about 18 GB of free space beside the dump, with the release folder on the same drive (twice that on two drives)

Without the DLC, leave its file out. That build has not been tried.

## Build

```sh
git clone https://github.com/NamelessSaint8/nxhost.git
cd nxhost
git checkout 1df8f290
python3 -m venv .venv
.venv/bin/python -m pip install --require-hashes -r requirements.txt
.venv/bin/python -m porter tools --download

.venv/bin/python -m porter inspect "/path/to/Kingdoms of Amalur"
.venv/bin/python -m porter port "/path/to/Kingdoms of Amalur" -k /path/to/prod.keys -o ../kingdoms-of-amalur-release
```

`porter inspect` lists the base game, the update and the DLC it found. If one is missing there, fix its file name before you build.

The `git checkout` line picks the commit that the hashes below belong to. Leave it out to build the newest version; its files can then differ from the table.

On an Apple M4 Max the whole build took under 2 minutes. The slow steps:

| Step | What it does | Time |
|---|---|---|
| 2 | unpack the game and write `RomFS.img` | 23 seconds |
| 5 | find the shaders and pair them | 65 seconds |

The first run also builds two small tools, so it takes a little longer. The build works in a folder `0100EF50132BE000_build` inside the game folder. Running the same command again reuses the finished steps. Delete that folder when you no longer need it.

The release folder then holds `KingdomsOfAmalurReReckoning.apk` and `KingdomsOfAmalurReReckoning-data/`.

## Check the result

```sh
cd ../kingdoms-of-amalur-release/KingdomsOfAmalurReReckoning-data
shasum -a 256 RomFS.img aoc/*.img shaders.dmsv mods/*.patched.bin cheats/* env.txt
```

| File | Bytes | SHA-256 |
|---|---|---|
| `RomFS.img` | 13,988,908,807 | `4ccbc8849000da3ca62417f9b7cce19fcc1b10a89d05b51b0386defae3ba9377` |
| `aoc/1.img` | 2,425,434,449 | `fb7a0577c714e16106bcdce39f9ad8328e46204e59b72eb355c6ca96d70f2be2` |
| `shaders.dmsv` | 7,892,772 | `a744f3f54a5a47e469b037b0b6f1316553311fda09898aa543ce571a6968821c` |
| `mods/main.patched.bin` | 25,211,720 | `ada45d9d22a7b5c02b0dd3a1a00fc23ed566abfab52b8be8db8858a84838d94b` |
| `mods/sdk.patched.bin` | 14,436,936 | `27d43d684c88b7f595ab2ca69e35c6288404d3cf2e3ca40ae17d5c1ef32d3af8` |
| `cheats/fa48b344ed72f24d.meta.tsv` | 1,739 | `3e5aa39afbee80b03cdf6c389a7dae00792a114153e37508cb4e054f9301dfb6` |
| `cheats/fa48b344ed72f24d.txt` | 3,250 | `141ab6d6ae15ac3dcbb29d36e25dd06029a283172b9f1d72c733c6fdd5531bad` |
| `env.txt` | 671 | `0d7a3af5eace59da0bce714624787d8422cc4639940c54e0893d8eb89307cf6a` |

These checksums come from a build at commit `1df8f290` on 2027-01-01. `shaders.dmsv` changes when the shader tools change.

| Program file | Build ID |
|---|---|
| `main` | `fa48b344ed72f24d04d6e68aac012f76` |
| `sdk` | `2f08862a30911f87a13b11f7dd0f509d` |

The shader step ends with `521 of 521 shaders`.

`env.txt` has this hash for a build in English, the default. The APK's own hash differs on every computer: it is signed with your key.

## Install

Turn on USB debugging, connect the device, and run one of these from the repository folder:

```sh
# on a microSD card
.venv/bin/python -m porter install ../kingdoms-of-amalur-release/KingdomsOfAmalurReReckoning-data --microsd

# in the device's main storage
.venv/bin/python -m porter install ../kingdoms-of-amalur-release/KingdomsOfAmalurReReckoning-data
```

The first install copies about 16.5 GB. Installing again skips files that are already there. With several devices connected, add `--device <serial>`; `adb devices` lists them.

`--microsd` puts the game data on the shared part of the card. If a part of the card is set up as internal storage (Android calls this adopted storage), the app and its saves go there too. Otherwise they stay in main storage. The shared part must be formatted as exFAT, because FAT32 cannot hold a file larger than 4 GB.

Always install the app and its data from the same build. After an update of the repository, build again and install again; your saves stay. Keep a copy of `~/Library/Application Support/nx2android/signing-key.json`, which the build makes. Android only updates an app signed with the same key, and removing the app to get past that deletes its saves.

## Playing

- The game runs at 60 FPS, twice the Switch's rate at the same game speed. The pause menu can hold it at 30.
- The pause menu's **Resolution** mode draws at 1920x1080. **Performance** is the handheld picture.
- Hold ZL and ZR together with a full Fate bar for Reckoning mode.
- The pause menu's **Cheats** page has 14 cheats, all off at first. **Move at double speed** starts and stops the next time you swing your weapon. The [cheat list](../../games/0100EF50132BE000/README.md#cheats) says what each one does.

## Tested so far

The tests below ran with the shader file of commit `407b10ca`. On 2027-01-01 the Y700 got the new `shaders.dmsv` of this page: the title screen came up as before at 60 FPS; the game has not been played with it. Only 2 of the 521 shaders changed, all to correct how they read neighbouring texture points on Adreno chips.

On 2026-12-28, on macOS with an Apple M4 Max, and on the Lenovo Legion Y700 (TB323FU, Adreno 840, Android 16) in its default Balance mode:

- A fresh clone of commit `407b10ca`, with a new Python environment and only the three game files in the folder, gave the hashes this page had then. It used the keys and tools already set up on that Mac.
- `porter port --recipe 0100EF50132BE000`, the command behind the Games tab, gave the same files from an empty folder.
- `porter install --microsd` put the app on the card's adopted part and the data on the shared part in 18 minutes.
- That app started from the card, held 60.0 FPS on the title screen for 12 seconds, mounted the Fatesworn DLC and showed all cheats. Play was measured before that, with a test build of the same code and data.

Nothing after the village of Gorhart has been played, Fatesworn itself has not been played, and nobody has listened to the sound yet. The [profile](../../games/0100EF50132BE000/README.md) has the details.
