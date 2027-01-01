# nxhost

Port your own Nintendo Switch games to Android or macOS, natively: the game's own arm64 code runs on the device or the Mac, with the Switch's system services stood in for by a host and NVN graphics replayed on Vulkan (Android) or Metal (macOS). Pick the game's folder, click **Port**, and get an APK plus the game's data, installed on your device if you like. Bring your own game files and keys; nothing from any game is in this repository.

This is the Android port of [nxnative](https://github.com/seedds/nxnative), which does the same on iPhone and iPad. How it is put together: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Games

Each game is a profile in `games/<title ID>/` with an `android.tsv`. Which games play: [docs/PORT_STATUS.md](docs/PORT_STATUS.md); what a finished port must do: [docs/PORT_STANDARDS.md](docs/PORT_STANDARDS.md), with an [assessment of every game](docs/PORT_ASSESSMENT.md); which ones each release has been checked to port: [docs/RELEASE_CHECK.md](docs/RELEASE_CHECK.md). The device's GPU must read BC-compressed textures (Adreno, Xclipse; not Mali or PowerVR).

Switch 1 games only: a Switch 2 title is refused by name (its program id starts `0400`). [docs/SWITCH2.md](docs/SWITCH2.md) has what porting one would need, measured on Mario Kart World: its 11,603 shaders split and 11,577 build, the rest being task/mesh programs this host cannot dispatch; the NVN2 command stream and services would be the work.

## For players: port a game without programming

The **nxhost** desktop app has a first-run wizard. Choose the bundle for your computer. [nxhost Releases](https://github.com/NamelessSaint8/nxhost/releases)

| Your computer | Download | Start the app |
|---|---|---|
| Windows x64 | `windows-x64.zip` | Unzip and open **nxhost.exe**. |
| Apple Silicon Mac | `macos-arm64.dmg` | Open the DMG and drag **nxhost** to **Applications**. |
| Linux x64 or arm64 | `linux-x64.tar.gz` or `linux-arm64.tar.gz` | Unpack and open **nxhost**. The wizard can add it to the app menu. |

To run the source version, follow [repository setup](#setup-from-the-repository) with Python 3.12 or later, then run `python -m gui`.

1. In **Setup**, click **Download missing tools** and choose your **prod.keys**. The wizard walks you through setup on first launch.
2. In **Port**, choose your game folder and where you want to play. Select a **Game version** to use a specific update. The app remembers where you build.
3. For Android, connect your device with USB debugging on, tick **Install on the device when done**, and click **Build and install**. Tap the game's icon after installation. For a Mac build, click **Open game** when it finishes.

The step-by-step guide is [packaging/INSTALL.md](packaging/INSTALL.md). You need your own game files and `prod.keys`, dumped from your own Switch; the tool never ships or downloads either. NSZ files must be decompressed to NSP first.

For a tested build, select the title on **Games** and click **Use build recipe…**. The recipe selects the update and build options after you choose your dump folder. [Android recipe catalog and verification](docs/ANDROID_PORT_RECIPE.md#build-a-recipe-from-your-own-dump)

For games with a benchmark profile, choose **Run benchmark** on the Port tab to see the scene and capture a report. The [Android reproduction recipe](docs/ANDROID_PORT_RECIPE.md) documents the Tomb Raider reference build and settings.

## Setup from the repository

Install [Python](https://www.python.org) 3.11 or later for the CLI, 3.12 or later for the GUI, and `python -m pip install -r requirements.txt` (a hashed lock generated from `requirements.in`, so pip checks every hash), then `python -m porter tools --download` (or install them yourself):
- [Android NDK r27c](https://developer.android.com/ndk/downloads) (only the NDK: no Android Studio, SDK or JDK)
- [.NET SDK 10](https://dotnet.microsoft.com/download)
- Android [platform-tools](https://developer.android.com/tools/releases/platform-tools) (adb), to install from the tool
- your own `prod.keys`, dumped from your Switch

## Port a game

The app:

```
python -m gui
```

Check the **Setup** tab, choose the game's folder (the base game NSP or XCI, its update and DLC) on the **Port** tab, and click **Port**.

Or the command line:

```
python -m porter doctor
python -m porter port "D:\Games\NEO" -k "D:\keys\prod.keys" --install
```

The APK (`NeoTheWorldEndsWithYou.apk`) and the data pack (`NeoTheWorldEndsWithYou-data/`) appear in the game folder (`-o` picks another). The first port takes a while (extraction, rewriting the game's code, translating its shaders); later ones reuse what has not changed. `python -m porter -h` lists the commands.

On a Mac with Apple silicon, `python -m porter port "…" --platform mac-app` makes a double-clickable `<App>.app` from the same game folder instead, with Xcode's toolchain and no Android NDK: ad-hoc signed, so it runs on the Mac that built it (docs/ARCHITECTURE.md, "The Mac app").

### Cheats on Android

To preload Atmosphère cheats, put the build's `.txt` file in `cheats/` inside the game folder before porting. Name it with the first 16 hexadecimal digits of the main executable's build ID, for example `cheats/1234567890abcdef.txt`. The Android data pack includes that file and its matching `.meta.tsv`, if present.

Open **Pause → Cheats** in the app and tap a cheat to toggle it. With a controller, hold Select and Start together (− and +) to open Pause; the Mode button and Back open it too. Select a row with the D-pad or the left stick, confirm with the right face button, and go back with the bottom face button. Use left/right or the shoulder buttons to change pages. The host remembers choices per build. Turning a cheat off stops repeated writes and runs its paired restore code when supplied. If Android ends the app while cheats are on, choose **Restore saved cheats** to reapply them on the next launch.

## Layout

| Folder | What is in it |
|---|---|
| `gui/` | The desktop app (`python -m gui`). |
| `porter/` | The port pipeline (`python -m porter`). The app runs it; it also works alone. |
| `engine/` | What runs on the device: the Switch system services (`host/`), graphics (`gfx/`), and the Android, iPhone and Mac sides. |
| `games/` | One folder per game, named by title ID. |
| `porttools/` | The tools a port runs for you: extraction, the code rewriter, the shader tools. |
| `devtools/` | The tools you run by hand: bringing up a game on a device, measuring, checking, making documentation pages. `devtools/device.json` names the device: `{"serial": "...", "package": "..."}`. |
| `recipes/` | Step-by-step rebuilds of single games. |
| `packaging/` | The player's bundle (`python packaging/build_bundle.py`). |
| `tests/` | The tests. The engine's own are beside it (`engine/*/tests/`) and in `porttools/tests/`. |
| `docs/` | How things work; `docs/engine/` is about the engine. |
| `probes/`, `RESEARCH.md` | The feasibility study and the first experiments on a device. |

## Building the bundle

```
python -m pip install -r requirements.txt -r requirements-build.txt
python packaging/build_bootloader.py      (Windows only)
python packaging/build_bundle.py
```

On Windows, `build_bootloader.py` compiles PyInstaller's launcher on this PC (it needs the Microsoft C++ Build Tools), because a few antivirus engines flag the prebuilt one every PyInstaller app shares. Run it again after installing or upgrading PyInstaller. macOS and Linux use PyInstaller's own launcher.

`build_bundle.py` builds for the host it runs on: `dist/nxhost-<version>-<os>-<arch>.<zip|dmg|tar.gz>` (`windows-x64.zip`, `macos-arm64.dmg` holding `nxhost.app`, `linux-x64.tar.gz`, `linux-arm64.tar.gz`), with the app, the committed `engine/`, `games/` and `porttools/`, and the install guide; no toolchains, keys or game files. `python packaging/smoke_bundle.py <archive or bundle folder>` checks it from a read-only copy.

## Tests

```
python -m unittest discover tests
```

## Commit messages

[Conventional Commits 1.0.0](https://www.conventionalcommits.org/en/v1.0.0/), with commitlint's `config-conventional` types and limits:

```
<type>[(<scope>)][!]: <description>

[body, after one blank line]

[footers: Co-Authored-By: …, BREAKING CHANGE: <what breaks>]
```

- type: `feat`, `fix`, `perf`, `refactor`, `docs`, `test`, `build`, `ci`, `chore`, `style` or `revert`, lower case.
- scope: optional and free, the part touched: `vk`, `android`, `porter`, `gui`, `profile`, `status`, `release`…
- description: no full stop at the end; it may start with a capital (game and API names). Header, body and footer lines at most 100 characters (a lone URL may run longer).
- `!` before the `:` or a `BREAKING CHANGE:` footer marks a breaking change.

```
fix(vk): a transfer read where a run of rasterizer-discard draws ends (XC3 grass flicker)
feat(profile): Tales of Eternia Remastered playable on update 2.0.0 (v65536)
docs(status): bundle 8372959 ported Tales of Eternia Remastered from scratch
chore(release): version 0.1.1
```

`.githooks/commit-msg` refuses other messages (merges, reverts and `fixup!` commits from git pass). Turn it on once per clone:

```
python devtools/hooks.py
```

It sets `core.hooksPath` to `.githooks` for this clone.

The commits before 2026-10-28 predate the rule.

## Taking work from nxnative

The engine and many of the game profiles started as a copy of [nxnative](https://github.com/seedds/nxnative). The two projects are no longer merged. What still comes from there is game profiles and large tool updates, such as Switch 2 support:

```
python devtools/from_nxnative.py game <title ID>
python devtools/from_nxnative.py pick <commit>
```

`game` copies one game's folder. `pick` applies one commit, with its paths changed to the folders used here. Neither commits anything.

## License

MIT. `engine/LICENSE` is nxnative's license, and it covers the code taken from nxnative wherever it is now: `engine/`, `games/`, `porttools/`, `devtools/` and `docs/engine/`. Third-party code keeps its own license.
