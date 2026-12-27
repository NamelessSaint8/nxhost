# Stellar Blade Complete Edition on Android

This recipe rebuilds the Android port of version 1.0.0, title `0400341027E14000`, from your own decrypted Switch 2 dump, packed as one `.nup` file, and nothing else. It needs no files captured on a tablet. `porter port` does not read Switch 2 packages, so the recipe has its own script.

## What you need

- the complete 1.0.0 game without updates as a `.nup`, about 26 GB. If your dump is a folder with `base/exefs/` and `base/romfs/`, pack it with the [NUP tools](https://github.com/a55uka/nup): `nup pack <dump folder> "Stellar Blade Complete Edition.nup" --icon <icon.jpg>`. The app needs the icon. Only a ready-made `.nup` was tested here; the script checks the build of each program file before the slow steps, and the table below has the hash of the `RomFS.img` it must make
- an Android 10 or later device with an Adreno or Xclipse GPU
- a Mac. The recipe has only been run on macOS
- Python 3.14 or later, or at least 3.13.4, 3.12.11 or 3.11.13 (older ones lack a security fix and are refused), Android NDK r27c, .NET SDK 10, and `glslang` and `spirv-tools` from Homebrew. The reference build used SPIRV-Tools v2026.5 and glslang 16.7.0. Another SPIRV-Tools version gives different bytes, and v2022.4 failed on 10 of 63 compute shaders tried, so keep the one in the NDK off your `PATH`
- about 50 GB of free space, with the work and release folders on the same drive

A `.nup` holds an already decrypted dump, so the script asks for no keys.

## Build

```sh
git clone --branch feat/android-switch2-perf https://github.com/NamelessSaint8/nxhost.git
cd nxhost
git checkout 601dcb23
python3 -m venv .venv
.venv/bin/python -m pip install --require-hashes -r requirements.txt
.venv/bin/python -m porter tools --download
brew install glslang spirv-tools

bash recipes/stellar-blade/build.sh "/path/to/Stellar Blade Complete Edition.nup" ../stellar-blade-work ../stellar-blade-release
```

The `git checkout` line picks the commit that the hashes below belong to. A later fix in the shader translator changes 34 engine shaders of this game, so newer versions of the branch make a different `shaders.dmsv`; they have not been tried on a tablet with this game.

The work and release folders must be two different, new folders outside the repository. On an Apple M4 Max with 64 GB of memory the whole build took 60 minutes in one run and 67 in another, with other work going on beside it:

| Step | What it does | Time |
|---|---|---|
| 1 | unpack the snapshot, check the program files, write `RomFS.img` | 2 minutes |
| 2 | read the shader archives and make the shader tables | 13 seconds |
| 3 | rewrite the program | 8 to 9 minutes |
| 4 | translate the shaders | 50 to 56 minutes |
| 5 | build the app | 6 seconds |
| 6 | write the settings pak | under a second |
| 7 | put the data pack together | under a second |

If the build stops after step 4, run the same command again: it keeps the finished `shaders.dmsv` in the work folder. Delete that file to translate the shaders again, for example after an update of the repository.

The release folder then holds `StellarBladeCompleteEdition.apk` and `StellarBladeCompleteEdition-data/`.

## Check the result

```sh
cd ../stellar-blade-release/StellarBladeCompleteEdition-data
shasum -a 256 RomFS.img shaders.dmsv mods/*.patched.bin play-settings/SB/Content/Paks/*.pak
```

| File | Bytes | SHA-256 |
|---|---|---|
| `RomFS.img` | 25,604,602,830 | `7963051aac9ad127b536692095b091e02aa4dc8ddc115ee8f87cc74a872c3c94` |
| `shaders.dmsv` | 5,014,113,904 | `0752c7672d1362b1b6c8c5d81e4b12a4078fddc14b2feaa428a8480997ec0ba1` |
| `mods/main.patched.bin` | 236,011,520 | `31a18e19a3f82badfeae3b222d255905b0a0e827aed2477f102e4b148b1cbbe8` |
| `mods/sdk.patched.bin` | 17,938,172 | `2d46dcd4768327760bb448efdae99ea8df285b73996f1ee9837817f691cc55b6` |
| `mods/subsdk2.patched.bin` | 978,440 | `a95516107da1f88b2440920637aa5732403d93a39d28a86ec349fb8d55a5c735` |
| `play-settings/SB/Content/Paks/nx2a-settings_0_P.pak` | 15,194 | `e990b01b003cdcfccbc8687468f0a3306cde7f05f97b148abe78908cdacd5e14` |

| Program file | Build ID |
|---|---|
| `main` | `7dd1a600b0d3d1a623d1f77c44eb8f25` |
| `subsdk2` | `c4bbc9e0ef506043dd933b3c540cafe3` |
| `sdk` | `7a68b13d88183767fb9c7babffe89f3d` |

The shader step ends with `98339 of 98344 shaders`. Five compute shaders cannot be translated yet: `0a4ead0fd9005fca`, `18a45ea2f36497ad`, `5ef07dd7cc2441b1`, `e013213c79675c14` and `e431dd16bc267358`. The `[RED]` lines about them, and the one about 6,333 texture reads of 144 shaders, are expected.

The APK's own hash differs on every computer: it is signed with your key and holds the paths of your folders.

## Install

Turn on USB debugging, connect the device, and run this from the repository folder:

```sh
.venv/bin/python -m porter install ../stellar-blade-release/StellarBladeCompleteEdition-data
```

This puts the app (`org.nx2a.stellarblade.test`) and about 31 GB of data in the device's main storage. For a microSD card, follow [the two-volume install](../../docs/ANDROID_PORT_RECIPE.md#install-and-check-the-profile) after setting `release_dir=../stellar-blade-release` and `package="org.nx2a.stellarblade.test"`, and write `StellarBladeCompleteEdition` in place of `TombRaiderDefinitiveEdition`. The version code is 1 here, and its `prewarm` check does not apply.

Keep a copy of `~/Library/Application Support/nx2android/signing-key.json`, which the build makes. Android only updates an app signed with the same key, and removing the app to get past that deletes its saves.

## The settings pak

`settings_pak.py` writes a 15 KB file from the game's own settings files, and the app reads it on top of the game's data. It changes five things:

| Setting | Value | Why |
|---|---|---|
| in-between pictures (FSR 3 frame generation) | off | every picture shown is a drawn one |
| `r.Tonemapper.Sharpen` | 0.5, in docked mode only | full sharpening makes hair and ground speckle in motion |
| object detail and textures of characters | one to two levels up | the Switch profile loads small textures for them |
| `PresentHangDuration` | 0 | on a first visit the driver can build shaders for more than 20 seconds, and the game's own freeze detector would close it |

The app starts in docked mode. The drawing size there stays the game's own, 50 to 58% of 1920x1080.

## Known limits

Measured on a Lenovo Legion Y700 TB323FU (Snapdragon 8 Elite Gen 5, Adreno 840, Android 16) in its normal Balance mode, on 2026-12-24 and 2026-12-25, with the same settings but an earlier build of the app and the shader file. No other device was tested. The files of this recipe then ran on the same tablet on 2026-12-25: title screen, a loaded save and 2.5 minutes of moving and fighting in the first ruined city, without a crash or a missing shader. Its speed was not measured again.

- **Speed:** 26.4 pictures a second on average over 24 minutes of play, with a limit of 30. 13 of 72 stretches of 20 seconds were under 24, the lowest 16.7. Story scenes run at about 19.5.
- **First visits:** the first time a scene appears, the driver builds its shaders. The longest wait was 25.5 seconds. Later visits do not have that wait.
- **After loading a save:** the picture stutters for about 9 seconds, with a gap of 0.2 seconds in the sound.
- **Graphics chip stops:** the chip stops and restarts for about a third of a second, once in each of two 24-minute sessions with these settings, and once in 3 to 10 minutes in some earlier runs. The app shows the picture before instead of a black one. Several stops within a few seconds can close the game. Recording the screen sets them off far more often.
- **Picture:** thin hair breaks into dots while running, and the glowing emblem on the suit's shoulder is ragged.
- **Tested so far:** from the start of the game to the first ruined city.
- **Missing shader:** one of the five untranslated compute shaders, `e431dd16bc267358`, is asked for in the story scene after the first fight. What it draws is not known.
