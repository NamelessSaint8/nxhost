# Persona 4 Golden (`010062B01525C000`)

Update 1.0.2 (`v131072`), SDK 14.3.0. Atlus's own engine with CRI middleware
(CRIWARE), on NVN. Modules `main`, `subsdk0` (NintendoSDK_movie) and `sdk`. No
game-specific rewriter cuts or host rules: `main` has 5 rewrite sites and the
standard rewriter covers them.

On the Mac: the opening movie with sound, the title screen and its menu, a new
game through the first in-game notices, and the Velvet Room dialogue scene, at
60 fps (frame time p50 16.66 ms), drawing 243 render passes a frame in the
busiest scene. No `[RED]` line during a run of 9,900 frames. Not tested on the
iPhone: no IPA was built, and the touch layout is untested.

## Build on Android

This rebuilds the Android port from your own game dump and nothing else. It was checked on 2026-12-25 from commit `e148a22b`: a fresh clone, a new Python environment, a new settings folder and only the two game files gave the same data files, byte for byte, as the tested port on the tablet. Only `env.txt` (package name and storage path) and `nx2a-data.json` (package name and build date) differ. A second build with only the tools that `porter tools --download` fetched gave the same files again. The tablet tests ran a debug build with the package `org.nx2a.p4g.test`.

You need:

- the base game and update 1.0.1 (`v65536`) as NSP or XCI files, in a folder of their own. Decompress NSZ and XCZ files first. The tested `main` is build `66b2b6d53549a6364a43f69e282e3882`. The build stops if the folder has no `v65536` update, so update 1.0.2 (`v131072`) alone does not work with the command below. If the `v65536` file holds another build, the log prints a `[RED]` line about a derived profile, and the result is not the tested port.
- your own `prod.keys`
- an Android 10 or later device with an Adreno or Xclipse GPU. Mali and PowerVR do not work, and the installer does not check this
- Python 3.14 or later, or at least 3.13.4, 3.12.11 or 3.11.13 (older ones lack a security fix and are refused), about 25 GB of free space, and a Mac, Windows or Linux computer. The checks ran on an Apple M4 Max with Android NDK 27.2.12479018 and .NET SDK 11.0.101 and 10.0.403

```sh
git clone https://github.com/NamelessSaint8/nxhost.git
cd nxhost
git checkout e148a22b
python3 -m venv .venv
. .venv/bin/activate   # Windows (not tested): use Git Bash, `python` for `python3`, and `. .venv/Scripts/activate`
python -m pip install --require-hashes -r requirements.txt
python -m porter tools --download

game_dir="/path/to/Persona 4 Golden"
python -m porter port "$game_dir" -k "/path/to/prod.keys" -p v65536 -o "$game_dir/Android"
```

`-p v65536` picks update 1.0.1 (`v65536`) even if the folder holds another one. The build took about 3 minutes on the reference Mac and translates all 26 shaders. It writes `Persona4Golden.apk` and `Persona4Golden-data/`. The sound fix `6a890e34` is part of this commit.

Compare the large files with these:

```sh
cd "$game_dir/Android/Persona4Golden-data"
shasum -a 256 RomFS.img shaders.dmsv mods/*.patched.bin
```

| File | Bytes | SHA-256 |
|---|---|---|
| `RomFS.img` | 9,711,752,900 | `409bce9857a5d7a2091fb98d6ebf4e38252a2cd1a08412027b28a5fd5f6a1635` |
| `shaders.dmsv` | 460,460 | `ab8debfcbd536a0e166cb7c31f184a806f348f6d5120c2d1e0b9aa4f48614fd4` |
| `mods/main.patched.bin` | 9,046,336 | `e11e8460ac7a7db7dedca45e987be2a22b0ea2d795062c771ccba67638b76678` |
| `mods/sdk.patched.bin` | 15,136,316 | `8b996f7a7459dd909737346a65965a959873b9f18aaf19c9b88dbf84034fcb6c` |
| `mods/subsdk0.patched.bin` | 7,422,152 | `a9096dc5cb5e9f71c6a8974f71dbcc925747f9929c9d829497e26d84137e0af3` |

The APK's own hash differs on every computer: it is signed with your key and holds the path of your checkout.

### Install

Turn on USB debugging, connect the device, and run this from the repository folder:

```sh
python -m porter install "$game_dir/Android/Persona4Golden-data"
```

This puts the app (`org.nx2a.p4g`) and its data in the device's main storage. For a microSD card, follow [the two-volume install](../../../docs/ANDROID_PORT_RECIPE.md#install-and-check-the-profile) with `release_dir="$game_dir/Android"`, `package="org.nx2a.p4g"` and `Persona4Golden` in place of `TombRaiderDefinitiveEdition`. Expect `versionCode=65537`, and skip its `prewarm` check. Tested on the Y700: the opening movie with sound, two loaded saves and the rooms, street and classroom at 60 fps. A new game, saving, the pause menu, battles, the on-screen gamepad and text entry are not tested.

Keep a copy of `signing-key.json` from your settings folder: `~/Library/Application Support/nx2android` on a Mac, `%APPDATA%\nx2android` on Windows, `~/.config/nx2android` on Linux. Android only updates an app signed with the same key, and removing the app to get past that deletes its saves.

## What it needs

| Setting | Where | Why |
|---|---|---|
| `sys_resource 0x0` | [`game.tsv`](game.tsv) | the NPDM declares 0 MB of system resource: `IsVirtualAddressMemoryEnabled` is false, so `main` maps its own heap and no heap check runs |
| 3.5 GB layout: `mem_reserve 0xe0000000`, `mem_alias 0x10000000`, `mem_stack 0x10000000`, `app_pool 0xCD500000` | `game.tsv` | the provisional layout, which holds through boot and the first scene: `main` carries about 471 MB of bss, counted by the big-module rule |
| `modules main subsdk0 sdk` | `game.tsv` | `main` imports from all three; `subsdk0` is NintendoSDK_movie |
| `shader_groups /sysdat.cpk/=sysdat` | `game.tsv` | every shader is a BNSH entry under `sysdat.cpk` |
| `romfs_marker data.cpk` | `game.tsv` | the RomFS is a root of CPKs |
| `pad_layout full` | `game.tsv` | the game uses the full controller; the touch layout is untested |

## Files

- RomFS: 12 files, 9.04 GB — eleven `.cpk` at the root (`data.cpk` 7.2 GB,
  `data_movie.cpk` 1.4 GB, one per language, and the small `sysdat.cpk` that
  holds the shaders) plus `data_cri/sound/adx2/common.acf`. The packer extracts
  it as a `DMROMFS1` image (`RomFS.img`, 9.7 GB), which the host mounts
  directly.
- `main` is 5.2 MB of text with 471 MB of bss; `subsdk0` supplies the movie
  player and `sdk` the system services.
- The CPKs are decoded by `cpk.py` (CRILAYLA), so the shader split reads them
  like a folder tree.

## Shaders

- 26 shaders in total, 8 vertex and 18 pixel, all BNSH entries under
  `sysdat.cpk/shaders` (`P4G/`, `system/`, `system/posteffect/hdr/`). All
  translate and compile for Mac.
- No shader pairs and no compute shaders, so `shader_pairs.tsv`,
  `pso_pairs.tsv` and `shader_facts.tsv` hold only their headers.
- `pso_manifest.tsv` covers boot, the opening movie, the title screen and a new
  game into the first Velvet Room scene.

## Memory

- Resident memory was 1370 MB with 1672 MB of Metal allocations at the end of a
  long run, after the game had loaded its opening scenes.

## Open

- The memory keys are the provisional ones; they hold through the tested route
  and were not measured further.
- Both the 1.0.1 (`v65536`) and 1.0.2 (`v131072`) builds are registered. Their
  NSO build IDs are identical and their shaders split to identical tables, so
  the update is data-only and one set of constants and tables serves both; the
  base 1.0.0 build is not registered. `shader_versions` names 1.0.1, the dump
  the tables were checked against: a folder holding only 1.0.2 derives a
  profile (the split wants every named version present) whose tables come out
  identical.
- iPhone: not built, not installed, not tested.

## Android

Brought up on a Lenovo Legion Y700 (`TB323FU`, Snapdragon 8 Elite Gen 5,
Adreno 840, Android 16) on 2026-11-03 with the 1.0.1 dump: it boots, the
opening movie plays with sound, and the title screen and its menu draw at
58–60 fps (frame p50 17.09 ms, GPU p50 2.05 ms) with no `[RED]` line. On
2026-11-18 two saves loaded, and the rooms, street and classroom drew without the
rainbow textures. A new game, saving, the pause menu, battles, the gamepad layout
and text entry are not tested yet; the profile's [`android.tsv`](android.tsv) says `boots`
until they are.

Sound in the opening movie, 2026-12-25, cold launches: Android refused the
low-latency stream every time, and the paced feed (`DM_AUDIO_PACE`) still played
200 of 200 blocks a second with no underrun, 3 launches of 3. With
`DM_AUDIO_PACE=0` it was 154, about 23 % silence. The game was 80 blocks ahead of
the speaker, 0.4 s; [the smoothing ring](../../../docs/engine/reference/audio.md#the-pcm-smoothing-ring-let-the-guest-run-400-ms-ahead)
now stops at 80 ms. With that change the same movie ran about 15 blocks ahead,
0.07 s, still with no underrun (one cold launch, 39 s). On the same build two saves
loaded at 60 fps, and one of them stood in a room for 26 minutes with no underrun.
Sound in other places and in battles is not measured.

