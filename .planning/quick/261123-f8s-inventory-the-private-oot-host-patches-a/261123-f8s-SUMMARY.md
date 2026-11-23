---
quick_id: 261123-f8s
status: complete
date: 2026-11-23
commit: 99907d6a
---

# Bring the private OoT benchmark host's fixes into the repo

The inventory and classification are in `261123-f8s-PLAN.md`. Every general item (G1-G7) is now in the core, with A/B switches.
The game data (P1, P3) is in the OoT profile. One more item turned up while measuring:
- **P4 `mem_map_limit on`.** The private host compiled against a private `game.tsv` with this key. Without it, the repo host held
  300-480 MiB more and met the 512 MiB free-memory guard early.
- P2, the frame-4370 gate, was dropped: the outdoor meshes are first drawn around present 4500.

## Result (TB323FU, same save route, keys, bundle 06217fe1, seed cache; 3 slots, 768 MiB images)

| Segment (fps) | repo R3 a / b | private a5 (a4) |
|---|---|---|
| indoor approach | 13.20 / 13.81 | 14.08 (16.30) |
| transition | 7.82 / 7.81 | 7.75 (7.78) |
| flyover | 9.06 / 9.01 | 8.99 (8.97) |
| dialogue | 14.84 / - | 14.82 (18.18) |
| late walk | 8.97 / - | 8.18 (7.99) |

- **Pictures.** Frames 4500/5000, repo vs private: MAE 1.71-1.99 and 0.89-1.10% of pixels off by more than 40. Two private runs
  differ by 1.49-1.77 and 0.62-0.89%. The difference maps show the same foliage-edge shimmer and falling leaves, and no broken
  object. The repo host before (R0t/R1t) drew black silhouettes and streaks.
- **Isolation.** 10,240 draws selected by present 4632, all isolated, 0 missed (32 command buffers per submission sufficed).
- **R2 (without P4)** matched the pictures but met the memory guard at presents 4634 and 6240.

## Tests

- `tests/test_vk_image_pages.py`: page runs against a first-fit reference, 250k operations.
- `tests/test_vk_report_maps.py`: the map gives the scanned set's answers past its 4096 limit.
- Architecture, porter and shadow-pool tests: 66 OK.
- The staged tree (HEAD + this task's hunks only) builds alone: 267 sources, 0 failed.

## Not done / open

- The benchmark still sets `DM_VK_CSKIP` (ten compute programs skipped since 2026-11-14) and preloads mimalloc. Both are not in
  the profile, and the fps numbers leave that compute out.
- The OoT `android.tsv` does not yet carry the rest of the benchmark env: shadow pool, lazy pools, CPU backing, image budget,
  in-flight slots.
- `gfx_vk_exec.c`, `switches.md`, `gfx_vk_tex.c` and another game's README hold the Persona 5 Royal session's uncommitted edits.
  They were left in the working tree, out of this commit.
