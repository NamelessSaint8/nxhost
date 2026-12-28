# INAZUMA ELEVEN: Victory Road

This Android profile builds update 5.0.0 (`v851968`) for the Switch 1 title `0100B36008F90000`. Level-5's engine uses Nintendo SDK 20.5.15, NVN and CRIWARE.

## Build for Android

From the repository root, use your base NSP, v5.0.0 update NSP and Switch keys.

```sh
python -m porter port "$game_dir" -k "$keys" --benchmark royal-academy --fps60 -o "$game_dir/Android/Release"
```

The output is `InazumaElevenVictoryRoad.apk` and `InazumaElevenVictoryRoad-data/`. The package is `org.nx2a.inazumaeleven`. For a tablet with both adopted and portable microSD, install the APK on the adopted volume and copy the 28.5 GiB pack to the portable volume. [Installation and path checks](../0100092021C80000/README.md#build-for-android)

## Frame rate

The 5.0.0 main reads its frame-limit flag at `main+0xc62ed8` before deciding whether to sleep. The patch clears that read at the 60 FPS target. It also supplies 60 to dynamic resolution at `main+0xc67584`, where the game normally divides the nominal refresh rate by its requested present interval. Both sites run the original instructions at targets 0 and 30. The rewriter applies the patch to main build `06da764115889906075fe72eac690639`. [FPSLocker configuration for the same build](https://github.com/masagrator/FPSLocker-Warehouse/blob/575eef0824e3519e6567c3fdb27707136448923a/SaltySD/plugins/FPSLocker/patches/0100B36008F90000/06DA764115889906.yaml)

## Cheats

Open the Android pause overlay and select **Cheats** during an offline match. **Freeze match clock** holds the current time while play continues. **Fast match clock** advances it faster when the match uses the default clock speed. Both start off on a fresh install. Switching a cheat off restores its original instruction. Freeze takes precedence if both are enabled.

The pack selects the cheat file by the 5.0.0 main build ID, `06da764115889906`. Each toggle checks the current instruction before writing. [Bundled cheats](cheats/06da764115889906.txt) · [LaMano's original codes](https://gbatemp.net/threads/inazuma-eleven-victory-road.677077/)

## Startup and shader findings

- The game asks `StandardAllocator` for 32 GiB of virtual address space and later reserves another 768 MiB. Capping the first reservation at 3 GiB fits both inside the host's 4.375 GiB alias region.
- The CRI archives carry 2,042 Switch 1 shader wrappers and 2,041 Switch 2 companions. The full split produced 1,490 unique shaders including startup shaders, and the Vulkan translator compiled all of them. [Level-5 shader wrappers](../../../docs/engine/reference/shaders.md#level-5-shader-wrappers-in-cri-cpk-archives)
- The SDK queries the retail server environment while initializing offline. [Retail server environment](../../../docs/engine/reference/services.md#the-retail-server-environment-is-available-offline)
- The startup loader uses the exact `ReadFile` overload with `ReadOption` after saving the language preferences. [Exact ReadFile with read options](../../../docs/engine/reference/services.md#exact-readfile-with-read-options)

## Tablet verification

The Lenovo Legion Y700 TB323FU ran the title at 5.0.0, saved the profile settings and reached the first match in Chronicle Mode. The APK and private saves were on the adopted microSD, and the 30,341,787,803-byte RomFS image and captures were on the portable microSD.

### Exposure buffer fix

The tutorial and first Chronicle match washed out the pitch after tone mapping. `cs_tex_reduction` writes 64 floats and `cs_buffer_reduction2x2` reads all 64, but the engine binds the four-byte element size as the Vulkan buffer range. Only the first sample contributed to exposure. Expanding just those two descriptors in the diagnostic build raised the measured exposure from about 0.0096 to 0.57 and restored the pitch.

The build-specific change at `main+0xf2bbd8` gives the exposure scratch object one 256-byte element. The engine then binds the full range while allocating and initializing the same 256 bytes. The two scalar exposure buffers still use four-byte elements. [Build-specific patch](patches.py) · [Vulkan buffer access rules](https://docs.vulkan.org/spec/latest/chapters/shaders.html)

### Pipeline preload

The data pack includes 256 pipeline states for main build `06da764115889906075fe72eac690639` and the matching shader bundle. The selection prioritizes slow compilations observed when starting the game and playing the Royal Academy match. The cold seeded launch began with an empty application pipeline cache and no learned states. It prepared all 256 pipelines in 1.78 seconds.

Both runs used the exposure fix, handheld mode, a 120 Hz display, and the same opening inputs. The 45-second SurfaceFlinger samples started after dismissing the first objective prompt in the Royal Academy match. The match progressed differently across the two runs.

| Displayed frames after kickoff | Cold without preload | Cold with preload |
| --- | ---: | ---: |
| Average FPS | 55.90 | 59.75 |
| 99th-percentile interval | 16.67 ms | 16.67 ms |
| Longest interval | 1,242 ms | 75.01 ms |
| Intervals over 50 ms | 7 | 2 |

A 30-second continuation of the seeded match averaged 60.00 displayed FPS. Its longest interval was 16.67 ms.
