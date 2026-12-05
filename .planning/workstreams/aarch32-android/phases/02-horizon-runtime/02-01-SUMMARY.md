---
phase: 02-horizon-runtime
plan: 01
status: complete
completed: 2026-12-05
---

# Horizon runtime summary

The Legion Y700 ran the original title through `nnMain`, launched the first AArch32 worker with separate TLS, and resumed it after the main thread released a mutex. The game mounted its RomFS and read startup data from portable microSD.

The focused CPU, SVC, IPC, scheduler and filesystem tests passed. [Tablet evidence and build instructions](02-PROGRESS.md)
