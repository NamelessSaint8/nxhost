# Kingdom Hearts Final Mix

The experimental Android profile covers program 1 of Kingdom Hearts HD 1.5 + 2.5 ReMIX, version 1.0.0. It uses the direct Vulkan bridge and mounts program 0's RomFS for collection settings.

## Save persistence

On the Lenovo TB323FU, the first save appeared in the Awakening slot list. The committed `KHFM.png` archive still had its previous contents when Android force-stopped the app two minutes later.

The game marks its in-memory archive dirty when it updates a slot. Its worker at `main+0x132f0` checks for dirty data after 601 seconds. The Android patch at `main+0x13354` reduces the interval to one second and retains the original save encoding and transaction. The patch checks the exact executable build and original instruction before applying.

On the same tablet with the patch applied, the first save reached disk within two seconds. The archive checksum was unchanged by force-stop and cold launch, and loading slot 01 restored the level 2 Awakening save point.

On the same build, returning from Android Home after 5 and 12 seconds restored the Awakening scene in the original process. The touchscreen opened both the host and in-game menus, and the Android gamepad fixture moved Sora and the camera.
