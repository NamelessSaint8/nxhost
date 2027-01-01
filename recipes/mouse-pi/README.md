# MOUSE: P.I. For Hire on Android

This recipe rebuilds the Android port of version 1.2.2.8822 (title `040094B02455C000`, update v458752) from your own decrypted Switch 2 dump, packed as one `.nup` file, and nothing else. `porter port` does not read Switch 2 packages, so the recipe has its own script. The [profile](../../games/040094B02455C000/README.md) has the measured speed of each level and the cheat list.

## What you need

- the v458752 update as a `.nup`, about 17.4 GB. This update is a complete build, so the base game is not needed. The script checks the build of each program file before the slow steps
- an Android 10 or later device with an Adreno or Xclipse GPU and about 19 GB of free space
- a Mac. The recipe has only been run on macOS
- Python 3.14 or later, or at least 3.13.4, 3.12.11 or 3.11.13 (older ones lack a security fix and are refused), Android NDK r27c, .NET SDK 10, and `glslang` and `spirv-tools` from Homebrew. The reference build used SPIRV-Tools v2026.5 and glslang 16.7.0. Another SPIRV-Tools version gives different bytes, so keep the one in the NDK off your `PATH`
- about 25 GB of free space, with the work and release folders on the same drive

A `.nup` holds an already decrypted dump, so the script asks for no keys.

## Build

```sh
git clone https://github.com/NamelessSaint8/nxhost.git
cd nxhost
git checkout 1df8f290
python3 -m venv .venv
.venv/bin/python -m pip install --require-hashes -r requirements.txt
.venv/bin/python -m porter tools --download
brew install glslang spirv-tools

bash recipes/mouse-pi/build.sh "/path/to/MOUSE P.I. For Hire.nup" ../mouse-pi-work ../mouse-pi-release cover.png
```

The `git checkout` line picks the commit that the hashes below belong to. Leave it out to build the newest version; its files can then differ from the table.

The work and release folders must be two different, new folders outside the repository. The reference `.nup` holds no icon, so name a square picture of the game as the fourth argument (`cover.png` above). Without one the build stops: a finished app carries its game's icon ([PORT_STANDARDS.md](../../docs/PORT_STANDARDS.md)).

On an Apple M4 Max with 64 GB of memory the whole build took 7 minutes, with other work going on beside it:

| Step | What it does | Time |
|---|---|---|
| 1 | unpack the snapshot, check the program files, write `RomFS.img` | 87 seconds |
| 2 | split the shaders and check the tables | 22 seconds |
| 3 | rewrite the program | 45 seconds |
| 4 | translate the shaders | 4 minutes 17 seconds |
| 5 | build the app | 5 seconds |
| 6 | put the data pack together | under a second |

If the build stops after step 4, run the same command again: it keeps the finished `shaders.dmsv` in the work folder. Delete that file to translate the shaders again, for example after an update of the repository.

The release folder then holds `MousePIForHire.apk` and `MousePIForHire-data/`.

## Check the result

```sh
cd ../mouse-pi-release/MousePIForHire-data
shasum -a 256 RomFS.img shaders.dmsv mods/*.patched.bin cheats/*
```

| File | Bytes | SHA-256 |
|---|---|---|
| `RomFS.img` | 17,282,938,439 | `0dedd0785a4e7b88fcc332fdfd3b87c0b956817de899d1702330eeeaadfcb647` |
| `shaders.dmsv` | 1,762,864,624 | `482d61798cefa9f24beb3acc41d613217af92ea2ecb1c67add1f20f258de22f7` |
| `mods/main.patched.bin` | 201,391,932 | `88913f49e90d3e513cb92780a1860ff4b8a182f9ee3d3e71049ee6d1e8ff2372` |
| `mods/sdk.patched.bin` | 18,330,116 | `327094d6abaded76062ac5e3df45e72863549b5c080280f32e50eac6ce11f0ec` |
| `mods/subsdk0.patched.bin` | 1,125,920 | `8605985df434ba276544c8536aad30c222ee7fa2732017e3bc8e59fc261cd045` |
| `cheats/bf453c0d862d3629.txt` | 16,281 | `2d756e1f0d24101b2184ef1285203ecb9192660e9c5b278eb60619c6cab1fac1` |
| `cheats/bf453c0d862d3629.meta.tsv` | 4,277 | `77bc2a339a81631f1119e4dec1306ad2173b2e626325399fb6f6fe647714861b` |

These checksums come from a build at commit `1df8f290` on 2027-01-01. `shaders.dmsv` changes when the shader tools change.

| Program file | Build ID |
|---|---|
| `main` | `bf453c0d862d3629012d027e04c0957c` |
| `subsdk0` | `7d98817943ff2266943b42d169ddf576` |
| `sdk` | `a7c2bf20edbf09bfbb4deee8913d7935` |

The shader step ends with `51421 of 51421 shaders`. The script stops if one is missing, or if the shader tables it reads from your dump differ from the profile's.

The APK's own hash differs on every computer: it is signed with your key and holds the paths of your folders.

## Install

Turn on USB debugging, connect the device, and run this from the repository folder:

```sh
.venv/bin/python -m porter install ../mouse-pi-release/MousePIForHire-data
```

This puts the app (`org.nx2a.mousepi`) and about 19 GB of data in the device's main storage. For a microSD card, follow [the two-volume install](../../docs/ANDROID_PORT_RECIPE.md#install-and-check-the-profile) after setting `release_dir=../mouse-pi-release` and `package="org.nx2a.mousepi"`, and write `MousePIForHire` in place of `TombRaiderDefinitiveEdition`. The version code is 1 here, and its `prewarm` check does not apply.

Keep a copy of `~/Library/Application Support/nx2android/signing-key.json`, which the build makes. Android only updates an app signed with the same key, and removing the app to get past that deletes its saves.

## Playing

- Leave **Settings → Graphics → Graphics Preset** on Performance. The other presets run at lower frame rates.
- The app's own menu has 27 cheats, all off at first. The [cheat list](../../games/040094B02455C000/README.md#cheats) says which ones act only when you close the pause notebook.
- Most levels hold 59-60 FPS. The swamp level does not: about 57 FPS in its fights and 46 at its opening view.

## Tested so far

The tests below ran with the shader file of commit `ad25aa71`. On 2027-01-01 the Y700 got the new `shaders.dmsv` of this page: the game started and showed its privacy notice at 60 FPS; no level has been played with it. Only 3 of the 51,421 shaders changed, all to correct how they read neighbouring texture points on Adreno chips.

On 2026-12-26 the app of this recipe ran on a Lenovo Legion Y700 TB323FU (Adreno 840, Android 16) in its default Balance mode: five level changes and two fights of 20 seconds, at 60.0 FPS in the opera and 58.1 FPS on the steamboat. Its shaders, program files and cheats are the same as in the build that the profile's level table was measured with. For these runs the app was packed under a test name, `org.nx2a.mousepi.test`.

Not tested: a full playthrough, `porter install` with this data pack, building on Windows or Linux, and any other device.
