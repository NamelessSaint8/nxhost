# Release check

Which games the player's bundle has been checked to port, from the game files to an APK and a data pack, on a Windows PC with nothing from the developer's machine: the bundle unzipped into an empty folder, its own player folder, the tools from its **Download missing tools**, and a game folder holding only the game's NSP files. Which games play is in [PORT_STATUS.md](PORT_STATUS.md).

The fork ships four bundles: Windows x64 (zip), macOS arm64 (DMG, signed and notarized), Linux x64 and Linux arm64 (tar.gz). Each comes from a `fork-release.yml` run (its artifacts for a dispatch run, the draft release for a `v*-ns.*` tag) or from `python packaging/build_bundle.py` on that host. The game ports below are checked on Windows; every host also gets the [host checks](#host-checks).

A release ships when every row of the results below has been ported by the bundle it ships.

## When to run the check again

| What changed | Run the check for |
|---|---|
| A new game profile (`nxnative/dm/games/<title ID>/` only) | that game: add its row |
| A game's profile (its `android.tsv`, `game.tsv`, `patches.py`) | that game |
| The core (`porter/`, `packaging/`, `nxnative/dm/{host,gfx,tools,android,third_party}`, `nxnative/scripts/`), or the NDK or .NET version | every game |
| `gui/` or docs only | nothing (start the app once) |

## How

1. Take the bundle from a `fork-release.yml` run, or build it (`python packaging/build_bundle.py`), and unzip it into an empty folder, say `C:\nx2a-test\nx2android`. On macOS open the DMG and port from the mounted app; on Linux unpack the tarball (`tar xzf`); the steps below are the same with `nx2android` for `nx2android.exe` and `export` for `set`.
2. Once per test folder, with a player folder of its own: `set NX2A_HOME=C:\nx2a-test\home`, then `nx2android.exe -m porter tools --download` and `nx2android.exe -m porter config keys <prod.keys>`.
3. Give each game a folder of hard links to its NSP files (`mklink /H <new> <nsp>`, or `ln` in Git Bash): a port from scratch without copying the game.
4. `python devtools/port_check.py C:\nx2a-test\nx2android <game folder> … --fresh --write` ports each one and puts its row below, replacing that game's earlier row.

## Reproducing a gameplay benchmark

The [Android port recipe and profile template](ANDROID_PORT_RECIPE.md) provides a worked example and a section to copy into a game profile.

Record the tested title ID, update, device, display mode, and storage layout in the game's profile note. Give a build command that works from a clean checkout with the player's own dumps. Put the benchmark's runtime defaults in the profile. Describe how a returning player can verify those settings since an update preserves their pause-menu choices.

Add a `benchmark` row in `android.tsv` with the update, capture duration, and start cue. Show the build and recorder commands in the profile note. Record the scene or replay and cache state. For a cold-cache test, use a fresh package or move `vk_pipelines.bin` and `vk_pipeline_cache.bin` aside while the app is stopped. For a shipped seed, check that the fresh data pack contains it and that the startup log confirms prewarm. For a warm benchmark, describe how to train the caches on the device under test. Record the clean build and on-device results separately.

On 2026-12-01, the three updates in the [profile notes](PORT_STATUS.md#profile-build-and-benchmark-notes) built from fresh game inputs on macOS with NDK r27c. All three shader bundles matched the reference builds byte for byte. Link's Awakening and Resident Evil 4 also reproduced their shipped pipeline seeds.

## Results

The v0.1.0 check (2026-10-27): bundle `7d2b374` ported four games and stopped on NEO, whose committed shader tables lacked the 20 Unity compute shaders the split reads since `386efda`. Bundle `e89aecb` differs from it only in NEO's profile tables and ported NEO. v0.1.0 differs from `e89aecb` only in documents. The v0.1.0 NEO port, installed beside the player's own as `org.nx2a.neo.test`, then played on the Legion Y700: through the DLC gifts and the opening, into free roam at Scramble Crossing with its crowd, at 40-60 fps, with no new `[RED]` lines.

The v0.1.1 check (2026-10-27): bundle `bd68d8b` (v0.1.0-5-gbd68d8b) ported Hades II, the game it adds, from scratch. By the maintainer's choice only the new game was checked for this release: the Vulkan backend changes it brings (`c9c9e38`) were not run through the check for the other five games, whose rows are still from v0.1.0's bundles. v0.1.1 differs from `bd68d8b` only in documents. The release build installed on the Legion Y700 (`org.nx2a.hades2`) was ported from the development checkout at `75a1a18`, the same sources but for the version number, and starts at the title at 60 fps.

The Tales of Eternia Remastered check (2026-10-27): bundle `8372959` (v0.1.1-1-g8372959) ported it, the game it adds, from scratch. The same commit makes AAudio call back every 5 ms for every game (`audiotoolbox_aaudio.c`); the other games' rows are still from earlier bundles, and only Tales of Eternia was played with that change.

The v0.1.2 release (2026-10-28): by the maintainer's choice no bundle was run through the check. The maintainer instead rebuilt every game from the development checkout while testing on 2026-10-28, and these were played on the Legion Y700 that day: NEO, Hades II, Unpacking and Tales of Eternia from a fresh build folder at `21a0d68` (60 fps), Graveyard Keeper 2 at 60 fps (`21a0d68`), Mario vs. Donkey Kong (`d84dca1`). The core changes since v0.1.1 that touch every game were therefore not run through the check: the display-timed presents (`4802f3c`), the frame rate governor (`dba318d`), the node area cut on the sdk build Graveyard Keeper 2, Tales of Eternia and Viractal share (`8056043`), AAudio's 5 ms callbacks (`8372959`), the FPS counter (`27b96fc`), and the porter's Windows fixes (`e490097`, `2ee2723`). Mario vs. Donkey Kong has no row below: no bundle has ported it yet.

<!-- port_check rows -->
| Game | Title ID | Version | Result | Output | Time | Bundle | Date |
|---|---|---|---|---|---|---|---|
| Graveyard Keeper 2 | `0100005027A18000` | 1.0.4 | ported | APK 1 MB, data 1.4 GB, 1 DLC | 4 min (from scratch) | 7d2b374 | 2026-10-27 |
| Hades II | `0100A00019DE0000` | 1.0.141667 | ported | APK 2 MB, data 4.7 GB | 1 min (from scratch) | v0.1.0-5-gbd68d8b | 2026-10-27 |
| NEO: The World Ends with You | `010043B013C5C000` | 1.03 | ported | APK 2 MB, data 6.7 GB, 2 DLC | 3 min (from scratch) | e89aecb | 2026-10-27 |
| Tales of Eternia Remastered | `010006E0230AC000` | 2.0.0 | ported | APK 2 MB, data 5.6 GB | 4 min (from scratch) | v0.1.1-1-g8372959 | 2026-10-27 |
| Unpacking | `0100701015846000` | 2.01 | ported | APK 2 MB, data 1.0 GB | 2 min (from scratch) | 7d2b374 | 2026-10-27 |
| Viractal | `0100FD501F95A000` | 1.4.5 | ported | APK 2 MB, data 2.3 GB | 5 min (from scratch) | 7d2b374 | 2026-10-27 |
| Xenoblade Chronicles 3 | `010074F013262000` | 2.2.0 | ported | APK 2 MB, data 19.2 GB, 4 DLC | 4 min (from scratch) | 7d2b374 | 2026-10-27 |
<!-- /port_check rows -->

## Host checks

What a bundle must do on each host besides porting. CI fills the glibc floor rows (the `glibc floor` lines in a `fork-release.yml` run's summary) and the Linux arm64 community NDK row (its "Community NDK download and probe (linux-arm64)" step); every `fork-release.yml` run also checks, on macOS and both Linux bundles, that the frozen app finds every tool with only `PATH=/usr/bin:/bin` (`smoke_bundle.py`). The others are run by hand on a machine of that host, from the bundle a run produced. A row left at "not run" is still to do.

| Host | Check | Result | Bundle | Date |
|------|-------|--------|--------|------|
| Windows x64 | Unzip on a PC without Python and start `nx2android.exe` (PKG-01) | not run | | |
| macOS 14+ arm64 | The DMG downloaded in a browser opens from Finder, the app dragged to Applications starts with no Gatekeeper warning, and `spctl -a -t open --context context:primary-signature -v` accepts the DMG (PKG-02) | not run | | |
| Linux x64 | Starts under X11 (`QT_QPA_PLATFORM=xcb`) and Wayland (`QT_QPA_PLATFORM=wayland`) with no Fontconfig errors (PKG-03) | not run | | |
| Linux arm64 | Starts under X11 (`QT_QPA_PLATFORM=xcb`) and Wayland (`QT_QPA_PLATFORM=wayland`) with no Fontconfig errors (PKG-04) | not run | | |
| macOS 14+ arm64 | Full port of a playable title from the mounted DMG, then `codesign --verify --deep --strict` on the app still passes (PKG-05) | not run | | |
| Each host | Cancel mid-port leaves no dotnet, MSBuild, clang or shader tool process, and `adb devices` still answers (BRDG-01) | not run | | |
| macOS 14+ arm64 | The app started from Finder (Applications, not a terminal) ports a playable title, and its Setup tab shows every tool (Android NDK, .NET SDK, adb) found by absolute path (TOOL-04, D-19) | not run | | |
| Linux x64 | The app started from its app-menu entry (the wizard's **Add to app menu**), not a terminal, ports a playable title with every tool found by absolute path (TOOL-04, D-20) | not run | | |
| Linux arm64 | The app started from its app-menu entry (the wizard's **Add to app menu**), not a terminal, ports a playable title with every tool found by absolute path (TOOL-04, D-20) | not run | | |
| Linux arm64 | After **Download all missing**, the Android NDK row is green with the note "community r27c build (HomuHomu833) …: not the build the titles were tested with" (TOOL-01; the `fork-release.yml` step "Community NDK download and probe (linux-arm64)" fills this row from CI) | not run | | |
| Each host | A device plugged in with USB debugging not yet allowed shows `unauthorized` with its fix in the wizard's device step, and turns to `device` after **Allow** on the device (DEV-01) | not run | | |
| Linux x64 and arm64 | A device on a machine without Android udev rules shows `no permissions` with the distribution's package command in the wizard's device step, and turns to `device` once it is installed and the device replugged (DEV-01, TOOL-03) | not run | | |
| Ubuntu 22.04 or Debian 12 x64 | With the distribution's adb 29.0.6 (`sudo apt install adb`) and no platform-tools download, a port installs on the device and the adb row's note says it pushes without `-Z` (TOOL-03) | not run | | |
| Before a release | `python devtools/ndk_pin.py` passes: the community NDK asset on GitHub still has the size and sha256 in `porter/pins.py` | not run | | |
| Linux x64 | glibc floor of the bundle, gate 2.35 (CI-04) | 2.35 (libpython3.14, libgcc_s, libcairo, libtcl, libtk) | 9e947b8 | 2026-10-29 |
| Linux arm64 | glibc floor of the bundle, gate 2.39 (CI-04) | 2.38 (the PySide6 Qt libraries, libicu) | 9e947b8 | 2026-10-29 |
