# Luigi's Mansion 2 HD on Android

This recipe rebuilds the Android port of version 1.0.0 (title `010048701995E000`, v0) from your own Switch dump and nothing else. It is a 32-bit game, which `porter port` does not take, so the recipe has its own script. The [profile](../../games/010048701995E000/README.md) has the measured speed and the known limits.

## What you need

- the base game (v0) as an `.nsp` and the `prod.keys` of your console. There is no update in this recipe
- the tools listed in the [Valkyria Chronicles recipe](../valkyria-chronicles/README.md#what-you-need), which builds the same way, and Unicorn 2.1.4 for step 2
- about 8 GB of free space, with the work and release folders on the same drive

## Build

```sh
python3 -m venv .venv
.venv/bin/python -m pip install --require-hashes -r requirements.txt
.venv/bin/python -m pip install unicorn==2.1.4
.venv/bin/python -m porter tools --download
brew install cmake ninja

bash recipes/luigis-mansion-2/build.sh /path/to/prod.keys "/path/to/Luigi's Mansion 2 HD.nsp" \
  ../luigis-mansion-2-work ../luigis-mansion-2-release
```

| Step | What it does |
|---|---|
| 1 | unpack the game, check the program files, write `RomFS.img` |
| 2 | make the movie player's shaders, split the other 985 and check the tables |
| 3 | translate all 988 shaders |
| 4 | build Dynarmic, which translates the game's 32-bit code while it runs |
| 5 | build the app and its data pack |

The game does not store the shaders of its movie player. It compiles them with a compiler in its own files when a movie starts. [`movie_shaders.py`](movie_shaders.py) runs that compiler on the Mac, so no capture from a device is needed.

The release folder then holds `LuigisMansion2HD.apk`, `LuigisMansion2HD-data/` and `dynarmic-notices/`. Install them as in the [Valkyria Chronicles recipe](../valkyria-chronicles/README.md#install).

## Check the result

```sh
cd ../luigis-mansion-2-release/LuigisMansion2HD-data
shasum -a 256 RomFS.img shaders.dmsv mods/* env.txt
```

| File | Bytes | SHA-256 |
|---|---|---|
| `RomFS.img` | 6,508,187,677 | `a6ae90eebb59f31f3ea5834b0e65bb6f3c36794384da3931619e9dfacbed4cc8` |
| `shaders.dmsv` | 40,585,080 | `185371996aa26ff5e3fab96983e1c9650995f0ce6d507198a186d5efe53fd6ed` |
| `mods/aarch32.dma` | 51,381,596 | `d91cfe4cf304a8e790f663151115f6d7642f90c444a882e85a51891eb1084311` |
| `mods/aarch32-hooks.tsv` | 10,522 | `092d8e604efba738918adbb3e945a139aa1b82000bdce380cdfe57184b8e74e5` |
| `env.txt` | 141 | `b144751786b2cf74c0ffeb92b00371f8adb21eee8a5108eb899edbfd68535d9d` |

These checksums come from a build at commit `1df8f290` on 2027-01-01. `shaders.dmsv` changes when the shader tools change. The port tested on 5 December 2026 has the file `46371a55…` (40,511,548 bytes), which the shader tools of commit `d2fdbcc6` make from the same dump. The app itself also differs on every computer: it is signed with your key and holds the paths of your folders.

## Tested so far

On 2026-12-31, on macOS with an Apple M4 Max, `RomFS.img`, both files in `mods/` and the settings came out the same as in the port installed on the Lenovo Legion Y700. On 2027-01-01 the rebuilt shader file replaced the older one there. The game reaches its title screen with all 58 stored pipelines and the same picture as before; nothing past the title has been played with it.
