# Horizon runtime progress

On December 5, 2026, the arm64 Android test APK ran the original Luigi’s Mansion 2 HD `nnMain` at guest address `0x008c25e4` on the Legion Y700. It borrowed a 16 KiB stack from the main module’s BSS, created and started the first worker, and executed the worker's original SDK entry at `0x04a71318`. The trace shows thread `0x1002` with its own TLS, blocking on `ArbitrateLock`, resuming after thread `0x1001` called `ArbitrateUnlock`, then waiting for an applet notification.

The scheduler preserves per-thread register and TPIDR state, shares guest memory and the exclusive monitor, and switches cooperatively. The A32 `CreateThread` ABI takes priority in r0, entry in r1, argument in r2, stack top in r3 and core in r4. It returns the Result in r0 and the handle in r1. The borrowed source stays inaccessible while the stack mapping is active.

The title mounted its real RomFS on portable microSD and read the file map and flow data. Dynarmic now executes the legacy A32 data memory barrier used by the SDK's atomic operations. With that support, a tablet run reached the SDK's 32 MiB graphics transfer-memory request. The typed graphics and display hooks reuse the existing host pool and window services and carry guest-only 32-bit display handles. The tablet reached the initial NVN procedure lookup.

Evidence is under the title’s external `Android/records/aarch32` directory. `device-aarch32-display.log` records the worker, RomFS, and display calls. `device-aarch32-transfer-memory.log` records the original SDK path into `CreateTransferMemory`. `device-display-storage.txt` records the adopted APK and private directory paths and the portable data paths. `romfs-host-sha256.txt` and `romfs-device-sha256.txt` record the matching 6,508,187,677-byte image. The Android boot APK remains an experimental developer build.

## Reproduce the startup build

```sh
python nxnative/dm/android/tools/build_dynarmic.py --ndk "$NDK" --out "$WORK/dynarmic"
python devtools/aarch32_boot.py "$SURVEY/extract" --ndk "$NDK" \
  --dynarmic "$WORK/dynarmic/prefix" --out "$WORK/boot" \
  --sdk-init-hooks --trace-svc --romfs-image "$ROMFS_IMAGE"
```

The files are published together under `$WORK/boot/artifacts`. Use the adopted volume for the test APK and private app files. Stage the data pack under the portable volume’s package-specific files directory with the manifest last, before launching the test app.
