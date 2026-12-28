---
phase: 15-one-project-layout
plan: 01
completed: 2026-12-28
---

# 15-01: `nxnative/` to the root

Commits `a757f3b9` (3,504 pure renames) and `a18fcea1` (paths only).

- `porter/paths.py` has `SRC` (the source tree: the checkout, or the bundle's copy) and `ENGINE = SRC / "engine"`, in place of `NXNATIVE` and `DM`.
- The bundle keeps the sources in `src/`: its `ENGINE` id file and an `engine/` folder are the same name on a disk that ignores case.
- Names a player's data depends on did not change: `~/Library/Application Support/nxnative`, `nxnative Saves`, `org.nxnative.*`, `dm/` inside a packed app, the `nx2android` settings folder.
