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
the speaker, 0.4 s; [the smoothing ring](../../../docs/reference/audio.md#the-pcm-smoothing-ring-let-the-guest-run-400-ms-ahead)
now stops at 80 ms. With that change the same movie ran about 15 blocks ahead,
0.07 s, still with no underrun (one cold launch, 39 s). On the same build two saves
loaded at 60 fps, and one of them stood in a room for 26 minutes with no underrun.
Sound in other places and in battles is not measured.

