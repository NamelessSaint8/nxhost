---
phase: 15-one-project-layout
verified: 2026-12-28
status: open (CI has not run on the branch)
---

# Phase 15: verification

"Before" is `f14fb81e`, "after" is `a80f59da`.

| # | Criterion | Result | Evidence |
|---|---|---|---|
| 1 | `nxnative/` is gone, the README names each folder | met | `arch_rules.py`: no `nxnative/` folder; README, Layout |
| 2 | `porttools/` is what a port runs, `devtools/` what a person runs | met | `arch_rules.py`: every tool in `porttools/` is reached; an orphan put there makes it fail |
| 3 | Suite and CI host builds as before; a game ported before and after is the same or explained | met locally, CI open | below |
| 4 | `git log --follow` reaches the history before the move | met | 8 of 10 files tried. The other two (`regress.py`, Wonder's `game.tsv`) came through the import merge: `--follow` finds nothing for them before the move either |
| 5 | One command copies a profile, one applies a commit | met | 15-05-SUMMARY.md |
| 6 | No rule to commit under another name | met | no match for `seedds@` or `user.name=seedds` outside `.planning/` |

## Criterion 3

- Fork suite: 622 tests before, 628 after (six new), all pass.
- The engine's 179 test files, one by one: 160 pass before, 161 after, none worse. The 18 that fail also failed before.
- Every path a Python file computes from its own place: 1,017 name the same file as before, 36 named nothing committed before either.
- Dr Kawashima's Brain Training (0100ED000D390000), ported by both trees with the same C text and the source folder masked: APK and `libdmhost.so` byte for byte the same. Three small files differ: `.build` (the build folder's path), `mods/build_src.sha256` (the hash of the rewriter's own source, whose path lines changed) and the time in `nx2a-data.json`.
- With the C text as it is now, the library also differs in log texts that name a tool's path.
- The Mac host links. The macOS bundle passes its smoke test and ported the same game.

## Not checked

- CI, so Windows, Linux and the two host builds there: the branch is not pushed.
- Nothing ran on a device. An iPhone build was not made; only `build_ipa.sh`'s tested parts ran.

## What changes for people

- Each player's caches are built again once after updating. Saves, settings and the signing key are not touched.
- Apps already shipped link "Game setup" to `nxnative/dm/games/<id>` on `main`. That link breaks once this is merged.
