# Port assessment, 2027-01-01

Every game with an Android profile (66), checked against the player-facing points of [PORT_STANDARDS.md](PORT_STANDARDS.md): on-screen gamepad, external controllers, cheats and enhancements, the metrics overlay, and the icon and launch screen. The other 111 game folders have no Android profile and are not covered.

How it was checked: by reading the code, the profiles, the recipes and the test records in this repository. **No game was run on a device for this assessment.** The fixes below were tried afterwards, on 2027-01-01, with one game: Valkyria Chronicles (32-bit, NVN) on the Legion Y700. The launch screen, the pause behind the menu, Select and Start, and the FPS counter and a cheat by controller worked, and the game stayed open when a controller brought a D-pad. That controller was a virtual one; a real one over Bluetooth or USB-C and the launch screen in a direct Vulkan game are still to be tried. The fixes were first compiled with the Android NDK: the NVN and direct Vulkan app libraries were built whole and packed into APKs that Google's `aapt2`, `zipalign` and `apksigner` accept. The 32-bit variant was compiled file by file, all but `aarch32_cpu.cpp`, whose few changed lines were compiled apart: Dynarmic was not at hand. The build for the Y700 linked it whole. The frame rates and controller tests are the ones each game's README, profile or [PORT_STATUS.md](PORT_STATUS.md) records, nearly all on a Lenovo Legion Y700.

## Result

| Point | Result |
|---|---|
| On-screen gamepad | All 66. It is part of the shared front end. Unpacking and Brain Training start with it off because they are played by touch or pen; their menu button stays. |
| External controller, Bluetooth or USB-C | All 66 by code: Android reports both the same way. The gamepad on screen hides within about a second and comes back when the last controller goes. Only Skyrim and Hades II record play with a real controller on Android; 10 more record a virtual one. |
| Connecting during play | Could close the game, now fixed: see below. |
| Menus with a controller | Was unreliable, now fixed: see below. |
| Cheats | 21 games ship cheats, 121 in all. 45 ship none. A player can add a cheat file for any game before porting it. |
| Other enhancements | All 66 have the picture mode switch. 54 have the 60/30 FPS switch; in the other 12 the game sets its own rate. |
| Metrics overlay | All 66 have an FPS counter, and **Show FPS** in the pause menu hides it. It is off at first start in 59, and on in 7 that are still being measured. |
| Icon | The game's own, taken from the dump. It was a plain square; it is now an adaptive icon. The dumps used for Mario Kart World, MOUSE and Star Fox hold no icon: those recipes take a picture from the player and stop without one. |
| Launch screen | None had one. All 66 get one with their next build. |
| 60 FPS | 42 games on record, 10 in part. |
| 30 FPS | 7 more hold 30. 5 do not hold it yet, and 2 have no published figure. |

## Mistakes found and corrected

All of these were in the shared code, so each fix reaches every game at its next build. Installed apps do not change until they are ported again.

1. **Connecting a controller could close the game.** Android restarts an app when a controller brings a D-pad or keyboard setting the app has not declared, and this app ends when it is restarted, so progress since the last save was lost. The app now declares every such change. The same gap closed the game when a foldable was opened or when dark mode, the language or the font size changed. Found in the manifest and in Android 16's own code, not seen on a device.
2. **No sure way to the pause menu with a controller.** The on-screen menu button hides with the gamepad, and the only controller key for it was Mode, which some controllers do not have or Android keeps for itself. Holding Select and Start together (− and +) now opens it. `DM_MENU_CHORD=0` turns that off for a game that needs both.
3. **Nothing said how to open it.** A line at the foot of the window now names the buttons for eight seconds when a controller connects, until the player has opened the menu that way once.
4. **The left stick did nothing in the menu or on the on-screen keyboard.** It now moves the selection like the D-pad.
5. **The menu kept its old picture** when a controller came or went while it was open. It is redrawn now.
6. **32-bit games kept running behind "PAUSED"** (Luigi's Mansion 2 HD, Valkyria Chronicles, Ni no Kuni). They now stop, and the pause does not count as game time.
7. **No launch screen.** The app now opens on the game's icon over a blurred backdrop, held until the game draws its first pictures.
8. **Plain icon.** The launcher gets an adaptive icon made from the game's own. Only a test build may go without one; it gets a drawn gamepad.
9. **Fallout 4's recipe never passed the game's icon** to the APK. It does now.

## Still open

In the order that brings the most to players:

1. **Cheats for the playable games.** 14 games are marked playable and only Fallout 4 ships cheats. The other 13: 13 Sentinels, Advance Wars 1+2, Donkey Kong Country Returns HD, Graveyard Keeper 2, Hades II, Mario vs. Donkey Kong, NEO, Skyrim, Smash Ultimate, Super Mario Bros. Wonder, Tales of Eternia, Unpacking, Viractal. Brain Training is the only game whose README records that the cheat databases were searched and had none.
2. **A real controller test** for every game but Skyrim and Hades II.
3. **The five games under 30 FPS:** Mario Kart World, Ni no Kuni (32-bit), Ocarina of Time, Star Fox, Stellar Blade.
4. **Benchmarks for the playable games.** 34 profiles have a repeatable benchmark, but of the 14 playable games only Smash Ultimate does. A bare "60" in the table is what the status page or profile says, with no capture behind it.
5. **Stops on record:** Skyrim 200-900 ms when an area loads, Castlevania 825 ms on a first run, Final Fantasy X up to 233 ms in a fight, Ocarina of Time two freezes of 9-11 s, Stellar Blade and Mario Kart World about 0.3 s. Ni no Kuni II has an open freeze and Big Buck Hunter an unexplained crash.
6. **The counter is on at first start** in LEGO Star Wars, Metroid Prime 4, MOUSE, Persona 5 Royal, Mario Kart World, Ocarina of Time and Star Fox. It goes off before any of them is marked playable; the profile reader refuses it otherwise.
7. **Fallout 4's status.** Its profile says playable, [PORT_STATUS.md](PORT_STATUS.md) lists it under experimental testing, its package still ends in `.test`, and Diamond City runs at 29 to 30 FPS.
8. **Second player, tried with virtual controllers only.** Each controller is a player of its own now, in the order of their first key. A game without local multiplayer takes them all as player 1. Rumble reaches player 1's controller only. Mario Kart 8, Mario Party, Smash Ultimate, Mario Tennis and Mario Golf still need a session with two real controllers.
9. **The records.** Since 2027-01-01 each game keeps what was seen in `games/<title ID>/standards.tsv`, and a new port gets its status only with them. The 53 games that had theirs before (`tests/fixtures/standards_before.txt`) have most rows still to fill. `python porttools/android/standards.py` counts them.
10. **Fallout 4's console code** (`engine/android/fallout_console.inc`) is game code inside the shared runtime, which [ARCHITECTURE.md](ARCHITECTURE.md) does not allow. The rule check finds title IDs, names and packages, and this file has none of them.

## Game by game

The on-screen gamepad, controller support, hideable counter, icon and launch screen are the same in every row, so the table shows only what differs.

- **Goal met**: 60 means 59.5 or more displayed FPS on every recorded route. "30, 60 in part" means it reaches 60 in some places or stays just under it.
- **Cheats**: number of cheats, not counting the entries that switch one off.
- **60/30 switch**: whether the pause menu offers it.

| Game | Status | Goal met | Displayed FPS on record | Cheats | 60/30 switch | Counter at first start | Controller test on record |
|---|---|---|---|---|---|---|---|
| 13 Sentinels: Aegis Rim | playable | 60 | 60 | none | yes | off | none |
| Advance Wars 1+2: Re-Boot Camp | playable | 60 | 60 | none | yes | off | none |
| Big Buck Hunter: Ultimate Trophy | wip | 60 | 60.0, no late frame in 48 hunts; one crash | 11 | yes | off | none |
| Castlevania: Belmont's Curse | wip | 60 | 60.00; 57.80 cold, with one stop of 825 ms | 2 | the game decides | off | virtual |
| Donkey Kong Country Returns HD | playable | 60 | 60 | none | yes | off | none |
| Dr Kawashima's Brain Training | wip | 60 | 59.73-60.00 | none | the game decides | off | virtual |
| Fallout 4 Anniversary Edition | playable | 30, 60 in part | 59.95 Sanctuary Hills, 29-30 Diamond City | 2 | the game decides | off | virtual |
| Final Fantasy X/X-2 HD Remaster | wip | 30 | 30.00 (X), 29.98 (X-2); gaps up to 233 ms in a fight | none | yes | off | none |
| Graveyard Keeper 2 | playable | 60 | 60 | none | yes | off | none |
| Hades II | playable | 60 | 60 | none | yes | off | real |
| Inazuma Eleven: Victory Road | wip | 60 | 59.75, longest gap 75 ms | 2 | the game decides | off | none |
| Kingdom Hearts Final Mix | experimental | no figure | none published | none | yes | off | virtual |
| Kingdoms of Amalur: Re-Reckoning | wip | 60 | 60, a few single late frames | 14 | yes | off | none |
| L.A. Noire | wip | 30, 60 in part | 59.94; 59.00 on the repeat, longest gap 100 ms | none | yes | off | none |
| The Legend of Zelda: Breath of the Wild | wip | 30 | 40.92-42.00 at the 60 target | 9 | yes | off | none |
| The Legend of Zelda: Link's Awakening | wip | 30, 60 in part | 58.75 over 30 min | none | yes | off | none |
| The Legend of Zelda: Ocarina of Time | experimental | not yet | 29.2 shown, but the game looks slow; two freezes of 9-11 s | none | yes | on | none |
| The Legend of Zelda: Tears of the Kingdom | wip | 30 | 52-54 outdoors at the 60 target, 57 running; caves not measured again since | 2 | yes | off | none |
| LEGO Star Wars: The Skywalker Saga | wip | 60 | 59.85; loading stops | none | yes | on | none |
| Luigi's Mansion 2 HD (32-bit) | wip | 30 | 30.00, 45 s | none | yes | off | none |
| Luigi's Mansion 3 | wip | 60 | 60.00 | none | yes | off | none |
| Mario & Luigi: Brothership | wip | 60 | 59.74 | none | yes | off | none |
| Mario + Rabbids Kingdom Battle | wip | 60 | 60.00 | 3 | yes | off | virtual |
| Mario Golf: Super Rush | wip | 30, 60 in part | 58.2-60.0 | none | yes | off | none |
| Mario Kart 8 Deluxe | wip | 60 | 59.89-60.00 | none | yes | off | none |
| Mario Kart World | experimental | not yet | 25-30, first races 16-17; game speed 58-98%; stops of 0.3 s | none | yes | on | none |
| Mario Tennis Aces | wip | 60 | 59.91-60.00 | none | yes | off | none |
| Mario vs. Donkey Kong | playable | 60 | 60 | none | yes | off | none |
| Metal Gear & Metal Gear 2: Solid Snake | wip | 60 | 59.89 and 60.00 | none | yes | off | none |
| Metal Gear Solid (Master Collection) | wip | 60 | 60.00 | none | the game decides | off | none |
| Metal Gear Solid 2 (Master Collection) | wip | 60 | 59.98 | none | the game decides | off | none |
| Metal Gear Solid 3 (Master Collection) | wip | 60 | 59.98 | none | the game decides | off | none |
| Metal Gear Solid 4 (Master Collection) | wip | 30, 60 in part | 51.61-60.00 Performance, 29.99 Resolution | 4 | yes | off | none |
| Metroid Prime 4: Beyond | wip | 60 | 59.94, one gap of 66.67 ms | none | yes | on | none |
| Monster Hunter Stories | wip | 60 | 60.00, twice 30 s | 2 | the game decides | off | virtual |
| MOUSE P.I. For Hire | wip | 30, 60 in part | 59-60, swamp 46-57 | 27 | yes | on | none |
| NEO: The World Ends with You | playable | 30, 60 in part | about 60, crowds 30-40 | none | yes | off | none |
| Ni no Kuni (32-bit) | experimental | not yet | 29.5, 17 gaps over 50 ms in 45 s | none | yes | off | none |
| Ni no Kuni II | wip | 60 | 60.00; a corridor freeze is open | none | yes | off | none |
| Nintendo World Championships: NES Edition | wip | 60 | 60.00, 30 s | 1 | the game decides | off | virtual |
| Octopath Traveler 0 | wip | 60 | 59.80, p99 16.67 ms | 3 | the game decides | off | virtual |
| Persona 4 Golden | boots | 30, 60 in part | 58-60 | none | yes | off | none |
| Persona 5 Royal | wip | 60 | 60.00, longest gap 16.67 ms | none | yes | on | none |
| Phoenix Wright: Ace Attorney Trilogy | wip | 60 | 60.00 | 2 | the game decides | off | virtual |
| Princess Peach: Showtime! | wip | 60 | 60.00, 45 s | 4 | yes | off | none |
| Resident Evil 4 | wip | 60 | 59.52 | 3 | yes | off | none |
| Resident Evil 5 | wip | 60 | 60.00 (30.00 in the 30 fps build) | 3 | yes | off | none |
| Resident Evil 6 | wip | 60 | 59.83-60.00 | 4 | yes | off | virtual |
| Star Fox | experimental | not yet | 29.89, longest gap 116.67 ms | none | yes | on | none |
| Stellar Blade Complete Edition | wip | not yet | 26.4 over 24 min, stops of about 0.3 s | none | yes | off | none |
| Super Mario Bros. Wonder | playable | 30, 60 in part | 60, dips to 40 | none | yes | off | none |
| Super Mario Galaxy | experimental | 60 | 60.00 over 2 min | none | yes | off | none |
| Super Mario Galaxy 2 | experimental | 60 | 59.98 over 1 min | none | yes | off | none |
| Super Mario Odyssey | wip | 60 | 60.00, Cap Kingdom, 45 s | none | yes | off | none |
| Super Mario Party Jamboree | wip | 60 | 59.86-60.00 | none | yes | off | none |
| Super Smash Bros. Ultimate | playable | 60 | 59.81-59.97 | none | yes | off | none |
| Tales of Eternia Remastered | playable | 60 | 60 | none | yes | off | none |
| The Elder Scrolls V: Skyrim | playable | 60 | 60, p99 16.67 ms; 200-900 ms stops when an area loads | none | yes | off | real |
| Tomb Raider: Definitive Edition | wip | 30, 60 in part | 30.00 at 1080p, the default; 52.86-60.00 in handheld mode | 2 | yes | off | none |
| Unicorn Overlord | boots | 60 | 60 | none | yes | off | none |
| Unicorn Overlord (Asia) | experimental | no figure | none published | none | yes | off | none |
| Unpacking | playable | 60 | 60 | none | yes | off | none |
| Valkyria Chronicles (32-bit) | wip | 30 | 30.00, no late frame in 30 s | 5 | the game decides | off | none |
| Valkyria Chronicles 4 | wip | 60 | 60.0, no late frame in 24 s | 16 | yes | off | none |
| Viractal | playable | 30 | 30 | none | yes | off | none |
| Xenoblade Chronicles 3 | wip | 30 | 30 | none | yes | off | none |
