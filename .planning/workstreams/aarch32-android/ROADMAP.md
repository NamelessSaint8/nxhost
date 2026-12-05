# AArch32 guests on Android

Start with Luigi’s Mansion 2 HD v1.0.0 on the arm64-only Legion Y700. The goal is a playable nxhost port and a measured 60 FPS attempt.

- [x] **Phase 1: Translated startup.** Build the pinned A32 Dynarmic backend for arm64 Android. Map the original NSOs, run rtld, enter SDK initialization and report the first unsupported operation. Verify on the tablet with the APK and private files on adopted microSD and guest data and logs on portable microSD. Completed December 5, 2026.
- [x] **Phase 2: Horizon runtime.** Complete the memory, thread and service operations needed by the title through `nnMain`. Reuse existing host services where the guest command layout agrees. Cover 32-bit pointer conversion, TLS, per-thread CPU state and shared exclusive access with focused tests. Completed December 5, 2026.
- [x] **Phase 3: Playable Android port.** Bridge AAPCS32 and the NVN entry points into the existing Vulkan renderer. Package RomFS and shaders with the experimental AArch32 builder. Verify the title screen and active first-mission play with controls, sound and save/reload. Completed December 5, 2026.
- [ ] **Phase 4: Frame pacing.** The stock A-1 scene reached 30 displayed FPS with movement on December 5, 2026. The later build-matched 60 FPS comparison remains open.
