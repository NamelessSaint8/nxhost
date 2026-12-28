---
phase: 15-one-project-layout
plan: 03
completed: 2026-12-28
---

# 15-03: `porttools/` and `devtools/`

Commits `b8954f36` (334 pure renames) and `3858b77d` (paths, 580 files).

- Split by reach: a tool that `porter/`, `packaging/`, the profile readers or the engine's build files lead to is in `porttools/`, everything else in `devtools/`. `arch_rules.py` now fails on a tool in `porttools/` that nothing reaches.
- All tool tests are in `porttools/tests/`, those of `devtools/` included.
- `dmsh_xlate.csproj` could not change (its hash is in the committed translator), so `porttools/shaders/Directory.Build.props` tells it where the translator source is.
- `dmsh_chain.h` was already out of date before the move and was not remade.
- `regress.py` and `usage.py` refuse revisions from before the move.
