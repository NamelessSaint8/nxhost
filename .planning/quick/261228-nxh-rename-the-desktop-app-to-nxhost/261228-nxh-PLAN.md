---
quick_id: 261228-nxh
description: Rename the desktop app from nx2android to nxhost
date: 2026-12-28
---

# The desktop app is called nxhost

The user, 2026-12-28: "It still says nx2android". The project is nxhost on GitHub; the app, its window and its downloads carried the first name.

1. Rename what a player sees: window titles and texts, the app, its executable, the archives, the Linux menu entry, README, INSTALL.md, ARCHITECTURE.md, RELEASE_CHECK.md, the release workflow, and the tests that pin them.
2. Keep the old name where changing it would break something:
   - the settings folder `nx2android`: it holds the signing key, and without it installed games cannot be updated (phase 15 decision);
   - the bundle identifier `io.github.namelesssaint8.nx2android`: macOS keeps its permissions for the app by it;
   - the header lines `datapack.py` and `fpslocker.py` write into a data pack: the recipes check those files' hashes;
   - links to shirai91/nx2android, `org.nx2a.*` packages, `NX2A_HOME`, the download User-Agent.
3. Verify: the whole suite, a local Mac build, `smoke_bundle.py` on it, and its real window.
