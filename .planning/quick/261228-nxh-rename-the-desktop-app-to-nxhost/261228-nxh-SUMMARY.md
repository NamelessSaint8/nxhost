---
quick_id: 261228-nxh
status: complete
date: 2026-12-28
---

# The desktop app is called nxhost

- Renamed: window titles and texts, `nxhost.app` / `nxhost.exe` / `nxhost`, the archives, the Linux menu entry, `packaging/nxhost.py` and `packaging/nxhost.spec`, the guides, the release workflow and the tests.
- Kept: the settings folder and bundle identifier (`nx2android`), data-pack header lines, upstream links, package names, User-Agent (reasons in the plan).
- "Your nx2android folder" reads "your settings folder"; INSTALL.md says why that folder has the old name and to delete an older `nx2android` app.
- Verified on macOS: 628 tests (9 skipped), a local ad hoc signed build, `smoke_bundle.py` "all checks passed", the real window titled nxhost, 65 Android games listed.
- Not verified: Windows and Linux bundles (the release workflow builds them), a signed build.
- Open: a port started from the Finder stops at the Vulkan shaders without `spirv-opt` (separate fix).
