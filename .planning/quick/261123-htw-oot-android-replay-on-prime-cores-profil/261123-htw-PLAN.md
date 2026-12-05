---
quick_id: 261123-htw
mode: quick
created: 2026-11-23
---

# OoT Android: replay on prime cores, profile parity and a first APK, scene-load memory, per-draw profile at 6 slots

Measured on 2026-11-23 (`frame-wait-20261123/CHECKPOINT.json`, external work folder):
- **Slot waits.** The game's presentation thread runs the replay and sleeps ~half of each frame in `slot_recycle`. OoT submits 6
  times a frame. At the benchmark's 3 slots the CPU leads the GPU by half a frame; at 6 slots (the default) indoors is +24-39%.
- **Scene-load memory.** All three 6-slot runs met the 512 MiB guard at the ~5246 scene load.
- **Prime cores.** The replay thread never ran on cores 6-7 by itself; pinning it there gave +2-10% at 3 slots.
- **Profile gap.** The shipped profile lacks the benchmark's settings, and no OoT APK has ever been built.

The user approved hand-assembling and installing the APK (the porter needs NSPs and the dump is extracted), and uninstalling it
afterwards.

## Tasks

1. **Replay on prime cores.** `hle_nvn.c`: without `DM_NVN_ASYNC`, each submitting game thread is placed once by
   `dm_perf_replay_thread` (`DM_PIN_REPLAY`). OoT `android.tsv`: `DM_PIN_REPLAY=prime`.
2. **Profile parity.** OoT `android.tsv` env for what the benchmark depends on: `DM_VK_SHADOW_POOL=1`, `DM_VK_LAZY_POOLS=1`,
   `DM_VK_CPU_BACKING=file`, `DM_VK_COMPILER_PURGE=1`, `DM_VK_IMAGE_BUDGET_MB=768`. Slots stay at the default 6, and no
   `DM_VK_CSKIP` (all compute costs nothing measurable).
3. **APK.**
   - Build: `build.py --lib` (debug), `mkapk.py` with package `org.nx2a.ocarinaoftime`, then `porter.datapack.build`. Inputs are the
     benchmark's rewritten modules (`bringup-20261115/device/mods`, identical to the device copy), the hard-linked RomFS
     (25 GB) and the benchmark bundle `06217fe1`.
   - Install with `porter.install`.
   - Test: push the benchmark save into the files folder and drive the same route with `DM_KEYS`. Compare the app's fps and
     pictures with the harness at the same settings.
   - Uninstall afterwards.
4. **Scene-load memory.** Sample memory, the allocation census and deferred frees around presents 5100-5400 at 6 vs 3 slots.
   Find what peaks at the load and cut it, so 6 slots completes the route under the guard.
5. **Per-draw profile at 6 slots on prime cores.** Re-profile the replay thread (`DM_VK_PROF`) and the thread states; pick the next
   per-draw lever.

Commit only this task's hunks (other sessions' edits stay unstaged). Docs: `switches.md` (`DM_PIN_REPLAY`), the OoT
`android.tsv` header and README.
