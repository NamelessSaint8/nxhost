# AArch32 Android requirements

- [x] **A32-01** Execute original AArch32 Switch code on the arm64-only tablet, with native AArch64 builds available independently.
- [x] **A32-02** Verify the translated test APK and app-private files on adopted microSD, and the startup data and runtime evidence on portable microSD.
- [x] **A32-03** Run the title through `nnMain` and support its first worker threads with the correct 32-bit ABI, virtual memory, IPC, and TLS.
- [x] **A32-04** Reach playable first-mission gameplay with rendering, controls, sound, and save/reload.
- [x] **A32-06** Reach 30 displayed FPS in the stock A-1 Front Yard scene on the Y700, with active input and original game timing.
- [ ] **A32-05** Measure stock gameplay and the build-verified 60 FPS patch on the tablet. Report actual frame rate and pacing.

| Requirement | Phase |
| --- | --- |
| A32-01, A32-02 | 1 |
| A32-03 | 2 |
| A32-04 | 3 |
| A32-05, A32-06 | 4 |
