---
quick_id: 261222-x3p
status: complete
---

# Texture reads of NVN2 graphics shaders whose handle merges words of the game's own table

Made in the same worktree, committed when the user asked (2026-12-23), nothing pushed.

- `BindlessElimination.cs`: under `ubo_texel_buffers`, words of the game's uniform buffers count as table words, and a bare word whose joined pair is there is dropped.
- `shader_vk.py`: a cook ends with a `[RED]` line for reads the translator removed; the 174 reads in 84 of Stellar Blade's 85,326 graphics shaders went unseen before.
- `tests/test_vk_nvn2_ubo_handles.py`, `shaders.md`: the game's own instructions with four values in the register; the rule, the check, the limits.
- Shader set `candidate-handles.dmsv` ran on the Legion Y700 from 2026-12-23 on without a new `[RED]` line.

No visible gain is proven: only 2 of the 1,119 shaders recorded in play had such a read. Limit: 69 shaders lose the sampler of two reads each and get the linear,
clamped stand-in. A full cook through `shader_vk.py` with all passes together has not been made.
