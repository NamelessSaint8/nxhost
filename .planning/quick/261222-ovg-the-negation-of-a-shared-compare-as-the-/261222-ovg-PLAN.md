---
quick_id: 261222-ovg
status: complete
---

# The negation of a shared compare as the opposite compare in the Android Vulkan cook (Stellar Blade's silver hair)

User (2026-12-22): "go ahead and run both candidates. We are so close." Eve's hair is white or silver on the Y700 where the game
has it black. The fix must be a general rule in the cook, not a per-game branch. Commit only when asked.

Cause (observed on the Legion Y700 TB323FU, Adreno 840, with output probes in the light shader):
- The seven deferred light shaders test `id == 5 || id == 9` before they light a surface with base colour 1 (subsurface profile).
- The translator writes one input of that test as `r316 = !r250`, where `r250 = id != 9` is computed once for two float selects too.
- `r316` reads true at every pixel while `id`, `r250`, `id >= 9`, `id != 5` and the flags before it read right.
- A test that computes its own compare is evaluated right. A variant with only the shared compare read again fails.
- Inferred, not shown: the driver's compiler mishandles the negation when it inverts a compare that has other readers.

## Tasks

1. `nxnative/dm/android/tools/not_compare_spv.py` from the scratch prototype: an `OpLogicalNot` of a compare with other users
   becomes the opposite compare on the same operands, where the compare holds at the negation (same block, or a bool local
   stored once in the function's first block).
2. `shader_vk.py`: run it on every module after its last rebuild and before its reflection; one count line.
3. Cache keys: the file in `porter/pipeline.py`'s Vulkan shaders stage key and in `dmsh_chain.py` FILES; regenerate
   `dm/gfx/nvn/dmsh_chain.h`.
4. `tests/test_vk_not_compare.py`: a glslang-built module evaluated before and after for every input, NaN included.
5. Docs: an entry in `nxnative/docs/reference/shaders.md` and its line in `nxnative/docs/agents/symptoms.md`.
6. Verify: the new test, `python -m unittest discover tests`, the tool's output against the modules the tablet ran.

## Out of scope

- Which part of the shape the driver needs. The rule rewrites every such negation.
- Putting corrected shaders into the shader set the installed app loads in play: the user's call.
- Ragged hair edges, the shoulder piece and ground shimmer.
