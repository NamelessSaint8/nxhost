---
quick_id: 261220-dy9
date: 2026-12-20
status: complete
---

# Picture-quality trades for Ocarina of Time at 30 fps

## Done

- `nxnative/dm/android/gfx_vk_exec.c`: live switch `DM_VK_X_EVERY=N/<key>[,<key>...]` (row in `switches.md`).
- Test app v25 (`npu-every-switch`) built, installed, moved to the adopted microSD (`pm path` checked).
- Session `tn5a` (current foliage overlay): every trade measured in a light view, with a screenshot and a 6 s clip each.
  Sheets: `quality-trades-20261220/` in the game work folder.

## Measured (GPU mean, base 31.0 to 31.3 ms)

| Trade | Saves | Picture |
| --- | ---: | --- |
| Cube faces every 3rd frame | 1.9 ms | no change in a still view |
| Cube faces every 2nd frame | 1.2 ms | no change |
| Leaf compute every 2nd frame | 0.5 ms | no change |
| 427x240 pass `066f5daf12e43c71` left out | 0.4 ms | no change seen |
| 427x240 pass `3500af98dd8372cb` left out | 0.3 ms | plants' sun shadows soft, ground darker: dropped |
| Atmosphere chain every 2nd frame | 0.3 ms | flickers: dropped |

## Turning and thinner undergrowth (sessions `tn6a`, `tn6b`, `tn6c`, tablet to itself)

- Cube faces and leaf compute every 3rd frame: still view 1.7 to 2.4 ms saved (no visible change); turning 29.8 fps
  against 28.0 to 28.8 cool, but 0 to 1.3 ms saved warm (27.7 to 28.0 fps).
- Undergrowth layer off: nothing measurable saved, ground plants visibly gone. Dropped.
- Heat (third run in a row, GPU 54 to 67 °C) costs about 1 frame a second while turning.
- No trade reaches a steady 30 while turning: turning GPU p90 is 38 to 41 ms, so about 15% less GPU work is needed.
  Details in the game note, "The trades while turning, and thinner undergrowth".

## Open

- Done: the user chose every 3rd frame; `android.tsv` carries `env DM_VK_X_EVERY=3/65d281ec666939bc,50d3050cfa7cded5` (parsed by
  `android_profile.load`, `tests.test_architecture` OK). Takes effect at the next port.
- A steady 30 while turning needs picture-neutral GPU work (next candidate: the raw-memory pool lookup).

## Checks

- Host v25 build: exit 0, no `error:` lines. `tests.test_architecture`, `tests.test_vk_image_restore`: 4 OK.
