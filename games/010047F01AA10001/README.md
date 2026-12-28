# Metal Gear Solid 3: Snake Eater — Master Collection Version

## Android 3.0.0

[Build recipe for the collection](../0100C1301A9C2000/README.md#build-all-three-games)

The profile launches gameplay program `010047F01AA10001` with the recorded English launch argument and one forwarded local account handle. The measured 2.32 GiB heap request fits in the 2.375 GiB heap region. The 60 FPS timing and triple-buffer edits are bound to the exact main build and original instruction bytes.

In Dremuchij South on the Lenovo Legion Y700 TB323FU, the game reloaded the save placed after the backpack sequence. The rebuilt shader bundle restores the tree bark and ground detail. The jungle fragment shader divides its texture coordinates by the fourth input component, which now starts at the NVN default of 1. [Shared shader fix](../../../docs/engine/reference/shaders.md#unwritten-components-of-a-written-output-start-as-0-0-0-1)

The profile uses asynchronous NVN replay on the prime cores, a median-work threshold for upward frame-rate adaptation, and the guest's requested timing. The renderer submits the first part of a long pass at 1,536 draws while the CPU records the rest, preserving color, depth, and the Adreno depth workaround. Periodic logs go through a separate writer to the portable microSD.

| Dremuchij South at 1280×720 | Duration | Displayed FPS | 99th-percentile interval | Longest gap |
| --- | ---: | ---: | ---: | ---: |
| Previous draw settings, live repeat | 25 s | 57.14 | 25.00 ms | 33.34 ms |
| Earlier render submission, live repeat | 25 s | 60.00 | 16.67 ms | 16.67 ms |
| Release settings, stationary | 45 s | 60.00 | 16.67 ms | 16.67 ms |
| Release settings, movement and camera turns | 36 s | 59.98 | 16.67 ms | 25.00 ms |

Later areas, longer sessions, game speed, and audio timing still need verification. The cause of the earlier intermittent long gaps remains open.
