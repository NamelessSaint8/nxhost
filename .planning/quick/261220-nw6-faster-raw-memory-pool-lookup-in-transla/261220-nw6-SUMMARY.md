---
quick_id: 261220-nw6
date: 2026-12-20
status: complete
---

# Faster raw-memory pool lookup for Ocarina of Time

## Result: no gain; the switch is removed

The translator's indexed pool lookup (`shader_vk.py --indexed-gmem-map`, 2 MiB hashed host buckets before the 13-step
search) made OoT's raw compute shaders slightly slower: 5.97 ms a frame with the buckets off, 6.26 ms with them on;
frame GPU unchanged (still 31.5 to 31.9 ms, turning 34.9 to 36.4). The buckets named only 27 of 4,511 ranges (2,031 of
5,320 MiB): each keeps the largest range hashed to it, so most lookups miss and pay an extra step. The picture is
unchanged. Details: game note, "The translator's indexed pool lookup does not help (2026-12-20)".

## What was done

- Host switch `DM_VK_X_GMEM_INDEX` (test app v26 only): added, measured, removed. `gfx_vk_gmem.inc`, `gfx_vk_exec.c`
  and `switches.md` are back to what they were; `build.py --only-compile` 268 sources, 0 failed.
- Work folder `pool-lookup-20261220/`: translator from current source, `cs-plain` / `cs-indexed` bundles of the 73 raw
  compute shaders (the plain build reproduces `bisect.dmsv`'s code byte for byte), `pack_indexed.py`,
  `bisect-indexed.dmsv`, per-window reports `tn7a-windows*.txt`, screenshot sheet `tn7a-sheet.png`.
- Session `tn7a` (test app v26, tablet to itself, performance level 2 throughout, no other-project runs). The
  other project's app (Interdict) was closed by the system's memory cleaner when the game loaded.

## Not done

- An exact page index (every range in one step). Ceiling about 2.6 ms of raw compute outside the test app's
  alternates, so at most a fraction of the ~6 ms a steady 30 while turning needs.
