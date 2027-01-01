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
| ![Xenoblade Chronicles 3](images/xenoblade-chronicles-3.jpg)<br>Xenoblade Chronicles 3<br><sub>update 2.2.0 · 30 fps · **work in progress**: some effects and models don't draw yet</sub> | ![Persona 4 Golden](images/persona-4-golden.jpg)<br>Persona 4 Golden<br><sub>update 1.0.1 · **boots**: the opening movie, the title screen and loading a save; a new game, saving, the pause menu and battles not tested yet</sub> |

Which games each release has been checked to port: [RELEASE_CHECK.md](RELEASE_CHECK.md). What a finished port must do: [PORT_STANDARDS.md](PORT_STANDARDS.md). Every game against it: [PORT_ASSESSMENT.md](PORT_ASSESSMENT.md).

## Profile build and benchmark notes

**The Elder Scrolls V: Skyrim** is playable on Android with update 1.1.177. On the Legion Y700 it ran at 60 FPS with a 16.67 ms p99, twice the Switch's rate, played by hand with a GameSir G8+: travel, interiors, combat, magic and saves. Loading a new area stops the picture for 200 to 900 ms. [Profile and measurements](../games/01000A10041EA000/README.md)

**Final Fantasy X/X-2 HD Remaster** 1.0.0 has a work-in-progress Android profile. On the Legion Y700 TB323FU a 106-second walk in X averaged 30.00 displayed FPS and an arena battle in X-2 averaged 29.98. A first fight in X had gaps of up to 233 ms. It stays at 30: at 60 the older parts of the game run too fast. [Android profile and measurements](../games/0100BC300CB48000/README.md#android)

**Fallout 4 Anniversary Edition** has an Android recipe for 1.11.290.0. The 40 FPS target is suitable for lighter scenes on the Legion Y700 TB323FU. The dense Diamond City overlook measured about 30 displayed FPS with the 12-slot setting. [Build and controller instructions](../recipes/fallout4/README.md) · [Renderer and benchmark notes](../games/0400B7A02454A000/README.md)

**Stellar Blade Complete Edition** 1.0.0 (Switch 2) has a work-in-progress Android recipe. It draws at 1920x1080 with the game's own scaling and averaged 26.4 pictures a second over 24 minutes of play on the Legion Y700 TB323FU, limited by the graphics chip. The chip sometimes stops for about a third of a second. Tested from the start to the first ruined city. [Build instructions and known limits](../recipes/stellar-blade/README.md)

**MOUSE: P.I. For Hire** 1.2.2.8822 (Switch 2) has a work-in-progress Android profile. On the Legion Y700 TB323FU it draws a 1920x1080 picture (the 3D scene at 1599x899) and holds 59-60 FPS in most levels. Swamp fights run at about 57 FPS, and the swamp's opening view at about 46 FPS. A script played 24 level scenes for 20 seconds each. Nobody has played the game through yet. [Measurements, cheats and known limits](../games/040094B02455C000/README.md)

**Valkyria Chronicles** 1.0.1 (32-bit) has a work-in-progress Android profile. The first battle holds 30 FPS, the game's own rate, on the Legion Y700 TB323FU with no late frame in 30 seconds. The first shot after a start and scene changes still have late frames. No later mission has been played. [Measurements, cheats and known limits](../games/0100CAF00B744000/README.md) · [Build instructions](../recipes/valkyria-chronicles/README.md)

**Valkyria Chronicles 4** 1.0.0 has a work-in-progress Android profile. The first battle runs at 60.0 FPS on the Legion Y700 TB323FU, twice the Switch's rate at the same game speed, with no late frame in 24 seconds of running. Saving and loading work. No later mission has been played. [Measurements, cheats and known limits](../games/01005C600AC68000/README.md)

**Big Buck Hunter: Ultimate Trophy** 0.1.2 has a work-in-progress Android profile. Hunts in all nine adventures run at 60.0 FPS at 1920x1080 on the Legion Y700 TB323FU, twice the Switch's rate at the same game speed. 48 hunts in a 64-minute session had no late frame, 12 seconds measured in each. Loading and scene changes still have late frames. The game crashed once in an earlier session, and the cause is not known. A script played the hunts; nobody has played the game through yet. [Measurements, cheats and known limits](../games/0100DC802164A000/README.md) · [Build instructions](../recipes/big-buck-hunter/README.md)

**Kingdoms of Amalur: Re-Reckoning** 1.0.7 with Fatesworn has a work-in-progress Android profile. It runs at 60 FPS at 1920x1080 on the Legion Y700 TB323FU, twice the Switch's rate at the same game speed, from the first cave to the village of Gorhart, with a few single late frames. Fights, Reckoning mode, saving and loading work. Later areas and Fatesworn itself have not been played. [Measurements, cheats and known limits](../games/0100EF50132BE000/README.md)

**Mario + Rabbids Kingdom Battle** has a work-in-progress Android profile for update 1.9.589692. The World 1-1 warm walk averaged 60.00 displayed FPS on the Legion Y700 TB323FU. The Vulkan storage texel fix restores lighting in World 1-1. The release reopened the autosave, and the health and coin cheats showed their effects on the HUD. [Build and benchmark recipe](../games/010067300059A000/README.md#build-for-android)

**Octopath Traveler 0** has a work-in-progress Android profile for update 1.0.5. The 30-second Wishvale walk averaged 59.80 displayed FPS on a Lenovo Legion Y700 TB323FU, with a 16.67 ms p99 interval. The tablet reopened the autosave and verified both sticks, D-pad text entry and the three battle cheat toggles. Some effects are skipped where the Android shader translator rejects dynamic texture handles. [Build and benchmark recipe](../games/01005270232F2000/README.md#build-on-android)

**Castlevania: Belmont's Curse** has a work-in-progress Android profile for update 1.1.0. On the Legion Y700 TB323FU, the 45-second riverbank route averaged 60.00 displayed FPS at 1920×1080 with deferred reporting to portable microSD. A virtual Xbox-style controller verified movement, jumps, whip attacks, and cheat menu navigation. [Build and benchmark notes](../games/0100BA4026E94000/README.md#tablet-verification)

**Princess Peach: Showtime!** has a work-in-progress Android profile for the base 1.0.0 release. A 45-second walk through Sparkle Theater 1F averaged 60.00 displayed FPS on the Legion Y700 TB323FU in handheld mode. The port plays the opening movie and reloads the lobby autosave. [Build and benchmark notes](../games/01007A3009184000/README.md)

**Mario Kart 8 Deluxe** has a work-in-progress Android profile for update 4.0.1. At 1920×1080 on the Legion Y700 TB323FU, warm replays averaged 60.00 displayed FPS on Paris Promenade and 59.89 on Mario Kart Stadium. [Profile and reproduction steps](../games/0100152000022000/README.md#android-401)

**Mario & Luigi: Brothership** has a work-in-progress Android profile for the base 1.0.0 release. On the Legion Y700 TB323FU, both 1600×900 docked beach captures averaged 59.74 displayed FPS at the 60 FPS target. The tablet completed the first Seedle battle. [Build and benchmark notes](../games/01006D0017F7A000/README.md)

**Super Mario Galaxy** ran through the Star Festival opening on Android with update 1.3.1. On the Legion Y700 TB323FU, handheld gameplay averaged 60.00 displayed FPS at 1280×720 over two minutes, with a 16.67 ms 95th-percentile frame interval. [Experimental build and device result](../games/010099C022B96000/README.md#android-bring-up)

**Super Mario Galaxy 2** ran the playable Star Festival opening on Android with update 1.3.1. On the Legion Y700 TB323FU, 1280×720 handheld gameplay averaged 59.98 displayed FPS over one minute. [Experimental build and device result](../games/0100FD8022DAA000/README.md#android-131)

**Super Mario Odyssey** has a work-in-progress Android profile for update 1.3.0. A warm 45-second Cap Kingdom camera sweep averaged 60.00 displayed FPS at 1280×720 on the Legion Y700 TB323FU. [Android profile and benchmark](../games/0100000000010000/README.md#android-130)

**The Legend of Zelda: Breath of the Wild** has a work-in-progress Android profile for update 1.6.0. On the Legion Y700 TB323FU, the 60 fps target produced 40.92–42.00 displayed fps in the Great Plateau test and 41.98 in the Shrine of Resurrection. The Mac 1.6.0 profile uses the game's native cadence. [Android benchmarks](../games/01007EF00011E000/README.md#android-160) · [Mac profile notes](../games/01007EF00011E000/README.md#mac-160)

**The Legend of Zelda: Tears of the Kingdom** has a work-in-progress Android profile for update 1.4.3. On the Legion Y700 TB323FU, the docked profile targets 60 FPS at 100% render scale, showed 52–54 pictures a second outdoors on the Great Sky Island, and prewarms 256 graphics pipelines. [Android build and benchmark instructions](../games/0100F2C0115B6000/README.md#build-on-android)

**[Super Smash Bros. Ultimate](../games/01006A800016E000/README.md#build-on-android)** is playable on update 13.0.2. Warm docked replays on the Legion Y700 TB323FU with Adreno 840 averaged 59.81–59.97 displayed FPS at 1920×1080 in the measured Garreg Mach, Midgar, and four-fighter Final Destination matches.

**[The Legend of Zelda: Link's Awakening](../games/01006BB00C6F0000/README.md#android-frame-rate)** has a work-in-progress Android profile for update 1.1.0. The handheld run on the Legion Y700 TB323FU averaged 58.75 displayed FPS over 30 minutes of early gameplay. The profile keeps the game's own cadence and prewarms the 17 pipelines used at the sword pickup.

**[Resident Evil 4](../games/010099A00BC1E000/README.md#build-on-android)** has a work-in-progress 60 FPS Android profile for update 1.0.2. At 1920×1080 on the Legion Y700 TB323FU, the first cabin encounter averaged 59.52 displayed FPS with Vulkan replay on the prime cores. The profile prewarms 256 pipelines.

**Tomb Raider: Definitive Edition** has a work-in-progress Android profile for update 1.0.3. On the Legion Y700 TB323FU, the 60 FPS handheld build averaged 52.86 displayed FPS in the shipwreck sequence and 60.00 at the Scavenger’s Den swing prompt. The 1920×1080 docked fidelity setting held 30.00 FPS in both scenes. The profile includes cheats and Vulkan pipeline recipes. [Build and benchmark notes](../games/0100092021C80000/README.md)

**Resident Evil 5** has a work-in-progress Android profile for the base 1.0.0 release. The Chapter 1-1 Civilian Checkpoint held 30.00 and 60.00 displayed FPS in separate 45-second 1920×1080 captures on the Legion Y700 TB323FU. Some character polygons still render black. [Build and benchmark notes](../games/010018100CD46000/README.md#chapter-1-1-benchmark)

**Resident Evil 6** has a work-in-progress Android profile for update 1.0.2. On the Legion Y700 TB323FU, three 30-second Prelude captures averaged 60.00 displayed FPS in Performance mode at 1280×720. Two 30-second alley captures averaged 59.83 FPS in Resolution mode at 1920×1080. A virtual Xbox-style controller verified both sticks and the cheat menu. [Build and benchmark notes](../games/01002A000CD48000/README.md#prelude-benchmark)

**[Mario Golf: Super Rush](../games/0100C9C00E25C000/README.md#build-on-android)** has a work-in-progress Android profile for update 4.0.0. On the Legion Y700 TB323FU, Rookie Course hole 1 averaged 58.3 displayed FPS at the tee, 58.2 through the first drive and 60.0 while lining up the second shot at 1920×1080. [Android test notes](../games/0100C9C00E25C000/README.md#android)

**Super Mario Party Jamboree** has a work-in-progress Android profile for update 2.0.0. On the Legion Y700 TB323FU with Adreno 840, warm runs at 1920×1080 docked with prime-core replay averaged 60.00 displayed FPS in Party Plaza and 59.86–59.95 at the Mega Wiggler turn-order dice. [Android build and benchmark notes](../games/0100965017338000/README.md#android-200)

**Luigi's Mansion 3** has a work-in-progress Android profile for update 1.4.0. Vulkan uploads the title and lobby HDR textures and the lobby's floor lighting mask. The warm lobby averaged 60.00 displayed FPS at 1280×720 on the Legion Y700 TB323FU. Later floors and multiplayer gameplay remain unverified. [Android build and benchmark notes](../games/0100DCA0064A6000/README.md#android-140)

**LEGO Star Wars: The Skywalker Saga** has a work-in-progress Android profile for update 1.10.0. The Lenovo Legion Y700 TB323FU averaged 59.85 displayed FPS during the first Boarding Party corridor test. Startup and loading hitches and a floor-texture artifact remain. Building the Android shader bundle uses the game’s Oodle decoder on Apple silicon. [Android build and benchmark notes](../games/010042D00D900000/README.md#android-1100)

**Persona 5 Royal** has a work-in-progress Android profile for update 1.0.2. A clean rebuild on the Legion Y700 TB323FU completed the first casino fight and averaged 60.00 displayed FPS in the victory benchmark in Performance Mode, with a 16.67 ms longest gap. The whole casino hall draws, and two spots measured after the fight hold 60 FPS in Balance Mode. Later battles and saving are not tested yet. [Build and benchmark steps](../games/01005CA01580E000/README.md#reproduce-the-casino-victory-benchmark)

**Metroid Prime 4: Beyond** has a work-in-progress Android profile for update 1.1.0. Validation reached the opening encounter on the Legion Y700 TB323FU. [Profile and benchmark results](../games/010019A01E2F2000/README.md)

**Mario Tennis Aces** has a work-in-progress Android profile for update 3.1.1. Offline singles ran on all four Marina Stadium courts, and Adventure reached the Dry Bones match at Bask Ruins. The Bask repeat reached 60.00 displayed FPS with the 125-state preload. The follow-up 197-state release reached 59.91 FPS on the measured clay repeat at 1920×1080 on the Legion Y700 TB323FU. [Profile and benchmark notes](../games/0100BDE00862A000/README.md)

**Metal Gear Solid 4: Guns of the Patriots** has a work-in-progress Android profile for the Japanese Master Collection v1.4.1 gameplay program. On the Legion Y700 TB323FU, the Red Zone NW Sector camera sweeps measured 29.99 displayed FPS in Resolution mode and 60.00 after a fresh launch in Performance mode. The Ground Zero battle reached 51.61 in Performance mode. Menus, subtitles and Codec text are in English. [Build recipe and benchmark](../games/0100D0B01C4F4002/README.md)

**Ni no Kuni II: Revenant Kingdom PRINCE’S EDITION** has a work-in-progress Android profile for update 1.10. The corrected Vulkan shaders restore the sky and water in the opening cutscenes. On the Lenovo Legion Y700 TB323FU, the release candidate cold-loaded the post-fight **Escape from Ding Dong Dell** autosave and held 60.00 displayed FPS in the 1920×1080 walking repeat. The earlier corridor freeze remains open. [Build and tablet results](../games/0100BE7013E06000/README.md#tablet-verification)

**L.A. Noire** has a work-in-progress Android profile for update 1.2. In handheld mode, the Lenovo Legion Y700 TB323FU averaged 59.94 displayed FPS in a 45-second drive-and-stop test in **Upon Reflection**. The guest swapchain was 1920×1080. The final build averaged 59.00 FPS on the route repeat after a foreground round trip and had a longest gap of 100.01 ms. [Build and tablet results](../games/0100830004FB6000/README.md#tablet-verification)

**Metal Gear Solid Master Collection Vol. 1** has Android profiles for Metal Gear Solid 3.0.0, Metal Gear Solid 2 2.1.0, and Metal Gear Solid 3 3.0.0. The Y700 measured 60.00 displayed FPS in the Dock, 59.98 on the Tanker after reloading, and 59.98 while moving and turning the camera in Dremuchij South. The Codec portraits and jungle surface detail render after rebuilding the Vulkan shader bundles. [Build recipe and profile notes](../games/0100C1301A9C2000/README.md)

**Metal Gear & Metal Gear 2: Solid Snake** has a work-in-progress Android profile for update 1.1.1 of the same collection. Each game is its own app. On the Legion Y700 TB323FU, the first rooms measured 59.89 displayed FPS in Metal Gear and 60.00 in Metal Gear 2. Saving and later areas are not checked. [Build recipe and results](../games/010083801AA14001/README.md)

**INAZUMA ELEVEN: Victory Road** has a work-in-progress Android profile for update 5.0.0. The exposure buffer fix restored the pitch in the Royal Academy Chronicle match. On the Lenovo Legion Y700 TB323FU, preloading 256 pipeline states raised the 45-second cold handheld sample from 55.90 to 59.75 displayed FPS and reduced the longest frame interval from 1,242 to 75.01 ms. [Profile and test details](../games/0100B36008F90000/README.md#tablet-verification)

**Phoenix Wright: Ace Attorney Trilogy** has an Android profile for update 1.1.0. The opening defendant lobby and the first cross-examination each averaged 60.00 displayed FPS at 1920×1080 on the Legion Y700 TB323FU. Episode selection and controller input worked. The profile includes No Penalties and Fast Dialogue Text. [Build and benchmark recipe](../games/0100CB000A142000/README.md#build-and-install-on-android)

**Nintendo World Championships: NES Edition** has a work-in-progress Android profile for the embedded 1.1.0 cartridge update. Mushzoom held 60.00 displayed FPS over 30 seconds at 1280×720 on the Legion Y700 TB323FU. A virtual controller verified navigation and gameplay movement, and the 1,000-coin cheat applied and restored the original balance display. [Build recipe and tablet verification](../games/0100AD10185F8000/README.md#tablet-verification)

**Monster Hunter Stories** has a work-in-progress Android profile for update 1.2.2. Two 30-second Secret Path runs held 60.00 displayed FPS in 1280×720 Performance mode on the Legion Y700 TB323FU. Virtual controller navigation, movement, camera control, and the money cheat worked. The kinship switch applied and restored both edits. Secret Path minimap icons show texture corruption. [Build recipe and tablet results](../games/010069301B1D4000/README.md#tablet-results)

## Experimental Android testing

**Mario Kart World** (Switch 2) has an experimental Android profile. In a race on the Legion Y700 it shows 25 to 30 pictures a second at 1664x936. Game speed was 94-100% on Peach Beach and 70-95% on one road race. The first races of a new install are slower, 16 to 17 pictures a second, while the driver builds the effects. The graphics chip can stop for 0.3 seconds. Other courses were not raced. [Measurements and open problems](../games/0400C3F00006E000/README.md)

**The Legend of Zelda: Ocarina of Time** (Switch 2) has an experimental Android profile, paused on 2026-12-22. One walk showed 29.2 FPS, but the game looks slower than the counter says, the colours are wrong, and one build froze twice for 9 to 11 seconds. [State and next steps](../games/0400486024DEC000/README.md)

**Ni no Kuni: Wrath of the White Witch** 1.0.2 (32-bit) has an experimental Android profile. A 45-second walk in Motorville averaged 29.5 displayed FPS on the Legion Y700 TB323FU, with 17 gaps over 50 ms. Saving and everything after Motorville were not played again on this build. [Android notes](../games/0100E5600D446000/README.md#android-102)

**Kingdom Hearts Final Mix** 1.0.0 has an experimental Android profile. On the Lenovo TB323FU it plays through the first tutorial combat, saves, and loads the save after a force-stop. No frame rate is published. [Android notes](../games/010090C022978001/README.md)

**Unicorn Overlord**, Asian release, has an experimental Android profile, tested on the Legion Y700 TB320FC with Android 15. No frame rate is published for it. [Profile](../games/010054B01AD92000/android.tsv)

**Fallout 4 Anniversary Edition** 1.11.290.0 averaged 59.95 displayed FPS with a 16.67 ms p99 on a 30-second Sanctuary Hills walk on the Lenovo Legion Y700 TB323FU. Corrected uniform-buffer ranges restored the house geometry. The Android recipe disables the god-rays effect to prevent white flashes. The build reopened the Sanctuary Hills save, and a virtual Xbox-style controller verified movement, camera input and both cheat toggles. [Android profile and test details](../games/0400B7A02454A000/README.md#android-bring-up)

**Dr Kawashima’s Brain Training for Nintendo Switch** has a work-in-progress Android profile for update 1.2.0. The Lenovo Legion Y700 TB323FU averaged 59.73 displayed FPS with handwriting input and 60.00 FPS in the warm repeat, both over 45 seconds in Daily Training’s Continuous Countdown. A virtual Xbox-style controller navigated Quick Play. [Build recipe and tablet verification](../games/0100ED000D390000/README.md#tablet-verification)

**Star Fox** v131072 (Switch 2) has an experimental Android profile. On the Legion Y700 TB323FU, the opening 40 seconds of Corneria averaged 29.89 displayed FPS with a 33.34 ms p99 and a longest gap of 116.67 ms. With an empty save, the test app reaches the title at 30 FPS and goes into the prologue. [Build inputs and measurements](../games/0400E88025B1A000/README.md)

**Luigi’s Mansion 2 HD** v1.0.0 reached controllable A-1 Front Yard gameplay at 1920×1080 on the Legion Y700 TB323FU. The translated Dynarmic build held 30.00 displayed FPS for 45 seconds in both the stationary test and the movement repeat, using the stock present interval and prime cores. Stereo audio played and a new save slot persisted after a cold launch. The tablet used adopted microSD for the APK and private app files, and portable microSD for game data, logs and captures. [Android profile and build](../games/010048701995E000/README.md#android-100)
