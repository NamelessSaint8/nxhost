---
quick_id: 261218-f8c
date: 2026-12-18
status: complete
---

# Summary

Run inline, without planner or executor agents: the instruction was worked out from the game's shader first. Nothing was committed.

- Translator: `AAtomsOne` in `InstEmitAmpereMem.cs` (0xf8c, an atomic add of 1 on shared memory, for the one encoding the game uses) and the
  shared-memory flag in `DecoderAmpere.cs`.
- Tests: two cases in `test_dmsh_ampere_mem.py` in the game's encoding. The first fails before the change with
  `Ampere instruction f8c ... is not implemented`; the second keeps another operation number refused.
- `dmsh_chain.h` regenerated (`215309deacc7`); the shader reference and the vendored translator's README name the instruction.

| Check | Result |
| --- | --- |
| `test_dmsh_ampere_mem.py` with `DMSH_TEST_XLATE` | 16 pass |
| `c7907bd589c55a4e` cooked for Vulkan | 1 of 1, `spirv-val` passes; reads as a count per texel value added into an R32Uint image |
| `python -m unittest discover tests` | 585 pass (8 skipped) |

Open: the meaning (add one) is read from the shader's structure, not from a disassembler; the picture on the Y700 with the shader in
the bundle. Five of the game's 13,011 compute shaders still do not cook (three handle refusals, 0x998 and 0x99c surface forms).
