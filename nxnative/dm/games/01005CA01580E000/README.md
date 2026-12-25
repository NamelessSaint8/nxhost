# Persona 5 Royal (`01005CA01580E000`)

Update 1.0.2 (`v65536`) over the base game, SDK 13.3.2. Atlus GFD / Needle on NVN, with CRI middleware. Modules `main`, `subsdk0` (NintendoSDK_movie) and `sdk`.

**Current:** opening casino gameplay tested on Mac with the complete shader library. The unsigned 1.0.2 IPA is built (15,969,549,546 bytes, about 14.9 GiB). iOS and later battles have not been tested.
**Android:** on the Y700 the opening plays at 60 fps with the whole casino hall drawn, through the first fight and into the backstage rooms after it (2026-12-25, [below](#android-retest-2026-12-25)). Later battles, save/load and the Mac on the current chain are still open.

## What it needs

| Setting | Where | Why |
|---|---|---|
| `mem_reserve 0x100000000`, `mem_alias 0x10000000`, `mem_stack 0x10000000`, `app_pool 0xCD500000` | [`game.tsv`](game.tsv) | the NPDM declares no system resource; the game sets a heap in the existing 4 GB layout |
| `mem_used 0x4c00000` | `game.tsv` | the rewritten modules require 76 MB, exceeding the default 64 MB deducted from the pool |
| `pad_layout full` | `game.tsv` | movement and camera use both sticks |

## Rendering

- **Resolved:** the first boot trapped in `SetupSurfaceInfoMemoryInside`, at `main+0x1028fbc`, asserting `ctx.memorySize <= localmemsetupinfo.memorySize`. A 16x16 RGBA8 texture with flags `0x44` (`IMAGE | LINEAR_RENDER_TARGET`) and stride 128 received only 1 KB from the host; the game independently calculated 2 KB. The general fix is linked below. No executable cut is needed.

- **Resolved:** the casino clears only alpha on a 1920x1080 RGBA8 texture (`mask 0x8`). The general partial-channel texture clear implementation preserves RGB and supports explicit regions; no game-specific override is needed.

## Files and builds

- `CPK/ALL_USEU.CPK` contains 94,631 files, 74,521 CRILAYLA-compressed; `CPK/PATCH1.CPK` contains one USM movie. The host reads the archives through the game's own CRI file system.
- The available release supports English, French, German, Spanish and Italian language codes. The build defaults to American English.
- Only the merged update is extracted and registered. Fixed addresses in this note refer to `main` build `d4b150b29a931cd381e2a30318fc299f`.

## Shaders

- **Resolved:** the initial split found no shaders. NEEDLE `HNSHV002` containers hold 228 shader records in `main` and 30,418 in nine GSC files inside `ALL_USEU.CPK`. The descriptor-based reader extracts 30,646 unique keys: 29,526 pixel, 1,114 vertex and 6 compute, with 3,342 single-stage cover pairs.
- All 13 shader control/code pairs captured during startup match the extracted package bytes and keys (8 from `main`, 5 from GSC files).
- **Resolved:** all 30,646 keys translated successfully for both Mac and iOS, producing 27,501 variants. The full libraries use chain `dec5ee141a9f` and profile-input stamp `f53e8a12f4ad`; there are no unfillable driver reads or undecoded bindings. Final Mac gameplay validation loaded this full stamped library on base `7a3b958`. The port was subsequently integrated onto `c3a0880`, whose upstream image-atomic changes advance the chain to `467efdfd0b62`; the affected Metal regression tests were rebuilt and passed there, but a full game shader rebuild and gameplay replay on that chain have not been performed. The existing IPA remains the validated earlier-chain build.

## Testing and running

On 2026-10-25, update 1.0.2 was tested on an M4 Pro Mac with Metal API validation enabled. Boot, startup movies, title and language menus, opening dialogue, and casino gameplay rendered. Movement, camera control and the first two platform jumps were exercised. The full-library run exceeded 35 minutes without a crash, missing shader or Metal validation error. Recent casino frame-time windows measured p50 33.33 ms and p95 33.36 ms (about 30 fps); occasional longer frames occurred during the run. Resident memory was about 1.9 GB and GPU allocations about 1.75 GB. This is an opening-sequence check, not a full playthrough.

Build with `scripts/build_ipa_from_nsp.py` pointed at the NSP folder and the local keys file. The output is `Persona5Royal.ipa`; it contains no code signature or provisioning profile. For Mac testing use the generated `<title ID>_build/tools/dmhost` and `patched_v65536`, with `DM_ROOT` set to the build directory, `DM_ROMFS` to `extract/v65536/RomFS`, `DM_MSL_DIR` to `shader/cache`, and `DM_FONT_DIR` to `font`. Set `DM_NVN_SHMAP` to this profile's `shader_map.tsv`, `DM_LANG=en-US`, and writable `DM_SAVE` / `DM_TEMP` directories under the NSP folder. See the [control-file recipe](../../../docs/agents/05-debugging.md) for `DM_CTL`.

Choose offline mode at the network prompt, then New Game and English voices. Advance the opening dialogue; Plus shows and confirms movie skipping. In the casino, the left stick moves, the right stick controls the camera, and A jumps at marked platform edges.

## Found on this game

- [Linear render-target storage without the LINEAR flag](../../../docs/reference/nvn-objects.md#linear-render-target-storage-without-the-linear-flag): sizing, row pitch and deswizzle eligibility must all recognize `LINEAR_RENDER_TARGET` independently.
- [Needle shader containers in main and GFD archives](../../../docs/reference/shaders.md#needle-shader-containers-in-main-and-gfd-archives): descriptor-based extraction of NVN control/code sections.

- [Texture clears with partial channel masks or regions](../../../docs/reference/rendering.md#texture-clears-with-partial-channel-masks-or-regions): a load/store draw applies the requested write mask and rectangle.

## Android (2026-11-18)

The Android row ([`android.tsv`](android.tsv), `status wip`) was written on 2026-11-18 and the port built with it: `python -m porter port <folder> --platform android`. The extraction matched the registered build (`main` `d4b150b2…`, `subsdk0` `a8cb9780…`, `sdk` `357efc19…`), so nothing was derived. Chain `8d58a1fdc9dd`.

| | |
|---|---|
| shader split | **30,646 shaders**, the profile's own count (2:32; the tables were rewritten, not re-derived) |
| Vulkan bundle | **30,646 of 30,646 translated**, no failures, 469 MB |
| host / APK / data pack | 2.7 MB / 2.9 MB / 14.7 GB (one 15.2 GB `RomFS.img`) |
| device install | 8:28 push to `org.nx2a.p5r` on the Y700 (`HA2M2W71`) |

Measured while playing (2026-11-18, window around present 7,800):

| | |
|---|---|
| boot | `>>> nnMain`, `[mem] heap 3.13 GB (heap region 3.25 GB)`, RomFS image mounted, Adreno 840 / Vulkan 1.4 / BC yes |
| frame rate | **30 fps, the game's own cap**: frame time p50 33.33 / p95 33.60 ms, on-screen p99 33.34 ms, dropped 0–1 per 300 frames |
| GPU | p50 **17.85** / p95 20.13 ms — about 54 % of the 33.33 ms budget |
| CPU replay | **9.11 ms** a frame: 1,135 draws, descriptor sets 2.35 ms, pipeline keys 1.05 ms, queue submit 0.24 ms |
| draws | 3,848,400 in 7,799 presents, **skipped (no program 0, no target 0, no pipeline 0)**; 104,304 compute dispatches, 454 pipelines |
| descriptors | 1,555,197 sets reused, 713,247 new over the run (hashing 0.29 ms a frame) |
| memory | Vulkan live 1.88 GB (zero-copy, inside the guest heap); process **PSS 2.53 GiB**, RSS 2.64 GiB |

- **The one `[RED]` line is the known one:** `SetRenderEnableConditional: the host draws anyway for now`, the same unvalidated conditional rendering the Mac run reports ([Open](#open)). Nothing failed to load, draw or dispatch.
- **`[movie]` is never called, even with `DM_MOVIE_TRACE=1`.** The title's videos go through CRI's own player in guest code rather than the SDK codec HLE, so the host's movie path is not on this title's route; boot, the Thieves' Guild prompt and the transition past the P-Studio logo all happen with zero movie-HLE calls.
- **Textures are drawn with something other than their storage, and it is not yet attributed.** The per-window `packaged textures` counters are **not measurements on Android** (`mtl_pkg_stats: not implemented on the Android backend`), so their `first uploads 0` and `re-uploads 0` say nothing. Seen in play: pop as an area appears, and a **black attack screen** with its UI drawn over it (2026-11-18). The instrument for this class is [`DM_VK_TEXLOG`](../../android/gfx_vk_tex.c), which answered the same question for Persona 4 Golden's blocks of colour by naming how each image was filled (`lin-copy`, `pkg-block`, or `lin-declined`/`no-layout`/`no-memory` for an image nothing filled) with hashes of the guest bytes and of the texels the GPU gets.
- **The 2D dialogue bustups upload through one reused staging block.** A `DM_VK_TEXLOG=5000` run into the casino prologue (2026-11-19) logged **438 `wrote-b2t` copies and 0 packaged uploads**: every compressed texture (BC1 `0x42`, BC2 `0x43`, BC3 `0x44`, BC7 `0x4d`) arrives through `nvngfxCommandCopyBufferToTexture`, and the bustups and the overlays drawn over them all read from the same three blocks (`0x…c67000` for the 768×768 BC7 bustups and their 128×80 overlays, two more for the casino's 3D textures). Each of those images was created once and filled once — no eviction and no re-upload appears for the serials that draw black — so the black is the copy's content, not a lost image. The class and its fix are [a buffer → texture copy read at execution](../../../docs/reference/rendering.md#a-buffer--texture-copy-reads-its-source-when-the-copy-runs-not-when-it-was-recorded); `DM_VK_B2T_SNAP=1` is armed for the bustup A/B, which is still the open check.
- `DM_CTL` is unset in a release build (`front_android.c`), so the live instruments can only be armed from `env.txt` at launch; `porter port --debug` builds a host that also takes live control lines.
- **The casino hall beyond the opening's pillars drew black, and Joker stood on an invisible chandelier** (2026-11-21). Fixed: the game itself left those objects out ([2026-12-25](#android-retest-2026-12-25)).
- The opening's dialogue bustups ("Boyish Voice", "Girl's Voice") are dark silhouettes with the switch on as well; the speakers are unnamed at that point, so this is probably the game's own look (not yet checked against a Switch capture).
- `porter triage` cannot boot this title: it looks for an experimental profile under `<build>/profile/<id>` and a repository profile has none. The boot above was started with `am start -n org.nx2a.p5r/android.app.NativeActivity` and read from `log.txt` in the app's files folder.

## Android retest (2026-12-04)

On the Lenovo Legion Y700 TB323FU, 1.0.2 loaded all 30,646 Vulkan shaders with the December 4 test host on chain `8eaaffb6eb47`. That host drew the casino hall and chandelier during gameplay with `DM_VK_B2T_SNAP=1`. The baseline run opened the in-game menu and completed the first two jumps.

The Vulkan backend had a separate texture-clear bug. It cleared RGBA when the game requested an alpha-only clear. Nine pixel readback cases passed on Adreno 840 with validation enabled in both Vulkan rendering modes. See [Texture clears with partial channel masks or regions](../../../docs/reference/rendering.md#texture-clears-with-partial-channel-masks-or-regions).

The patched build logged an alpha-only clear of the casino's 1920×1080 RGBA8 texture. It reached and won the Sacrificial Pyrekeeper fight. The arena, both characters, the melee attack and the Eigaon cut-in and damage effect were visible. Steady 300-frame windows ran at about 30 fps, with median frame times of 33.33–33.34 ms. The test app loaded its system data after an APK update. Gameplay save/load and later battles remain open.

The release APK updated `org.nx2a.p5r` in place. The tablet reported the package and private save path on adopted microSD. The release boot mounted RomFS and loaded its shader bundle from portable microSD, which also held the runtime log.

### Android victory transition

The 1.0.2 profile preloads `BP01.AWB`, `BE_04_B.AWB`, and `BES_VICTORY_CAPTURE.BCD`. The three ranges total about 1.9 MiB. During the earlier uncached runs, portable microSD took up to 922 ms for a battle voice read and 885 ms for the 347-byte victory script. [RomFS reads on portable storage](../../../docs/reference/packing.md#small-romfs-reads-can-stall-on-portable-storage)

On December 4, 2026, the installed release used adaptive 60 FPS in docked mode on the Legion Y700 TB323FU with Adreno 840. Each 15-second SurfaceFlinger capture started just before the final blow in the first casino fight. The captures ended on the post-victory dialogue.

| Game Assistant mode | Displayed FPS, runs 1 and 2 | Longest displayed gap, runs 1 and 2 |
|---|---:|---:|
| Balance | 60.00 / 59.76 | 16.67 / 66.67 ms |
| Performance | 59.90 / 60.00 | 33.34 / 16.67 ms |

The 99th-percentile interval was 16.67 ms in all four runs. In the 66.67 ms gap, the main and resource threads woke one another 756 times. The measurements cover the first casino victory. Later fights and save/load remain open.

On a clean rebuild, the profile preloaded all three RomFS ranges and completed the melee and Persona attacks through the victory dialogue. With the default renderer and Game Assistant in Performance Mode, the named benchmark recorded 900 displayed frames at 60.00 FPS. The longest gap and 99th-percentile interval were both 16.67 ms. A separate run with Vulkan dynamic rendering enabled recorded the same figures to two decimal places.

Part of the hall and the chandelier rendered dark in the opening shot in both clean runs. The December 4 test host rendered both with the same rebuilt data pack: it held the linear writeback that entered the repository a day later ([2026-12-25](#android-retest-2026-12-25)).

#### Reproduce the casino victory benchmark

Build from your base game and 1.0.2 update dumps. The benchmark selects `v65536`, and the data pack defaults to English, docked mode, adaptive 60 FPS and the FPS counter.

```sh
python -m porter port "$GAME_FOLDER" -k "$PROD_KEYS" --benchmark casino-victory -o "$OUTPUT_FOLDER"
```

On the Y700, place the APK and private data on adopted microSD and the unpacked data pack on portable microSD. Check the mounted volumes with `adb shell sm list-volumes all`, the APK with `adb shell pm path org.nx2a.p5r`, and the paths reported at the start of `log.txt`. Copy the pack into the portable volume’s `Android/data/org.nx2a.p5r/files` directory, with `nx2a-data.json` copied last. For an existing install, choose **Resolution** for docked mode and enable **60 FPS** and **Show FPS** in the app menu. The runtime log should report three preloaded RomFS ranges.

1. In Lenovo Game Assistant, swipe inward from the left-edge handle and select **Performance Mode**. Run the same capture in **Balance Mode** for comparison. Restore your preferred Game Assistant mode afterward.
2. Choose offline play, start a New Game with English voices and advance to the casino. Use Plus to skip the opening movies and guard cutscene. Follow the only route across the chandelier and casino sign to the Sacrificial Pyrekeeper fight.
3. Use a melee attack, then select **Persona → Eigaon** and confirm. Wait for the next command menu with the enemy low on health.
4. Run the command below. Press Enter at the cue, wait about one second and use **Attack** to finish the fight. Leave the post-victory dialogue on screen through the end of the capture. Repeat from a fresh app launch with the same settings.

```sh
python devtools/frame_pacing.py --profile 01005CA01580E000 --benchmark casino-victory --samples "$RESULTS/casino-victory.tsv"
```

Use a results folder on the portable microSD for on-device captures. Compare `max_ms` and `p99_ms` as well as `displayed_fps`. At 60 FPS, two frame intervals are about 33.34 ms.

## Android retest (2026-12-25)

A debug build of `2646170e` with the AudioOut delay fix ([the smoothing ring](../../../docs/reference/audio.md#the-pcm-smoothing-ring-let-the-guest-run-400-ms-ahead)) ran on the Legion Y700 TB323FU in Balance Mode, docked, at the 60 fps setting.

**The dark hall was the game's own culling.** The game draws a six-level depth pyramid (R32F, 720×405 down to 23×13) into CPU-visible linear targets and reads it on the CPU to leave out hidden objects. The older host kept those pixels in a Vulkan image, so the game read depths that were never written and left out about 700 draws a frame. [Linear writeback](../../../docs/reference/rendering.md#writeback-for-cpu-visible-linear-render-targets) (`d2fdbcc6`, on by default) gives them back.

| `DM_VK_LINEAR_WRITEBACK`, same opening shot | Hall | Draws a frame |
|---|---|---:|
| `0` from launch | black | 1,183–1,184 |
| `1`, switched live | whole hall within 1 s | 1,866–1,881 |
| `0` again, camera still | stays: the memory still holds good depths | 1,828–1,878 |
| default, separate launch | whole hall | 1,884–1,885 |

So a test that switches the writeback off late proves nothing; set it before launch.

The default run went on through the first fight (melee and Eigaon) to the balcony, the backstage storage rooms, two doors, a stairwell and the guard scene behind the window. All of it drew.

| Place | Displayed | Longest gap | GPU busy |
|---|---:|---:|---:|
| balcony, 15 s | 60.00 fps | 16.67 ms | 68 % |
| one storage room, camera still, 12 s | 60.00 fps | 16.67 ms | 71 % |

From the casino through the fight 41 of 34,493 frames were dropped, after it 10 of 15,897. The process held 2.6 GiB PSS.

Sound, with the smoothing ring at its 80 ms: one gap in 35 minutes over four launches, 485 ms long, as a new voice line started in the opening shot. The picture held 60 fps and CRI logged `Output buffer underrun`, so the game itself had stopped supplying sound. The same spot stayed clean in the two launches after it, one of them with four voice lines each left waiting for a minute first, and neither logged a RomFS read over 50 ms. The cause is not known; December's logs show such gaps with the longer ring too.

## Open

- Test later battles, story scenes and save/load over a longer playthrough.
- Android: the one 485 ms sound gap of 2026-12-25. If it comes back, start with `DM_FS_SLOW_MS=50 DM_AUDIO_LOG=1` and look for a slow read just before CRI's message.
- `SetRenderEnableConditional` still reports that the host draws unconditionally. No visual failure was identified in the tested opening; conditional rendering remains unvalidated.
- Android: compare named dialogue portraits with `DM_VK_B2T_SNAP` off and on. In the retest with snapshots on, the prologue's unnamed portraits had dark shading with visible eyes and edge detail.
- Android: make `porter triage` find a repository profile, so this title's bring-up loop is one command.
