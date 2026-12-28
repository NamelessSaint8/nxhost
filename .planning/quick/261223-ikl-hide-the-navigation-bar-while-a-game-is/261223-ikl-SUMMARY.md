---
quick_id: 261223-ikl
status: complete
---

# Hide the navigation bar while a game is on screen

`hide_system_bars` in `nxnative/dm/android/front_android.c` asks for sticky immersive mode through JNI, beside the window flags. The device guide has the
symptom and the readable GPU clock. Committed when the user asked (2026-12-23), nothing pushed.

## Verified on the Legion Y700 (test app `hidden-bar.apk`, 13,330,070 bytes, installed with the user's go-ahead 2026-12-23)

| | bar on screen | bar hidden |
|---|---|---|
| sampling jobs while the game draws, one fight run | 2,023 | 0 in each of 6 runs |
| runs with a GPU hang (work queued, clock restarted) | 10 of 16 | 0 of 6 |

- The old count: two runs seen in the kernel trace, the other eight by the same mark in the log (a pause of 279-356 ms after a scene of usual GPU time). The new runs were all traced.
- By the old rate six clean runs in a row would happen by luck about once in 350 times ((6/16)^6).
- All five traced hangs: a sampling job 6-8 ms after the last finished job, the restart 277-280 ms after that job.
- One swipe from the bottom edge keeps the game in front, two leave it. Picture and on-screen gamepad unchanged.
- Whole test suite: 606 tests, 9 skipped, before the guide was edited.

## Left

- The other programs' jobs (the system's own screen parts, about one a second) still interrupt the game; no hang seen on one.
- Pauses with another cause: first builds of shader programs in play (50-80 ms each, kept afterwards), and a 0.1-0.3 s stop near 255 s of every run in which the
  game sends nothing. Neither is explained by card reads: 1 such gap in each fight had a read over 5 ms under way.
- Only checked on Android 16 with Lenovo's taskbar.
