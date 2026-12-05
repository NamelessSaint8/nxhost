# LEGO Star Wars: The Skywalker Saga

Update 1.10.0 (v589824), Nintendo SDK 12.3.6. TT Games stores the precompiled NVN shaders in CC4 DAT archives. Extracting the Oodle-compressed members uses the game’s decoder on an Apple silicon Mac. The Android app uses the resulting Vulkan shader bundle.

## Android 1.10.0

The Lenovo Legion Y700 TB323FU with Adreno 840 loaded the opening montage, menus and the Episode IV save. The port mounted 17 DLC packs. The profile defaults to handheld mode, a 60 FPS target and prime-core Vulkan replay. The executable-specific frame-rate file selects the engine’s dynamic-resolution thresholds for 60 FPS. The matching shader bundle has a seed of 106 measured graphics pipelines.

| Scene | Sample | Displayed FPS | Longest interval |
| --- | ---: | ---: | ---: |
| Save confirmation through the opening of Episode IV | 45 s | 56.77 | 158.34 ms |
| Walking and turning in the first Boarding Party corridor | 30 s | 59.85 | 33.34 ms |

SurfaceFlinger recorded these results after relaunching with the learned driver cache. The gameplay sample had no intervals above 50 ms. Startup and loading can still hitch. A floor-texture artifact appears in the corridor. Later levels and co-op are unverified.

Build on Apple silicon with `python -m porter port "<game folder>" --benchmark boarding-party`. Measure that route with `python devtools/frame_pacing.py --profile 010042D00D900000 --benchmark boarding-party`.
