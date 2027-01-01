---
quick_id: 261231-std
status: complete
date: 2026-12-31
---

# Port standards and assessment

- Written: docs/PORT_ASSESSMENT.md (66 profiles) and docs/PORT_STANDARDS.md; the seven games docs/PORT_STATUS.md left out; `tests/arch_rules.py` refuses a playable profile with the counter on.
- Corrected, all in shared code: the manifest declares every configuration change (a controller connecting could end the game); Select and Start together open the pause menu and a line says so;
  the left stick moves in the menu and the text entry; the menu is redrawn when a controller comes or goes; 32-bit games stop behind the menu; a launch screen; adaptive icons; the Fallout 4
  recipe passes its icon.
- Verified: the main suite, where the four failures of tests/test_from_nxnative.py are the unchanged project's on this computer; NDK r27c builds of the NVN (Smash Ultimate) and direct Vulkan (Super Mario
  Galaxy) libraries without a warning in the changed files; the APKs pass aapt2, zipalign (16 KB) and apksigner.
- Not verified: anything on a device. The 32-bit variant was compiled without Dynarmic: all files but `aarch32_cpu.cpp`, and no link.
- 2027-01-01: main merged for the pull request (FSR, seven recipes, four cheat files); the assessment's cheats, frame rates and icons follow it.
- Open: cheats for 13 playable games, real controller tests, a second player, five games under 30 FPS, benchmarks for the playable games. The order is in docs/PORT_ASSESSMENT.md.
