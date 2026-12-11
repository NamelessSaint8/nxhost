# The run's own log (D-01, D-02): porter, not the GUI, writes each long command (port, install, tools --download) to <user dir>/logs/<time>-<command>.log,
# as readable text: the lines the GUI's log pane shows (stage start and end with times, say lines, [RED] errors) and the traceback of a crash.
# The protocol gets {"ev":"log","path"} first, {"ev":"error","msg","type","log"} when the run fails and "log" on the result event (docs/ARCHITECTURE.md).
# A one-shot --json command that crashes answers {"error": "<Type>: <message>"} on stdout instead of a bare traceback. A port's build folder holds a marker
# while it runs that names the stage it is in, so the next port of a game that was cut off says where; the reuse keys, written last and whole, decide what runs again (D-09).
# Every command but doctor refuses a Python without the CVE-2025-4517 tarfile fix (toolchain.python_ok, D-13), with one message in the CLI, the JSON and the log.
import errno, json, os, platform, re, sys, threading, time, traceback

from porter import paths, procs, toolchain

LONG = ('port', 'install', 'benchmark')   # and tools --download, tools --prepare
MARKER, LOGS_KEPT = '.port-running', 30
RED = re.compile(r'(?:\[\d\d:\d\d:\d\d\] )?\[RED\] (.*)', re.S)   # upstream's say() puts the clock first
_lock = threading.Lock()   # PROG.say runs on other threads too (the stage pollers)
S = {}


def reset():   # the run's state: the open log, its path, the stage it is in, the last [RED] message
    S.clear(); S.update(f=None, path=None, stage='', red='', work=None, tools=None, platform=None, t0=time.time())


reset()


def set_platform(platform):   # D-08: the target a both run is building, so its stage events can be told apart (the GUI keys a row by (platform, k)); None between targets
    S['platform'] = platform


def _w(text):
    with _lock:
        if S['f']: S['f'].write(text.rstrip('\n') + '\n')


def _close(last):   # the last lines, then the log is closed (a second call does nothing)
    with _lock:
        f, S['f'] = S['f'], None
        if not f: return
        f.write(f'{last}\n[{time.strftime("%H:%M:%S")}] ended after {int(time.time() - S["t0"])} s\n')
        if S['tools']: f.write(f'per-tool logs: {S["tools"]}\n')
        f.close()


def cut_off():   # a stop: the stage the run was in, then the log is closed (procs' Windows watcher calls it just before it ends the job)
    _close(f'[RED] cancelled during {S["stage"] or "the start"}')


def build_folder(work, logs):
    """The port's build folder is known (pipeline.inputs): name it and its per-tool logs in the run log, and mark the run.
    A marker already there is a port that never ended: say the stage it was in. Its keys stay: a stage removes its key first and writes it last and whole,
    after its outputs are swapped in, so only the stages it had not finished run again (D-09)"""
    S.update(work=work, tools=logs)
    _w(f'title ID {work.name.removesuffix("_build")}, build folder {work}')
    m = work / MARKER
    if m.exists():
        from porter.upstream import say
        try: stage = m.read_text(encoding='utf-8', errors='replace').partition('\t')[2].strip()   # Phase 1 markers have no stage
        except OSError: stage = ''
        rest = ': the stages it had not finished run again'
        say(f'[RED] the last port of this game was cut off in {stage}{rest}' if stage else f'[RED] the last port of this game was cut off{rest}')
    _mark('')


def _mark(stage):   # <pid> <time>, a tab, the stage the run is in; written in place (a torn one reads as an unknown stage)
    (S['work'] / MARKER).write_text(f'{os.getpid()} {time.strftime("%Y-%m-%d %H:%M:%S")}\t{stage}\n', encoding='utf-8')


def _unmark():   # a run that ended, well or with a reported error; a stop keeps the marker
    if S['work']:
        try: (S['work'] / MARKER).unlink(missing_ok=True)
        except OSError as e: _w(f'[RED] cannot remove {S["work"] / MARKER}: {e}')


def _prune(d):   # the newest LOGS_KEPT logs stay, the new one included; the names start with the time, so they sort by it
    for p in sorted(d.glob('*.log'))[:-(LOGS_KEPT - 1) or None]:
        try: p.unlink()
        except OSError: pass   # another porter still writing it (Windows)


def _event(a, obj):
    if getattr(a, 'progress', '') == 'json': print(json.dumps({**obj, 't': round(time.time(), 3)}, ensure_ascii=False), flush=True)


def _open(a):
    d = paths.user_dir() / 'logs'; d.mkdir(exist_ok=True); _prune(d)
    stem = f'{time.strftime("%Y%m%d-%H%M%S")}-{a.cmd}'; p, n = d / f'{stem}.log', 1
    while True:   # two runs started in the same second get -2, -3 …
        try: f = open(p, 'x', encoding='utf-8', buffering=1); break   # line-buffered: a killed run's log is whole up to the kill
        except FileExistsError: n += 1; p = d / f'{stem}-{n}.log'
    try: ver = (paths.REPO / 'VERSION').read_text(encoding='utf-8').strip()
    except OSError: ver = 'dev'
    # argv only: the paths of prod.keys and the game, never a file's contents
    f.write(f'$ porter {" ".join(sys.argv[1:])}\nnx2android {ver} · {platform.platform()} · Python {platform.python_version()}\nstarted {time.strftime("%Y-%m-%d %H:%M:%S")}\n')
    S.update(f=f, path=p, t0=time.time())
    return p


def _wrap(prog, nsp):
    """Mirror the progress view into the log: wrapping the instance's public methods keeps the log the same in json, lines, bar and off modes"""
    orig = {n: getattr(prog, n) for n in ('stage', 'end', 'say', '_json')}

    def stage(name, poll=None, step='', **kw):
        orig['stage'](name, poll, step, **kw)
        S['stage'] = name; _w(f'[{nsp.clock()}] [{prog.k}/{prog.n}] {name}' + (f' · {step}' if step else ''))
        if S['work']:
            try: _mark(name)
            except OSError as e: _w(f'[RED] cannot write {S["work"] / MARKER}: {e}')

    def end(summary='', ok=True):
        with prog.lock:
            st = prog.cur; orig['end'](summary, ok)
            if st: _w(f'[{nsp.clock()}] {"✓" if ok else "✗"} [{prog.k}/{prog.n}] {st.name} ({nsp.hms(time.time() - st.t0)})' + (f': {summary}' if summary else ''))

    def say(msg):
        orig['say'](msg); _w(msg)
        m = RED.fullmatch(msg)
        if m: S['red'] = m.group(1)

    def _json(obj):
        if obj.get('ev') == 'result': obj = {**obj, 'log': str(S['path'])}
        # D-08: the target rides on the stage events, never on the result (targets[] names the targets there); added here, not in the engine subtree
        if S.get('platform') and obj.get('ev') in ('stage', 'step', 'progress', 'stage_end'):
            obj = {**obj, 'platform': S['platform']}
        # D-26: bytes per second at upstream's last-minute rate, added here so the engine subtree's emitter is not edited
        if obj.get('ev') == 'progress' and obj.get('unit') == 'B' and obj.get('eta') and obj.get('total') and obj.get('done') is not None:
            obj = {**obj, 'rate': round((obj['total'] - obj['done']) / obj['eta'])}
        orig['_json'](obj)

    prog.stage, prog.end, prog.say, prog._json = stage, end, say, _json
    return lambda: [prog.__dict__.pop(n, None) for n in orig]   # the class's methods again (tests run several commands in one process)


def _explain(e):   # D-17: a macOS privacy denial is EPERM, not EACCES (RESEARCH Pitfall 10); the purpose strings ship in packaging/nx2android.spec
    if sys.platform == 'darwin' and isinstance(e, PermissionError) and e.errno == errno.EPERM:
        return (f"macOS did not let nx2android open {e.filename or 'the game folder'}: allow nx2android in System Settings › Privacy & Security › Files and Folders "
                '(or Full Disk Access), then try again')
    return None


def _refuse(a, long):   # a Python whose tarfile filter can be bypassed: doctor still runs and shows the red row
    v = sys.version_info
    msg = f'Python {v.major}.{v.minor}.{v.micro} lacks the tarfile fix (CVE-2025-4517): use 3.11.13, 3.12.11, 3.13.4, 3.14 or later, or the bundle (porter doctor shows it)'
    if getattr(a, 'json', False) and not long: print(json.dumps({'error': msg}, ensure_ascii=False), flush=True)
    elif getattr(a, 'progress', '') != 'json': print(f'[RED] {msg}', file=sys.stderr)
    if not long: return 1
    reset(); p = _open(a); _w(f'[RED] {msg}')
    _event(a, {'ev': 'log', 'path': str(p)}); _event(a, {'ev': 'error', 'msg': msg, 'type': 'PythonError', 'log': str(p)})
    _close('failed'); return 1


def run(a, fn):
    """Run one command; a long one inside its log"""
    long = a.cmd in LONG or (a.cmd == 'tools' and (getattr(a, 'download', False) or getattr(a, 'prepare', False)))
    if a.cmd not in ('doctor', 'setup') and not toolchain.python_ok(): return _refuse(a, long)   # both show the red Python row instead of refusing
    note = procs.setup(a, cut_off)
    if not long:
        if not getattr(a, 'json', False): return fn(a)
        try: return fn(a)
        except Exception as e:   # a missing lz4 used to look like a network failure to the GUI
            traceback.print_exc(); print(json.dumps({'error': _explain(e) or f'{type(e).__name__}: {e}'}, ensure_ascii=False), flush=True); return 1
    reset(); p = _open(a)
    if note: _w(note)
    _event(a, {'ev': 'log', 'path': str(p)})   # first, so a run that dies at once still names its log
    unwrap = lambda: None
    try:
        from porter.upstream import PROG, nsp   # the engine modules (lz4, capstone) are lazy now: a missing one fails at the stage that first needs it, below
        unwrap = _wrap(PROG, nsp)
        try: code = fn(a)
        except KeyboardInterrupt: code = 130   # a stop before _with_progress took over
    except Exception as e:
        _w(traceback.format_exc().rstrip()); msg = _explain(e)
        _event(a, {'ev': 'error', 'msg': msg or str(e), 'type': type(e).__name__, 'log': str(p)})
        _unmark(); _close(f'[RED] {msg or f"{type(e).__name__}: {e}"}'); unwrap()
        raise
    unwrap()
    if code != 130: _unmark()
    if code == 1:
        _event(a, {'ev': 'error', 'msg': S['red'] or 'failed', 'type': 'BuildError', 'log': str(p)})
        _close('failed')
    elif code == 130: cut_off()
    else: _close('done' if code == 0 else f'exit code {code}')
    return code
