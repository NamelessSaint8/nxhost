---
phase: 15-one-project-layout
plan: 04
completed: 2026-12-28
---

# 15-04: rules and guides

Commit `eb47a05c`. One line per folder in the README, no subtree rules, no rule to commit under another name.

Probes (113 files; nothing moved or deleted, the user decides):

- 49 are used by a test or a tool.
- 4 are used by nothing: `shaders/npu-f32-input.comp`, `npu-f32-output.comp`, `npu-u8-input.comp`, `npu-u8-output.comp`.
- 60 are named only by a page in `docs/`, by `probes/README.md`, or by another probe of this group: `vknvn2_replay.c` with its 29 `.inc` files, `cpuprobe.c`, `vkprobe.c` and `vksh.c` among them.
