---
quick_id: 261223-h0n
status: complete
---

# Summary: a warp's lane walk is one clustered subgroup operation; the motion search of FSR 3 costs 1.35 ms less a scene

Made in the clean worktree beside 261222-wry and 261222-x3p. Committed when the user asked (2026-12-23), nothing pushed.

| File | Change |
|---|---|
| `nxnative/dm/android/tools/lane_reduce_spv.py` | new: `lower(binary)` returns the module and the number of walks replaced |
| `nxnative/dm/android/tools/shader_vk.py` | called after the shared-compare pass; one count line |
| `porter/pipeline.py` | the file in the Vulkan shaders stage key |
| `nxnative/dm/gfx/tools/dmsh_chain.py`, `nxnative/dm/gfx/nvn/dmsh_chain.h` | the file in the chain's FILES; version 518de8a2ef1c (covers 261222-x3p too: regenerate when one is committed alone) |
| `tests/test_vk_lane_reduce.py` | same bits for 64 lanes before and after; incomplete walks stay |
| `nxnative/docs/reference/shaders.md`, `nxnative/docs/agents/symptoms.md` | "A warp-wide minimum or sum walks all 32 lanes" and its index line |

Checks:

- `python -m unittest discover tests`: 606 OK (9 skipped).
- The pass gives the module the tablet ran, byte for byte (`12e12790292dfd94`, 35,784 -> 23,752 bytes); `spirv-val` passes.
- 9,450 lane values of that shader, old against new with random lanes active: all equal.
- Whole set of 98,334 shaders: three match (`12e12790292dfd94`, `40050aaf78fc2186`, `512d273174ce3121`); bundle `candidate-lanes.dmsv`.
- Tablet, docked, on a save copy: the search's largest step 3.91 -> 2.77 ms, its second 1.01 -> 0.71 ms; GPU a scene 37.9 -> 36.2 ms and 24.9 -> 25.4 drawn
  scenes a second standing, 21.5 -> 22.4 in the fight's first half (other runs of the old set: 21.0 and 21.2). The pictures look the same.

Not checked: a full cook through `shader_vk.py` with the pass in it (the three shaders were put into a copy of the finished set), another GPU than the Adreno 840.
