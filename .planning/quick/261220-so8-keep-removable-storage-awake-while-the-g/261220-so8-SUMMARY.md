---
quick_id: 261220-so8
status: complete
---

# Summary: keep removable storage awake while the game is in front

- `nxnative/dm/android/front_android.c`: `storage_keepawake_start()` after the env file is read. When the data root is
  not on internal shared storage, a detached thread reads 4 KB of `RomFS.img` (else `shaders.dmsv`) every 1.5 s at a
  random offset, page dropped first, while `!g_bg`. `DM_STORAGE_KEEPAWAKE=0` turns it off (read each tick, live).
- Docs: `switches.md` row, `docs/ARCHITECTURE.md` front-end list, game note section.

Measured (Legion Y700, test app v27, sessions tn9a and tn9b): card reads from adb 656-818 ms after 3 s or more idle,
19-60 ms after 2 s or less; inside the running game 12-15 ms with the keep-awake, 694-805 ms with it off. No
0.8-1 s stall in about 10 minutes of play with it on (one 468 ms stall during a swap-in burst, outside the replay). The
cold first turn is swap-ins, not the card: unchanged by the keep-awake (96.1% against 96.3% on time).

Verified: Android build (268 sources, 0 failed), `tests.test_architecture` OK. Not committed (commit only when asked).
Not checked: battery cost of the reads; a data pack on adopted storage only (the thread reads from the data root, which
was the portable volume here).
