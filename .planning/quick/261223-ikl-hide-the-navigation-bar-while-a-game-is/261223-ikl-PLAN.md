---
quick_id: 261223-ikl
status: complete
---

# Hide the navigation bar while a game is on screen

User (2026-12-23): "it seems like we're just about these as long as framerates and hitches are sorted". Commit only when asked.

Cause: the front end hides the status bar only. Android samples the picture behind a visible gesture bar every 100 ms (the compositor's RegionSampling
thread: 67 wakes in 6.9 s, 100 ms apart), and every sample is a graphics job that cuts into the game's. In the trapped pause of Stellar Blade on the
Adreno 840 the chip stopped on such a job: nothing finished for 270 ms, until the driver restarted the graphics chip's controller.

## Tasks

1. `nxnative/dm/android/front_android.c`: `hide_system_bars` through JNI, called in `ANativeActivity_onCreate` beside the window flags.
2. Build a test app. Installing it needs the user's go-ahead.
3. Verify on the tablet: Android reports the navigation bar as not visible, the sampling thread rests, a swipe still brings the bar, and the pauses of
   0.2 s and more over at least as many minutes of fights as were recorded before.

## Out of scope

A switch to keep the bar, committing, pushing, the tablet's own settings.
