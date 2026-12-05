---
phase: 01-translated-startup
plan: 01
status: complete
completed: 2026-12-05
---

# Translated startup summary

The optional Android boot build executes original 32-bit Switch NSOs through Dynarmic. The startup pack keeps guest code separate from the APK. The original runtime linker loads five modules and reaches SDK startup on the tablet.

The devtool builds the APK and a boot data pack from a porter survey extraction. `build_dynarmic.py` pins the translation dependency and gathers its notices. The standard AArch64 Android release build compiles without it.

The tablet evidence and tests are recorded in [01-VERIFICATION.md](01-VERIFICATION.md).
