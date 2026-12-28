---
quick_id: 261220-rcb
status: complete
---

# Summary: DM_VK_X_CUTANY=1 in the Ocarina of Time profile

- `nxnative/dm/games/0400486024DEC000/android.tsv`: `env DM_VK_X_CUTANY=1` with the measurement in its comment.
- Game note: section "Cuts before any pass take turning to 98% of frames on time (2026-12-20)" with the tn8c table,
  the tn8b trace finding and the picture check.
- `switches.md`: the CUTANY row says what it does now (LRZ touch kept) and what it bought Ocarina of Time.

Result (TB323FU, test app v26, four slots, performance level 2): turning frames on screen on time 91-92% -> 97.6-98.5%,
29.3-29.4 -> 29.9-30.0 fps (one window 28.6 from a single 0.85 s stall). Still: 30.0 fps, 0 flagged frames either way.

Verified: `python -m unittest tests.test_architecture` OK. No code change. Not committed (commit only when asked).
Not checked: a warm (third-in-a-row) session with the switch; the player's own build (the profile line reaches it at the
next port).
