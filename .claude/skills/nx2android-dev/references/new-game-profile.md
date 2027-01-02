# Adding a game profile

A profile is data only: `games/<base game's title ID>/` with upstream's `game.tsv` and shader tables (`shader_map.tsv` + `.conflicts.tsv`, `shader_facts.tsv`, `shader_pairs.tsv`, `pso_manifest.tsv`, `bf_want.tsv`), an optional `patches.py`, and nx2android's `android.tsv`. Upstream's key reference is `games/README.md`; Android keys are in docs/ARCHITECTURE.md "Game profiles on Android". Viractal (`0100FD501F95A000`) was brought up this way and is the worked example.

## 0. Can it be ported at all?

Run `python -m porter inspect "<game folder>"`. The port refuses:
- a game whose `main` renders with Vulkan or OpenGL (the Android host replays NVN only);
- one whose shaders need a step upstream runs by booting the game on a Mac (GLSLC capture, Unreal / Oodle decoding).
NSZ files must be decompressed to NSP first. The game folder for development work is `.gamedump/<App>/` in the repository (git-ignored; `<App>` is the APK's name, e.g. `HadesII`): decompress NSZ there (`nsz --keys <prod.keys> -D -o .gamedump/<App> <file>.nsz`), hard-link NSPs that came as NSP (`ln`, no copy), and never write into the downloaded game's folder. The port's `_build`/`_survey` folders, APK and data pack then land there too. If the game has an iOS profile in `games/` (52 do), its constants are already proven: start from it.

## 1. Experimental port

```
python -m porter port "<game folder>" --experimental --debug -k <prod.keys>
```

- No profile: upstream's survey writes `<game folder>/<id>_survey/survey.md` (modules, build IDs, SDK, engine markers, RomFS containers, rewrite-site census, imports vs host hooks) and a provisional profile guessed from the files.
- iOS-only profile: it is copied.
- Either way the profile lands in `<game folder>/<id>_build/profile/<id>/` with an `android.tsv` of status `experimental`, found by every tool through `DM_GAMES_DIR`. Nothing in the repository changes yet.
- Read survey.md before going further, and the stage logs in `<id>_build/logs/` when a stage fails.

Then install it under a test package (ask the user first) and follow [device-loop.md](device-loop.md):

```
python -m porter port "<game folder>" --experimental --debug --install --package org.nx2a.<short>.test --device <serial>
```

## 2. Bring it up

Iterate: read `log.txt`, find the first `[RED]` line or crash, fix, port again (only changed stages rerun). Typical first failures and where they are fixed:

| Symptom | Where |
|---|---|
| A stub named in a `[RED]` line (an SDK / NVN function the host lacks) | Implement it in the core by its semantics (`engine/host/hle_*.c`, `engine/gfx/nvn/hle_nvn.c`) — see [core-changes.md](core-changes.md) |
| `program shader … is not in the bundle` / shaders failing to translate | The shader split's readers (`porttools/shaders/shader_split.py`, `unityfs.py` …) or the translator (`porttools/shaders/dmsh_xlate`, `engine/third_party/ryujinx`) |
| Wrong rendering | The Vulkan backend `engine/android/gfx_vk_*.c`; diagnostics in [device-loop.md](device-loop.md) |
| Crash in the game's own code on one build | Upstream's bring-up catalogue `docs/engine/agents/03-bringup.md`; a per-build cut in the profile's `patches.py` only when no general rule fits |
| Memory / address-space layout | `game.tsv` keys (upstream README), checked against the survey |

Upstream's agent guide (`docs/engine/agents/`: 01-extract, 02-survey, 03-bringup, 04-graphics, 05-debugging) is written for the Mac host but its failure catalogue and survey method apply; the Mac-only steps (lldb, the Mac host, Metal) do not run here.

Play past the title into real gameplay before calling it more than `boots`: Viractal's first two "soft-locks" were the game's own responses to wrong inputs, and its name entry needed a core feature (the overlay keyboard).

## 3. Move the profile into the repository

When the game boots on the device:

1. Copy the profile files (not the build folder's other contents) into `games/<id>/`: `game.tsv`, `shader_map.tsv`, `shader_map.tsv.conflicts.tsv`, `shader_facts.tsv`, `shader_pairs.tsv`, `pso_manifest.tsv`, `bf_want.tsv` (and `patches.py` if one was written).
2. Check `game.tsv` by hand against survey.md (the survey's values are guesses where the README says so); scrub any local path from its comments.
3. Write `android.tsv`: a comment header (game, engine, SDK, what was tested on which device and date, known gaps), then rows. Only these keys exist:
   ```
   status       playable | wip | boots | experimental
   tested       <version> <device>
   package      org.nx2a.<name>            (default org.nx2a.t<title id>)
   orientation  landscape | any
   requires     bcn                        (BC textures; the installer checks)
   setting      overlay=1 / rumble=1 / docked=0   (pause-menu defaults → settings.txt)
   env          KEY=VALUE                  (a host switch the game needs → env.txt)
   overlay      <control> <x> <y> [<r>]    (moves one control of engine/android/overlay_default.tsv)
   ```
   `android.tsv` is not part of the shader keys: editing it re-translates nothing.
4. Port again without `--experimental`; it must reuse or rebuild cleanly from the repository profile.

**Shader tables after a reader or translator fix.** For a profile in `games`, the split refuses when the tables it makes differ from the profile's ("the split shader tables differ from game profile …"), so a change that finds more shaders stops the next port. The new tables are left in `<id>_build/shader/pkg.partial/tables/`: diff them against the profile's (more rows, none lost, the shaders that were missing now present), copy the three tables in, port again. Check the same for every other profile the change could touch (port NEO too).

## 4. Playable

[docs/PORT_STANDARDS.md](../../../../docs/PORT_STANDARDS.md) says what `playable` requires and has the checklist: 30 FPS held and 60 as the goal, no hitches, controllers, cheats, the counter, icon and launch screen, saves, and the evidence for each. Update the game's row in [docs/PORT_ASSESSMENT.md](../../../../docs/PORT_ASSESSMENT.md).

- `python porttools/android/standards.py <title ID>` lists what is not proven yet. `wip` needs a row for every must of sections 3 to 7, `playable` every must; the tests refuse the status otherwise.
- `python devtools/standards_check.py <title ID>` on the installed game writes the rows a machine can prove (about 4 minutes, nobody at the device; `--long` for the 10 minutes in the background). `--pacing` and `--session 30` measure while you play. Add the rows a person has to see, hear or hold by hand.

- Play it on the device: title, menus, gameplay, a save, the pause menu, the on-screen gamepad, a controller if the game uses one, text entry if it asks for names, a few minutes of steady frame rate (`[perf]` lines) and no new `[RED]` lines.
- Set `status playable` and `tested <version> <device>`; update the header comment and the games table in docs/PORT_STATUS.md (the game's icon is the build's `<title ID>_build/extract/<version>/icon.jpg`, copied to docs/images/).
- Run `python -m unittest discover tests`; uninstall the test app; commit when asked.
