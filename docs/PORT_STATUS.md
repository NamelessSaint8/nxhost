# Games

Tested on a Lenovo Legion Y700 (Snapdragon 8 Elite, Adreno 830). The device's GPU must read BC-compressed textures (Adreno, Xclipse; not Mali or PowerVR).

| | |
|:---:|:---:|
| ![13 Sentinels: Aegis Rim](images/13-sentinels.jpg)<br>13 Sentinels: Aegis Rim<br><sub>update 1.10 · 60 fps</sub> | ![Advance Wars 1+2: Re-Boot Camp](images/advance-wars-1-2-re-boot-camp.jpg)<br>Advance Wars 1+2: Re-Boot Camp<br><sub>base game 1.0.0 · 60 fps (30 in battle on Switch)</sub> |
| ![Donkey Kong Country Returns HD](images/donkey-kong-country-returns-hd.jpg)<br>Donkey Kong Country Returns HD<br><sub>update 1.1.0 · 60 fps</sub> | ![Graveyard Keeper 2](images/graveyard-keeper-2.jpg)<br>Graveyard Keeper 2<br><sub>update 1.0.4 · 60 fps (30 on Switch)</sub> |
| ![Hades II](images/hades-ii.jpg)<br>Hades II<br><sub>update 1.0 · 60 fps</sub> | ![Mario vs. Donkey Kong](images/mario-vs-donkey-kong.jpg)<br>Mario vs. Donkey Kong<br><sub>update 1.0.1 · 60 fps</sub> |
| ![NEO: The World Ends with You](images/neo-the-world-ends-with-you.jpg)<br>NEO: The World Ends with You<br><sub>update 1.03</sub> | ![Super Mario Bros. Wonder](images/super-mario-bros-wonder.jpg)<br>Super Mario Bros. Wonder<br><sub>update 1.2.1 · 60 fps, dips to 40 · button icons show as ?</sub> |
| ![Tales of Eternia Remastered](images/tales-of-eternia-remastered.jpg)<br>Tales of Eternia Remastered<br><sub>update 2.0.0 · 60 fps</sub> | ![Unicorn Overlord](images/unicorn-overlord.jpg)<br>Unicorn Overlord<br><sub>update 1.05 · 60 fps · **boots**: saving and a full battle not tested yet</sub> |
| ![Unpacking](images/unpacking.jpg)<br>Unpacking<br><sub>update 2.01 · 60 fps · played by touch</sub> | ![Viractal: Will You Trust Your Party?](images/viractal.jpg)<br>Viractal: Will You Trust Your Party?<br><sub>update 1.4.5</sub> |
| ![Xenoblade Chronicles 3](images/xenoblade-chronicles-3.jpg)<br>Xenoblade Chronicles 3<br><sub>update 2.2.0 · 30 fps · **work in progress**: some effects and models don't draw yet</sub> | ![Persona 4 Golden](images/persona-4-golden.jpg)<br>Persona 4 Golden<br><sub>update 1.0.1 · **boots**: the opening movie and the title screen; a new game, a save and the pause menu not tested yet</sub> |

Which games each release has been checked to port: [RELEASE_CHECK.md](RELEASE_CHECK.md).

## Profile build and benchmark notes

**[Super Smash Bros. Ultimate](../nxnative/dm/games/01006A800016E000/README.md#build-on-android)** is playable on update 13.0.2. Warm docked replays on the Legion Y700 TB323FU with Adreno 840 averaged 59.81–59.97 displayed FPS at 1920×1080 in the measured Garreg Mach, Midgar, and four-fighter Final Destination matches.

**[The Legend of Zelda: Link's Awakening](../nxnative/dm/games/01006BB00C6F0000/README.md#android-frame-rate)** has a work-in-progress Android profile for update 1.1.0. The handheld run on the Legion Y700 TB323FU averaged 58.75 displayed FPS over 30 minutes of early gameplay. The profile keeps the game's own cadence and prewarms the 17 pipelines used at the sword pickup.

**[Resident Evil 4](../nxnative/dm/games/010099A00BC1E000/README.md#build-on-android)** has a work-in-progress 60 FPS Android profile for update 1.0.2. At 1920×1080 on the Legion Y700 TB323FU, the first cabin encounter averaged 59.52 displayed FPS with Vulkan replay on the prime cores. The profile prewarms 256 pipelines.

**Persona 5 Royal** has a work-in-progress Android profile for update 1.0.2. A clean rebuild on the Legion Y700 TB323FU completed the first casino fight and averaged 60.00 displayed FPS in the victory benchmark in Performance Mode, with a 16.67 ms longest gap. Part of the casino hall and the chandelier render dark in the opening shot. [Build and benchmark steps](../nxnative/dm/games/01005CA01580E000/README.md#reproduce-the-casino-victory-benchmark)
