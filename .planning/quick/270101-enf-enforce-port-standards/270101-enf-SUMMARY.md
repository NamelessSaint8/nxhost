---
quick_id: 270101-enf
status: complete
date: 2027-01-01
---

# The port standards are enforced

- **One rule list:** `porttools/android/standards.py` holds every rule of `docs/PORT_STANDARDS.md` by name, with its section, must or should, and how it is proven (build, device, person). `tests/test_standards.py` keeps document and list in step.
- **Every build is checked:** `engine/android/apk/mkapk.py`, which porter, the recipes and the 32-bit tool all go through, refuses an app that breaks a rule a build controls and names what is not proven yet.
- **Status needs evidence:** `games/<id>/standards.tsv` has one row a rule. `playable` needs every must, `wip` needs a row for every must of sections 3 to 7. 53 games that had their status before today are in `tests/fixtures/standards_before.txt`, a list that can only shrink.
- **Added to the app:** size and opacity of the on-screen gamepad in the pause menu, a second controller as player 2, a warning before an option that changes a save for good, a sign of work when the first picture takes over 10 seconds, the cheat page opening on a row, the device's language at first start.
- **The rule check sees more:** `.inc` files and `0400` title IDs count as shared code and game IDs too.
- **The device check:** `devtools/standards_check.py` measures what a cable and a virtual controller can prove and writes the rows.

## Checked

- **Three kinds of app on the Y700:** Link's Awakening (porter), Super Mario Galaxy (direct Vulkan) and Valkyria Chronicles (32-bit): 14 of 15 rows pass in each.
- **The open row is `resume`** in all three: Home and back after 10 seconds works. Ten minutes need `--long`, and the locked screen cannot be tried by a tool on a tablet with a PIN.
- **The tablet has its own versions back,** the same bytes as before the check. Left behind: shader caches and one older log file in the three apps.
- **Tests:** 663 run, 0 failed, 10 skipped.

## Not done

- Rumble goes to player 1 only.
- The recipes do not pass a game's languages on, so those apps start in the language of their profile.
- Direct Vulkan games do not have the black picture wait at the start yet.
- No real controller was used: `ctl-real`, `ctl-rumble` and `ctl-two` need a person.
- The installed games do not have this yet. They need one more update round after the merge.

