# Mario Golf: Super Rush (`0100C9C00E25C000`)

Update 4.0.0 (`v262144`) over the cartridge base. Camelot's engine uses
NintendoWare G3d and Vfx on NVN with Nintendo SDK 11.4.0.

The boot executable decodes one NRO at runtime. The port extracts it offline and
checks its SHA-256 against the RomFS registration. The NRO supplies the file
index of the CRA archive at `rom:/42` and imports the movie API from
`subsdk0`. The archive and the NRO contain 25,270 shaders, all of which translate
to SPIR-V.

The original profile reached Standard Golf on the Mac. [Upstream profile](https://github.com/seedds/nxnative/blob/main/dm/games/0100C9C00E25C000/README.md)

## Build on Android

After setting up nxhost, put your base game and the 4.0.0 update dumps in
the same folder. Select that folder in the GUI and click **Port**, or run
this command from the repository root. [nxhost setup](../../../README.md#setup-from-the-repository)

```sh
python -m porter port "/path/to/Mario Golf Super Rush" --benchmark rookie-tee -k "/path/to/prod.keys"
```

The porter creates `MarioGolfSuperRush.apk` and `MarioGolfSuperRush-data/`.
The profile enables sparse pool support, prime-core affinity for Vulkan
replay and Adreno color compression. New installs start in Docked mode
with adaptive frame pacing. Each Rookie Course benchmark selects update 4.0.0.

### Repeat the measurements

1. Set the Legion Y700 TB323FU display to 120 Hz and select Docked in the
   game's pause menu. The benchmark used adopted microSD for the app and
   saves and portable microSD for the game data, logs and screenshots.
2. Open **Play Golf**, choose **Standard Golf**, and start Stroke Play
   with button controls, Mario and one CPU player on Rookie Course.
   Play the route once to warm the Vulkan pipeline cache. Start a new
   round and let the hole 1 flyover and start prompt finish.
3. Run the recorder from the repository root. The profile sets each sample's
   duration and starting cue. Keep the game in the foreground and take
   screenshots after timing ends.

```sh
python devtools/frame_pacing.py --profile 0100C9C00E25C000 --benchmark rookie-tee > mario-golf-tee.json
```

Use `rookie-drive` for the first drive or `rookie-second-shot` for the
settled second-shot view. If you built with a package override, pass the
installed package name with `--package`.

## Android

On December 2, 2026, the Lenovo Legion Y700 (TB323FU, Adreno 840) played the
opening movie, reached Rookie Course hole 1 in local Standard Golf, and hit
a drive with the on-screen A button. The docked game rendered at 1920×1080
and the tablet displayed at 120 Hz.

The opening movie initially crashed in `h_movie_Configure` because the NRO
imports the base-object decoder constructor (`C2`). The host now handles
that constructor along with the complete-object form. See the
[movie decoder notes](../../../docs/engine/reference/movies.md#sdk-4s-moviedecoder-constructor-without-a-priority).

The Android profile enables `DM_VK_ATLAS=1` so Vulkan uses the game's sparse
pool page table. The first run reported 1,186 remap failures. With the page
table enabled and the linear texture transfer fixed, the same route reached
the tee with zero remap failures. See the
[Vulkan pool notes](../../../docs/engine/reference/rendering.md#full-linear-virtual-pools-grant-access-to-their-physical-backing).

The Android profile puts replay on the fastest CPU cores and enables Vulkan
color format lists for Adreno framebuffer compression. The host also caches
repeated physical-span lookups until a sparse mapping changes.

SurfaceFlinger measured 58.3 FPS over 35 seconds at the settled tee, up from
50.9 FPS on the original build. The 99th-percentile frame interval was
25.0 ms in both runs. The tuned build averaged 58.2 FPS over
25 seconds including the first drive and its follow-up camera. It had five
display gaps above 50 ms, with a maximum of 317 ms. The settled second-shot
view averaged 60.0 FPS over 25 seconds, with a maximum gap of 25.0 ms.
The repeat runs reused the driver pipeline cache, which the original drive
was still populating.
The final build used the normal adaptive frame rate and targeted 60 FPS
throughout these samples. Its first course transition still contained an
11.2-second frame. A replay CPU sample of the opening load found that
scanning the texture cache for overlapping images took the most samples.

Rookie Course requested a 7168×7168 to 3584×3584 D32 depth copy when loading.
The Adreno driver skipped the blit before the fallback supported depth-only
images. With the copy restored, the fairway had lit areas between the trees and
distinct tree shadows. The teeing area remained visibly short-cut in both
captures. [Depth copy details](../../../docs/engine/reference/rendering.md#vulkan-scales-depth-and-stencil-when-a-blit-is-unavailable)

The movie log still contained intermittent VP9 packet errors. Other courses,
Golf Adventure and a full round still need testing.
