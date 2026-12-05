# nxhost

Port your own Nintendo Switch games to Android or macOS, natively: the game's own arm64 code runs on the device or the Mac, with the Switch's system services stood in for by a host and NVN graphics replayed on Vulkan (Android) or Metal (macOS). Pick the game's folder, click **Port**, and get an APK plus the game's data, installed on your device if you like. Bring your own game files and keys; nothing from any game is in this repository.

This is the Android port of [nxnative](https://github.com/seedds/nxnative), which does the same on iPhone and iPad. How it is put together: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Games

Each game is a profile in `nxnative/dm/games/<title ID>/` with an `android.tsv`. Which games play: [docs/PORT_STATUS.md](docs/PORT_STATUS.md); which ones each release has been checked to port: [docs/RELEASE_CHECK.md](docs/RELEASE_CHECK.md). The device's GPU must read BC-compressed textures (Adreno, Xclipse; not Mali or PowerVR).

Switch 1 games only: a Switch 2 title is refused by name (its program id starts `0400`). [docs/SWITCH2.md](docs/SWITCH2.md) has what porting one would need, measured on Mario Kart World: its 11,603 shaders split and 11,577 build, the rest being task/mesh programs this host cannot dispatch; the NVN2 command stream and services would be the work.

## For players: port a game without programming

1. Download `nx2android-<version>-windows-x64.zip` from [Releases](https://github.com/shirai91/nx2android/releases/latest), unzip it and start **nx2android.exe**.
2. **Setup** tab: click **Download missing tools** (the Android NDK, the .NET SDK and platform-tools, about 1 GB, from Google and Microsoft), then set your **prod.keys**. Every line turns green.
3. **Port** tab: choose the folder with the game's NSP or XCI files (base game, update, DLC) and click **Port**.
4. Tick **Install on the device when done** with the device plugged in and USB debugging on, or copy the APK and the data folder yourself.

The step-by-step guide is [packaging/INSTALL.md](packaging/INSTALL.md). You need your own game files and `prod.keys`, dumped from your own Switch; the tool never ships or downloads either. NSZ files must be decompressed to NSP first.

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

Open **Pause → Cheats** in the app and tap a cheat to toggle it. With a controller, open Pause with the Mode button, select a row with the D-pad, confirm with the right face button, and go back with the bottom face button. Use left/right or the shoulder buttons to change pages. The host remembers choices per build. Turning a cheat off stops repeated writes and runs its paired restore code when supplied. If Android ends the app while cheats are on, choose **Restore saved cheats** to reapply them on the next launch.

## Layout

- `porter/`: the port pipeline (`python -m porter`).
- `gui/`: the desktop app (`python -m gui`).
- `nxnative/`: nxnative, kept as a git subtree of `seedds/nxnative` (squashed), with the Android runtime in `nxnative/dm/android/` and the game profiles in `nxnative/dm/games/`.
- `packaging/`: the player's bundle (`python packaging/build_bundle.py`).
- `devtools/`: scripts for bringing up a game on a connected device (`devtools/device.json` names the device: `{"serial": "...", "package": "..."}`).
- `probes/`, `RESEARCH.md`: the feasibility study and the first on-device probes.
- `.githooks/`: the commit-msg hook (see Commit messages).

## Building the bundle

```
python -m pip install -r requirements.txt -r requirements-build.txt
python packaging/build_bootloader.py      (Windows only)
python packaging/build_bundle.py
```

On Windows, `build_bootloader.py` compiles PyInstaller's launcher on this PC (it needs the Microsoft C++ Build Tools), because a few antivirus engines flag the prebuilt one every PyInstaller app shares. Run it again after installing or upgrading PyInstaller. macOS and Linux use PyInstaller's own launcher.

`build_bundle.py` builds for the host it runs on: `dist/nx2android-<version>-<os>-<arch>.<zip|dmg|tar.gz>` (`windows-x64.zip`, `macos-arm64.dmg` holding `nx2android.app`, `linux-x64.tar.gz`, `linux-arm64.tar.gz`), with the app, the committed `nxnative/` and the install guide; no toolchains, keys or game files. `python packaging/smoke_bundle.py <archive or bundle folder>` checks it from a read-only copy.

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

## Updating nxnative

```
git subtree pull --prefix nxnative https://github.com/seedds/nxnative.git main --squash
```

## License

MIT, as nxnative (see `nxnative/LICENSE`). Third-party code keeps its own license.
