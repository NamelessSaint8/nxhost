# docs/ARCHITECTURE.md's rules, checked on the committed tree (tests/test_architecture.py runs it; also `python tests/arch_rules.py`).
import ast, re, subprocess, sys
from pathlib import Path

R = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent).resolve()
tracked = subprocess.run(['git', '-C', str(R), 'ls-files', '-z'], capture_output=True, text=True, check=True).stdout.split('\0')
files = [f for f in tracked if f and (R / f).exists()]
fails, notes = [], []
def check(name, ok, detail=''):
    print(f"{'PASS' if ok else 'FAIL'}  {name}" + (f": {detail}" if detail else ''))
    if not ok: fails.append(name)

def strip_c(s): return re.sub(r'//[^\n]*', '', re.sub(r'/\*.*?\*/', '', s, flags=re.S))
def strip_py(s): return re.sub(r'#[^\n]*', '', s)
# A title ID split across a concatenation ("0100" "000000AAA000", '0100' + '000000AAA000') passed rule 1 piece by piece (CONCERNS.md "Per-game data sits next to shared core").
# Each match starts at a literal and takes the run after it, so literals pair left to right as rule 1's blanking pairs them.
# shortcut: regex-based, so an escaped quote inside a literal can mis-join; upgrade to a tokenizer if that ever gives a false result.
LIT_RUN = {q: re.compile(f'{q}[^{q}\\n]*{q}(?:\\s*\\+?\\s*{q}[^{q}\\n]*{q})*') for q in '"\''}
def join_literals(code):
    for q, rx in LIT_RUN.items(): code = rx.sub(lambda m: q + ''.join(re.findall(f'{q}([^{q}\\n]*){q}', m.group(0))) + q, code)
    return code
profiles = sorted(p.name for p in (R / 'games').iterdir() if p.is_dir() and re.fullmatch(r'0100[0-9A-F]{12}', p.name))
names = set()
for pid in profiles:
    g = R / 'games' / pid / 'game.tsv'
    for line in g.read_text(encoding='utf-8', errors='replace').splitlines():
        k, _, v = line.partition('\t')
        if k == 'name' and len(v) > 3: names.add(v.strip())
pkgs = set()
for pid in profiles:
    a = R / 'games' / pid / 'android.tsv'
    if a.exists(): pkgs |= {l.split('\t')[1].strip() for l in a.read_text(encoding='utf-8').splitlines() if l.startswith('package\t')}
GAME_RX = re.compile(r'0100[0-9A-Fa-f]{12}|\bNEO\b|Viractal|' + '|'.join(re.escape(k) + r'\b' for k in pkgs))   # profiles' own packages, not generic defaults

# 1. Core, Android runtime: no title IDs, game names or per-game branches in code
hits = []
for f in files:
    if not f.startswith(('engine/android/', 'porttools/android/')) or not f.endswith(('.c', '.h', '.py', '.m')): continue
    s = (R / f).read_text(encoding='utf-8', errors='replace')
    code = join_literals(strip_c(s) if f.endswith(('.c', '.h', '.m')) else strip_py(s))
    code = re.sub(r'"[^"\n]*"', lambda m: m.group(0) if GAME_RX.search(m.group(0)) or any(n in m.group(0) for n in names) else '""', code)
    for m in GAME_RX.finditer(code): hits.append(f'{f}: {m.group(0)}')
    for n in names:
        if n in code: hits.append(f'{f}: {n}')
check('engine/android and porttools/android have no game-specific code', not hits, '; '.join(hits[:5]))
check('arch_rules joins split string literals', all(GAME_RX.search(join_literals(s)) for s in ('x = "0100" "000000AAA000";', "x = ('0100' +\n     '000000AAA000')")))

# 2. Core, shared: no title IDs in code outside the profiles (upstream's own per-game rules live in patches.py / sdk_patches.py)
hits = []
for f in files:
    if not re.match(r'engine/(host|gfx)/', f) or not f.endswith(('.c', '.h', '.m')): continue
    code = strip_c((R / f).read_text(encoding='utf-8', errors='replace'))
    if re.search(r'DM_ANDROID|__ANDROID__', code) and re.search(r'0100[0-9A-Fa-f]{12}', code): hits.append(f)
check('shared core: no title-ID branch in Android-guarded code', not hits, ', '.join(hits))
diff = subprocess.run(['git', '-C', str(R), 'log', '--format=%h', '--', 'engine/host', 'engine/gfx', 'porttools', 'engine/third_party'], capture_output=True, text=True).stdout.split()
notes.append(f'{len(diff)} commits touch the shared core since the subtree')

# 3. Game profiles: data only, android.tsv keys from the documented set
KEYS = {'status', 'tested', 'package', 'orientation', 'runtime', 'requires', 'setting', 'env', 'overlay', 'benchmark'}
STATUS = {'playable', 'wip', 'boots', 'experimental'}
bad = []
for f in files:
    m = re.match(r'games/(0100[0-9A-F]{12})/(.+)', f)
    if not m: continue
    if f.endswith(('.c', '.h', '.m', '.cs', '.sh')) or (f.endswith('.py') and m.group(2) != 'patches.py'): bad.append(f)
check('profiles hold data only (code only as patches.py)', not bad, ', '.join(bad))
atsv = [f for f in files if f.endswith('/android.tsv') and f.startswith('games/')]
bad = []
for f in atsv:
    rows = [l.split('\t', 1) for l in (R / f).read_text(encoding='utf-8').splitlines() if l and not l.startswith('#')]
    for r in rows:
        if r[0] not in KEYS: bad.append(f'{f}: key {r[0]}')
    st = [r[1] for r in rows if r[0] == 'status']
    if len(st) != 1 or st[0] not in STATUS: bad.append(f'{f}: status {st}')
    if st in (['playable'], ['wip']) and not any(r[0] == 'tested' for r in rows): bad.append(f'{f}: {st[0]} without tested')
check(f'android.tsv keys and status valid ({len(atsv)} profiles)', not bad, '; '.join(bad))
ap = (R / 'porttools/android/android_profile.py').read_text(encoding='utf-8')
missing = [k for k in KEYS if f"'{k}'" not in ap]
check('android_profile.py reads every documented key', not missing, ', '.join(missing))

# 4. Port pipeline: no UI
def imports(path):
    try: t = ast.parse((R / path).read_text(encoding='utf-8'))
    except SyntaxError as e: return {f'<syntax error {e}>'}
    out = set()
    for n in ast.walk(t):
        if isinstance(n, ast.Import): out |= {a.name for a in n.names}
        elif isinstance(n, ast.ImportFrom) and n.module: out.add(n.module)
    return out
porter = [f for f in files if f.startswith('porter/') and f.endswith('.py')]
ui = [f for f in porter if any(i.split('.')[0] in ('PySide6', 'PyQt5', 'PyQt6', 'tkinter', 'gui') for i in imports(f))]
check('porter/ imports no UI', not ui, ', '.join(ui))
dev = [f for f in porter if any(i.split('.')[0] == 'devtools' for i in imports(f))]
check('porter/ needs nothing from devtools/', not dev, ', '.join(dev))

# 5. GUI: no pipeline logic: it reaches the pipeline only through `python -m porter` (runner.py), never upstream or the engine's tools
guif = [f for f in files if f.startswith('gui/') and f.endswith('.py')]
bad = []
for f in guif:
    imps = imports(f); s = (R / f).read_text(encoding='utf-8')
    if any(i.startswith(('porter.upstream', 'porter.pipeline', 'porter.install', 'porter.datapack')) for i in imps): bad.append(f'{f}: imports pipeline internals')
    if re.search(r'nxnative|porttools|patch_nso|shader_split|build_ipa_from_nsp|mkapk|build\.py', re.sub(r"'[^'\n]*'|\"[^\"\n]*\"", "''", strip_py(s))): bad.append(f'{f}: names an engine tool')
check('gui/ holds no pipeline logic', not bad, '; '.join(bad))
runner = (R / 'gui/runner.py').read_text(encoding='utf-8')
check("gui/runner.py drives 'python -m porter'", "'-m', 'porter'" in runner or '"-m", "porter"' in runner)

# 5b. First-run views (FRUN-03): readiness lives in porter, so gui/firstrun.py and the new shell reach it only through gui/runner.py and keep nothing on disk
def outside(path, allowed):   # path's imports that are neither the standard library, PySide6 nor one of `allowed` (dotted; `from gui import x` counts as gui.x)
    try: t = ast.parse((R / path).read_text(encoding='utf-8'))
    except SyntaxError as e: return [f'<syntax error {e}>']
    out = []
    for n in ast.walk(t):
        if isinstance(n, ast.Import): mods = [a.name for a in n.names]
        elif isinstance(n, ast.ImportFrom): mods = [f'gui.{a.name}' for a in n.names] if n.module == 'gui' and not n.level else ['.' * n.level + (n.module or '')]
        else: continue
        out += [m for m in mods if m.split('.')[0] not in sys.stdlib_module_names | {'PySide6'} and m not in allowed]
    return out
WRITES = re.compile(r'\bopen\(|\.write_text\(|\.write_bytes\(|QSettings')   # \b: firstrun's first_open( is no open(
def writes(path): return sorted(set(WRITES.findall(strip_py((R / path).read_text(encoding='utf-8')))))
for f, allowed, name in (('gui/firstrun.py', {'gui.runner'}, 'gui/firstrun.py imports only gui.runner, PySide6 and the standard library, and writes no file'),
                         ('gui/shell.py', {'gui.runner', 'gui.firstrun'}, 'gui/shell.py imports only gui.runner, gui.firstrun, PySide6 and the standard library, and writes no file')):
    bad = outside(f, allowed) + writes(f)
    check(name, not bad, ', '.join(bad))

# 6. CLI covers what the GUI does: every porter subcommand the GUI runs exists in cli.py
cli = (R / 'porter/cli.py').read_text(encoding='utf-8')
subs = set(re.findall(r"add_parser\('([a-z-]+)'", cli))
gui_calls = set()
for f in guif: gui_calls |= set(re.findall(r"\[\s*'(doctor|profiles|inspect|port|install|devices|tools|config)'", (R / f).read_text(encoding='utf-8')))
gui_calls |= set(re.findall(r"call_json\(\s*\[?\s*'([a-z]+)'", ''.join((R / f).read_text(encoding='utf-8') for f in guif)))
gui_calls |= set(re.findall(r"call_json\([^,()\[]*,\s*\['([a-z-]+)'", ''.join((R / f).read_text(encoding='utf-8') for f in guif)))   # call_json(<owner>, ['<cmd>', …: setup, config, desktop-entry
check('every GUI action is a CLI subcommand', gui_calls <= subs, f'GUI uses {sorted(gui_calls)}; CLI has {sorted(subs)}')

# 7. Stages: the documented ones are the pipeline's, in order
pipe = (R / 'porter/pipeline.py').read_text(encoding='utf-8')
for st in ('inputs', 'extract', 'rewrite', 'shaders', 'host', 'apk', 'data', 'install'):
    if not re.search(rf'def {st}\(self', pipe): check(f'stage {st} in pipeline.py', False)
check('all documented stages exist in pipeline.py', all(re.search(rf'def {st}\(self', pipe) for st in ('inputs', 'extract', 'rewrite', 'shaders', 'host', 'apk', 'data', 'install')))
check('host stage: --release unless --debug', "['--release']" in pipe and 'host-debug' in pipe)
check('porter imports upstream build_ipa_from_nsp (not a copy)', any('build_ipa_from_nsp' in (R / f).read_text(encoding='utf-8') for f in porter)
      and not any(Path(f).name == 'build_ipa_from_nsp.py' for f in files if f != 'porttools/build_ipa_from_nsp.py'))

# 8. Toolchains: not shipped, checked by doctor
ship = [f for f in files if re.search(r'(^|/)(android-ndk|platform-tools|dotnet)(/|$)', f) or f.startswith('tools/')]
check('no toolchain committed', not ship, ', '.join(ship[:5]))
tc = (R / 'porter/toolchain.py').read_text(encoding='utf-8')
check('doctor checks NDK, .NET, adb, keys', all(w in tc for w in ('ndk', 'dotnet', 'adb', 'keys')))

# 9. Keys and game files never in the repository
leak = [f for f in files if re.search(r'\.(nsp|nsz|xci|nca|keys)$|prod\.keys|title\.keys|signing-key', f, re.I)]
check('no keys, game files or signing keys committed', not leak, ', '.join(leak))
gen = [f for f in files if Path(f).name in ('game_profile.h', 'android_profile.h') and '/tests/' not in f]   # upstream's engine/host/tests/memory_profile/game_profile.h is a hand-written synthetic layout, not a generated one
check('generated profile headers not committed', not gen, ', '.join(gen))

# 10. Repository layout
for d in ('docs/ARCHITECTURE.md', 'porter', 'gui', 'devtools', 'packaging/build_bundle.py', 'packaging/nx2android.spec', 'packaging/nx2android.py', 'packaging/INSTALL.md', 'tests', 'requirements.txt', 'probes', 'engine', 'games', 'porttools', 'RESEARCH.md'):
    if not (R / d).exists(): check(f'layout: {d}', False)
check('repository layout as documented', all((R / d).exists() for d in ('docs/ARCHITECTURE.md', 'porter', 'gui', 'devtools', 'packaging/build_bundle.py', 'packaging/nx2android.spec', 'packaging/nx2android.py', 'packaging/INSTALL.md', 'tests', 'requirements.txt', 'probes', 'engine', 'games', 'porttools', 'RESEARCH.md')))
check('no scripts/ or nxnative/ folder left at the root', not any(f.startswith(('scripts/', 'nxnative/')) for f in files))
gone = [d for d in ('engine/android/', 'engine/host/', 'engine/gfx/', 'porttools/', 'porttools/android/', 'devtools/', 'games/') if not any(f.startswith(d) for f in files)]
check('the folders these rules select files by exist (a rule over no files would pass)', not gone, ', '.join(gone))
req = (R / 'requirements.txt').read_text(encoding='utf-8').lower()
check('requirements.txt has lz4, capstone, pillow, PySide6', all(m in req for m in ('lz4', 'capstone', 'pillow', 'pyside6')))

# 10a. porttools/ holds only what a port or its build runs; a tool run by hand belongs in devtools/. Followed by name from porter/, packaging/, the game profiles' readers and the engine's build files
# shortcut: a tool counts as used when its name is anywhere in the code, docstrings included; follow real imports if a dead tool ever hides behind that
tools = {Path(f).stem: f for f in files if f.startswith('porttools/') and f.endswith('.py') and '/tests/' not in f}
todo = [f for f in files if re.match(r'(porter|packaging)/\w+\.py$|games/\w+\.py$|engine/(host/Makefile|(android|mac)/(\w+/)?\w+\.py|ios/tools/\w+\.(py|sh))$', f)]
unused = dict(tools)
while todo:
    words = set(re.findall(r'\w+', strip_py((R / todo.pop()).read_text(encoding='utf-8', errors='replace'))))
    todo += [unused.pop(n) for n in words & unused.keys()]
check('every tool in porttools/ is used by a port or its build', tools and not unused, ', '.join(sorted(unused.values())))

# 10b. Distribution: the launcher only dispatches (to the GUI, `-m porter`, or a tool's script), and the bundle takes only committed files
launcher = (R / 'packaging/nx2android.py').read_text(encoding='utf-8')
check('packaging/nx2android.py only dispatches', not ({i.split('.')[0] for i in imports('packaging/nx2android.py')} - {'multiprocessing', 'os', 'runpy', 'sys', 'ctypes', 'gui'}))
check('the bundle copies only committed files', "tracked('engine', 'games', 'porttools')" in (R / 'packaging/build_bundle.py').read_text(encoding='utf-8'))
check('frozen porter finds its sources beside the executable', "frozen" in (R / 'porter/paths.py').read_text(encoding='utf-8'))

# 11. devtools: the device from device.json / NX2A_DEVICE, device.json not committed
dt = [f for f in files if f.startswith('devtools/') and f.endswith('.py')]
hard = [f for f in dt if re.search(r'192\.168\.\d+\.\d+|org\.nx2a\.neo\b', strip_py((R / f).read_text(encoding='utf-8')))]
check('devtools/ has no hard-coded device or package', not hard, ', '.join(hard))
check('devtools/device.json not committed', 'devtools/device.json' not in files)

# 12. engine/host: the Makefile's hand-listed SRC against the directory. Android globs host/*.c (engine/android/build.py HOST), so a new host source compiles there unasked; the Mac list has to name each file
# by hand (engine/gfx is the wildcard side), so the same file links on Android and breaks the Mac link only when someone on a Mac builds. That is the failure a CI link would find minutes later and this
# check finds by name, on every host (QUAL-09). hle_*.c is the Makefile's own wildcard, so those files need no entry and are never reported.
mk_path = R / 'engine/host/Makefile'
mk_lines = mk_path.read_text(encoding='utf-8', errors='replace').splitlines()
mk_no, mk_src = next((i, l) for i, l in enumerate(mk_lines, 1) if l.startswith('SRC='))
explicit = set(re.findall(r'[\w.-]+\.(?:c|m|S)\b', mk_src.replace('$(sort $(wildcard hle_*.c))', '')))   # the tokens of SRC=, the wildcard taken as the pattern below
have = sorted(p.name for p in (R / 'engine/host').iterdir() if p.suffix in ('.c', '.m', '.S'))   # the directory, not git ls-files: a file being added is the moment this rule has to fire
missing = [n for n in have if n not in explicit and not (n.startswith('hle_') and n.endswith('.c'))]
check(f'engine/host: every source is in the Makefile SRC (line {mk_no})', not missing,
      '; '.join(f'{n} (add it to SRC in engine/host/Makefile)' for n in missing))

# 13. Signal handlers that can land on guest code carry SA_ONSTACK. arm64 Linux writes the signal frame just below sp, and the rewriter's x18 shadow
# stubs keep live registers there (stp x0,x1,[sp,#-0x10]), so a frame placed on the guest stack corrupts the guest silently and surfaces later as a wild
# pointer (crash.c and hle_thread.c carry the flag; DM_VK_PROF once did not and cost two Skyrim crashes on 2026-11-03, c933cc78). signal() cannot set
# the flag at all, so a function handler installed through signal() is a violation too; SIG_IGN and SIG_DFL install no handler and are exempt.
def signal_violations(name, code):
    flags = {}
    for m in re.finditer(r'(\w+)\.sa_flags\s*=\s*([^;]+);', code): flags[m.group(1)] = m.group(2)          # sa.sa_flags = …;
    for m in re.finditer(r'struct\s+sigaction\s+(\w+)\s*=\s*\{([^}]*)\}', code):                            # struct sigaction sa = {.sa_flags = …}
        fl = re.search(r'\.sa_flags\s*=\s*([^,}]+)', m.group(2))
        if fl: flags.setdefault(m.group(1), fl.group(1))
    out = []
    for m in re.finditer(r'\bsigaction\s*\(\s*[^,]+,\s*&\s*(\w+)', code):
        if 'SA_ONSTACK' not in flags.get(m.group(1), ''): out.append(f'{name}: sigaction(&{m.group(1)}) without SA_ONSTACK')
    for m in re.finditer(r'(?<![_.\w])signal\s*\(\s*[^,]+,\s*(\w+)\s*\)', code):                            # not pthread_cond_signal / dispatch_semaphore_signal / G.signal
        if m.group(1) not in ('SIG_IGN', 'SIG_DFL'): out.append(f'{name}: signal({m.group(1)}) cannot set SA_ONSTACK')
    return out
sig = []
for f in files:
    if re.match(r'engine/(host|android)/', f) and '/tests/' not in f and f.endswith(('.c', '.h', '.m')):
        sig += signal_violations(f, strip_c((R / f).read_text(encoding='utf-8', errors='replace')))
check('signal handlers in engine/host and engine/android carry SA_ONSTACK', not sig, '; '.join(sig[:5]))
check('arch_rules sees a handler without SA_ONSTACK',
      signal_violations('x', 'struct sigaction sa = {.sa_flags = SA_SIGINFO}; sigaction(SIGSEGV, &sa, 0);')
      and not signal_violations('x', 'struct sigaction sa = {.sa_flags = SA_SIGINFO | SA_ONSTACK}; sigaction(SIGSEGV, &sa, 0);')
      and signal_violations('x', 'signal(SIGTERM, forward);') and not signal_violations('x', 'signal(SIGTERM, SIG_IGN);'))

# 14. Android stub counters announce themselves (QUAL-11). engine/android/gfx_common.c answers the Metal-only statistics with 0, and a plain 0 in the log reads as a
# measured failure (a zero "first uploads 0" was pursued as a lead on 2026-11-03), so every counter calls STUB0 once. The list is a fixture: a counter added
# without a line in tests/fixtures/gfx_stub_counters.txt fails, and so does a listed name that stops calling STUB0. The functions that answer with a real value,
# do nothing, or are commands rather than counters are exempt, each named here with its reason.
GC_PATH = 'engine/android/gfx_common.c'
gc_fns = {}
for line in (R / GC_PATH).read_text(encoding='utf-8', errors='replace').splitlines():
    if line.startswith(('//', '#', ' ')): continue
    m = re.match(r'^.*\b(\w+)\s*\([^;]*\)\s*\{', line)
    if m: gc_fns[m.group(1)] = line
STUB_EXEMPT = {
    'mtl_res_counts', 'mtl_mem_stat', 'mtl_ub_present', 'mtl_ab_gpu',                                            # event hook, value in, pacing hint, phase trace in
    'mtl_link_rate', 'mtl_link_stalled', 'mtl_link_tick', 'mtl_link_wait_ticks',                                 # no display link: 60 and 0 are true answers
    'mtl_snap_on', 'mtl_pso_prebuild_tool',                                                                      # switches: snapshots off, no archive tool (logs its own [RED])
    'mtl_prog_prefetch', 'mtl_queue_activate', 'mtl_queue_forget', 'mtl_set_queue_origin_lower_left',            # no-ops
    'nvn_cap_submit', 'nvn_cap_present',                                                                         # DM_NVN_CAPTURE, a Mac diagnostic off here
    'dm_gfx_passdump_next', 'dm_gfx_shot_at', 'dm_gfx_texdump_next', 'dm_gfx_texlist', 'dm_gfx_texraw',          # commands, not counters
}
listed = {l.split('#')[0].strip() for l in (R / 'tests/fixtures/gfx_stub_counters.txt').read_text(encoding='utf-8').splitlines() if l.split('#')[0].strip()}
stub_bad = [f'{n}: listed but not a function in {GC_PATH}' for n in sorted(listed - set(gc_fns))]
stub_bad += [f'{n}: a function in {GC_PATH} is neither listed nor exempt (add it to the fixture with STUB0)' for n in sorted(set(gc_fns) - listed - STUB_EXEMPT)]
stub_bad += [f'{n}: listed but does not call STUB0' for n in sorted(listed & set(gc_fns)) if 'STUB0' not in gc_fns[n]]
check(f'Android stub counters call STUB0 and are listed ({len(listed)} counters)', not stub_bad, '; '.join(stub_bad[:5]))

for n in notes: print('note ', n)
print(f'\n{len(fails)} failed' if fails else '\nall checks passed')
sys.exit(1 if fails else 0)
