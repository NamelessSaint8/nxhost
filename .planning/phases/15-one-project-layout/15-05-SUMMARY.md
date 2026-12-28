---
phase: 15-one-project-layout
plan: 05
completed: 2026-12-28
---

# 15-05: taking work from nxnative

Commit `a80f59da`: `devtools/from_nxnative.py` with `game <title ID>` and `pick <commit>`, and six tests.

Against the real nxnative (`d8470df77`), in a scratch clone:

- `game 0100276009872000` copied its 4 files and unpacked the pipeline list.
- 80 commits since the last import: 74 clash in the same files as on the code before the move, 12 apply cleanly. In 4 the two differ by one documentation or test file; 2 had nothing to take.
- A pick refuses only when it would write over uncommitted work, not in every dirty tree as planned.
