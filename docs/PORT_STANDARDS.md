# Port standards

What every Android port must do before it is called finished. It applies to each game in `games/<title ID>/`, whoever makes the port. How to build one is in [ANDROID_PORT_RECIPE.md](ANDROID_PORT_RECIPE.md); where each game stands is in [PORT_ASSESSMENT.md](PORT_ASSESSMENT.md).

**Must** means the game cannot be marked `playable` without it. **Should** means it is expected, and the game's README says why if it is missing.

The word in code type at the end of a rule, such as `fps-30`, is its name. `porttools/android/standards.py` holds the same names and checks them: see [Evidence](#11-evidence).

## 1. Frame rate

| Level | Target | Measured as |
|---|---|---|
| First goal | 30 FPS | at least 29.5 displayed FPS, 99th percentile interval no more than 33.4 ms |
| Overall goal | 60 FPS | at least 59.5 displayed FPS, 99th percentile interval no more than 16.7 ms |

- Every port **must** meet the first goal on its benchmark routes, including the heaviest scene known. `fps-30`
- Every port **should** meet 60. A game that runs at 30 on the Switch gets 60 only if its speed stays right. `fps-60`
- The game **must** run at its own speed: 98 to 102% of the wall clock at every rate offered. The counter cannot show this, so time an action or a clock in the game. `speed`
- A steady 30 is better than an uneven 60. If 60 does not hold, ship 40 or 30 as the default and leave 60 in the menu.
- Lower the resolution before the frame rate, and say in the README what was lowered.

## 2. Smoothness

The standard is buttery smooth play: relatively few hitches, and none a player would remember. A hitch is a gap between two displayed pictures of more than 50 ms.

| When | Limit |
|---|---|
| Warm run of the benchmark route, at least 45 seconds | no hitch `smooth-warm` |
| First run on a fresh install, 10 minutes of play | at most 5 hitches, none over 250 ms `smooth-first` |
| 30-minute session | at most 1 hitch in 10 minutes, no freeze `smooth-30min` |
| Loading screens, cuts and scene changes | not counted as hitches, but no freeze over 1 second without a loading picture `loading` |

- Shaders and pipelines **must** be prepared at start-up or on a loading screen, not at first use in play. Ship a pipeline seed when first-use compiles show in the capture. `prepared`
- Sound **must** play without gaps: no underrun in the log over the 30-minute session, and speech in time with the picture. `sound`

## 3. On-screen gamepad

- **Must** be there at first start, with every control the game uses. A game played wholly by touch may start with it off. `pad-controls`
- **Must** not cover health, maps, prompts or subtitles. Move controls with `overlay` rows in the profile. `pad-clear`
- The menu button **must** stay on screen while no controller is attached, even with the gamepad off. `pad-menu`
- On or off **must** be the player's choice in the pause menu and be kept between starts. `pad-choice`
- Its size follows the screen's density; size and opacity **should** be the player's choice too. `pad-look`

## 4. External controllers

- **Must** work over Bluetooth and over USB-C, connected before the start or during play. Connecting or losing one **must** never restart or close the game. `ctl-connect`
- The gamepad on screen **must** hide within 2 seconds of a controller connecting, and come back when the last one goes, without a restart. `ctl-hide`
- Both sticks, the D-pad, all face and shoulder buttons, analog triggers, stick clicks, − and + **must** reach the game. Confirm and back sit where the Switch has them. `ctl-keys`
- **Must** be tested with at least one real controller. A virtual one proves the mapping, not the pairing. The README names the controller. `ctl-real`
- Rumble **should** work on controllers that support it. `ctl-rumble`
- In a game with local multiplayer, a second controller **should** be the second player. Places go by the first key pressed, and in a one-player game every controller is player 1. `ctl-two`
- A controller that drops out in play **must** not leave a button or stick held. `ctl-drop`

## 5. Menus, cheats and enhancements

- The pause menu and every page in it **must** be usable from start to finish with a controller alone and with touch alone. `menu-use`
- Holding Select and Start together (− and +) **must** open it on any controller, as do Mode and Android's Back. A profile may turn the button pair off (`DM_MENU_CHORD=0`) only if the game itself uses it, and then says how to open the menu. `menu-chord`
- The game **must** stop while the menu is open, sound included. `menu-pause`
- All known cheats that work on the shipped build **must** be in the **Cheats** page, each one checked in the game or marked as not checked. `cheats`
- Each cheat **must** be matched to the exact build ID, be off at first start, be named by what it does in plain words, and be reversible or marked as permanent. `cheats-form`
- If no cheats exist for the build, the README **must** say which sources were searched and when. `cheats-none`
- Every enhancement the port has **must** be in the menu: frame rate, picture mode and resolution, and any game-specific option. None may need a file edit or a computer. `options`
- A cheat or option that can harm a save **must** say so before it is switched on: the menu asks for a second press. A one-time cheat always does; any other needs `1` in the `save` column of its `.meta.tsv`. `save-warning`

## 6. Metrics overlay

- Every port **must** have an FPS counter that **Show FPS** in the pause menu turns on and off, with touch or a controller, and the choice **must** be kept. `fps-counter`
- The counter **must** be off at first start in a `playable` port. It may be on while a `wip` port is being measured. `fps-off`
- The counter **must** show displayed pictures, not pictures drawn. `fps-shown`
- The detailed view (`DM_VK_METRICS=1`) hides with the same switch. Hidden, it **must** cost nothing measurable. `fps-free`

## 7. Icon and launch screen

- The app **must** carry the game's own icon as an adaptive icon and the game's proper name. The drawn gamepad is only for test builds (`org.nx2a.<name>.test`): `mkapk.py` refuses any other app without a picture. `icon`
- The app **must** open on a launch screen with a background and the game's icon, not a black or white window, and hold it until the game draws. `launch`
- If the first picture takes more than 10 seconds on a first start, the screen **should** show that work is going on: a light runs to and fro under the icon. `launch-busy`
- `mkapk.py` makes both from the one `--icon` picture, so a recipe passes it. For a dump without a picture, `NX2A_ICON=<square PNG>` gives one to any build.

## 8. Saves, pausing and stability

- A save **must** survive: write one, force-stop the app, open it and load it. `save`
- The game **must** come back from Home, a locked screen and a phone call after 10 seconds and after 10 minutes, with its sound and at the same place. `resume`
- Turning the device, opening a foldable, and a change of dark mode, language or font size **must** not close the game. `config`
- An update installed over the old app **must** keep saves and settings. That needs the same signing key and package name. A finished port has no `.test` package. `update`
- There **must** be no crash and no freeze in 60 minutes of play, and no steady growth in memory. `stable`
- After 30 minutes of play the last 5 minutes **should** be within 5% of the first 5. The README gives the device's power mode. `heat`

## 9. Picture, text and language

- There **must** be no missing models, wrong colours or flicker on the tested route. Known faults are listed in the README. `picture`
- The picture **must** keep its shape on 16:9, 16:10 and phone-wide screens. `shape`
- Names and other text **must** be possible to type with touch and with a controller. `text`
- The game **should** start in the device's language if it has it. A language chosen for the port wins. `language`
- Movies **must** play, with sound, and be skippable where the game allows it. `movies`

## 10. Install and storage

- A person who has never built one **must** be able to go from their own dump to the running game with the app and the README alone. `install`
- The README **must** give the size on the device, the free space needed, and whether the data can sit on a microSD card. `readme-size`
- The port **must** say plainly if a device cannot run it, before the long copy starts. `refuse`
- Keys, game files and FPSLocker configs **must** never be shipped. Icons and saves from a dump stay with the player. `legal`

## 11. Evidence

A claim counts only with its record. Each game keeps its records in `games/<title ID>/standards.tsv`, one row a rule: the rule's name, the result, date, device, build, and what was seen.

| Result | Means |
|---|---|
| `pass` | seen to hold, on the device and build named |
| `n/a` | the game has nothing the rule is about; the row says why |
| `open` | not met, or not tried; the row says what is missing |

Who proves a rule:

- **The tools**, in every app they make. `mkapk.py`, which every way of building goes through, refuses an app that breaks a rule it can see, and prints what the game has not proven yet. These rules take no row.
- **`python devtools/standards_check.py <title ID>`**, on a connected device with the game installed. It tries the menu, a virtual controller, the launch screen and the pauses, and writes the rows.
- **A person**, for what has to be played, heard or held. Add the row by hand.

`python porttools/android/standards.py <title ID>` lists what is left. The test suite refuses a status the rows do not carry.

The game's README gives, for each measurement: date, device, Android version, build, picture mode, frame rate target, route, length, displayed FPS, 99th percentile, longest gap and gaps over 50 ms.

- At least one `benchmark` row in the profile **must** cover normal play. The heaviest known scene has its own. `benchmark`
- Use `python devtools/frame_pacing.py --profile <title ID> --benchmark <name>`. The on-screen counter is not evidence.
- What was not tested **must** be listed as not tested. `untested`
- A change to the shared code is checked on at least one game of each kind it touches: NVN, direct Vulkan and 32-bit.

## 12. What each status means

| `status` | Requires |
|---|---|
| `experimental` | It builds. Nothing is promised. |
| `boots` | It reaches the title screen. |
| `wip` | It can be played, and every must of sections 3 to 7 has a row, the open ones too. |
| `playable` | Every must in this document, with the evidence: no row open. |

Ports that had their status before these checks keep it while the gaps in [PORT_ASSESSMENT.md](PORT_ASSESSMENT.md) are closed. They are named in `tests/fixtures/standards_before.txt`, which only gets shorter. A new port gets its status only by the table above.

## Release checklist

Copy this into the game's README or the pull request.

```markdown
- [ ] 30 FPS held on every route; 60 FPS held, or the README says why not
- [ ] Game speed 98-102% of the wall clock at every rate offered
- [ ] Warm route without a hitch; first run and 30-minute session within limits
- [ ] No sound gaps in 30 minutes
- [ ] On-screen gamepad complete, covers nothing important
- [ ] Real controller: Bluetooth and USB-C, connected before and during play (name it)
- [ ] On-screen gamepad hides, and comes back; the game never closes when a controller comes or goes
- [ ] Pause menu opened and every page used with the controller only, then touch only
- [ ] All known cheats in the menu and checked, or the search recorded
- [ ] Every enhancement in the menu
- [ ] FPS counter off at first start, turns on and off, choice kept
- [ ] Adaptive icon, right name, launch screen until the first picture
- [ ] Save survives a force-stop; app comes back after 10 seconds and 10 minutes
- [ ] Update over the old version keeps saves
- [ ] 60 minutes without a crash; memory steady
- [ ] Text entry by touch and controller; movies play with sound
- [ ] README: size, space, device, measurements, known faults, what was not tested
- [ ] `python porttools/android/standards.py gate <title ID>` prints nothing
- [ ] `python -m unittest discover tests` passes
```
