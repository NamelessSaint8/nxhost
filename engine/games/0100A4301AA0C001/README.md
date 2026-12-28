# Metal Gear Solid 2: Sons of Liberty — Master Collection Version

## Android 2.1.0

[Build recipe for the collection](../0100C1301A9C2000/README.md#build-all-three-games)

The profile launches gameplay program `0100A4301AA0C001` directly. The host supplies the recorded English launch argument and the local account handle once. The guest requested about 2.33 GiB of heap on the Y700, so the layout provides a 2.375 GiB heap region. The timing and triple-buffer edits are bound to the exact main build and original instruction bytes. The Android pause menu leaves timing under guest control.

On the Lenovo Legion Y700 TB323FU, the Tanker Aft Deck save reloaded into controllable gameplay after a full restart and averaged 59.98 displayed FPS. The initial 25-second gameplay sample had a 16.67 ms 99th-percentile interval and zero gaps over 50 ms. Game speed and audio timing still need comparison with stock.

The 141.12 Codec call shows both portraits after rebuilding the Android shader bundle. The portrait vertex shader writes RGB, and the pixel shader multiplies texture alpha by the fourth varying component. Vulkan now supplies the NVN default of 1 for that component. [Shared shader fix](../../../docs/engine/reference/shaders.md#unwritten-components-of-a-written-output-start-as-0-0-0-1)

The built-in Missions code unlocked Snake (MGS1) on the Y700 and retained the unlock after restarting. The current pack contains no external gameplay cheat file.
