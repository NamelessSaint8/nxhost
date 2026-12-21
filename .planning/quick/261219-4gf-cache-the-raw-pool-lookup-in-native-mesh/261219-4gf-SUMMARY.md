---
quick_id: 261219-4gf
date: 2026-12-19
status: complete
---

# Summary

Run inline, without planner or executor agents: the change was already prototyped and measured, and the working tree holds other
uncommitted work. Nothing was committed. The tablet was not touched by this task (the measurement was made earlier the same night).

- `gmem_cache_spv.py`: `cache_lookup` accepts a closed branching search. Beyond the prototype it also refuses a search that calls a
  function or stores outside its own locals.
- `shader_vk.py`: the cache runs for native mesh programs (`require_mixed` off); a refused mesh helper keeps its uncached module.
- `probes/make_lookup_cache_proof.py`: `--short-circuit` (`build(..., short_circuit=True)`).
- `test_compute_capture.py`: one test, four cases (accepted and valid; return inside; store to a global; index read again).
- `dmsh_chain.h` regenerated (`f15ace57fb01`); `shaders.md`, the game note and `probes/README.md` updated.

| Check | Result |
| --- | --- |
| The 27 mesh modules of the game's bundle | cached; byte-identical to the modules measured on the Y700 (13.55 -> 5.22 ms a frame, 19.1 -> 22.8 fps) |
| The 105 modules the old tool accepted (16 vertex, 20 fragment, 69 compute) | byte-identical to the old tool's output |
| 12 compute modules | declined by both, as before |
| Short-circuit fixture, 8,192-row map | baseline, cached and both guarded modules byte-identical to the ones proved on the Adreno 840 |
| `nxnative/dm/gfx/tests`: `test_android*`, `test_compute_capture` | 98 pass, 24 skipped |
| `python -m unittest discover tests` | 594 pass, 8 skipped |
| `dm/tools/tests/test_docs.py` | 8 pass; the same 3 fail as before the change (missing note for `0100005027A18000`, `05-debugging.md` over length, 9 links to files not in this checkout) |
| `docs_symptoms.py --check` | current |

Open:

- A bundle with changed mesh modules aborts in the Adreno compiler on a cold compile in the game. The test app needs the pipeline
  cache seeded outside the game (`prewarm_mesh.py` in the work folder: 8 of 27 seeded). No shipped route exists.
- The bundle build itself was not rerun end to end: the rule was checked on the bundle's final mesh payloads, which is the point in
  the build where it runs.
- Applying the cache before the spirv-cross round trip would need no recognizer change; its output is not the measured one. Not tried.
- Task shaders and the nine uncached compute shaders with a read-only helper (about 2.9 ms a frame): not measured.
