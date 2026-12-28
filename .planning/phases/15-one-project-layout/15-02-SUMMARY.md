---
phase: 15-one-project-layout
plan: 02
completed: 2026-12-28
---

# 15-02: `games/` out of the engine

Commit `c35908d3` (1,566 pure renames). Its path fixes are in `3858b77d`, together with 15-03's: both stages change the same lines, so one check covers both.

The tables in `games/<id>/` were not rewritten, not even their header comments: the shader library stamps hash the whole files.
