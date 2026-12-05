# Translated startup verification

**Status:** Passed on December 5, 2026.

The debug APK ran on the Lenovo Legion Y700 TB323FU, which reports only `arm64-v8a`. Dynarmic translated the original runtime linker, which discovered and relocated five modules. The SDK then queried the guest memory ranges, main-thread priority and thread ID.

The adopted microSD supplied the APK and private app files under `/mnt/expand/78416e28-4857-4c38-a89f-20168dcb69e7`. The portable volume supplied the startup image and log under `/storage/6AEF-5710/Android/data/org.nx2a.luigismansion2.a32boot/files`. The startup image SHA-256 matched the host copy.

The NDK compiled the host and its pinned Dynarmic dependency. The native AArch64 release control build, the porter suite, and the focused AArch32 packer, CPU, SVC and IPC tests passed.

Evidence lives in the title’s external working folder under `Android/records/aarch32`. The evidence includes `device-storage.txt`, `device-before-csrng.log`, and `android-workflow.log`.
