---
quick_id: 261222-ovg
status: complete
---

# Summary: the cook writes the negation of a shared compare as the opposite compare; Stellar Blade's hair is dark on the Y700

Made in a clean worktree at 38567a79 (the main tree's `shader_vk.py`, `porter/pipeline.py` and `shaders.md` carry another
session's uncommitted changes), then committed on `feat/android-switch2-perf` when the user asked (2026-12-22): the code, test
and reference docs as aa2882ea fix(vk), this folder and the state row in the commit after it. Nothing pushed. The other
session's edits in the main tree are kept: the change was merged into those three working files.

| File | Change |
|---|---|
| `nxnative/dm/android/tools/not_compare_spv.py` | new: `lower(binary)` returns the module and the number of negations rewritten |
| `nxnative/dm/android/tools/shader_vk.py` | every module through it after its last rebuild, before its reflection; one count line |
| `porter/pipeline.py` | the file in the Vulkan shaders stage key |
| `nxnative/dm/gfx/tools/dmsh_chain.py`, `nxnative/dm/gfx/nvn/dmsh_chain.h` | the file in the chain's FILES; version 6fa6ed7d4048 -> 8d745a700daf |
| `tests/test_vk_not_compare.py` | values equal before and after for id 0..15 and k in (-1, 0, 1, NaN); a compare with one reader stays |
| `nxnative/docs/reference/shaders.md`, `nxnative/docs/agents/symptoms.md` | "A negated compare with other users reads wrong on Adreno" and its index line |

Checks:

- `python -m unittest tests.test_vk_not_compare`: 2 OK. `python -m unittest discover tests`: 603 OK (8 skipped).
- The tool's output for the seven light shaders is byte-identical to the modules the tablet ran (probe `notc`).
- Tablet, gameplay on a save copy, three dumps: 0 of 1,376 / 969 / 1,388 hair pixels lit as white, against 22 to 37% before.
- Tablet, cutscene on a save copy (probe `notccs`, 20 cycles): Eve's hair dark, eyelashes and brows show, the suit no longer
  chalk white. Both runs ended with the game stopped and the play settings restored.
- A 1,513-shader sample of the game's 98,334: 1,035 modules change (5,086 negations), all pass `spirv-val`, 2.1 ms a shader.
- The whole set through the pass (`build_all_notc.py` in the game folder's hair tools, bundle `candidate-notc.dmsv`,
  SHA-256 `171c8c9d7444...`): 67,588 shaders change, 343,089 negations, 196 s on one thread.
- Tablet, that bundle, gameplay and cutscene on a save copy (probe `notcall`): hair dark (2 to 5% of hair pixels read just
  over the measure's threshold, a narrow highlight band), and far more changes than with the seven shaders: Tachy's suit
  black and yellow, Eve's green, tracks and blood decals on the ground, shadowed sand dark instead of pale. Same 53 `[RED]`
  lines of the same kinds, no shader missing, frame time p50 18.4 ms in both runs.

Play mode (the user's word, 2026-12-22): the Y700's play settings now name the all-shader bundle `candidate-notc.dmsv` in
place of `candidate-branch.dmsv`. The old settings file is kept as `env.play.branch-20261222.txt` in the scene-color work
folder, and the old bundle stays on the card.

Not done, and why:

- No cook was run through `shader_vk.py` with the pass: the tested bundle was made by applying `lower()` to a cooked
  bundle's modules. No game other than Stellar Blade was tested. The rule will change other games' shaders at their next
  cook; the values are equal by construction.
- Whether each change in the all-shader picture matches the real game is the user's to judge; none looks wrong to me.
- The chain header was generated in this worktree. With the main tree's other changes to `shader_vk.py` it must be generated
  again (`dmsh_chain.py --header`) when both land.
- The game has no profile folder in the repo, so there is no game README to update.
- Per-module `spirv-val` in the cook: left out (about 67,000 runs for this game); the sample above stands in for it.
- Still wrong in the picture: ragged, dotted hair edges; the shoulder piece and ground shimmer were not looked at.
