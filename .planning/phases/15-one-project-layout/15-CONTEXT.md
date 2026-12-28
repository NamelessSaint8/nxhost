# Phase 15: One project layout - Context

Gathered 2026-12-28 with the user. Status: ready for `/gsd-plan-phase 15`.

## Decisions (the user's)

- **D-01** The layout below. It replaces the idea of translating the project to Rust: the wish behind that was partly a repository that reads as one project. Rust stays open for single tools in `porttools/`, after a profile shows a slow one.
- **D-02** The fork owns its engine copy. No more subtree merges and no attempt to merge the two projects: priorities differ and the other side does not answer messages.
- **D-03** seedds/nxnative stays useful for two things only: significant tooling (Switch 2) and game library updates. The move must not make either harder.

## Layout

| New home | Holds | From |
|---|---|---|
| `gui/`, `porter/`, `packaging/`, `recipes/`, `tests/` | as today | unchanged |
| `engine/` | what runs on the device: `host/`, `gfx/`, `android/`, `ios/`, `mac/`, `third_party/`, `font/`, `sanitizers/`, and `LICENSE` (MIT, nxnative contributors: it must stay with this code) | `nxnative/dm/*`, `nxnative/LICENSE` |
| `games/` | one folder per title ID, `game.py`, the settings tables | `nxnative/dm/games/` |
| `porttools/` | tools a port or its build runs or imports | parts of `nxnative/dm/tools/`, `dm/gfx/tools/`, `dm/android/tools/`, `nxnative/scripts/` |
| `devtools/` | tools only a person runs | the rest of those folders, plus today's `devtools/` |
| `docs/engine/` | the engine's docs | `nxnative/docs/` |

- `probes/`: move the pieces still used by `tests/` and `recipes/`, then archive the rest. Ask the user before deleting anything.
- Do not rename the `nx2android` settings folder: it holds the player's signing key, and without that key installed games cannot be updated.
- Do not use `inspect/` or `tools/` as folder names: the first is a standard library module, the second is the ignored local toolchain folder (`porter/paths.py` `LOCAL_TOOLS`).

## Evidence (measured 2026-12-28, fork at fbfc8192)

- Last taken from the original: `65501fbb`, 2026-11-02 (`78799035` here). **Keep this ID**: every later comparison starts from it.
- The original is now 3,710 commits past it (`d8470df77`).
- Its `dm/games` has 2,075 folders this fork lacks. 647 hold a `game.tsv`; the rest hold only `pso_manifest.tsv.gz`, a prebuilt pipeline list for the Metal backend. 590 of the 647 use only settings this fork's `game.py` and tables name. Not tested: whether any of them ports or plays on Android.
- Single commits applied to this fork, each on its own, generated files and docs set aside:

| Kind | Commits | Apply without a code conflict |
|---|---|---|
| Games only | 969 | 801 |
| Tools | 566 | 65 |
| Host and graphics | 1,939 | 110 |
| Subject names Switch 2, NVN2, Ampere or SM86 | 122 | 4 |

- So games can be copied, but Switch 2 tooling has to be ported feature by feature, with their code as the reference. Many of these conflicts come from earlier commits the fork does not have.
- One single catch-up merge instead: 780 conflict spots in 123 files under `dm/host`, `dm/gfx`, `dm/tools` and `scripts`, 107 of them in the Metal-only `nvn_mtl.m`. Not planned (D-02). The move does not rule it out.
- The new folders do not make picks harder: 12 commits spread over the range gave the same conflicts, file for file, in the old and the new layout. All 12 had conflicts, so a clean pick through the map is still to be shown.
- 113 files outside `nxnative/` and `.planning/` name that folder. 344 Python files use `__file__`, 90 lines edit `sys.path`.
- Stage reuse keys hash a file's name and content, not its folder (`fingerprint()` in `build_ipa_from_nsp.py`), so a pure move keeps caches; a tool whose path lines change rebuilds its stage once.
- 58 of 174 Python tools in the six tool folders are named by no other code outside tests (a word search: check each before it moves).

## Taking things from the original after the move

Map their paths to ours, then let git do a normal three-way merge. Tried in a scratch clone:

1. Fetch by URL (`git fetch https://github.com/seedds/nxnative.git main`); no remote is needed.
2. Rewrite the trees of the commit and of its parent with the path map (`git ls-tree -r`, `git update-index --index-info` with a temporary `GIT_INDEX_FILE`, `git write-tree`).
3. `git merge-tree --write-tree --merge-base=<mapped parent> HEAD^{tree} <mapped commit>`.

The map needs one row per tool file once `porttools/` and `devtools/` split a folder. Leave out generated files and rebuild them here: `dmsh_chain.h`, `dmsh_chain.lock`, `dmsh_xlate_bin/`, `docs/agents/symptoms.md`, `docs/agents/game-patches.md`.

## Before the first move

- The open work of 2026-12-28 is committed. Still open: OpenWolf's five local files (`.claude/`), whose hooks point at the ignored `.wolf/`: commit them or keep them local.
- Merge `feat/android-switch2-perf` into `main` (73 commits ahead, 0 behind). Merge or drop `feat/player-launch-and-benchmarks` (1 commit not in this branch, in its own worktree).
- Record the baseline: suite result, CI host builds, and one port's data pack and native library hashes.

## Order

One folder at a time, each stage ending green: `nxnative/` to the root (15-01), `games/` out of the engine (15-02), the tools split (15-03), docs and rules (15-04), the way to take from the original (15-05). In each stage, one commit of pure `git mv` and a second one with only the path fixes, so history follows and the review stays small. No other code change in this phase.

Changed 2026-12-28 while planning: `games/` was to go first. Lifting `nxnative/dm` to `engine/` keeps the folder depth, so that stage is a prefix change and no reference passes through a `../..` form.

Rules to rewrite in the last stage: `nxnative/AGENTS.md:32` (tells agents to commit as seedds; at least 62 commits from 2026-11-02 to 2026-12-16 in the fork's own layout carry that name), `tests/arch_rules.py`, `.claude/CLAUDE.md`, both project skills, `docs/ARCHITECTURE.md`, `README.md`. Do not rewrite the pushed history.
