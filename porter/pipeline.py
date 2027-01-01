# The port: a game folder (NSP / XCI) + prod.keys + the game's profile → <App>.apk and <App>-data/ (docs/ARCHITECTURE.md "The port"), or with --platform mac-app a
# double-clickable <App>.app for the Mac that runs the port (nxnative's engine/mac/pack_app.py); --platform both builds the two from one run (run_both, Android first).
# The steps every platform shares are upstream's (porter.upstream.nsp: scan, extraction, the shader split, stage reuse, progress); the Android ones are here:
# the rewrite for DM_TARGET=android, the Vulkan shader bundle, the host built with the player's NDK, the APK, the data pack and the install. The Mac ones are
# upstream's Mac-only build (DM_TARGET=apple, the Metal shader chain, the host Xcode builds, the app) driven from run_mac().
# Work files go where upstream's NSP script puts them, <game folder>/<title ID>_build/ (extract/, aoc/, shader/, logs/ are shared with an iOS build of the same folder),
# with each platform's own outputs in its android/ or mac/ folder.
import os, re, shutil, sys
from dataclasses import dataclass, field, replace
from pathlib import Path

from porter import childenv, config, datapack, fpslocker, install, nuget, paths, pins, profiles, recipes, toolchain
from porter.adb import Adb, AdbError
from porter.paths import ENGINE, SRC
from porter.upstream import BuildError, PROG, android_profile, game, nacp, nsp, profile_guess, say, standards

PY = sys.executable
BOTH = ('android', 'mac-app')   # D-04: a both run's order — Android first, so a broken toolchain or profile fails in minutes, not after the Metal chain
MAC_NEEDS_MAC = 'a Mac app is built on a Mac: it runs the game\'s own arm64 code natively and links with Xcode (--platform mac-app needs macOS)'


class TargetSkipped(BuildError):
    """A target this run cannot build on this host or with this profile — a reported skip, never a failure (D-06/D-07)"""


@dataclass
class Options:
    folder: Path                       # the game's folder: the base game, its updates and DLC
    keys: Path = None                  # prod.keys
    out: Path = None                   # where the APK and the data pack go (default: the game folder); with platform mac-app, the .app or the folder it goes in
    platform: str = 'android'          # 'android' = the APK and the data pack; 'mac-app' = a double-clickable Mac app (built on a Mac, with Xcode; engine/mac/pack_app.py)
    version: str = ''                  # v<N> to pack (default: the newest in the folder)
    language: str = ''                 # a code or a name (default: English)
    app_name: str = ''                 # the launcher label (default: the game's name in its control data)
    install: bool = False              # install on the device after packing
    device: str = ''                   # adb serial
    replace_signer: bool = False       # uninstall an app of the same package signed with another key
    debug: bool = False                # a development build: debug information, debuggable, DM_CTL
    experimental: bool = False         # a game not ported to Android yet: a provisional profile from upstream's survey (or a copy of its iOS profile), status experimental
    package: str = ''                  # the app's package instead of the profile's (a test install beside another build of the game)
    fps60: bool = False                # 60 fps: the profile's own frame-rate cap, else the build's FPSLocker-Warehouse config (porter/fpslocker.py)
    allow_other_metal: bool = False    # platform mac-app: build the Metal shaders with this Mac's compiler even when it is not the one dmsh_chain.lock pins (upstream's --allow-other-metal)
    title_id: str = ''                # the game to port when the folder holds several, e.g. a cartridge dump with two games (upstream's --title-id / TITLE_ID)
    tool_device: str = ''              # run the Mac-host steps (the heap check, captures) on an Android device instead: an adb serial, or 'any' for the first attached
    jobs: int = field(default_factory=lambda: os.cpu_count() or 8)
    program_index: int = 0             # program within the application selected by title_id
    program_romfs: tuple = ()          # repeatable INDEX=IMAGE entries for sibling program data on Android
    guest_vulkan_shaders: Path = None  # original-module SHA-256 names for replacements in direct Vulkan debug builds
    benchmark: str = ''                # a named Android benchmark selects the version from the registered profile
    recipe: str = ''                   # Android recipe title ID, including a collection's program index


def app_stem(g, name):   # the file name of the APK and the data pack: the profile's iOS IPA name without .ipa (NeoTheWorldEndsWithYou)
    ipa = g.get('ipa') or nsp.ipa_name(name, g.title_id)
    return ipa[:-4] if ipa.endswith('.ipa') else ipa


def version_code(ver):   # the APK's versionCode: the Switch version number (v196608 → 196609), so an update of the game installs over the base game's port
    return nsp.vnum(ver) + 1


def translated_builder_reason(profile):
    return (f'{profile.name} uses devtools/aarch32_boot.py for its translated Android build. '
            f'See games/{profile.id}/README.md for the build inputs.')


def inspect(folder, title_id=''):
    """What a game folder holds, without extracting anything: the GUI's game card and `porter inspect`"""
    f = Path(folder)
    if not any((*f.glob('*.nsp'), *f.glob('*.xci'))) and any((*f.glob('*.nsz'), *f.glob('*.xcz'))):
        # keyless: NSZ / XCZ files only. A port converts them (upstream's decompress_nsz); inspect names no keys, so it refuses here
        raise BuildError('this folder has only NSZ / XCZ files: decompress them to NSP / XCI first (nsz -D with your prod.keys), then choose the folder with the NSP files')
    app, fam = nsp.scan_nsps(f, int(title_id, 16) if title_id else None)
    g, ap = profiles.by_title(app)
    info = dict(title_id=f'{app:016X}', base=fam['base'].name, updates=[{'version': f'v{v}' if v is not None else None, 'file': p.name} for v, p in fam['updates']],
                dlc=[{'title_id': f'{t:016X}', 'file': p.name} for t, _, p in fam['dlc']], profile=None, android=None, versions=[], pack=None, supported=False, reason='')
    info['experimental'] = not (g and ap)   # a port can still be tried: porter port --experimental
    if profiles.switch2_program(app):   # before any profile lookup: no profile can port one, and a survey of its files would only guess
        info['switch2'] = True
        info['reason'] = f'{app:016X} {profiles.SWITCH2}'
        return info
    if not g:
        info['reason'] = f'no game profile for {app:016X}: this game is not supported yet (an experimental port surveys it and guesses a profile; it may not start)'
        return info
    benchmark_profile = ap or profiles.versioned_android(g)
    if benchmark_profile:
        info['benchmarks'] = [dict(name=name, version=bench.version, seconds=bench.seconds, cue=bench.cue,
                                   settings=benchmark_profile.settings)
                              for name, bench in benchmark_profile.benchmarks.items()]
    builds = g.builds()
    have = nsp.nsp_versions(fam, builds)
    pack = max(have, key=nsp.vnum)
    variant, variant_android = profiles.by_version(g, pack)
    if variant:
        g, ap = variant, variant_android
        builds = g.builds()
        info['experimental'] = not ap
    info.update(profile=g.id, name=g.get('name', g.id), versions=sorted(have, key=nsp.vnum), pack=pack,
                registered={v: b.get('display', '') for v, b in builds.items()}, derived=pack not in builds)
    if not ap:
        info['reason'] = f'{g.get("name", g.id)} has a game profile (iOS) but is not ported to Android yet (an experimental port tries it with that profile)'
        return info
    info.update(android=profiles.entry(g, ap).as_dict(), supported=True)
    if ap.runtime == 'aarch32':
        info.update(supported=False, reason=translated_builder_reason(ap))
        return info
    if ap.status == 'wip': info['reason'] = f'{g.get("name", g.id)} is a work in progress: it plays, but parts of it are missing (docs/PORT_STATUS.md says which)'
    if pack not in builds:
        info['reason'] = (info['reason'] + '; ' if info['reason'] else '') + f'{pack} is not a version the profile was brought up on ({", ".join(builds)}): it is packed from a derived profile, without that version\'s fixes'
    return info


class Port:
    def __init__(self, opts):
        self.o = opts
        self.mac = opts.platform in ('mac', 'mac-app')   # a Mac app, built on a Mac: run_mac's stages instead of the Android port's
        self.cfg = config.load()
        self.result = {}
        self.env = dict(os.environ)   # until run() gives the port its child environment (dotnet on PATH); inputs() may be called first (tests do)
        self.work = None              # set by begin(): a child of a both run inherits it, and so neither scans nor takes the lock again (QUAL-13)
        self.parent_app = None        # required by the extractor when targeting a secondary program
        self.program_images = {}
        self.langs = ()               # the game's languages, when the player chose none (extract)
        self.shader_overrides = ()
        self.guest_vulkan = False
        self.runtime_glslc = False
        self.ue_inline_decoder = False
        self.ue_shader_archives = False
        self.multi_target = False     # a both run's target: a profile with no android.tsv is a skip for it, not a failure (D-07)
        self.versioned_profile = False
        self.recipe = None
        self.input_profile_dir = None

    def _preflight(self):   # the folder, the prod.keys and the output folder, resolved and checked before any tool is probed (a both run's children inherit them)
        o = self.o
        if o.recipe:
            if o.platform != 'android' or any((o.version, o.title_id, o.program_index, o.benchmark, o.debug,
                                               o.experimental, o.fps60, o.tool_device, o.program_romfs, o.guest_vulkan_shaders)):
                raise BuildError('--recipe selects the Android title, version and build options. Use it with the dump folder and optional output or install options.')
            self.recipe = recipes.load().get(o.recipe.upper())
            if self.recipe is None:
                raise BuildError(f'no Android build recipe for {o.recipe} (see porter profiles --json)')
            o.title_id, o.program_index, o.version = self.recipe.application, self.recipe.program, self.recipe.version
            o.debug = 'debug' in self.recipe.flags
            o.fps60 = 'fps60' in self.recipe.flags
            o.experimental = 'experimental' in self.recipe.flags
        if o.benchmark and o.platform != 'android':
            raise BuildError('--benchmark requires --platform android')
        if o.program_romfs:
            if o.platform != 'android': raise BuildError('--program-romfs requires --platform android')
            self.program_images = datapack.program_images(o.program_romfs, o.program_index)
        if o.guest_vulkan_shaders is not None:
            if o.platform != 'android' or not (o.experimental and o.debug):
                raise BuildError('--guest-vulkan-shaders requires --platform android --experimental --debug')
            self.shader_overrides = datapack.guest_shader_files(o.guest_vulkan_shaders)
        o.folder = Path(o.folder).expanduser().resolve()
        if not o.folder.is_dir(): raise BuildError(f'not a folder: {o.folder}')
        keys = o.keys or self.cfg.get('keys')
        if not keys: raise BuildError('no prod.keys: give -k / --keys, or set it once with `porter config keys <path>`')
        o.keys = Path(keys).expanduser().resolve()
        o.out = Path(o.out or self.cfg.get('out') or o.folder).expanduser().resolve()

    def run_both(self):
        """One run, two targets (D-04, D-06, D-08): Android first, then the Mac app, in one process with one scan and one lock, and one result whose targets[] sits
        beside today's flat apk/data/app keys (install_now() reads those, RESEARCH Pitfall 7). Only BuildError is a target failure — anything else propagates as the crash
        it is (matching cli._with_progress), so a TypeError never reads as 'the Mac app failed'"""
        o = self.o
        self._preflight()
        dotnet = toolchain.find_dotnet(self.cfg)   # the one scan names a package from its meta NCA with dotnet; the NDK and Xcode are each target's own requirement
        self.env = childenv.dotnet(dotnet, o.jobs) if dotnet else dict(os.environ)
        self.begin()   # D-05/QUAL-13: the scan and the lock happen once, for the run, and the children inherit them (extraction is shared through its reuse key)
        from porter import runlog
        rows = []
        for platform in BOTH:
            if platform == 'mac-app' and sys.platform != 'darwin':   # D-03/D-06: a target this host cannot build is a skip, never a failure and never a crash
                rows.append({'platform': platform, 'status': 'skipped', 'out': '', 'reason': MAC_NEEDS_MAC})
                continue
            child = Port(replace(o, platform=platform))
            child.work, child.app, child.fam, child.parent_app = self.work, self.app, self.fam, self.parent_app
            child.multi_target = True
            runlog.set_platform(platform)
            try:
                res = child.run()
            except TargetSkipped as e:   # a skip is not a failure (D-06/D-07), and it is caught before BuildError, its base
                rows.append({'platform': platform, 'status': 'skipped', 'out': '', 'reason': str(e)})
            except BuildError as e:   # D-06: the other target still runs, and the run's exit code carries this failure
                rows.append({'platform': platform, 'status': 'failed', 'out': '', 'reason': str(e)})
            else:
                rows.append({'platform': platform, 'status': 'ok', 'out': res.get('apk') or res.get('app') or '', 'reason': ''})
                for k in ('apk', 'data', 'app', 'title_id', 'name', 'package', 'version', 'display', 'language'):   # D-08: additive, filled from whichever targets built
                    if res.get(k): self.result[k] = res[k]
            finally:
                runlog.set_platform(None)
        words = {'android': 'the APK', 'mac-app': 'the Mac app'}   # player words: the log names what was built, not the flag's spelling (D-08)
        for row in rows:
            if row['status'] == 'failed': say(f'[RED] {words[row["platform"]]} failed: {row["reason"]}')   # runlog reads the [RED] line for the run's error event
        say('done: ' + ' / '.join(f'{words[r["platform"]]} built ({r["out"]})' if r['status'] == 'ok' else f'{words[r["platform"]]} {r["status"]}: {r["reason"]}' for r in rows))
        self.result['platform'] = 'both'
        self.result['targets'] = rows
        return self.result

    # ---- the whole port ----
    def run(self):
        o = self.o
        if o.platform not in ('android', 'mac', 'mac-app', 'both'): raise BuildError(f'platform must be android, mac-app or both: {o.platform}')
        if self.mac: o.platform = 'mac-app'; self.mac_options()
        self._preflight()   # the folder, the keys and the output folder: a single target and the driver both need them before a tool is probed
        # D-04/D-06: both is a driver over two Ports, so each target requires its own toolchain — a host without the NDK still builds the Mac app
        if o.platform == 'both': return self.run_both()
        try: self.tools = toolchain.require(self.cfg, str(o.keys), adb=o.install or bool(o.tool_device), mac=self.mac)   # a tool device needs adb too: the heap check boots over it
        except toolchain.ToolError as e: raise BuildError(str(e)) from e
        for n in self.tools['notes']: say(n)   # D-09: a community arm64 NDK's port says so in its log
        # every child gets this env and the process environment is never written (HARD-06). Windows resolves a bare program name through the parent's PATH, not the child's,
        # so dotnet always runs by absolute path: porter's own calls use self.tools['dotnet'], upstream's build_nx_extract looks it up in this env's PATH.
        # DOTNET_ROOT: where nx_extract's apphost looks for the runtime (else the system's, which may lack .NET 10).
        # PYTHONUTF8: the engine's tools write their tables with open() and no encoding, which is the ANSI code page on Windows (shader_split.py's "→" failed)
        # NUGET_PACKAGES: every dotnet call restores into and builds from the one folder porter/nuget.py checks against pins.NUGET (RESEARCH Pitfall 7)
        # D-18: built by porter/childenv.py (dotnet's real root, invariant globalization, a UTF-8 LANG), which Prepare's .NET tools share
        self.env = childenv.dotnet(self.tools['dotnet'], o.jobs, ndk=self.tools['ndk'])
        if self.mac: return self.run_mac()   # everything below is the Android port's
        if o.tool_device:   # the tool steps (heap check) boot on the device: build.py wants the NDK, boot_android wants adb (M2)
            self.env = dict(self.env, DM_TOOL_DEVICE=o.tool_device, ANDROID_NDK_HOME=str(self.tools['ndk']),
                            PATH=os.pathsep.join([str(Path(self.tools['adb']).parent), self.env.get('PATH', '')]))

        self.inputs()
        if o.install:
            files = {self.fam['base'], self.have.get(self.pkg_ver), *(f for _, _, f in self.fam['dlc'])}
            input_bytes = sum(path.stat().st_size for path in files if path)
            o.device = install.preflight(self.tools['adb'], o.device or self.cfg.get('device'), self.ap, input_bytes)
        PROG.plan(1 + len(self.versions) + bool(self.fam['dlc']) + bool(o.fps60) + 6 + bool(o.install))   # nx_extract, the versions, the DLC, 60 fps, rewrite / split / Vulkan shaders / host / APK / data, install
        self.extract()
        self.check_space(extracted=True)   # the real sizes: a drive too small stops the port here, not mid data pack
        self.check_graphics()
        self.fps_unlock()
        self.rewrite()
        if self.guest_vulkan:
            self.dmsv = None  # guest vkCreateShaderModule supplies SPIR-V at runtime
            PROG.stage('Vulkan shaders')
            PROG.end('supplied by the game at runtime')
        else:
            if o.install and self.recipe is None: self.pull_captures()
            self.shaders()
        self.host()
        self.apk()
        self.data()
        if o.install: self.install()
        nsp.rmtree(self.work / 'tmp')
        self.result.update(title_id=self.g.id, name=self.app_name, package=self.package, version=self.pkg_ver, display=self.display, language=self.lang,
                           status=self.ap.status, derived=bool(self.derived), installed=bool(o.install))
        if self.recipe: self.result['recipe'] = self.recipe.title
        say(f'done: {self.result["apk"]} and {self.result["data"]}')
        if self.derived and not self.recipe: say(f'[RED] {self.derived}: the port is built from a derived profile and may not run as the profile\'s tested version does')
        return self.result

    # ---- inputs: the folder's games and versions, the profile, the version to pack ----
    def begin(self):
        """The run's own prologue both targets share (D-05/QUAL-13): one scan of the folder and the one-port-at-a-time lock. A single port does it from
        inputs(); a both run does it once and gives the children its work folder, app and family, so a child neither scans nor locks again"""
        o = self.o
        say(f'game folder: {o.folder}')
        want = int(o.title_id, 16) if o.title_id else None
        if not 0 <= o.program_index <= 255:
            raise BuildError('program index must be between 0 and 255')
        with nsp.package_title_reader(SRC, o.keys, self.env) as reader:   # a package with neither a ticket nor a [title ID] tag names itself from its meta NCA
            self.app, self.fam = nsp.scan_nsps(o.folder, reader, reader.contents, want)
        if o.program_index:
            self.parent_app = self.app
            self.app += o.program_index
            say(f'program {o.program_index} ({self.app:016X}) of application {self.parent_app:016X}')
        tid = f'{self.app:016X}'
        self.work = o.folder / f'{tid}_build'
        from porter import lock; self.lock = lock.take(self.work, 'port')   # D-06/D-07: one port or install of this game folder at a time, held until porter ends

    def inputs(self):
        o = self.o
        if self.work is None: self.begin()   # a both run's child inherits work: the driver already scanned and locked
        tid = f'{self.app:016X}'
        if profiles.switch2_program(self.app):   # both targets: the Mac host replays NVN too, and --experimental has nothing to survey it with
            raise BuildError(f'{tid} {profiles.SWITCH2} (a Switch 2 dump: devtools/nvn2_shader_census.py measures one)')
        g, ap = profiles.by_title(self.app)
        if o.benchmark:
            try:
                benchmark_profile = ap or (profiles.versioned_android(g) if g else None)
                if benchmark_profile is None:
                    raise BuildError(f'{tid} has no Android benchmark profile')
                benchmark = benchmark_profile.benchmark(o.benchmark)
            except android_profile.ProfileError as error:
                raise BuildError(str(error)) from error
            if o.version and o.version != benchmark.version:
                raise BuildError(f'benchmark {o.benchmark!r} requires {benchmark.version}, but --version selects {o.version}')
            o.version = benchmark.version
            say(f'Android benchmark {o.benchmark}: building {o.version}')
        available = None
        if g:
            # The recipe selects the known build even when a lone update has no version tag.
            available = nsp.nsp_versions(self.fam, {o.version: None} if self.recipe else g.builds())
            version = o.version or max(available, key=nsp.vnum)
            if version not in available:
                raise BuildError(f'the version to pack ({version}) is not in the folder, which holds {", ".join(sorted(available, key=nsp.vnum))}')
            variant, variant_android = profiles.by_version(g, version)
            if variant:
                g, ap = variant, variant_android
                self.versioned_profile = True
                self.use_profile_dir(g.dir.parent, first=True)
        if ap and ap.runtime == 'aarch32':
            if self.multi_target: raise TargetSkipped(translated_builder_reason(ap))
            raise BuildError(translated_builder_reason(ap))
        self.provisional = False
        if self.mac:   # a Mac app needs the game profile only: the 52 iOS profiles port as they are, and there is no package (the app is its own bundle)
            if g is None:
                if self.multi_target: raise TargetSkipped(f'no game profile for {tid}: this game is not supported yet')   # D-06: the Mac row of a both run is a skip too
                if not o.experimental: raise BuildError(f'no game profile for {tid}: --experimental surveys it and guesses one (it may not start; profiles: `porter profiles --all`)')
                g, ap = self.experimental_profile(g, tid)
            self.g, self.ap, self.package = g, ap, None
            say(f'game profile: {g.id} {g.get("name", "")} (Mac app' + (f', Android: {ap.status}' if ap else '') + ')')
        else:
            if not (g and ap):
                if self.multi_target:   # D-07: a skip for this run, in player words; --experimental is a single-target remedy and is not offered here
                    why = f'{g.get("name", g.id)} ({g.id}) has a game profile but is not ported to Android yet' if g else f'no game profile for {tid}: this game is not supported yet'
                    raise TargetSkipped(f'{why}: no android.tsv for this game')
                what = f'no game profile for {tid}' if not g else f'{g.get("name", g.id)} ({g.id}) has a game profile but is not ported to Android yet (no android.tsv in {g.dir})'
                if not o.experimental: raise BuildError(f'{what}: --experimental tries it anyway (profiles: `porter profiles`)')
                g, ap = self.experimental_profile(g, tid)
            self.g, self.ap = g, ap
            self.input_profile_dir = g.dir
            self.package = o.package or ap.package
            if not re.fullmatch(r'[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)+', self.package): raise BuildError(f'not a package name: {self.package}')
            say(f'game profile: {g.id} {g.get("name", "")} (Android: {ap.status}' + (f', tested on {ap.tested}' if ap.tested else '') + ')')
        builds, need = g.builds(), g.words('shader_versions')
        have = available if available is not None and not self.provisional else nsp.nsp_versions(self.fam, builds)
        self.derived = ''
        if self.recipe:
            self.pkg_ver = self.recipe.version
            if self.pkg_ver not in builds:
                raise BuildError(f'{tid}: recipe update {self.pkg_ver} is missing from the game profile')
            missing_dlc = set(self.recipe.dlc) - {f'{i:016X}' for i, _, _ in self.fam['dlc']}
            if missing_dlc:
                raise BuildError(f'{tid}: add the DLC required for this recipe: {", ".join(sorted(missing_dlc))}')
            if 'resplit' in self.recipe.flags:
                self.derived = f'the recipe regenerates shader tables from {self.pkg_ver}'
            else:
                missing = [v for v in need if v not in have]
                if missing:
                    raise BuildError(f'{tid}: add the shader source updates required for this recipe: {", ".join(missing)}')
        elif self.provisional:   # the version the survey saw
            self.pkg_ver = o.version or g.get('package')
            if self.pkg_ver not in builds: raise BuildError(f'the version to pack must be one the provisional profile registers: {", ".join(builds)}')
        else:
            self.pkg_ver = o.version or max(have, key=nsp.vnum)
            if self.pkg_ver not in have: raise BuildError(f'the version to pack ({self.pkg_ver}) is not in the folder, which holds {", ".join(sorted(have, key=nsp.vnum))}')
            if self.pkg_ver not in builds: self.derived = f'{self.pkg_ver} is not a version game profile {g.id} registers ({", ".join(f"{v} " + b["display"] for v, b in builds.items())})'
            elif not all(v in have for v in need): self.derived = f'the folder has no {", ".join(v for v in need if v not in have)}, whose files the profile\'s shader tables were made from'
            if self.derived: say(f'{self.derived}: packing {self.pkg_ver} from a profile derived from it')
        self.versions = [self.pkg_ver] if self.derived else need + ([self.pkg_ver] if self.pkg_ver not in need else [])
        self.have = have
        self.check_space()
        self.aw = self.work / ('android-recipe' if self.recipe else 'mac' if self.mac else 'android'); self.logs = self.work / 'logs'
        for d in (self.aw, self.logs, self.work / 'tmp'): d.mkdir(parents=True, exist_ok=True)
        from porter import runlog; runlog.build_folder(self.work, self.logs)   # D-08: the cut-off marker, and the run log names the per-tool logs
        # DM_GAME picks the profile for every tool; WORK keeps their temporary folders inside the build folder (the shader translator writes thousands of files)
        self.env.update(DM_GAME=g.id, DM_ROOT=str(self.work), WORK=str(self.work / 'tmp'))

    def check_space(self, extracted=False):
        """Stop when the game folder's drive cannot hold the port: a build folder takes about 1 to 2 times the game files (NEO 7.0 GB of 6.8, Viractal 2.7 of 1.4), less what
        an earlier port left there, plus a margin. Runs before extracting and again after (extracted), with the build folder's real size then"""
        fam = self.fam; size = lambda d: sum(f.stat().st_size for f in d.rglob('*') if f.is_file()) if d and d.is_dir() else 0
        # exactly what the port reads, wherever the scan found it (D-15, HARD-09)
        game = sum(f.stat().st_size for f in {fam['base'], *(u for _, u in fam['updates']), *(f for _, _, f in fam['dlc'])} if f)
        built = size(self.work)
        need, free = max(0, 2 * game - built) + 2**30, shutil.disk_usage(self.o.folder).free
        if free < need: raise BuildError(f'not enough disk space on {self.o.folder.anchor}: the port needs about {need / 2**30:.1f} GB more ({game / 2**30:.1f} GB of game files), '
                                         f'{free / 2**30:.1f} GB is free')
        if not extracted: return
        out = next(d for d in (self.o.out, *self.o.out.parents) if d.exists())
        output_device = os.stat(out).st_dev
        sibling_bytes = sum(image.stat().st_size for image in self.program_images.values() if image.stat().st_dev != output_device)
        same_device = output_device == os.stat(self.work).st_dev
        if same_device and not sibling_bytes: return
        # another volume: the data pack's hard links become copies there (datapack.link_or_copy)
        need, free = sibling_bytes + 2**30, shutil.disk_usage(out).free
        if not same_device:
            rs = Path(nsp.rfs.source(self.game))
            need += (rs.stat().st_size if rs.is_file() else size(rs)) + size(self.aoc)
        if free < need: raise BuildError(f'not enough disk space for the output folder {self.o.out}: the data pack needs about {need / 2**30:.1f} GB there, {free / 2**30:.1f} GB is free')

    def use_profile_dir(self, pdir, first):   # every tool finds the game's profile in pdir (game.py DM_GAMES_DIR; first: before games)
        dirs = [str(pdir)] + [d for d in self.env.get('DM_GAMES_DIR', '').split(os.pathsep) if d and d != str(pdir)]
        self.env['DM_GAMES_DIR'] = os.pathsep.join(dirs)   # self.env only: in-process lookups load the profile by its folder
        if first: self.env['DM_GAMES_FIRST'] = '1'

    def experimental_profile(self, g, tid):
        """A profile for a game not ported to Android, in <build folder>/profile/<id>/ (outside the repository): upstream's survey and provisional profile when the game has
        none (porttools/build_ipa_from_nsp.py survey / write_profile, games/profile_guess.py), or a copy of its iOS profile; plus an android.tsv with status experimental.
        A game brought up this way gets its profile into games by hand (docs/ARCHITECTURE.md "Adding a game")"""
        pdir = self.work / 'profile'; d = pdir / tid
        # built in <id>.partial and swapped in whole: a cut-off copy with game.tsv already written used to be reused with tables missing (RESEARCH Pitfall 5)
        tmp = d.with_name(d.name + '.partial')
        if g is None:
            if (d / 'game.tsv').is_file(): say(f'no game profile for {tid}: reusing the provisional profile from the last run ({d}; delete it to survey again)')
            else:
                with nuget.restored(SRC / 'porttools/nx_extract', self.tools['dotnet'], self.env, self.work / 'logs' / 'nuget_restore.log'):   # survey builds nx_extract
                    facts = nsp.survey(self.o.folder, self.app, self.fam, self.o.keys, SRC, PY, self.env, parent_app=self.parent_app)
                facts['survey'] = f'<NSP folder>/{tid}_survey/survey.md'
                nsp.rmtree(tmp); nsp.write_profile(tmp, self.app, facts); nsp.swap_in(tmp, d)
            self.provisional = True
            say('[RED] provisional game profile: values guessed from the survey, the game may not start')
        elif not (d / 'game.tsv').is_file() or (g.dir / 'game.tsv').stat().st_mtime > (d / 'game.tsv').stat().st_mtime:   # the iOS profile as it is now
            nsp.rmtree(tmp); shutil.copytree(g.dir, tmp, ignore=shutil.ignore_patterns('patches.py', '__pycache__'))   # patches.py stays in games, where patch_nso.py finds it
            nsp.swap_in(tmp, d)
        if not (d / 'android.tsv').is_file():
            nsp.write_whole(d / 'android.tsv', f'# Written by porter for an experimental port: the game has not been brought up on Android\nstatus\texperimental\n'
                                              f'package\torg.nx2a.t{tid.lower()}\norientation\tlandscape\n')
        self.use_profile_dir(pdir, first=True)
        g = game.load(str(d))
        return g, android_profile.AndroidProfile(g)

    # ---- extract: nx_extract, each version the shaders come from, the DLC ----
    def extract(self):
        o, g = self.o, self.g
        picks = nsp.pick_nsps(self.fam, self.have, self.versions)
        ex = self.work / 'extract'; ex.mkdir(parents=True, exist_ok=True)
        need = sum({p.stat().st_size for b, u in picks.values() for p in (b, u) if p}) / 2**30 + 6
        if nsp.free_gb(self.work) < need and not all((ex / v).exists() for v in self.versions): raise BuildError(f'less than {need:.0f} GB free on the volume of {self.work}')
        PROG.stage('build nx_extract')
        with nuget.restored(SRC / 'porttools/nx_extract', self.tools['dotnet'], self.env, self.logs / 'nuget_restore.log'):
            nx = nsp.build_nx_extract(SRC, self.work, self.logs, self.env)
        PROG.end()
        self.dirs = {ver: nsp.extract(nx, o.keys, ex, ver, *picks[ver], None, self.logs, g, self.app, env=self.env, parent_app=self.parent_app) for ver in self.versions}
        bad = [] if self.derived and not self.recipe else [f'{v}: {x}' for v in self.versions for x in nsp.build_mismatch(self.dirs[v], v, g)]
        if bad and (self.recipe or self.provisional or self.versioned_profile):
            raise BuildError(f'not the builds this profile registers: {"; ".join(bad)}')
        if bad:
            self.derived = f'not the builds game profile {g.id} registers: {"; ".join(bad)}'
            say(f'{self.derived}: packing {self.pkg_ver} from a profile derived from it')
            self.versions, self.dirs = [self.pkg_ver], {self.pkg_ver: self.dirs[self.pkg_ver]}
        self.game = self.dirs[self.pkg_ver]
        if self.derived:   # the derived profile (android.tsv included) goes into the build folder, and every tool takes it first
            pdir = self.work / 'profile-derived'   # not profile/: an experimental port's copy there is the profile it derives from
            disp = nsp.derive_profile(g, pdir / g.id, self.pkg_ver, self.game, g.words('modules'))
            self.use_profile_dir(pdir, first=True)
            self.g = game.load(str(pdir / g.id)); self.ap = android_profile.AndroidProfile(self.g)
            say(f'derived game profile for {self.pkg_ver} ({disp}): {self.g.dir}')
        self.aoc = nsp.extract_aoc(nx, o.keys, SRC, self.work, self.parent_app or self.app, self.fam, self.logs, env=self.env, game=self.game)
        self.base = next((self.dirs[v] for v in self.versions if picks[v][1] is None), self.dirs[self.versions[0]])
        self.app_name = o.app_name or nacp.name(self.base / 'control.nacp') or self.g.get('name', self.g.id)
        self.display = nacp.version(self.game / 'control.nacp') or nacp.version(self.base / 'control.nacp') or '1.0'
        lang_in = o.language or self.cfg.get('language')
        want = nsp.language_code(lang_in) if lang_in else 'en-US'
        if not want: raise BuildError(f'unknown game language {lang_in!r}')
        have = nacp.languages(self.game / 'control.nacp') or nacp.languages(self.base / 'control.nacp')
        self.lang = nsp.game_language(want, bool(lang_in), have); self.langs = () if lang_in else have   # no choice made: the device's language, when the game has it (front_android.c)
        say(f'app: {self.app_name} {self.display}' + (f' ({self.package})' if self.package else '') + f', game language {self.lang}')
        # mkapk.py refuses the same, an hour of shaders later
        if not self.mac and (faults := standards.app_faults(self.package, self.app_name, self.icon())): raise BuildError('not a finished app (docs/PORT_STANDARDS.md): ' + '; '.join(faults))

    def check_graphics(self):
        """Select the graphics path from the game's imports and shader sources."""
        src = profile_guess.build_sources(self.game / 'ExeFS', nsp.rfs.source(self.game), self.g.words('modules'))
        gfx = src['graphics'][0]
        if self.o.guest_vulkan_shaders is not None and gfx != 'vulkan':
            raise BuildError(f'--guest-vulkan-shaders requires a direct Vulkan game; {self.app_name} uses {gfx}')
        self.ue_shader_archives = gfx == 'nvn' and src['ue_decode'][0]
        if gfx == 'nvn' and src['ue_legacy'][0]:
            if sys.platform != 'darwin' or not nsp.apple_silicon():
                raise BuildError(f'{self.app_name} needs its own decoder to extract inline Unreal shaders. Build on a Mac with Apple silicon and Xcode.')
            self.ue_inline_decoder = True
        if self.mac:   # the Mac host runs NVN, Vulkan and GL, but porter drives the NVN path (every Android profile's): upstream's script takes the others
            if gfx != 'nvn':
                raise BuildError(f'{self.app_name} renders with {gfx} ({src["graphics"][1]}): porter builds the NVN path for the Mac '
                                 f'(python porttools/build_ipa_from_nsp.py <folder> --platform mac-app builds the others)')
            extra = [k for k in ('glslc_capture', 'oodle_packs') if src[k][0]]
            if extra:
                raise BuildError(f'{self.app_name} needs a step that boots the game in the Mac host ({"; ".join(src[k][1] for k in extra)}): '
                                 f'python porttools/build_ipa_from_nsp.py <folder> --platform mac-app runs it')
            return
        if gfx == 'vulkan' and self.o.experimental:
            commands = (ENGINE / 'android/guest_vk_commands.inc').read_text(encoding='utf-8')
            supported = set(re.findall(r'^[A-Z_]+\((vk\w+)[,)]', commands, re.M))
            for module in self.g.words('modules'):
                image = profile_guess.nso(self.game / 'ExeFS' / module)[0]
                imports = {s for s, defined, _ in profile_guess.nso_syms.dynsyms(image) if not defined and re.match(r'vk[A-Z]', s)}
                missing = sorted(imports - supported)
                if missing:
                    raise BuildError(f'{module} needs Vulkan commands outside the Android bridge: {", ".join(missing)}')
            self.guest_vulkan = True
            PROG.add(-1)  # direct Vulkan has no offline shader split
            say('experimental Android guest Vulkan: the game supplies its SPIR-V to the device driver')
            return
        if gfx != 'nvn':
            reason = 'direct Vulkan requires --experimental' if gfx == 'vulkan' else 'the Android host has no backend for this graphics API'
            raise BuildError(f'{self.app_name} renders with {gfx} ({src["graphics"][1]}): {reason}')
        if src['glslc_capture'][0]:
            if sys.platform != 'darwin' or not nsp.apple_silicon():
                raise BuildError(f'{self.app_name} compiles shaders at runtime. Build on a Mac with Apple silicon and Xcode to capture them.')
            self.runtime_glslc = True
        if src['oodle_packs'][0]:
            raise BuildError(f'{self.app_name} needs a step that boots the game in the Mac host ({src["oodle_packs"][1]}), which a Windows port cannot run yet')

    # ---- 60 fps (--fps60): the profile's own cap (fps_target: frame-step stubs or hle_fpslock.c's rows), else the community's FPSLocker config of the build ----
    def fps_unlock(self):
        self.fps_env, self.fps_files = [], {}
        self.env.pop('DM_PATCHES_EXTRA', None)
        if not self.o.fps60: return
        PROG.stage('60 fps', step='the game profile')
        if self.g.get('fps_target', '0') != '0':
            self.fps_env = ['DM_FPS_TARGET=60']; PROG.end('the game profile\'s own frame-rate cap (fps_target), at 60'); return
        img, bid = fpslocker.nso_image(self.game / 'ExeFS/main')
        src = fpslocker.url(self.g.id, bid); d = self.aw / 'fpslock'; d.mkdir(exist_ok=True); cache = d / f'{bid[:16].upper()}.yaml'
        PROG.set(step='fetching the FPSLocker-Warehouse config')
        try: got = fpslocker.fetch(self.g.id, bid)
        except OSError as e:
            if self.recipe and not cache.is_file():
                raise BuildError(f'the recipe requires the pinned 60 FPS config: {e}') from e
            if not cache.is_file(): say(f'[RED] 60 fps: {src} could not be fetched ({e}): the game keeps its own frame rate'); PROG.end('not fetched: the game keeps its own frame rate'); return
            raw = cache.read_text(encoding='utf-8'); m = re.match(r'# FPSLocker-Warehouse commit (\S+)\n', raw)   # a cache from before the pin has no commit line
            got = (raw[m.end():], m[1]) if m else (raw, 'unknown'); say(f'[RED] 60 fps: {src} could not be fetched ({e}): using the copy fetched before')
        if got is None:
            if self.recipe: raise BuildError(f'no 60 FPS config for the recipe build {bid[:16].upper()}')
            nsp.rmtree(cache); say(f'60 fps: FPSLocker-Warehouse has no config for main build {bid[:16].upper()}: the game keeps its own frame rate'); PROG.end('no config for this build'); return
        import hashlib
        text, commit = got
        if self.recipe and commit != pins.FPSLOCKER:
            raise BuildError(f'the recipe needs the 60 FPS config from pinned commit {pins.FPSLOCKER}')
        nsp.write_whole(cache, f'# FPSLocker-Warehouse commit {commit}\n{text}')   # whole: an offline port never converts half a config
        u = fpslocker.url(self.g.id, bid, commit if commit != 'unknown' else 'v4'); src = f'{u} (commit {commit[:12]}, sha256 {hashlib.sha256(text.encode()).hexdigest()})'
        if commit != pins.FPSLOCKER: say(f'[RED] 60 fps: {u} is not the pinned commit\'s config (a newer build than porter/pins.py\'s FPSLocker-Warehouse commit): untested')
        try: tsv, cuts = fpslocker.convert(text, img, bid, src)
        except fpslocker.Refused as e:
            if self.recipe: raise BuildError(f'the recipe cannot apply its 60 FPS config: {e}') from e
            say(f'[RED] 60 fps: {src} cannot be applied ({e}): the game keeps its own frame rate'); PROG.end('config not applicable: the game keeps its own frame rate'); return
        (d / 'fpslock.tsv').write_text(tsv, encoding='utf-8', newline='\n')
        if cuts:   # code bytes: the rewriter's cuts, applied before it rewrites main (patch_nso.py DM_PATCHES_EXTRA; part of the rewrite's reuse key)
            (d / 'patches.py').write_text(fpslocker.patches_py(bid, cuts, src), encoding='utf-8', newline='\n'); self.env['DM_PATCHES_EXTRA'] = str(d / 'patches.py')
        # FPSLocker paces the presents for its target itself, whatever interval the game asks for, so its configs leave the game's interval alone: presents follow the display (present_interval display)
        self.fps_env = ['DM_FPS_TARGET=60', f'DM_FPS_LOCKS={datapack.files_folder(self.package)}/fpslock.tsv', 'DM_PRESENT_INTERVAL=display']
        self.fps_files = {'fpslock.tsv': d / 'fpslock.tsv'}
        n = tsv.count('\n') - 3
        say(f'60 fps: FPSLocker-Warehouse config {src}, by masagrator and contributors: {n} memory write(s)' + (f', {len(cuts)} code cut(s)' if cuts else ''))
        PROG.end(f'{n} memory write(s)' + (f', {len(cuts)} code cut(s)' if cuts else ''))

    # ---- rewrite: patch_nso.py for this host's thread slots (DM_TARGET; the rewrite's reuse key does not include the target, so each has its own folder) ----
    def rewrite(self):
        self.patched = self.aw / f'patched_{self.pkg_ver}'   # beside, not over, an iOS build's or the other platform's patched_<version>
        self.g = nsp.rewrite(PY, SRC, self.game / 'ExeFS', self.patched, dict(self.env, DM_TARGET='apple' if self.mac else 'android'), self.logs, self.g,
                             provisional=self.provisional)
        if self.derived or self.provisional:   # the keys that need the rewritten modules (upstream's provisional steps)
            nsp.provisional_prep(PY, SRC, self.env, self.logs, self.g)
            self.g = nsp.refine_after_rewrite(self.g, self.game, self.patched)
            if self.provisional and profile_guess.heap_check_needed(self.game / 'ExeFS') and not nsp.heap_checked(self.g):
                say('[RED] no heap check: it boots the game in the Mac host; the provisional profile keeps its guessed heap keys')

    # ---- shaders: upstream's split, then this platform's libraries (SPIR-V for Android's Vulkan backend, MSL for the Mac) ----
    def split(self):
        """Upstream's shader split, one package for both platforms (it reads the game's files, not the target). Returns the package's content key"""
        import ttdat

        sv = self.versions
        if self.ue_shader_archives:
            PROG.add(1)
            nsp.decode_ue_shaders(SRC, {v: self.dirs[v] for v in sv}, self.pkg_ver,
                                  self.mac_shader_modules, self.work, self.env, self.logs, self.g)
        pkg = self.work / 'shader' / 'pkg'
        env = nsp.boot_nro_env(self.env, self.patched)
        roms = [nsp.rfs.source(self.dirs[v]) for v in sv]
        dlc_roms = sorted(p for p in self.aoc.iterdir() if p.is_dir() or p.suffix == '.img') if self.aoc else []
        oodle = None
        if self.ue_inline_decoder or ttdat.archives_need_oodle(roms + dlc_roms):
            if not self.mac:
                PROG.add(1)
            decoder = self.mac_shader_decoder()
            oodle = lambda: decoder
        return nsp.split_shaders(PY, SRC, roms, [self.dirs[v] / 'ExeFS/main' for v in sv], pkg, env, self.logs, self.g,
                                 bool(self.derived or self.provisional), oodle=oodle, dlc_roms=dlc_roms)

    def mac_shader_modules(self):
        if self.mac:
            return self.patched
        modules = self.work / 'mac' / f'patched_{self.pkg_ver}'
        nsp.rewrite(PY, SRC, self.game / 'ExeFS', modules, dict(self.env, DM_TARGET='apple'), self.logs, self.g)
        return modules

    def mac_shader_decoder(self):
        if sys.platform != 'darwin' or not nsp.apple_silicon():
            raise BuildError('Shader extraction uses the game’s decoder in the Mac host and requires Apple silicon')
        modules = self.mac_shader_modules()
        host = nsp.build_mac_host(SRC, self.work / 'tools/dmhost', self.env, self.logs, self.g)
        return {'DM_OODLE_HOST': str(host), 'DM_OODLE_MODULES': str(modules)}

    def shaders(self):
        pkg = self.work / 'shader' / 'pkg'
        if self.mac:   # the Mac's libraries: dmsh_build.py compiles the Metal the host loads, into <shader>/cache/b-<chain>
            nsp.check_metal(PY, SRC, self.env)   # seconds, where the split and the build take minutes: a Mac with another Xcode stops here
            nsp.chain_header(PY, SRC, self.env, self.logs)   # the shader builder, host and app launcher use the same chain
            pkey = self.split()
            self.msl = nsp.build_shaders(PY, SRC, self.work / 'shader', SRC / 'porttools/shaders/dmsh_xlate_bin/dmsh_xlate', self.env, self.logs, self.g, pkey, mac=True)   # the shipped binary: dmsh_chain.lock fingerprints it
            return
        if self.runtime_glslc:
            PROG.add(2)
            # Keep capture on the Mac even when --tool-device is used for the heap check.
            env = {key: value for key, value in self.env.items() if key != 'DM_TOOL_DEVICE'}
            nsp.capture_glslc(SRC, self.dirs, self.pkg_ver, self.mac_shader_modules(), self.work, env, self.logs, self.g)
        self.split()
        self.dmsv = self.aw / 'shaders.dmsv'; kf = self.aw / 'shaders.dmsv.key'
        cap = self.aw / 'captured_shaders' if not self.recipe else None
        PROG.stage('Vulkan shaders', step='building the translator')
        xlate, xkey = self.translator()
        PROG.set(step='checking the inputs')
        shader_tools = [SRC / 'porttools/android' / name for name in ('shader_vk.py', 'layer_index_spv.py', 'nvn2_ubo_handles.py', 'dmsv_pad.py', 'not_compare_spv.py', 'lane_reduce_spv.py')]
        patches = self.g.dir / 'patches.py'   # only a profile that reworks a shader has its patches among the shaders' inputs
        if patches.is_file() and 'SHADER_GLSL' in patches.read_text(encoding='utf-8'): shader_tools += [patches, SRC / 'porttools/android/easu.glsl']
        captures = sorted(cap.glob('*.bin')) if cap is not None else []
        key = nsp.fingerprint(nsp.package_key(pkg), ('files', shader_tools + nsp.tool_files(SRC)), ('files', nsp.profile_files(self.g)), xkey,
                              ('files', captures))
        if self.dmsv.is_file() and (note := nsp.reused(kf, key)) is not None:
            PROG.end(f'{note}, reused (inputs unchanged)'); return
        tmp = self.dmsv.with_name('shaders.dmsv.partial'); nsp.rmtree(tmp); nsp.rmtree(kf)
        def line(s):
            if m := re.match(r'translating (\d+) shaders', s): PROG.set(step=f'translating {int(m.group(1)):,} shaders')
        capture_args = ['--capture', cap] if cap is not None else []
        nsp.run([PY, SRC / 'porttools/android/shader_vk.py', pkg, tmp, '--jobs', str(self.o.jobs), '--dotnet', self.tools['dotnet'], '--xlate', xlate, *capture_args],
                self.logs / 'android_shaders.log', env=self.env, on_line=line)
        m = re.search(r'^(\d+) of (\d+) shaders', (self.logs / 'android_shaders.log').read_text(errors='replace'), re.M)
        if not m or m.group(1) == '0': raise BuildError(f'no shader translated (see {self.logs / "android_shaders.log"})')
        note = f'{int(m.group(1)):,} of {int(m.group(2)):,} shaders, {tmp.stat().st_size / 2**20:,.0f} MB'
        nsp.swap_in(tmp, self.dmsv); nsp.write_whole(kf, f'{key}\n{note}\n')
        PROG.end(note)
        for d in (self.work / 'tmp').glob('shvk_*'): nsp.rmtree(d)   # the translator's work folders

    def pull_captures(self):
        """Shaders whose code no game file holds: the app saves each one the bundle lacks on the device (gfx_vk_shader.c vk_shader_missing), and they are
        pulled here into <build folder>/android/captured_shaders, kept from port to port, for shader_vk.py to translate into the bundle (Xenoblade Chronicles 3: effect and model shaders).
        Only for an install, which has the device; a device that cannot be reached leaves the captures already pulled"""
        adb = Adb(self.tools['adb'], self.o.device or self.cfg.get('device'), log=say)
        try:
            adb.pick()
            got = adb.pull_new(f'{datapack.files_folder(self.package)}/captured_shaders', self.aw / 'captured_shaders', pattern=lambda n: re.fullmatch(r'[0-9a-f]{16}\.bin', n))
        except AdbError as e: say(f'shaders captured on the device not pulled ({e})'); return
        if got: say(f'{len(got)} shader(s) missing from the bundle, captured on the device: {" ".join(n[:16] for n in got)}')

    def translator(self):
        """The shader translator (porttools/shaders/dmsh_xlate over engine/third_party/ryujinx) built from the repository's source with the player's .NET SDK, once for every game,
        in <user dir>/tools/dmsh_xlate-<key[:12]>: (dmsh_xlate.dll, the source's key). Not the iOS chain's prebuilt porttools/shaders/dmsh_xlate_bin, which only a Mac can rebuild
        (its lock fingerprints Apple's Metal compiler): Android takes a translator fix as soon as it is in the source"""
        src = SRC / 'porttools/shaders/dmsh_xlate'; ryu = ENGINE / 'third_party/ryujinx'
        files = sorted([*src.glob('*.cs'), *src.glob('*.csproj'), *ryu.glob('*.props')] + [p for p in (ryu / 'src').rglob('*') if p.suffix in ('.cs', '.csproj', '.props')
                                                                                         and not {'bin', 'obj'} & set(p.relative_to(ryu).parts)])
        key = nsp.fingerprint(('files', files), ('cmd', [str(self.tools['dotnet']), '--version']), env=self.env)
        # CR-03: each key builds into its own folder, so a rebuild for another key never removes a dll a running port's shader_vk.py --xlate is using
        # shortcut: translators of older keys stay (about 5 MB each, one per translator source or .NET change); prune them once a port records which one it is using
        out = paths.user_dir() / f'tools/dmsh_xlate-{key[:12]}'; kf = out.with_name(out.name + '.key'); dll = out / 'dmsh_xlate.dll'
        if dll.is_file() and nsp.reused(kf, key) is not None: return dll, key
        with nuget.restored(src, self.tools['dotnet'], self.env, self.logs / 'nuget_restore_translator.log'):   # .partial is shared by every game's port
            if dll.is_file() and nsp.reused(kf, key) is not None: return dll, key   # CR-03: another port built it while this one waited for the tools lock
            tmp = out.with_name('dmsh_xlate.partial'); nsp.rmtree(tmp); nsp.rmtree(kf)
            nsp.run([self.tools['dotnet'], 'build', src, '-c', 'Release', '-o', tmp, '-nologo', '-v', 'quiet', '-nodeReuse:false'], self.logs / 'android_translator_build.log', env=self.env)
            if not (tmp / 'dmsh_xlate.dll').is_file(): raise BuildError(f'the translator built without dmsh_xlate.dll (see {self.logs / "android_translator_build.log"})')
            nsp.swap_in(tmp, out); nsp.write_whole(kf, f'{key}\n')
        return dll, key

    # ---- host: the Android host built with the player's NDK, or the Mac host Xcode builds (upstream's mac_host) ----
    def host(self):
        if self.mac:
            self.host_bin, self.font = nsp.mac_host(PY, SRC, self.work, self.env, self.logs, self.g)
            return
        PROG.stage('host', step=f'NDK {self.tools["ndk"].name}')
        out = self.aw / ('host-debug' if self.o.debug else 'host')
        nsp.run([PY, ENGINE / 'android/build.py', '--game', self.g.id, '--ndk', self.tools['ndk'], '--out', out, '--lib', '--jobs', str(self.o.jobs)]
                + (['--guest-vulkan'] if self.guest_vulkan else []) + ([] if self.o.debug else ['--release']),
                self.logs / 'android_host.log', env=self.env)
        self.so = out / 'libdmhost.so'
        if not self.so.is_file(): raise BuildError(f'build.py made no {self.so}')
        PROG.end(f'{self.so.stat().st_size / 2**20:.1f} MB')

    # ---- apk: the host as a NativeActivity app, signed with the player's key ----
    def apk(self):
        PROG.stage('APK')
        stem = self.android_stem()
        self.apk_path = self.o.out / f'{stem}.apk'; self.o.out.mkdir(parents=True, exist_ok=True)
        icon = self.icon()
        nsp.run([PY, ENGINE / 'android/apk/mkapk.py', self.so, self.apk_path, paths.signing_key(), '--package', self.package, '--label', self.app_name, '--lib', 'dmhost',
                 '--version-code', str(version_code(self.pkg_ver)), '--version-name', self.display]
                + (['--landscape'] if self.ap.landscape else []) + (['--icon', icon] if icon else []) + ([] if self.o.debug else ['--release']),
                self.logs / 'android_apk.log', env=self.env)
        self.result['apk'] = str(self.apk_path); say(standards.summary(self.ap))
        PROG.end(f'{self.apk_path.name}, {self.apk_path.stat().st_size / 2**20:.1f} MB')

    def icon(self):   # the game's icon (nx_extract saves the control data's English one as icon.jpg) as a 256 px PNG; None without Pillow or an icon
        src = self.env.get('NX2A_ICON') or next((d / 'icon.jpg' for d in (self.game, self.base) if (d / 'icon.jpg').exists()), None)
        if not src: say('[RED] no game icon in the extraction: the app gets a drawn gamepad as its icon'); return None
        try: from PIL import Image
        except ImportError: say('[RED] no Pillow (pip install pillow): the app gets a drawn gamepad as its icon'); return None
        dst = self.aw / 'icon.png'
        Image.open(src).convert('RGB').resize((256, 256), Image.LANCZOS).save(dst)
        return dst

    # ---- data: the files the app reads from its files folder ----
    def android_stem(self):
        if self.o.program_index and self.o.app_name:
            return f'{nsp.ipa_name(self.o.app_name, self.app)[:-4]}-p{self.o.program_index}'
        stem = app_stem(self.g, self.app_name)
        return f'{stem}-p{self.o.program_index}' if self.o.program_index else stem

    def data(self):
        PROG.stage('data pack', step='linking')
        dst = self.o.out / f'{self.android_stem()}-data'
        main = self.game / 'ExeFS/main'
        seed = datapack.matching_pipeline_seed(self.g.dir, main, self.dmsv)
        if seed is None and self.input_profile_dir and self.input_profile_dir != self.g.dir:
            # A derived profile rebuilds the shader tables. The original recipes
            # still apply when the executable matches.
            seed = datapack.matching_pipeline_seed(self.input_profile_dir, main, self.dmsv)
        if seed: say('preloaded pipelines: the list recorded with this version of the game')
        elif self.dmsv and any((d / 'android-pipelines').is_dir() for d in (self.g.dir, self.input_profile_dir) if d):
            say('preloaded pipelines: none, the profile has a list for another version of the game only')
        cheats = datapack.matching_cheat_files(None if self.recipe else self.o.folder, main, self.g.dir, self.input_profile_dir)
        if cheats:
            say(f'preloaded cheats: {next(name for name in cheats if name.endswith(".txt"))}')
        fps_files, fps_env = dict(self.fps_files), list(self.fps_env)
        if 'fpslock.tsv' not in fps_files and (fpslock := datapack.matching_fpslock(main, self.g.dir, self.input_profile_dir)):
            fps_files['fpslock.tsv'] = fpslock
            fps_env.append(f'DM_FPS_LOCKS={datapack.files_folder(self.package)}/fpslock.tsv')
        man = datapack.build(dst, profile=self.ap, version=self.pkg_ver, display=self.display, patched=self.patched, romfs=Path(nsp.rfs.source(self.game)), shaders=self.dmsv, fonts=(SRC / 'engine/font/standard.ttf', SRC / 'engine/font/nintendo_ext.ttf'),
                             aoc=self.aoc, language=self.lang, package=self.package, build=self.work, env=fps_env, files={**fps_files, **cheats}, pipeline_seed=seed, program_images=self.program_images, languages=self.langs,
                             guest_vulkan_shaders=self.shader_overrides, progress=lambda what: PROG.set(step=f'linking {what}'))
        self.data_path = dst; self.result['data'] = str(dst)
        PROG.end(f'{man["files"]:,} files, {man["bytes"] / 2**30:.1f} GB')

    # ---- install (optional) ----
    def install(self):
        install.install(self.apk_path, self.data_path, self.tools['adb'], self.o.device or self.cfg.get('device'), replace_signer=self.o.replace_signer)

    # ---- mac: the app packed from the Mac host, the Metal libraries and the build's files (upstream's mac_app) ----
    def pack_app(self):
        out = self.o.out
        stem = nsp.mac_app_name(self.o.app_name or self.app_name)
        if self.o.program_index: stem += f'-p{self.o.program_index}'
        dst = out if out.suffix == '.app' and not out.is_dir() else out / f'{stem}.app'
        nsp.mac_app(PY, SRC, dst, self.app, self.work, self.game, self.patched, self.host_bin, self.font, self.msl, self.aoc, 'nvn', self.lang, self.g,
                    self.app_name, self.display, f'org.nxnative.{self.app:016x}', self.icon(), '-', self.env, self.logs)   # '-' = ad-hoc: the app runs on the Mac that built it
        self.app_path = dst
        self.result['app'] = str(dst)

    # ---- the whole Mac port: upstream's Mac-only build, packed into a double-clickable app ----
    def mac_options(self):
        """What --platform mac-app cannot be combined with, and the Metal override: checked before the tools are, so a wrong flag costs no probing"""
        o = self.o
        if o.install or o.device or o.replace_signer: raise BuildError('a Mac app is not installed over adb: open it from Finder (--install, --device and --replace-signer are the Android port\'s)')
        if o.fps60: raise BuildError("--fps60 is the Android pause menu's switch: on the Mac the launcher's Frame rate row sets it (games/settings.tsv)")
        if o.debug: raise BuildError('--debug is the Android development build: a Mac app is always a release build (a windowless dmhost run is the Mac development path, docs/development.md)')
        if o.package: raise BuildError('--package names an Android app: a Mac app is its own bundle')
        if o.tool_device: raise BuildError('--tool-device runs an Android port\'s Mac-host steps on a device: a Mac build runs the Mac host itself, here')
        if o.allow_other_metal: nsp.ALLOW_OTHER_METAL = True   # upstream's --allow-other-metal: the Metal compiler this Mac has, not the one dmsh_chain.lock pins

    def run_mac(self):
        o = self.o
        if sys.platform != 'darwin': raise BuildError(MAC_NEEDS_MAC)   # D-03: the same sentence a both run's skip carries
        if not nsp.apple_silicon(): raise BuildError('a Mac app is built on Apple silicon: the Mac host runs the game\'s own arm64 code natively')
        nsp.check_prereqs(self.env, SRC / 'porttools/shaders/dmsh_xlate_bin/dmsh_xlate', mac=True)   # Xcode, make, zstd, the Metal toolchain and the chain's binaries, before the extraction
        self.inputs()
        PROG.plan(1 + len(self.versions) + bool(self.fam['dlc']) + 4)   # nx_extract, the versions, the DLC, shader split / Mac shaders / Mac host / Mac app (the pipeline archive adds a stage of its own)
        self.extract()
        self.check_space(extracted=True)
        self.check_graphics()
        self.rewrite()
        self.shaders()
        self.host()
        self.pack_app()
        nsp.rmtree(self.work / 'tmp')
        self.result.update(title_id=self.g.id, name=self.app_name, platform='mac-app', version=self.pkg_ver, display=self.display, language=self.lang,
                           status=self.ap.status if self.ap else 'mac', derived=bool(self.derived), app=str(self.app_path))
        say(f'done: {self.result["app"]}; open it from Finder. Its save is in ~/Library/Application Support/nxnative/{self.app:016X}/, '
            f'its log in ~/Library/Logs/nxnative/{self.app:016X}.log')
        if self.derived: say(f'[RED] {self.derived}: the app is built from a derived profile and may not run as the profile\'s tested version does')
        return self.result


def emit_result(r):   # the last JSON event of a port (the GUI's done screen); a summary line in the other modes
    if PROG.mode == 'json': PROG._json({'ev': 'result', **r})
