---
quick_id: 261219-5tb
date: 2026-12-19
status: complete
---

# Summary

Run inline, without planner or executor agents: the change is one line of the bundle build, and the working tree holds other
uncommitted work. Nothing was committed.

- `shader_vk.py`: the read-only lookup cache also runs for vertex and pixel shaders (`st in ('vs','ps','cs','ms')`); a refused
  helper keeps its uncached module; compute keeps `require_mixed`.
- `dmsh_chain.h` regenerated (`4c64d3c771ff`); `shaders.md` and the game note updated. `gmem_cache_spv.py` is unchanged.

| Check | Result |
| --- | --- |
| The game's 16 vertex and 20 pixel modules with a pool map | cached by the same call the rule makes; valid; a second pass caches nothing; the loader's static preparation takes cached and original the same way |
| Y700, clone save, pass timing on, vertex and pixel modules cached | a face 15.87 -> 6.44 ms, faces 9.94 -> 3.99 ms a frame, GPU p50 42.0 -> 37.5 ms, p95 53 -> 41 ms; other keyed steps 19.87 and 19.88 ms a frame |
| Picture | ground 210 to 212 in 20 screenshots of the timed run and in the untimed boot; no crash |
| 43 recorded graphics pipelines with a changed module | compiled outside the game in 17.9 s |
| `nxnative/dm/gfx/tests`: `test_android*`, `test_compute_capture` | 98 pass, 24 skipped |
| `python -m unittest discover tests` | 594 pass, 8 skipped |
| `dm/tools/tests/test_docs.py` | 8 pass; the same 3 fail as before the change |
| `docs_symptoms.py --check` | current |

Open:

- With compute read-only helpers cached as well (not part of this change), three of five boots drew the forest without direct
  sunlight for the whole session. Neither group alone did it in two boots each. Not traced; a run that changes shaders needs
  its ground brightness checked.
- The bundle build was not rerun end to end. The measured modules are what the rule's call returns for the bundle's final
  vertex and pixel payloads.
- Displayed frame rate with only this change was not measured (frame time p50 38.0 to 38.4 ms). The target of a stable 30 fps
  is not reached: GPU p95 is 41 ms.
- A fragment still pays one full search for each buffer it reads (69 in a face fragment). A row hint shared between
  invocations is being tried in `lookup-hints-20261219/` in the game work folder.
