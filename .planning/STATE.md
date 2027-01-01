---
gsd_state_version: "1.0"
milestone: v1.0
current_phase: 12
current_phase_name: One command that verifies a change
status: planning
stopped_at: Completed 11-03-PLAN.md
last_updated: "2026-12-28T22:27:01.559Z"
last_activity: 2026-11-23
last_activity_desc: Phase 13 closed in the roadmap; Phases 1, 2, 11 and 13 complete of 14
state_head: a83693edea0c4ad2c476b9600c84848bd85ee41c
progress:
  total_phases: 14
  completed_phases: 4
  total_plans: 42
  completed_plans: 42
milestone_name: milestone
---

# Project State

## Project Reference

See: .planning/PROJECT.md (updated 2026-10-31)

**Core value:** A tester on any supported host (Windows x64, macOS Apple Silicon, Linux x64, Linux arm64) can take their own Switch dump and get a working port onto their Android device through the GUI, without help.
**Current focus:** Phase 12 — One command that verifies a change

## Current Position

Phase: 12 — One command that verifies a change
Plan: Not started
Status: Ready to plan
Last activity: 2026-11-23 - Completed quick task 261123-f8s: Inventory the private OoT host patches and port the general ones to the repo

Progress: [██████████] 100% (every plan written so far is complete: 42 of 42; phases 1, 2, 11 and 13 of 14 closed)

## Performance Metrics

**Velocity:**

- Total plans completed: 27
- Average duration: -
- Total execution time: 0.0 hours

**By Phase:**

| Phase | Plans | Total | Avg/Plan |
|-------|-------|-------|----------|
| 01 | 10 | - | - |
| 02 | 13 | - | - |
| 11 | 4 | - | - |

**Recent Trend:**

- Last 5 plans: -
- Trend: -

*Updated after each plan completion*
**Per-Plan Metrics:**

| Plan | Duration | Tasks | Files |
|------|----------|-------|-------|
| Phase 01 P01 | resumed | 3 tasks | 8 files |
| Phase 01 P05 | 3 min | 2 tasks | 3 files |
| Phase 01 P02 | 7 min | 3 tasks | 6 files |
| Phase 01 P06 | 9 min | 3 tasks | 9 files |
| Phase 01 P03 | 10min | 3 tasks | 5 files |
| Phase 01 P04 | 11min | 3 tasks | 11 files |
| Phase 01 P07 | 2 fix rounds | 3 tasks | 12 files |
| Phase 01 P08 | 3 sessions | 3 tasks | 7 files |
| Phase 01 P09 | 2min | 2 tasks | 5 files |
| Phase 01 P10 | 77min | 3 tasks | 4 files |
| Phase 02 P01 | 10 min | 2 tasks | 8 files |
| Phase 02 P02 | 4 min | 3 tasks | 8 files |
| Phase 02 P03 | 7 min | 3 tasks | 8 files |
| Phase 02 P04 | 8 min | 3 tasks | 12 files |
| Phase 02 P05 | 4 min | 3 tasks | 4 files |
| Phase 02 P06 | 5 min | 3 tasks | 6 files |
| Phase 02 P07 | 5 min | 3 tasks | 4 files |
| Phase 02 P08 | 3 min | 2 tasks | 5 files |
| Phase 02 P09 | 4 min | 2 tasks | 4 files |
| Phase 02 P10 | 8 min | 3 tasks | 9 files |
| Phase 02 P11 | 2 min | 2 tasks | 3 files |
| Phase 02 P12 | 4 min | 3 tasks | 4 files |
| Phase 02 P13 | 7 min | 3 tasks | 6 files |
| Phase 03 P01 | 8 min | 3 tasks | 10 files |
| Phase 03 P02 | 15min | 3 tasks | 6 files |
| Phase 03 P03 | 8 min | 3 tasks | 6 files |
| Phase 03 P04 | 8min | 3 tasks | 11 files |
| Phase 03 P05 | 8min | 2 tasks | 10 files |
| Phase 03 P06 | 4 min | 2 tasks | 6 files |
| Phase 03 P07 | 3 min | 2 tasks | 4 files |
| Phase 03 P08 | 25min | 3 tasks | 7 files |
| Phase 03 P12 | 6min | 2 tasks | 2 files |
| Phase 03 P09 | 15min | 2 tasks | 7 files |
| Phase 03 P10 | 8 min | 2 tasks | 2 files |
| Phase 03 P11 | 10min | 3 tasks | 5 files |
| Phase 03 P13 | 3 min | 3 tasks | 5 files |
| Phase 03 P14 | 10 min | 3 tasks | 2 files |
| Phase 03 P15 | 8 min | 3 tasks | 10 files |
| Phase 11 P01 | 20min | 3 tasks | 5 files |
| Phase 11 P04 | 3min | 3 tasks | 6 files |
| Phase 11 P02 | 15min | 2 tasks | 2 files |
| Phase 11 P03 | 45min | 2 tasks | 4 files |

## Accumulated Context

### Decisions

Decisions are logged in PROJECT.md Key Decisions table.
Recent decisions affecting current work:

- [Roadmap]: PySide6 6.12 on every host (Linux arm64 tester on glibc 2.39+, macOS testers on 14+), so no PySide6 6.8 fallback or per-arch lock
- [Roadmap]: BRDG-01 is whole in Phase 1, including the Windows Job Object and MSBuild node-reuse env that research had put in Phase 2
- [Roadmap]: GUI features are vertical slices (porter JSON command + view per phase); the new shell starts in Phase 3 beside `gui/app.py` and becomes the default in Phase 6
- [Roadmap]: DEV-06 (launch on device) and DEV-07 (logcat) stay in v1 per REQUIREMENTS.md, although research listed them as v1.x
- [Phase 01]: Runtime, build and dev deps each get their own .in and hashed uv lock; build/dev locks constrained by requirements.txt
- [Phase 01]: 01-05: frozen porter builds from <user dir>/engine/<ENGINE id>/nxnative; a missing or non-alphanumeric ENGINE id falls back to the bundle's own nxnative
- [Phase 01]: 01-05: other engine versions are pruned only by the start that installs a copy
- [Phase 01]: 01-02: runlog prints its own log and error events, so a failed porter.upstream import still names its log
- [Phase 01]: 01-02: the cut-off key sweep prunes the top-level extract/ folder and never walks the extracted RomFS
- [Phase 01]: 01-02: LOGS_KEPT = 30 counts the new log (29 old ones stay)
- [Phase 01]: 01-06: CFBundleShortVersionString is the dotted numeric prefix of the fork tag (0.1.2 of 0.1.2-ns.1), 0.0.0 for hash builds
- [Phase 01]: 01-06: build_bootloader.py is required on Windows only; macOS and Linux bundles use PyInstaller's own bootloader
- [Phase 01]: 01-06: smoke_gui.py runs from the checkout through the frozen exe, so the bundle is not changed for the smoke test
- [Phase 01]: Porter._kill never signals a pgid <= 1; stop() before started falls back to QProcess.kill
- [Phase 01]: A stopped run ending by signal (CrashExit) reports 130 even with exit code 0; unstopped CrashExit with code 0 reports -1
- [Phase 01]: Failed downloads show their escaped cause and an Open log link inline; 130 shows cancelled
- [Phase 01]: test_bridge sets NX2A_HOME in setUpModule because test_porter sets its own at import
- [Phase 01]: 01-04: one-shot calls report done(obj, code, fail); the exit code alone is no failure (inspect exits 2 for an unportable game)
- [Phase 01]: 01-04: a one-shot whose owner is destroyed mid-call calls nothing and kills its own session (shiboken6.isValid guard)
- [Phase 01]: 01-04: port_build_error.jsonl records a port of a missing folder (machine-independent, names the folder); fake_porter --hang makes a one-shot hang
- [Phase 01]: The GUI needs Python 3.12+ (PySide6 6.12 drops a ref on True per signal emit, aborting 3.11); the CLI keeps 3.11+. Supersedes the GUI part of 'Python 3.11+ for dev runs'
- [Phase 01]: test_bridge skips on Python < 3.12 in CI too: a declared version floor, a deliberate exception to TEST-02's fail-in-CI rule
- [Phase 01]: Linux x64 floor is glibc 2.35 (PKG-03), not 2.34: the ubuntu-22.04 runner's libpython, libgcc_s, cairo, tcl and tk need it; user chose this over a container build or trimming (supersedes RESEARCH Open Question 4)
- [Phase 01]: fork-release retries stapler staple up to 4 times; notarization itself is not retried
- [Phase 01]: TLS trust: porter/tls.py context() loads the first host CA file only when the default store holds no CA; no truststore, no process-wide SSL_CERT_FILE
- [Phase 01]: G-01-7 fixed by what ships: packaging/hooks overrides drop PySide6's gtk3 theme and glib network plugin, the spec refuses libgio-2.0/libgtk-3; no GIO or Qt theme env var
- [Phase 02]: Build-folder lock: porter/lock.py OS lock on <tid>_build/.porter.lock; install finds the folder via the host-only sidecar <App>-data.build (D-14)
- [Phase 02]: Data pack swapped aside via <App>-data.old; datapack.recover runs first in build and porter install (HARD-07)
- [Phase 02]: Signing key published with os.link (no-clobber), not os.replace: two simultaneous first ports end with one signer
- [Phase 02]: An unreadable signing key is a required red doctor row, so porter port stops before any stage; mkapk.py never replaces it
- [Phase 02]: Existing group/other-readable signing key tightened to 0600 on POSIX on next use
- [Phase 02]: arch_rules join_literals joins a literal and the run after it, pairing left to right as rule 1 blanking does
- [Phase 02]: Ryujinx base is Ryubing Canary-1.3.351 (475615f) plus nxnative-local.patch (paths relative to ryujinx/, apply with --directory); the unmarked hunks are the fixed-input geometry path
- [Phase 02]: Toolchain downloads pinned in porter/pins.py (NDK r27c, platform-tools 37.0.1, .NET SDK 10.0.403); vendor-newest fallback only on 404/410, marked untested; NDK never falls back
- [Phase 02]: Archive member-name check applies to tar too (filter='data' alone strips a leading / and extracts)
- [Phase 02]: runlog.run refuses every command but doctor on a Python without the CVE-2025-4517 fix (floors or os.path.ALLOW_MISSING), error type PythonError
- [Phase 02]: HARD-06: a port never writes os.environ; every child gets self.env with an absolute dotnet and DOTNET_ROOT, profiles load by path
- [Phase 02]: HARD-09/D-15: disk check counts the scanned base, updates and DLC plus the build folder recursively, and re-checks after extraction (output volume too)
- [Phase 02]: Upstream overrides live in porter/upstream.py _overrides and raise AssertionError naming the attribute at import
- [Phase 02]: HARD-05/D-08: every reuse key is written last and whole through write_whole (temp file + os.replace) after its outputs are swapped in; the experimental profile copy goes through <id>.partial + swap_in
- [Phase 02]: D-09: the .port-running marker names the stage (rewritten at each stage start) and keeps every reuse key; the Phase 1 key sweep and its extract/ exemption are gone
- [Phase 02]: 02-07: an unknown porter tools --only name is a usage error: named message, exit 2
- [Phase 02]: 02-07: per-OS detection tests swap the module's os/sys for stand-ins instead of patching os.name (pathlib would build WindowsPath on POSIX)
- [Phase 02]: HARD-03/D-03: FPSLocker configs come from pins.FPSLOCKER; a 404 there falls back to v4 head, logged [RED] untested
- [Phase 02]: A pre-pin FPSLocker cache is used offline as commit unknown and flagged untested
- [Phase 02]: inspect reads language flags only from an extraction a port made (packed version first); none gives all 16 nacp.LANGUAGES
- [Phase 02]: GUI language box: 'English (default)' plus porter inspect's languages; the chosen code survives a re-inspect
- [Phase 02]: NuGet packages are pinned by content hash (obj/project.assets.json sha512) in pins.NUGET, generated by devtools/nuget_pins.py; every NuGet-backed build runs inside nuget.restored()
- [Phase 02]: Shared tool builds (restore, check, nx_extract build, translator .partial/build/swap) hold <user dir>/tools/.porter.lock with wait=True
- [Phase 02]: Zip links are checked in two passes: folder check as each link is made, then every link resolved once all exist (CR-01, order-independent)
- [Phase 02]: 02-12: each shader-translator key builds into <user dir>/tools/dmsh_xlate-<key[:12]>, chosen over holding the tools lock around the shaders stage (deadlocks on POSIX flock); reuse is re-checked inside the lock; the lock file is opened unbuffered so the holder read stays below the Windows-locked byte
- [Phase 02]: 02-13: links resolved in memory from the installed folder (_top), one rule for check and install (CR-04)
- [Phase 02]: 02-13: link resolution capped at 40 substitutions so loops are a BuildError on every Python (IN-06)
- [Phase 02]: 02-13: link names/targets must be printable ASCII; case-variant, duplicate and member-under-link refused (APFS)
- [Phase 02]: 02-13: installed toolchain renamed to .<folder>.old and restored on failure or cut-off swap (WR-05)
- [Phase 03]: setup --json is the readiness document; legal notice VERSION=1 accepted only via config legal <VERSION> --json
- [Phase 03]: prod.keys judged by key names and highest generation (master_key_XX or titlekek+key_area_key_application pair); values never leave porter
- [Phase 03]: desktop Exec quoting follows the spec exactly (literal backslash = four); paths with line breaks refused
- [Phase 03]: find_dotnet dedupes candidates by resolved path, keeping the earliest spelling (Homebrew's dotnet link asked once)
- [Phase 03]: hosttools.source_of falls back to 'known place' for LOCAL_TOOLS and find_dotnet's other fixed folders
- [Phase 03]: childenv.dotnet is the one env builder for dotnet children; Port.run uses it and Prepare (03-09) must too
- [Phase 03]: 03-03: a 206 for another offset discards the .part and re-requests without Range; only a 206 whose Content-Range starts at the part size is appended
- [Phase 03]: 03-03: rate (bytes/s) is added to unit-B progress events in runlog._wrap from upstream's eta, never in the engine subtree
- [Phase 03]: NDK rows are green only after a compile probe links an aarch64-linux-android29 program; only passes are cached in probe.json
- [Phase 03]: build.py copies probe.host_folder's arm64 rule, held equal by a source-text test
- [Phase 03]: require() returns every passing row's note and Port.run says each in the port log (community NDK, adb without -Z)
- [Phase 03]: TOOL-03 stays pending until 03-06 adds the udev fix
- [Phase 03]: 03-05: the wizard reaches a later start page by walking next() from the legal page, so QWizard's Back still reaches earlier steps (D-04)
- [Phase 03]: 03-05: every exit from the wizard goes through done(), which clears the gate and deletes it; Run/Continue setup with no setup answer asks porter again
- [Phase 03]: devices() reads the lines after the List of devices attached header, so a daemon notice on stdout cannot shift the header into the rows
- [Phase 03]: devices --json fix text comes only from porter literals chosen by state kind and os-release family; the plugdev user name from adb is never copied (T-03-21)
- [Phase 03]: Push -Z is gated per Adb by a cached hosttools.push_flags: one adb version, asked only when pushing
- [Phase 03]: gui/shell.py is a second window on gui/firstrun.py's protocol (fetch, recheck, set_ready); it imports nothing from gui/app.py and has no port_a_game in Phase 3
- [Phase 03]: tests/arch_rules.py 5b keeps gui/firstrun.py and gui/shell.py pure views: stdlib, PySide6 and gui.runner (+ gui.firstrun) only, no open(/write_text(/write_bytes(/QSettings; rule 6 reads hyphenated subcommands and call_json(<owner>, [...]) calls
- [Phase 03]: smoke_bundle.py bare_env_check runs frozen in fork-release and unfrozen in the suite; a missing tool row fails naming it (D-19)
- [Phase 03]: The linux-arm64 release job downloads the community NDK through the frozen bundle and requires an ok NDK row with the community note (TOOL-01)
- [Phase 03]: The D-10 fallback NDK recipe uses a bin/clang wrapper passing -resource-dir and --sysroot in a linux-arm64 host folder, documented only
- [Phase 03]: 03-12: the keys page saves on itemSelectionChanged, not currentItemChanged, so focusing the list never saves its first row
- [Phase 03]: Setup tools items get download {version,size} from pins only for names in downloadable, so arm64 adb never shows Google's x86-64 size
- [Phase 03]: porter tools --prepare calls pipeline.Port.translator unbound with a SimpleNamespace(tools, env, logs) so the translator key and folder are the port's own; nx_extract is built once in a temp folder
- [Phase 03]: 03-10: device polling follows the wizard's currentIdChanged (QWizard skips initializePage on Back); the next devices --json is scheduled 2.5 s after each answer, one call outstanding
- [Phase 03]: 03-10: the done page's No device yet note comes from the device page's last answer in this wizard (in memory, None when it never asked)
- [Phase 03]: 03-10: QWizard.NoDefaultButton only on the done page keeps Port a game the default
- [Phase 03]: 03-11: the progress line's speed is porter's rate; [k/n] joined with a space, the other parts with ' · '
- [Phase 03]: 03-11: the Prepare .NET tools chain follows only a download the tools page started; a failed Prepare is a note, never a blocker
- [Phase 03]: 03-11: Wizard.primary(i) makes a page's own primary button (done, tools) the default instead of QWizard's Next
- [Phase 03]: 03-13: _download treats a body shorter than have + Content-Length as a dropped link (retried ConnectionResetError); http.client.HTTPException is retried too
- [Phase 03]: 03-13: the probe cache is best-effort (per-process mkstemp + os.replace, OSError swallowed); only passes are cached
- [Phase 03]: 03-14: the Prepare guard lives in ToolsPage.start and in the chain, so neither the automatic chain nor the Prepare .NET tools button starts a run on a quitting window
- [Phase 03]: 03-14: colour(None, key) reads the application palette, so failed() keeps its one-argument signature
- [Phase 03]: 03-14: the banner restyles on the host window's PaletteChange (Gate.paint via an event filter), not on a setup --json answer
- [Phase 03]: 03-15: the Setup tab's Save and check writes only fields changed since the last load; every re-check reloads untouched fields from config.json (CR-01)
- [Phase 03]: 03-15: Porter.start refuses a second run (returns False) and emits started before QProcess.start; the Setup tab asks setup --json one at a time (WR-03/WR-04)
- [Phase 11]: A both run's result is additive: targets[] ({platform,status,out,reason}) sits beside the flat apk/data/app keys, because gui install_now() reads those and the bridge goldens pin the single-target shape (D-08)
- [Phase 11]: Both is a driver over two Port objects, each requiring its own toolchain: a host without the Android NDK fails Android and still builds the Mac app (D-04, D-06)
- [Phase 11]: Port.begin() owns the folder scan and the one-port-at-a-time lock; a both run's children inherit work/app/fam and never take the lock again (QUAL-13)
- [Phase 11]: MAC_NEEDS_MAC is one sentence shared by run_mac()'s refusal and a both run's skip reason, so the two cannot drift (D-03)
- [Phase 11]: The host compiles in CI as two independent path-filtered jobs named for their target (host-apple on macos-26 through the Makefile, host-android on ubuntu-22.04 through build.py); MACOS_MIN comes from the runner's SDK on the make command line, so dm/mac/min_os.mk keeps 26.6
- [Phase 11]: dm/host CFLAGS carries -Werror=implicit-function-declaration (never a blanket -Werror), and tests/arch_rules.py rule 12 fails by name when a dm/host source is missing from the hand-listed SRC that Android's glob would compile
- [Phase 11]: tool_lock.main(argv) returns 0 clean / 1 mismatch / 2 usage with the [RED] sentence in the MISMATCH constant; usage exiting 2 instead of 1 is the refactor's only code change
- [Phase 11]: Phase 11-02 target default (option-a, D-02 rule 4): on macOS only Mac app is ticked, everywhere else only Android APK; the other box stays tickable where the host offers it
- [Phase 11]: 11-03: the per-target rows are drawn on the `result` event and cleared by every `run()`, so the block has no empty state and a run that dies before `result` shows none (rules 15-16, 25)
- [Phase 11]: 11-03: `targets[].status` crosses exactly one map (STATUS_WORD / STATUS_GLYPH / STATUS_KEY) — the view never decides a target's outcome itself — and the stage tree is keyed by `(platform, k)` with the `<Target> · ` prefix only on events that carry a platform, so a single-target run reads exactly as before
- [Phase 11]: 11-03: `record.py` drives the both fixture as a real `porter port --platform both` (`cmd='port'`), because `runlog.run` only wraps — and so only stamps `platform` — when the command is `port` or `install`; it also takes a fixture name so one golden can be regenerated without rewriting the others

### Roadmap Evolution

- Phases 7–14 added (2026-11-04): the tooling and code quality workstream, plan of record `docs/TOOLING_PLAN.md` whose T0–T7 are these phases in order — measure what a port costs, make the cold shader stage predictable, one entry point for Android and Mac, saves between devices, the C host in CI, one command that verifies a change, guards from past incidents, upstream cadence. Requirements QUAL-01…QUAL-12; coverage 60 → 72. One edge into the GUI milestone: Phase 9 must land before Phase 4 is planned.
- Phase 11 re-scoped (2026-11-04, discuss-phase): the user asked for one-or-both targets chosen in the UI with the work following that choice, so Phase 11 now also delivers `--platform both`, the Port view's two checkboxes and per-target results. It absorbed Phase 9's GUI half (QUAL-07) and gained QUAL-13; Phase 9 keeps QUAL-06, whose CLI half already landed. Coverage 72 → 73.
- Phase 15 added (2026-12-28): One project layout. The user chose to own the engine copy rather than keep the `nxnative/` subtree mergeable, and to take only games and significant tooling from seedds/nxnative; it replaces Phase 14's criteria 1 and 2
- Phase 15 executed (2026-12-28) on branch `refactor/one-project-layout`: five plans done, checks pass locally (15-VERIFICATION.md). Open: CI on the branch, the merge, and what to do with the unused probes

### Pending Todos

None yet.

### Blockers/Concerns

- [Phase 1]: packaging/nx2android.spec refuses any PyInstaller but 6.22.3 (WR-03 fix): after recompiling requirements-build.txt to a newer 6.22.x, copy the stock QtGui/QtNetwork hooks into packaging/hooks/ again, keep the filter lines, then bump the version in the spec
- [Phase 1]: A root CA that exists only in the macOS keychain (TLS-inspecting proxy) is not trusted; the player can set SSL_CERT_FILE. Read the keychain (truststore) when a tester needs it
- [Phase 2]: Research: whether older platform-tools URLs stay downloadable after pinning
- [Phase 3]: Research: HomuHomu833 arm64 NDK (asset re-uploaded in place, so the pinned hash can drift; clang build parity with r27c; its glibc), minimum distro adb and when `push -Z` arrived (Debian 12 ships 29.0.6)
- [Phase 5]: Research: confirm `feature:android.hardware.vulkan.version` on the Y700 via `pm list features`, and `pm list packages --show-versioncode` reliability
- Upstream sync: merge shirai91/nx2android weekly (never rebase); keep edits to `pipeline.py`, `cli.py`, `gui/app.py` to hook lines

### Quick Tasks Completed

| # | Description | Date | Commit | Directory |
|---|-------------|------|--------|-----------|
| 261111-fxs | Cut Android Vulkan descriptor-collection CPU for atlas shaders (atlas set memo + per-submission env/format caches); code uncommitted | 2026-11-11 | 0dca94f1 | [261111-fxs-cut-android-vulkan-descriptor-collection](./quick/261111-fxs-cut-android-vulkan-descriptor-collection/) |
| 261118-nit | Align Android buffer-texture copies to the format block size, fixing Persona 4 Golden's rainbow textures (verified on the Y700) | 2026-11-18 | this row's commit | [261118-nit-align-android-buffer-texture-copies-to-t](./quick/261118-nit-align-android-buffer-texture-copies-to-t/) |
| 261123-1x3 | OoT Android: CPU shadow snapshot + memo + distinct words and typed shadow pool (repo host 2.5 -> 10.4 fps indoor), cheap diagnostics; CB_DRAWS/NVN_ASYNC no gain; code uncommitted | 2026-11-23 | 99378698 | [261123-1x3-oot-android-replay-cost-async-replay-sha](./quick/261123-1x3-oot-android-replay-cost-async-replay-sha/) |
| 261123-f8s | OoT: private benchmark host's fixes in the core (isolated mesh draws, report maps, host-sync fence, image pages, async image retire, app pool, mem_map_limit); repo host matches private pictures and fps | 2026-11-23 | 99907d6a | [261123-f8s-inventory-the-private-oot-host-patches-a](./quick/261123-f8s-inventory-the-private-oot-host-patches-a/) |
| 261123-oum | OoT: counted memory rewritten under queued draws (DM_VK_X_RACEWATCH) and tried copies at replay (DM_VK_UBO_SNAP): the black bands stay at six slots, three slots remain the cure (0 of 192 frames, twice) | 2026-11-23 | bd51c18f | [261123-oum-oot-android-constant-buffer-snapshot-at-](./quick/261123-oum-oot-android-constant-buffer-snapshot-at-/) |
| fast | Android replay: take a uniform-buffer texture/sampler pair in either operand order (`ubo_tex_handle`; a third of Stellar Blade's pairs were swapped, black scene); confirmed on the Y700 with a rebuilt APK | 2026-12-16 | branch feat/android-stellar-blade-nvn2 | - |
| fast | NVN2 shaders (Stellar Blade): register and uniform-register handle atomics, fetches, gathers and stores, 3D size queries, graphics texel-buffer fetches, handle proofs across loops and per half of a pair; title land, intro and first fight drawn on the Y700 with a trial bundle | 2026-12-17 | branch feat/android-stellar-blade-nvn2 | - |
| 261216-n87 | NVN2 compute: keep texture reads whose handles are composed from uniform-buffer words (Stellar Blade's depth of field, 541 -> 0 removed reads); confirmed on the Y700 | 2026-12-16 | branch feat/android-stellar-blade-nvn2 | [261216-n87-keep-nvn2-compute-texture-reads-composed](./quick/261216-n87-keep-nvn2-compute-texture-reads-composed/) |
| 261219-4gf | Android: raw pool lookup cached in native mesh shaders (closed branching search accepted; OoT forest mesh shaders 13.55 -> 5.22 ms a frame, 19.1 -> 22.8 fps on the Y700); code uncommitted | 2026-12-19 | uncommitted | [261219-4gf-cache-the-raw-pool-lookup-in-native-mesh](./quick/261219-4gf-cache-the-raw-pool-lookup-in-native-mesh/) |
| 261219-5tb | Android: raw pool lookup cached in vertex and pixel shaders (OoT environment faces 15.9 -> 6.4 ms each, GPU p50 42.0 -> 37.5 ms on the Y700; compute left out: no sunlight in 3 of 5 boots with every stage cached); code uncommitted | 2026-12-19 | uncommitted | [261219-5tb-cache-the-raw-pool-lookup-in-vertex-and-](./quick/261219-5tb-cache-the-raw-pool-lookup-in-vertex-and-/) |
| 261219-9x4 | Android: live switch DM_VK_X_PRESENT_SERIAL, a bit set of waits for the presenting thread and the game's other threads (OoT lost distant objects for one frame in 34 of 559 frames at three slots, 0 of 1,815 at two; holding the first submission alone still gave 46 of 989); measured with test app v16: 43 of 4,412 at four slots, 0 of 997 with bit 2 at about 20 fps against 25; bit 4 deadlocks; code uncommitted | 2026-12-19 | uncommitted | [261219-9x4-add-a-default-off-live-switch-dm-vk-x-pr](./quick/261219-9x4-add-a-default-off-live-switch-dm-vk-x-pr/) |
| 261219-ma1 | Android: live switches DM_VK_X_GMEM_NOWAIT and DM_VK_X_GMEM_PAGES for the raw global-memory wait (OoT at twelve slots: 0 of 6,176 frames with missing objects; the 11 ms wait removed changes no frame rate, the frame is GPU-bound at 26 to 27 fps still and about 19 turning; the tablet caps CPU clocks at 54% by policy); code uncommitted | 2026-12-19 | uncommitted | [261219-ma1-add-a-default-off-live-switch-dm-vk-x-gm](./quick/261219-ma1-add-a-default-off-live-switch-dm-vk-x-gm/) |
| 261219-ve9 | Ocarina of Time missing objects: cause found and fixed in the profile. The terrain's CPU-filled height and material tiles were never uploaded on Android (`DM_VK_TEXLOG=all`); `game.tsv` now sets `tex_flush_upload` and `tex_dirty_upload`. Test app v21: ring 8 clean in 3 of 3 boots (broken in 9 of 10), four slots 0 of 5,204 frames at 28.4 to 29.4 fps. Adds `DM_VK_X_RACEWATCH=2` and `DM_VK_X_RING`; code uncommitted | 2026-12-20 | uncommitted | [261219-ve9-ocarina-of-time-missing-object-fault-two](./quick/261219-ve9-ocarina-of-time-missing-object-fault-two/) |
| 261220-07m | Ocarina of Time: a lazy pool's swap losing game writes, counted and ruled out (0 of about 4,400 spans changed while copied); counter and guard removed again | 2026-12-20 | uncommitted | [261220-07m-oot-missing-objects-lazy-pool-swap-races](./quick/261220-07m-oot-missing-objects-lazy-pool-swap-races/) |
| 261220-2az | Ocarina of Time's one-second stalls: the GPU image file cache reads and saves on a microSD that sleeps (0.7 to 1.0 s after 4 s idle; internal storage 13 to 29 ms). The cache now backs off images that keep coming back (saves 46.9 to 22.7 per 1,000 presents); with its files on internal storage no restore over 28.7 ms and 29.9 frames a second in a still view; keeping pages did not help and is not in the profile | 2026-12-20 | uncommitted | [261220-2az-image-file-cache-churn-back-off-evicting](./quick/261220-2az-image-file-cache-churn-back-off-evicting/) |
| 261220-4ei | Ocarina of Time: the full barriers around compute dispatches cost nothing measurable (live switch DM_VK_X_NOCSBAR in test app v24, GPU 31.2 to 31.8 ms against 31.4 to 31.6; switch removed again). The frame rate depends on where the camera looks: GPU 31.9 to 38.6 ms over twelve headings (mean 35.0, four fit 30 frames a second); turning 26 frames a second on v23 (22.2 on v21); a 1,536 MiB image budget changes nothing | 2026-12-20 | uncommitted | [261220-4ei-live-switch-dm-vk-x-nocsbar-measure-the-](./quick/261220-4ei-live-switch-dm-vk-x-nocsbar-measure-the-/) |
| 261220-dy9 | Ocarina of Time picture-quality trades (live switch DM_VK_X_EVERY, test app v25): cube faces every 3rd frame save 1.9 ms with no change in a still view; leaf compute 0.5 ms; the atmosphere chain flickers; the second half of the session was spoiled by another project's tests on the tablet. Sessions tn6a-c (tablet to itself): every 3rd frame (cube faces + leaf) saves 1.7-2.4 ms still, 0-2 ms turning; undergrowth layer off saves nothing and strips the ground plants; heat costs ~1 fps turning; no trade reaches a steady 30 while turning (GPU p90 38-41 ms). The user chose every 3rd frame: in android.tsv. Next: picture-neutral GPU work | 2026-12-20 | uncommitted | [261220-dy9-picture-quality-trades-for-ocarina-of-ti](./quick/261220-dy9-picture-quality-trades-for-ocarina-of-ti/) |
| 261220-nw6 | Ocarina of Time: the translator's indexed pool lookup (2 MiB host buckets before the raw pool search) in 69 raw compute shaders, live host switch DM_VK_X_GMEM_INDEX in test app v26: compute 5.97 -> 6.26 ms a frame with it on (buckets name 27 of 4,511 ranges), frame unchanged; switch removed, result in the game note | 2026-12-20 | uncommitted | [261220-nw6-faster-raw-memory-pool-lookup-in-transla](./quick/261220-nw6-faster-raw-memory-pool-lookup-in-transla/) |
| 261220-rcb | Ocarina of Time: command-buffer cuts before any pass (DM_VK_X_CUTANY=1) in android.tsv. Turning frames on screen on time at 33 ms 91-92% -> 97.6-98.5%, 29.3-29.4 -> 29.9-30.0 fps; still views 30.0 fps and 0 flagged frames either way; turning clips no more one-frame changes (sessions tn8a, tn8c, test app v26, four slots). Trace tn8b: the GPU is fed except ~0.9 ms a frame; kgsl idle is inside its own work | 2026-12-20 | uncommitted | [261220-rcb-add-dm-vk-x-cutany-1-to-the-ocarina-of-t](./quick/261220-rcb-add-dm-vk-x-cutany-1-to-the-ocarina-of-t/) |
| 261220-so8 | Android front end keeps removable storage awake (4 KB read of the data pack every 1.5 s while in front, DM_STORAGE_KEEPAWAKE=0 off): the Y700 microSD took 0.66-0.82 s for a read after 3 s idle, the cause of the 0.8-1 s stalls in play; in-game probes 12-15 ms with it, 694-805 ms without. OoT cold first turn is swap-ins (pswpin = majflt), 96% on time with CUTANY either way; turning 29.9-30.1 fps, 98-99.8% on time (test app v27, tn9a/tn9b) | 2026-12-20 | uncommitted | [261220-so8-keep-removable-storage-awake-while-the-g](./quick/261220-so8-keep-removable-storage-awake-while-the-g/) |
| 261220-tjy | Image cache: DM_VK_IMAGE_SUPERSEDED_KEEP=<presents> (live, off by default) drops GPU-written images another image over their memory was written after; wseq now orders every GPU write; memory census classes idle GPU-written images. OoT first turn: swap-out 1.98 GB -> 14 MiB, Vulkan peak 7.58 -> 6.95 GB with 8, but frames on time unchanged (93.9%) and 40 s turns 88.7-92.2% -> 85.6-87.3% (images made again), so off | 2026-12-20 | uncommitted | [261220-tjy-drop-gpu-images-drawn-over-at-the-same-s](./quick/261220-tjy-drop-gpu-images-drawn-over-at-the-same-s/) |
| 261220-wph | Ocarina of Time: pipeline warm-up on (DM_VK_NOPREWARM=1 out of android.tsv and the player preset); first turn builds 8 pipelines instead of 169, worst frame 257 -> 110 ms (tn15a-c A-B-A). | 2026-12-20 | uncommitted | [261220-wph](./quick/261220-wph-turn-the-pipeline-warm-up-on-for-ocarina/) |
| 261221-2dj | Android presentation: DM_VK_PRESENT_DIVISOR=fit (and in the live DM_VK_PRESENT_CONTROL file) sizes the swapchain to take the game picture 1:1; Ocarina of Time stretch 0.54 -> 0.31 ms, turning on time 98.8-98.9% -> 99.6-99.7% (tn19a); in android.tsv and the player preset. | 2026-12-21 | uncommitted | [261221-2dj](./quick/261221-2dj-add-a-fit-to-picture-screen-image-size-t/) |
| 261221-2p0 | Ocarina work committed on local branch feat/android-switch2-perf (5 commits) and feat/android-stellar-blade-nvn2 merged in (4b58f7cc); the duplicated raw-memory wait switch made one, DM_VK_SPV_ALT rules combined; 600 tests OK, Ocarina host builds; nothing pushed | 2026-12-21 | 4b58f7cc | [261221-2p0](./quick/261221-2p0-commit-the-ocarina-work-on-a-local-branc/) |
| 261221-mkw | Mario Kart World test app on the merged branch: two host crashes from the Star Fox stand-ins fixed (chat GetRoomInfo zeroes the RoomInfo header; hle_new_event accepts a NULL write end); Ocarina levers measured in a parked race: no gain (GPU-bound, 43 of 52 ms); profile README updated | 2026-12-21 | f441d821 | - |
| 261221-l06 | Offline loopback TCP and the guest errno for the socket stand-ins (Star Fox's libuv wakeup pipes; empty-save boot abort): title at 30 fps, prologue after one A press; Ocarina of Time unchanged on the Y700 in A-B-A boots | 2026-12-21 | 0381147b | [261221-l06-offline-loopback-tcp-and-guest-errno-for](./quick/261221-l06-offline-loopback-tcp-and-guest-errno-for/) |
| 9 | Give misaligned sampled buffer textures an aligned copy instead of the zero dummy (Stellar Blade colour blocks); branch feat/android-stellar-blade-nvn2, confirmed on the Y700 | 2026-12-17 | 0f9789dd | — |
| 261218-f8c | Ampere: ATOMS without a data register (0xf8c) adds one, so Stellar Blade's counting compute shader `c7907bd589c55a4e` translates (dispatch skipped every frame before); ran on the Y700 from a bundle rebuilt with it (`candidate-hist.dmsv`) | 2026-12-18 | branch feat/android-stellar-blade-nvn2 | [261218-f8c-ampere-atoms-without-a-data-register](./quick/261218-f8c-ampere-atoms-without-a-data-register/) |
| fast | Android: temporal stand-in for NVN2's DLSS (`dlss_temporal`, `shaders/dlss_temporal.comp`), which takes the game's jitter out (Stellar Blade's shimmer), and `nvnWindowBuilderGetPresentInterval`; first version run on the Y700 (still views clean, combs along moving shadows), then fixed; confirmed on the Y700: 55% of still pixels flickering down to 3.7%, no measurable cost | 2026-12-17 | branch feat/android-stellar-blade-nvn2 | - |
| fast | Android shader build: trim the unused clip and cull distances from every geometry shader's `gl_in` (`trim_geometry_distances`); Stellar Blade's point-light shadow pass 400 ms -> 8 ms on the Y700, confirmed on the Y700 with the bundle's 121 geometry shaders swapped | 2026-12-17 | branch feat/android-stellar-blade-nvn2 | - |
| fast | Android: live experiment switch `DM_VK_GMEM_WAIT=0` skips the replay's wait for the GPU after raw global-memory writers when every pool is zero-copy (`vk_gmem_finish`; Stellar Blade spends 43.5 of 71 ms of replay per scene there); default unchanged; on the Y700 the still beach goes from 14 to 30 scenes a second and the first fight from 12 to 25 with the same picture, and 30 hold over 15 minutes | 2026-12-17 | branch feat/android-stellar-blade-nvn2 | - |
| fast | Android: `vkQueuePresentKHR` goes to a second queue of the same family when the GPU has one, outside the queue lock, so the replay's submits no longer wait while Android's `queueBuffer` sleeps for the buffer queued before (Stellar Blade's fight on the Y700: 8.8 ms a scene behind the lock); `DM_VK_PRESENT_QUEUE=0` keeps one queue; on the Y700 the lock wait falls from 8.7 to 9.4 ms a scene to 0.00 and the same 30 s of the fight go from 24.7 to 26.3 scenes a second to 27.6 to 27.9 (two runs each), same picture | 2026-12-17 | branch feat/android-stellar-blade-nvn2 | - |
| fast | Android: live cost-measurement switch `DM_VK_X_CSBAR=1/2/3` for the full barriers around every compute dispatch (source stage narrowed; none after; none at all), default unchanged; Stellar Blade's fight on the Y700 is bound by the GPU at 34 ms a scene and its 300 single-group dispatches take 23 µs each (7.0 ms a scene); measured on the Y700 2026-12-18 (still beach with each setting twice in turn, and the fight): 23 µs with 0, 1 and 2, 21 with 3, scene rate unchanged, so the barriers are not the cost | 2026-12-17 | branch feat/android-stellar-blade-nvn2 | - |
| fast | Android: while shaders are looked up, one block of the shader bundle is read every 2 s so removable storage stays awake (`DM_VK_STORAGE_AWAKE=0` turns it off); on the Y700 a microSD left alone for 5 s took 0.73-0.80 s for its next 4 KB read (11-57 ms awake) and Stellar Blade froze 0.85 s at a compute shader's first use in 15 of 17 runs; with a shell loop reading a block every 2 s the same read took 3.4 ms; in the app on the Y700 (three rounds each way at the still beach): no stall with it on (longest frame 53-62 ms), a 0.90-0.93 s frame in 2 of 3 rounds with it off | 2026-12-18 | branch feat/android-stellar-blade-nvn2 | - |
| fast | Android debug aids: `DM_VK_SPV_ALT` now takes a shader's file for every pipeline (it skipped skinned meshes, whose bone indices arrive as integers; the file declares them itself) and `DM_VK_UBO_DUMP` also writes each buffer texture, the index data and each vertex stream of the logged shader's draws; a pass trace names each attribute's own stream. Run on the Y700 with Stellar Blade: the dumps (126 files a capture) place both cloth-simulated meshes at Eve's back, the masked ponytail and the suit's translucent back piece, where the picture has them, and a flat-colour file for the back piece's fragment shader was taken live and dropped again | 2026-12-18 | branch feat/android-stellar-blade-nvn2 | - |
| 261222-ovg | Android Vulkan cook: the negation of a shared compare as the opposite compare (not_compare_spv.py); Stellar Blade's silver hair on the Adreno 840 is dark, 0 of about 1,380 hair pixels lit white against a third; with all shaders through it suit colours and ground decals too | 2026-12-22 | aa2882ea | [261222-ovg-the-negation-of-a-shared-compare-as-the-](./quick/261222-ovg-the-negation-of-a-shared-compare-as-the-/) |
| 261222-s7r | Android stand-in for NVN2's DLSS: a pass over the depth (dlss_dots.comp) marks the dot patterns of masked hair by the spread of their dots, and dlss_temporal.comp takes the frame as an even mean there (DM_VK_DLSS_DOTS, live); Stellar Blade's hair on the Y700 has smooth edges, 4.41 -> 4.00 levels from the 3x3 mean around Eve, for 0.4 ms of GPU a frame | 2026-12-22 | df5692ea | [261222-s7r-even-out-dot-patterns-in-the-dlss-stand-](./quick/261222-s7r-even-out-dot-patterns-in-the-dlss-stand-/) |
| 261222-wry | Android stand-in for NVN2's DLSS keeps detail finer than a sample (dlss_temporal.comp): drift judged as a mean over frames, a depth test for uncovered places, thin history filled in on screen; the dot pass and DM_VK_DLSS_DOTS are gone. Stellar Blade on the Y700: 6.23 to 5.02 levels from a 30-frame mean, standing hair 4.96 to 3.12; no strands yet while she runs | 2026-12-23 | 740511dc | [261222-wry-true-hair-and-shoulder-detail-the-dlss-s](./quick/261222-wry-true-hair-and-shoulder-detail-the-dlss-s/) |
| 261222-x3p | Shader translator: a handle that merges words of an NVN2 game's own table is traced (BindlessElimination.cs), and the cook counts reads without a handle in a [RED] line; 174 reads in 84 of Stellar Blade's 85,326 graphics shaders gave 0 | 2026-12-23 | 5d80c551 | [261222-x3p-graphics-reads-of-merged-table-handles](./quick/261222-x3p-graphics-reads-of-merged-table-handles/) |
| 261223-h0n | Android Vulkan cook: a warp's lane walk as one clustered subgroup operation (lane_reduce_spv.py); Stellar Blade on the Y700: motion search 3.9 to 2.8 ms, standing scene 37.9 to 36.2 ms | 2026-12-23 | 34720722 | [261223-h0n-lane-walks-of-a-warp-as-one-clustered-su](./quick/261223-h0n-lane-walks-of-a-warp-as-one-clustered-su/) |
| 261223-ikl | Android front end hides the navigation bar (hide_system_bars): Android's 100 ms sampling behind it hung the Adreno 840 for 0.3 s; Stellar Blade on the Y700: hangs in 10 of 16 fights before, 0 of 6 after | 2026-12-23 | 756f5c93 | [261223-ikl-hide-the-navigation-bar-while-a-game-is](./quick/261223-ikl-hide-the-navigation-bar-while-a-game-is/) |
| 42 | Android present: the picture a chip stop broke (the black flashes of Stellar Blade) is replaced by the one before (`gfx_vk_keep.inc`, `DM_VK_KEEP_PICTURE=0` live); on the Y700 40 stops with 0 dark pictures against 25 with 25 (fd752159) | 2026-12-24 | fd752159 | — |
| 261227-vc1 | Valkyria Chronicles (32-bit) plays its first battle on the Y700 at a steady 30 fps in Balance, with a cheat menu, installed on the microSD card from its recipe; HUD flicker on Adreno fixed; Ni no Kuni starts again and went from 5.9 to 29.5 fps | 2026-12-27 | 180ee3fa | [261227-vc1-valkyria-chronicles-32-bit-bring-up](./quick/261227-vc1-valkyria-chronicles-32-bit-bring-up/) |
| 261227-vc4 | Valkyria Chronicles 4 plays its first battle on the Y700 at a steady 60 fps in Balance, with its 12 DLC packs and 16 cheats, installed on the microSD card; NVN alpha test on Android; a rare start hang fixed | 2026-12-27 | 38a446fa | [261227-vc4-valkyria-chronicles-4-bring-up](./quick/261227-vc4-valkyria-chronicles-4-bring-up/) |
| 261227-bbh | Big Buck Hunter: Ultimate Trophy 0.1.2 plays on the Y700 at a steady 60 fps in Balance (48 hunts in 64 minutes, no late frame) with 11 cheats, installed on the microSD card from its recipe; barriers that only drop shader caches keep the render pass, the keep-awake read reaches the card; one graphics hang, cause not known | 2026-12-28 | 925274ea | [261227-bbh-big-buck-hunter-bring-up](./quick/261227-bbh-big-buck-hunter-bring-up/) |
| 261228-koa | Kingdoms of Amalur: Re-Reckoning 1.0.7 with Fatesworn plays from the first cave to Gorhart on the Y700 at 60 fps in Balance, a few single late frames, 14 cheats (13 proven), installed on the microSD card from its recipe; aPLib shader paks read, window pictures keep their own format, the coloured ground patches of Reckoning mode fixed | 2026-12-28 | 407b10ca | [261228-koa-kingdoms-of-amalur-bring-up](./quick/261228-koa-kingdoms-of-amalur-bring-up/) |
| 47 | A one-shot whose owner goes before its started signal: no RuntimeError on quit, no process left running (gui/runner.py, test_owner_gone_before_started) | 2026-12-28 | d2c1b0d8 | — |
| 261228-nxh | The desktop app is called nxhost (window, app, downloads, guides); settings folder and bundle identifier keep nx2android | 2026-12-28 | this row's commit | [261228-nxh-rename-the-desktop-app-to-nxhost](./quick/261228-nxh-rename-the-desktop-app-to-nxhost/) |
| 261229-mkw | Mario Kart World's playable speed on the Y700 (15-17 to 25-30 pictures a second in a race): one GPU write list per submission, replay and GPU work can overlap, texture feedback, faster atlas, the game's real-speed patch; the leaner shader set, FSR and the 1440 settings are still outside the project; a 0.3 s GPU hang now and then, mostly while the screen is recorded (the compositor's GPU job interrupts the game's), no cure found | 2026-12-29 | this row's commit | [261229-mkw-take-the-playable-mario-kart-world-fixes](./quick/261229-mkw-take-the-playable-mario-kart-world-fixes/) |
| 48 | Android shaders: a textureGather exactly on a texel centre reads the right four pixels on Adreno (`gather_bias` in dmsh_xlate, set by shader_vk.py), also with separate samplers; shaders of 11 games compared, not yet run on a tablet | 2026-12-31 | this row's commit | — |
| 49 | Stored pipeline lists are picked by the game's build ID alone, so a translator change no longer drops them (17 games got none since 2026-12-22); the port log says whether one is used; not yet run on a tablet | 2026-12-31 | this row's commit | — |
| 261231-rcp | Rebuild recipes for installed games that had none: Super Mario Galaxy 1 and 2 in the catalog (new flag `experimental`), scripts for Star Fox, Luigi's Mansion 2 HD and Ni no Kuni, commands for Kingdom Hearts Final Mix, Metal Gear 2 and Bravely Default II; each built from the dump and compared with the installed port | 2026-12-31 | this row's commit | [261231-rcp-recipes-for-games-without-one](./quick/261231-rcp-recipes-for-games-without-one/) |
| 261231-kit | Android recipes carry what the tablet had and they lacked: 26 pipeline lists, four cheat files, the better start settings of Tomb Raider and Resident Evil 6, Tears of the Kingdom's 60 fps settings; private packages of all installed ports are kept outside the repository | 2026-12-31 | this row's commit | [261231-kit-complete-android-recipes](./quick/261231-kit-complete-android-recipes/) |
| 261231-tab | What only the tablet's ports had is in the project: FSR 1.0 in both enlarging steps of Tears of the Kingdom (`DM_PRESENT_UPSCALE=fsr`, `SHADER_GLSL` in patches.py), a recipe for Mario Kart World with the lean atlas lookup, FSR, 1440 setting and overlap, Fallout 4's 12 slots; both rebuilds measured against the installed games on the Y700 | 2026-12-31 | this row's commit | [261231-tab-tablet-only-improvements](./quick/261231-tab-tablet-only-improvements/) |
| 50 | The `shaders.dmsv` checksums in nine game notes are right again, measured with full builds at `03ca5a68`, and each table names that commit | 2027-01-01 | this row's commit | — |
| 261231-std | Standards for every port (docs/PORT_STANDARDS.md) and an assessment of all 66 Android profiles (docs/PORT_ASSESSMENT.md); corrected in shared code: a connecting controller could end the game, Select and Start open the pause menu, the stick moves in it, 32-bit games stop behind it, a launch screen, adaptive icons; built with the NDK, not run on a device | 2026-12-31 | this row's commit | [261231-std-port-standards-and-assessment](./quick/261231-std-port-standards-and-assessment/) |
| 51 | The checksums in the five recipes without a named commit are measured again with full builds at `1df8f290` and name it; Fallout 4's shader checksum was outdated, Mario Kart World's game image had held eleven `.DS_Store` files; Fallout 4, Luigi's Mansion 2 and Star Fox have the new shader files on the Y700 (title screens checked) | 2027-01-01 | this row's commit | — |
| 52 | Big Buck Hunter, Kingdoms of Amalur, MOUSE P.I. For Hire and both Valkyria Chronicles have shader files with the texture-read correction on the Y700, and their recipe pages name `1df8f290` instead of five older commits, with new checksums for `shaders.dmsv` and three `env.txt` files; every changed shader passes `spirv-val`; only title screens and opening scenes checked; a change under `recipes/` now starts the two host checks that main requires | 2027-01-01 | this row's commit | — |

## Deferred Items

Items acknowledged and deferred at milestone close, most recent first:

| Category | Item | Status | Deferred At | Milestone |
|----------|------|--------|-------------|-----------|
| *(none)* | | | | |
| fast | Android missing-shader log and capture without the 256-key cap (nvn_hmap under a mutex): Ocarina of Time logged 330 keys on the woods run; the 88 skipped on the stream route fixed white Link (tn27b) | 2026-12-21 | 045b086c | - |
| fast | shader_vk.py skips a capture whose NVN2 mesh layout is refused ([RED] line) instead of ending the cook and the re-port; tests/test_shader_vk_capture.py | 2026-12-22 | adeac4a9 | - |
| fast | MOUSE: P.I. For Hire (Switch 2) port: profile, 27 cheats, translator, stencil and thread fixes, and a from-scratch recipe built twice with equal files; run on the Y700 | 2026-12-26 | 3dc176e3..eac2279e | - |
| 270101-enf | Every rule of docs/PORT_STANDARDS.md as data (`porttools/android/standards.py`), checked in every app build and by `devtools/standards_check.py` on the device; status needs evidence; gamepad size and opacity, player 2, save warning, sign of work; 14 of 15 rows pass on three kinds of app on the Y700 | 2027-01-01 | this row's commit | [270101-enf-enforce-port-standards](./quick/270101-enf-enforce-port-standards/) |

## Session Continuity

Last session: 2026-11-04T17:09:39.175Z
Stopped at: Completed 11-03-PLAN.md
Resume file: None
