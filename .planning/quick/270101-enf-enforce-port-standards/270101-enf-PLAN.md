---
quick_id: 270101-enf
description: Implement every rule of docs/PORT_STANDARDS.md and enforce it for every game that is built
date: 2027-01-01
---

# Enforce the port standards

The user, 2027-01-01: "implement all the rules set forth in PORT_STANDARDS.md and ensure they are enforced for each game we build".

Until now one rule is checked (`playable` with the counter on is refused). The rest is prose.

1. **One rule list.** `porttools/android/standards.py`: every rule with its section, must or should, and how it is proven (build, device, person). A test keeps it in step with the document.
2. **Evidence per game.** `games/<id>/standards.tsv`, data: rule, result, date, device, build, note. `playable` needs every must, `wip` needs sections 3 to 7 or the gap named. Profiles that
   had their status before this get a list that can only shrink.
3. **Every build is checked.** `engine/android/apk/mkapk.py` is the one place all apps pass through (porter, five recipes, the 32-bit tool): it refuses what a build controls and names
   what is not proven yet.
4. **What the runtime lacks.** Gamepad size and opacity in the pause menu, a second controller as player 2, a warning before an option that can harm a save, a sign of work when the first
   picture takes over 10 s, the cheat page opening on a row, the device's language at first start, game code out of the shared front end's blind spot (`.inc`, `0400` IDs in the rule check).
5. **The device check.** `devtools/standards_check.py` measures the rules a cable and a virtual controller can prove and writes them as evidence; the rest stays a person's.
6. Verify: whole test suite, NDK builds of the three kinds, one game of each kind on the tablet. Then the installed games are built again with it.
