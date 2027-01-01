# Ni no Kuni: Wrath of the White Witch on Android

This recipe rebuilds the Android port of version 1.0.2 (title `0100E5600D446000`, update v131072). It is a 32-bit game, which `porter port` does not take, so the recipe has its own script. The [profile](../../games/0100E5600D446000/README.md) has the measured speed and the known limits.

**Your dump alone is not enough.** The game compiles most of its shaders while it runs. The port's `shaders.dmsv` (1.4 MB) was collected over several play sessions, and only a few of its shaders can be read from the dump. Keep that file beside your dump. It holds shaders of the game, so it is not in this repository.

## What you need

- the base game (v0) and the 1.0.2 update (v131072), each as an `.nsp`, and the `prod.keys` of your console
- the `shaders.dmsv` of your earlier build. It is also in the app's data folder on the device
- the tools listed in the [Valkyria Chronicles recipe](../valkyria-chronicles/README.md#what-you-need), which builds the same way
- about 7 GB of free space, with the work and release folders on the same drive

## Build

```sh
python3 -m venv .venv
.venv/bin/python -m pip install --require-hashes -r requirements.txt
.venv/bin/python -m porter tools --download
brew install cmake ninja

bash recipes/ni-no-kuni/build.sh /path/to/prod.keys "/path/to/Ni no Kuni [v0].nsp" "/path/to/Ni no Kuni [v131072].nsp" \
  /path/to/shaders.dmsv ../ni-no-kuni-work ../ni-no-kuni-release
```

The release folder then holds `NiNoKuni.apk`, `NiNoKuni-data/` and `dynarmic-notices/`. Install them as in the [Valkyria Chronicles recipe](../valkyria-chronicles/README.md#install).

## Check the result

```sh
cd ../ni-no-kuni-release/NiNoKuni-data
shasum -a 256 RomFS.img shaders.dmsv mods/* env.txt
```

| File | Bytes | SHA-256 |
|---|---|---|
| `RomFS.img` | 6,129,980,391 | `f28238d7bbb9a59d1af80c5a0518c1719dc0dbfc6aa05c55602b1794a230d8f9` |
| `shaders.dmsv` | 1,462,076 | `8789614d40c395294ee2b885143a78226acb47505ed4d755483da96ebb9c0def` |
| `mods/aarch32.dma` | 46,778,632 | `21b5f1f0a3ce1d36753211c710d95bd2fc84adc419bf6fb625e440a680172880` |
| `mods/aarch32-hooks.tsv` | 10,446 | `019f478989ad88baa187f768966a21b171e47eabf3d952ae5b81e768ce996c6f` |
| `env.txt` | 136 | `f3ff15e184a7f7c7e77e17e34720914cbcc2590cc553722674d35cf617bcabfa` |

These checksums come from a build at commit `1df8f290` on 2027-01-01, with the `shaders.dmsv` of the installed port handed in. The app itself differs on every computer: it is signed with your key and holds the paths of your folders.

## Tested so far

On 2026-12-31, on macOS with an Apple M4 Max, every file of the data pack came out the same as in the port installed on the Lenovo Legion Y700.
