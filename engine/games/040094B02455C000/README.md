# MOUSE: P.I. For Hire

A Switch 2 game (NVN2 shaders, Unity 6000.3.13f1 with IL2CPP, the Universal Render Pipeline and Wwise). The profile is for update v458752, which the game's menu calls 1.2.2.8822. That update is a complete build: it needs no base game. Its main build ID is `bf453c0d862d3629012d027e04c0957c`.

## Android

The game plays on the Lenovo Legion Y700 (TB323FU). Every level was loaded, 24 scenes were played for 20 seconds each by a script, and their pictures looked right. Nobody has played the game through yet.

The profile tells the game that the handheld panel is 1080p, as on the console (`DM_HANDHELD_HEIGHT=1080`). The game's Performance preset then draws the scene at 1599x899 and the interface at 1920x1080. Leave **Settings → Graphics → Graphics Preset** on Performance, which is the 60 FPS mode.

### Speed

Each number comes from 20 seconds of play at 1080p, with the tablet in its default Balance mode. A script makes the hero run, turn and shoot without a pause. Where a level has an arena, its enemies attack at the same time.

| Level | FPS | Missed frames |
|---|---|---|
| Vaudeville01, Streets02, FilmGates03, FilmChase04, Opera06, OperaBurned07, SewersTunnels11, Lab18, Zeppelin23, BurnedOffice | 60.0 | 0 |
| FilmSets05, Marina08, Underwater09, Moonshiners13, Mansion19, SpookyVillage20, Asylum21, CarnivalCircus | 59.5-59.9 | 2-10 of 1,200 |
| FairGrounds22 (the start of the level, not its arena) | 59.0 | 18 of 1,200 |
| Steamboat14 | 58.9 | 21 of 1,200 |
| SewersSubway10 | 58.8 | 23 of 1,200 |
| Swamps12 | 56.8 | 63 of 1,200 |

The tablet's Savage mode raises the steamboat to 59.7 FPS and the swamp to 57.9 FPS.

**The swamp's opening view runs at about 46 FPS.** It looks across the whole level, and the graphics chip needs 21.7 ms for it. A lower resolution helps little (17.2 ms at 720p) because the game draws about 2,600 objects twice there. The fight in the same level is much faster.

Hell17's opening also ran at 59.5-60.0 FPS, without enemies. All six of its parts load, but each one starts at the same place, so its later areas and its fights were not measured.

### Fixes this game needed

- **Crash about once in 10 to 25 level loads.** Unity's NVN2 device changes two global ID sets from several threads without a lock. `patches.py` adds the lock. See [threads](../../../docs/engine/reference/threads.md#unitys-nvn2-device-changes-two-id-sets-without-a-lock).
- **A level load that never ended.** The garbage collector stopped the thread that owned the heap lock it needed next. The host now lets that thread finish. See [threads](../../../docs/engine/reference/threads.md#a-stopped-thread-owns-the-lock-its-stopper-needs).
- **Dark shapes across walls and floors.** The Vulkan backend dropped stencil writes of hidden light volumes. The fix is in `gfx_vk_exec.c`.
- **Invisible text.** The shader translator read the wrong half of a packed register. The fix is in the Ampere part of the translator.

## Cheats

The app's Cheats menu has 27 cheats for this build. They are off until you switch them on, and switching one off brings back the game's own behaviour (items you were given stay). No Switch cheats for this game were found online, so these were written for this port.

| Cheat | What it did on the tablet |
|---|---|
| God mode | No damage in a fight |
| Infinite ammo, no reload | The magazine stays full |
| Infinite reserve ammo | An empty gun reloads from nothing. You still reload |
| One-hit kills | An enemy with 60 health fell to one shot (a normal hit takes 13) |
| Infinite stamina | A dash costs nothing (normally 30 of 100) |
| No recoil, Perfect accuracy | The aim does not climb, and a whole burst hits one point |
| Rapid fire and fast reload | 16 pistol shots in 3 seconds in place of 8, reloads included |
| No secondary fire cooldown | The tommy gun's pause between bursts falls from 1.5 to 0.3 seconds. Secondary fire needs upgraded weapons |
| Power-ups are not used up | A health pack heals and stays |
| Move speed +50%, Jump height +50% | 8 to 12 metres a second, 1.5 to 2.3 metres |
| All movement abilities | Double jump works. The other abilities were not tried one by one |
| Infinite air under water | The air stands still. Tested with a patch that treats dry land as water |
| Enemies ignore you | No enemy of a new wave attacked. Turn it off for bosses and arenas |
| Show enemy health bars | The boss bar appears for the enemy you hit last |
| Cash 99,999, prize tokens 50, schematics 99 | The notebook shows the new amounts |
| All weapons and ammo, All weapons fully upgraded | Every weapon, upgraded to level 3 |
| All baseball cards | 41 cards |
| One more of every power-up | One of each of the nine. Two of them are unfinished items of the game |
| Collect everything in this level | The clues, cards and schematics that are loaded |
| Defeat every enemy that is attacking | The wave falls and the next one comes |
| Finish this level | The next level starts |
| Lockpicking timer stopped | **Not confirmed in play.** It changes the timer in the same way as the air cheat |

These cheats work at the moment the pause notebook closes: all weapons, all upgrades, all baseball cards, one more of every power-up, collect everything, defeat every enemy, and finish this level. Switch the cheat on, open the notebook, close it, then switch the cheat off.

Use the cash, token and schematic cheats after you load a save. Saving keeps what they gave you.

## Build on Android

`porter port` refuses Switch 2 titles, so this game has its own script, which needs only the v458752 `.nup`: [MOUSE: P.I. For Hire recipe](../../../recipes/mouse-pi/README.md). It lists the tools, the commands and the hash of every large file.
