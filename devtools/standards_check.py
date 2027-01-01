#!/usr/bin/env python3
"""Try docs/PORT_STANDARDS.md's device rules on an installed port and write what was seen into games/<title ID>/standards.tsv.

  standards_check.py <title ID>                 launch screen, menu, gamepad, a virtual controller, Home, system settings (about 4 minutes, nobody touches the device)
  standards_check.py <title ID> --long          the same, with 10 minutes in the background
  standards_check.py <title ID> --apk new.apk   the same, with an update to this APK in the middle (the installed one again without it)
  standards_check.py <title ID> --pacing        you play: every benchmark route of the profile, started by Enter
  standards_check.py <title ID> --session 30    you play: that many minutes as they come (--first: the first session after a fresh install)

The game runs on an empty save of its own. env.txt, settings.txt and the cheats' choices come back as they were, also after a check that was cut off."""
import argparse, datetime, json, re, struct, subprocess, sys, tempfile, time
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))
from porter import frame_pacing, profiles   # noqa: E402
from porter.adb import Adb, AdbError   # noqa: E402
from porter.toolchain import find_adb   # noqa: E402
from porter.upstream import standards   # noqa: E402

LAYOUT = (REPO / 'engine/android/overlay_layout.h').read_text(encoding='utf-8')
ROWS = re.search(r'enum \{ (OVM_OVERLAY.*?) \};', LAYOUT)[1].split(', ')
# the virtual controller's keys (Linux codes) and what the game has to read for each, by place: an Xbox-style pad's lower button is the Switch's B
KEYS = {304: 'B', 305: 'A', 307: 'Y', 308: 'X', 310: 'L', 311: 'R', 312: 'ZL', 313: 'ZR', 314: 'Minus', 315: 'Plus', 317: 'LS', 318: 'RS'}
AXES = {0: (-32768, 32767), 1: (-32768, 32767), 2: (-32768, 32767), 5: (-32768, 32767), 16: (-1, 1), 17: (-1, 1)}   # left stick, right stick (Z, RZ), d-pad
MOVES = {(16, -1): 'Left', (16, 1): 'Right', (17, -1): 'Up', (17, 1): 'Down', (0, 32767): 'L1.00/', (0, -32768): 'L-1.00/', (2, 32767): 'R1.00/', (5, -32768): r'R-?0.00/1.00'}


def menu_row(item, width, height):   # where a finger finds a row of the pause menu: overlay_layout.h ov_menu_rect at its full size
    row, pad = (float(re.search(rf'#define {k} ([\d.]+)f', LAYOUT)[1]) for k in ('OV_MENU_ROW', 'OV_MENU_PAD'))
    fit = float(re.search(r'fit = ([\d.]+)f', LAYOUT)[1]); s = fit / (len(ROWS[:-1]) * row + row + 2 * pad)
    return width // 2, int(height * ((1 - fit) / 2 + s * (pad + row * (ROWS.index(item) + 1.5))))


def recorded(text):   # the key names in a DM_REC file, and the whole text
    return set(re.findall(r'(?<=[:+])[A-Za-z]+(?=[+~])', text))


def silent_for(dump):   # seconds since the device's output last carried a sound: `date +%m-%d\ %T.%N` and AudioFlinger's loudness history, which gets no entry while all is silent
    when = lambda day, clock: datetime.datetime.strptime(f'2000-{day} {clock[:12]}', '%Y-%m-%d %H:%M:%S.%f'); now = when(*dump.split('\n', 1)[0].split())
    ends = [when(d, t) + datetime.timedelta(seconds=0.05 * len(re.findall(r'-?\d+\.\d', v.split(']')[0]))) for block in dump.split('Signal power history (resolution: 50.0 ms):')[1:]
            for d, t, v in re.findall(r'^ +(\d\d-\d\d) (\d\d:\d\d:\d\d\.\d{3}):(.*)', block.split('-|')[0], re.M)]
    return (now - max(ends)).total_seconds() if ends else float('inf')


def pacing_rows(runs, session=0, first=False):   # [(scene, timestamps in ns)] -> {rule: (result, seen)}; a rule is as good as its worst scene
    low, gaps, freezes, seen = 1e9, 0, 0, []
    for scene, stamps in runs:
        edges = range(stamps[0], stamps[-1] - 10 * 10**9 + 1, 10 * 10**9); worst = min((sum(a <= s < a + 10 * 10**9 for s in stamps) / 10 for a in edges), default=0)   # the worst 10 seconds
        g = [(b - a) / 1e6 for a, b in zip(stamps, stamps[1:])]; n = sum(x > 50 for x in g); low, gaps, freezes = min(low, worst), gaps + n, freezes + sum(x > 250 for x in g)
        seen.append(f'{scene}: {(stamps[-1] - stamps[0]) / 1e9:.0f} s, {len(g) / ((stamps[-1] - stamps[0]) / 1e9):.1f} pictures/s, worst 10 s {worst:.1f}, longest gap {max(g):.0f} ms, {n} over 50 ms')
    seen = '; '.join(seen); is_ok = lambda ok: ('pass' if ok else 'open', seen)
    if session:
        if first: return {'smooth-first': is_ok(session >= 10 and gaps <= 5 and not freezes)}
        return {'smooth-30min': is_ok(session >= 30 and gaps <= session / 10 and not freezes)}
    return {'fps-30': is_ok(low >= 29.5), 'fps-60': is_ok(low >= 59), 'smooth-warm': is_ok(not gaps and all(s[-1] - s[0] >= 44 * 10**9 for _, s in runs))}


class Pad:   # a USB controller Android sees as real: adb's uinput command keeps it for as long as its input stays open
    def __init__(self, adb):
        self.p = subprocess.Popen(adb.cmd('shell', 'uinput', '-'), stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, text=True)
        # key 353 and the d-pad's keys: with them Android changes its navigation setting as it does for a real pad, which once restarted the app
        self.send(command='register', name='nxhost check pad', vid=0x1234, pid=0x5678, bus='usb',
                  configuration=[{'type': 100, 'data': [1, 3]}, {'type': 101, 'data': [*KEYS, 316, 353, 103, 105, 106, 108, *range(1, 84)]}, {'type': 103, 'data': list(AXES)}],
                  abs_info=[{'code': c, 'info': {'value': 0, 'minimum': a, 'maximum': b, 'fuzz': 0, 'flat': 0, 'resolution': 0}} for c, (a, b) in AXES.items()])

    def send(self, **k): self.p.stdin.write(json.dumps({'id': 1, **k}) + '\n'); self.p.stdin.flush()
    def events(self, *e): self.send(command='inject', events=[x for t in e for x in t] + [0, 0, 0]); time.sleep(0.15)

    def press(self, *keys):
        for k in keys: self.events((1, k, 1))
        for k in keys: self.events((1, k, 0))
        time.sleep(0.25)

    def move(self, axis, value): self.events((3, axis, value)); self.events((3, axis, 0)); time.sleep(0.2)

    def gone(self):   # pulled out, whatever it holds
        self.p.stdin.close()
        try: self.p.wait(5)
        except subprocess.TimeoutExpired: self.p.kill()


class Check:
    def __init__(self, adb, pkg, profile):
        self.adb, self.pkg, self.p = adb, pkg, profile; self.rows = {}; self.shots = Path(tempfile.mkdtemp(prefix='standards-'))
        self.files = self.sh(f'for d in /storage/*/Android/data/{pkg}/files /sdcard/Android/data/{pkg}/files; do [ -r $d/env.txt ] && echo $d; done; true').split('\n')[0]
        if not self.files: sys.exit(f'{pkg} has no data pack on the device')
        info = self.sh(f'dumpsys package {pkg}'); self.data = re.search(r'dataDir=(\S+)', info)[1]; apk = self.sh(f'pm path {pkg}').split('\n')[0].removeprefix('package:')
        self.build = f'{re.search(r"versionName=(.*)", info)[1].strip()} {self.sh(f"sha256sum {apk}")[:12]}'; self.apk = apk
        self.device = f'{adb.prop("ro.product.marketname") or adb.prop("ro.product.model")} (Android {adb.prop("ro.build.version.release")})'

    def sh(self, c, **k): return self.adb.shell(c, **k).replace('\r', '').strip()
    def log(self): return self.sh(f'cat {self.files}/log.txt', check=False)
    def pid(self): return self.sh(f'pidof {self.pkg}', check=False)
    def settings(self): return dict(re.findall(r'^(\w+)=(-?\d+)$', self.sh(f'cat {self.files}/settings.txt'), re.M))
    def row(self, rule, ok, seen): self.rows[rule] = ('pass' if ok else 'open', seen); print(f'{"ok  " if ok else "OPEN"} {rule}: {seen}', flush=True)

    def wait(self, text, n, seconds):   # seconds until the log holds this n times, None if it never does
        t = time.monotonic()
        while (d := time.monotonic() - t) < seconds:
            if self.log().count(text) >= n: return d
            time.sleep(0.2)
        return None

    def shot(self, name):
        png = subprocess.run(self.adb.cmd('exec-out', 'screencap', '-p'), capture_output=True, timeout=30).stdout; (self.shots / f'{name}.png').write_bytes(png)
        return struct.unpack('>II', png[16:24])

    def pictures(self, seconds=2):   # new pictures on the screen in that time
        layer = frame_pacing.activity_layer(self.sh('dumpsys SurfaceFlinger --list'), self.pkg); ask = lambda: frame_pacing.latency_sample(self.sh(f"dumpsys SurfaceFlinger --latency '{layer}'"))[1]
        a = ask(); time.sleep(seconds); return len(ask() - a)

    def work(self, seconds=3):   # the share of one core the app uses
        ticks = lambda: sum(map(int, self.sh(f'cat /proc/{self.pid()}/stat').rsplit(')', 1)[1].split()[11:13])); a = ticks(); time.sleep(seconds); return (ticks() - a) / seconds

    def sound(self):   # a stream of the app's is open and a sound came out in the last 3 seconds (held, the app's stream stays open and plays silence)
        return bool(re.search(rf'u/pid:\d+/{self.pid()} .*state:started', self.sh('dumpsys audio'))) and silent_for(self.sh("date '+%m-%d %T.%N'; dumpsys media.audio_flinger")) < 3

    def start(self):
        t = time.monotonic(); since = lambda seen: None if seen is None else time.monotonic() - t; self.sh(f'rm -f {self.files}/log.txt; am start -n {self.pkg}/android.app.NativeActivity')
        up = since(self.wait('the launch picture is up', 1, 30)); gone = since(self.wait('the launch picture is gone', 1, 240)); time.sleep(3); self.size = self.shot('start')
        return up, gone

    def tap(self, x, y): self.sh(f'input tap {x} {y}'); time.sleep(0.5)
    def tap_row(self, item): self.tap(*menu_row(item, *self.size))
    def tap_menu(self): self.tap(self.size[0] // 2, self.size[1] // 20)   # where prepare() put the button

    # ---- what is the player's: taken before the check, back after it ----
    def prepare(self):
        f = self.files
        self.restore()   # a check that was cut off
        keep = self.settings().get('docked', '0') if self.sh(f'ls {f}/settings.txt', check=False) else '0'
        self.sh(f'mkdir -p {f}/check-backup/cheats; cp {f}/env.txt {f}/check-backup/; cp {f}/settings.txt {f}/log.txt {f}/check-backup/ 2>/dev/null; cp {f}/cheats/*.enabled {f}/cheats/.cheats-* {f}/check-backup/cheats/ 2>/dev/null; touch {f}/check-backup/whole')
        env = '\n'.join(l for l in self.sh(f'cat {f}/env.txt').split('\n') if not l.startswith(('DM_ANDROID_SAVE', 'DM_SAVE=', 'DM_REC='))) + f'\nDM_SAVE={self.data}/files/save-standards-check\nDM_REC={f}/check-backup/keys.txt\n'
        self.put('env.txt', env); self.put('settings.txt', f'overlay=1\nrumble=1\ndocked={keep}\nfps=0\nhint=1\npad_size=1\npad_alpha=2\nmenu_x=5000\nmenu_y=500\n')

    def put(self, name, text):
        t = self.shots / name; t.write_text(text, encoding='utf-8', newline='\n'); self.adb.run('push', t, f'{self.files}/{name}')

    def restore(self):
        f = self.files
        self.sh(f'am force-stop {self.pkg}; if [ -e {f}/check-backup/whole ]; then cp {f}/check-backup/env.txt {f}/env.txt && if [ -e {f}/check-backup/settings.txt ]; then cp {f}/check-backup/settings.txt {f}/; else rm -f {f}/settings.txt; fi '
                f'&& cp {f}/check-backup/log.txt {f}/ 2>/dev/null; rm -f {f}/cheats/*.enabled {f}/cheats/.cheats-*; cp {f}/check-backup/cheats/*.enabled {f}/check-backup/cheats/.cheats-* {f}/cheats/ 2>/dev/null; rm -rf {f}/check-backup; fi; true')

    # ---- the checks ----
    def launch(self):
        up, gone = self.start()
        black = re.search(r'the game shows something, ([\d.]+) s', self.log()); stays = 'pictures stay black' in self.log()
        self.row('launch', up is not None and gone is not None and self.pid() and not stays, 'the launch picture did not come' if up is None else 'the launch picture did not go: no picture of the game in 4 minutes' if gone is None
                 else f'picture up within {up:.1f} s of the start, the game\'s own within {gone:.1f} s' + (f', its first {black[1]} s of black behind the launch picture' if black and float(black[1]) >= 0.1 else ', all black for 20 s' if stays else ''))
        return self.pid() and gone is not None

    def touch(self):   # by finger alone, and the choices a restart has to keep
        opened = self.log().count('[menu] opened'); self.tap_menu(); ok = self.wait('[menu] opened', opened + 1, 3) is not None; self.shot('menu')
        for item in ('OVM_OVERLAY', 'OVM_SIZE', 'OVM_ALPHA', 'OVM_FPS'): self.tap_row(item)
        want = {'overlay': '0', 'pad_size': '2', 'pad_alpha': '0', 'fps': '1'}; s = self.settings(); took = {k: s.get(k) == v for k, v in want.items()}
        cheats = self.sh(f'ls {self.files}/cheats/', check=False); page = not cheats; chosen = lambda: len(re.findall(r'\[cheats\] .*: (?:on|off|apply queued)$', self.log(), re.M))
        if cheats:   # the first cheat that can be chosen, on and off again
            self.tap_row('OVM_CHEATS'); self.shot('cheats'); n = chosen()
            for item in ROWS[:ROWS.index('OVM_RATE') + 1]:
                self.tap_row(item)
                if page := chosen() > n: self.tap_row(item); break
            self.tap_row('OVM_RESUME')   # Back has Resume's place
        self.tap_row('OVM_RESUME'); closed = self.wait('[menu] closed', opened + 1, 3) is not None; self.shot('gamepad-off')
        self.tap_menu(); still = self.wait('[menu] opened', opened + 2, 3) is not None; self.tap_row('OVM_RESUME')
        self.row('pad-menu', still, 'with the gamepad off and no controller, a tap on the menu button opened the menu' if still else 'with the gamepad off, a tap on the menu button opened nothing')
        self.by_touch = ok and closed and page and all(took.values()); self.touch_seen = ', '.join(k for k, v in {'the menu opened': ok, 'gamepad off': took['overlay'], 'size': took['pad_size'], 'opacity': took['pad_alpha'], 'FPS on': took['fps'], 'a cheat on and off': page and cheats, 'Resume closed it': closed}.items() if v)
        self.sh(f'am force-stop {self.pkg}'); self.start()
        self.tap_menu(); self.tap_row('OVM_RUMBLE'); self.tap_row('OVM_RUMBLE'); s = self.settings(); self.tap_row('OVM_RESUME'); kept = {k: took[k] and s.get(k) == v for k, v in want.items()}   # written again from what the game holds
        say = lambda k, what: f'{what} by touch, still so after a restart' if kept[k] else f'{what} by touch: {"lost by a restart" if took[k] else "the row did not take it"}'
        self.row('pad-choice', kept['overlay'], say('overlay', 'turned off')); self.row('pad-look', kept['pad_size'] and kept['pad_alpha'], say('pad_size', 'largest size') + '; ' + say('pad_alpha', 'lowest opacity'))
        self.row('fps-counter', kept['fps'], say('fps', 'turned on'))

    def controller(self):
        # past a silent loading screen first
        pid, loud, busy = self.pid(), any(self.sound() or time.sleep(2) for _ in range(20)), self.work(); t = time.monotonic(); pad = Pad(self.adb); on = self.wait('[input] controller attached', 1, 8); on = on and time.monotonic() - t; time.sleep(1); self.shot('controller')
        if on is None: pad.gone(); return self.row('ctl-connect', False, 'the virtual controller was not seen')
        for k in KEYS: pad.press(k)
        for m in MOVES: pad.move(*m)
        time.sleep(0.5); opened = self.log().count('[menu] opened'); pad.press(314, 315); chord = self.wait('[menu] opened', opened + 1, 3) is not None
        if 'DM_MENU_CHORD=0' not in self.p.env: self.row('menu-chord', chord, 'Select and Start together opened the menu' if chord else 'Select and Start together did not open the menu')
        if chord:
            time.sleep(1); held, still, quiet = self.work(), self.pictures(), not self.sound()
            self.row('menu-pause', held < max(15, busy / 4) and still < 5 and loud and quiet, f'the app used {busy:.0f}% of a core before and {held:.0f}% with the menu open; {still} new pictures in 2 s; its sound ' + ('was not playing before' if not loud else 'stopped' if quiet else 'went on'))
            fps = self.settings().get('fps'); [pad.move(17, 1) for _ in range(ROWS.index('OVM_FPS'))]; pad.press(305); took = self.settings().get('fps') != fps; pad.press(305)
            pad.press(304); closed = self.wait('[menu] closed', opened + 1, 3) is not None
            self.row('menu-use', self.by_touch and took and closed, f'touch alone: {self.touch_seen}; controller alone: opened, ' + ('moved to Show FPS and changed it, ' if took else 'the row did not change, ') + ('B closed it' if closed else 'B did not close it'))
        pad.events((1, 305, 1)); pad.events((3, 0, 32767)); time.sleep(0.5); t = time.monotonic(); pad.gone(); off = self.wait('the gamepad is shown', 1, 8); off = off and time.monotonic() - t; self.sh('input gamepad keyevent BUTTON_Y'); time.sleep(1.5)   # one more button, adb's: what is still held would be in the same step
        keys = self.sh(f'cat {self.files}/check-backup/keys.txt', check=False); got = recorded(keys); missing = [v for v in KEYS.values() if v not in got] + [v for v in MOVES.values() if not (v in got or re.search(r'[:+]' + v, keys))]
        self.row('ctl-keys', not missing, 'every button, the d-pad and both sticks reached the game in the Switch\'s places' if not missing else 'the game did not read: ' + ', '.join(missing))
        steps = re.findall(r':(\S+?)~', keys); held = any(s.startswith('A+L1.00') for s in steps); let = held and steps[-1] != 'A' and steps[-1].isalpha()
        self.row('ctl-drop', let, 'pulled out with A and the left stick held: the game read both, then only the next button' if let else f'pulled out with A and the left stick held: the last the game read was {steps[-1] if steps else "nothing"}')
        again = Pad(self.adb); back = self.wait('[input] controller attached', 2, 8); again.gone(); self.wait('the gamepad is shown', 2, 8)
        self.row('ctl-hide', on < 2.5 and off is not None and off < 2.5, f'hidden {on:.1f} s after the controller came, back {"never" if off is None else f"{off:.1f} s"} after it went')   # the half second is adb's
        self.row('ctl-connect', pid and self.pid() == pid and back is not None, 'two times in and out while the game ran: the same process' if self.pid() == pid else 'the game did not stay open')

    def back(self, pid, loud): return self.pid() == pid and self.pictures() > 5 and self.sound() >= loud

    def background(self, long):
        pid, loud = self.pid(), self.sound(); out = []; free = 'successfully' in self.sh('locksettings verify 2>&1', check=False)   # with a PIN nobody is there to unlock it
        for secs in (10, 600) if long else (10,):
            self.sh('input keyevent HOME'); time.sleep(secs); self.sh(f'am start -n {self.pkg}/android.app.NativeActivity'); time.sleep(3); out.append((f'Home, {secs} s', self.back(pid, loud)))
        if free: self.sh('input keyevent SLEEP'); time.sleep(10); self.sh('input keyevent WAKEUP; wm dismiss-keyguard'); time.sleep(3); out.append(('screen off, 10 s', self.back(pid, loud)))
        todo = ([] if long else ['10 minutes (--long)']) + ([] if free else ['a locked screen (the device has a PIN)'])
        self.row('resume', all(ok for _, ok in out) and loud and not todo, '; '.join(f'{w}: {"the game went on" + (" with its sound" if loud else ", no sound before or after") if ok else "the game did not come back whole"}' for w, ok in out) + ('; not tried: ' + ', '.join(todo) if todo else ''))

    def config(self):
        pid = self.pid(); night = self.sh('cmd uimode night').split()[-1]; font = self.sh('settings get system font_scale'); tongue = re.search(r'\[(.*)\]', self.sh(f'cmd locale get-app-locales {self.pkg} --user 0', check=False)); w, h = map(int, re.findall(r'(\d+)x(\d+)', self.sh('wm size'))[-1]); size = 'Override' in self.sh('wm size'); bad = []
        try:
            for what, c in (('dark mode', f'cmd uimode night {"no" if night == "yes" else "yes"}'), ('font size', 'settings put system font_scale 1.3'), ('language', f'cmd locale set-app-locales {self.pkg} --user 0 --locales de-DE'),
                            ('another window shape, as a fold makes', f'wm size {w}x{h * 9 // 10}' if not size else 'true')):
                self.sh(c, check=False); time.sleep(3)
                if self.pid() != pid: bad.append(what); self.start(); pid = self.pid()
        finally:
            self.sh(f'cmd uimode night {night}; cmd locale set-app-locales {self.pkg} --user 0 --locales "{tongue[1] if tongue else ""}"' + ('' if size else '; wm size reset') + (f'; settings put system font_scale {font}' if font != 'null' else '; settings delete system font_scale'), check=False)
        time.sleep(3); went = self.pid() == pid and self.pictures() > 5
        self.row('config', not bad and went, 'dark mode, font size, the app\'s language and a shorter window while it ran: the same process, still drawing' if not bad and went else 'closed by: ' + ', '.join(bad or ['going back to the old settings']))

    def update(self, apk):
        when = lambda: re.search(r'firstInstallTime=(.*)', self.sh(f'dumpsys package {self.pkg}'))[1]; self.sh(f'am force-stop {self.pkg}'); before, old = when(), self.settings()
        if not apk: apk = self.shots / 'installed.apk'; apk.write_bytes(subprocess.run(self.adb.cmd('exec-out', 'cat', self.apk), capture_output=True, check=True, timeout=120).stdout)   # adb pull may not read an app on a card
        volume = re.match(r'/mnt/expand/([^/]+)/', self.apk); self.adb.run('install', '-r', *(['--force-uuid', volume[1]] if volume else []), apk, timeout=600)   # an app on a card stays on it
        ok = when() == before and self.settings() == old; up, gone = self.start(); ok = ok and gone is not None and self.wait('save-standards-check', 1, 90) is not None
        self.row('update', ok, 'installed over itself: the same data folder, settings as they were, the game started from its save folder' if ok else 'installed over itself: settings, data or the start did not hold')

    def write(self):
        today = datetime.date.today().isoformat(); standards.record(self.p.game.dir, {k: standards.Row(r, today, self.device, self.build, seen) for k, (r, seen) in self.rows.items()})
        print(f'{len(self.rows)} rows in {self.p.game.dir / "standards.tsv"}; screenshots in {self.shots}\n{standards.summary(self.p)}')


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter); a.add_argument('title_id'); a.add_argument('--device'); a.add_argument('--package', help='a test build of the game instead of its own app')
    a.add_argument('--long', action='store_true'); a.add_argument('--apk', type=Path); a.add_argument('--pacing', action='store_true'); a.add_argument('--session', type=float, metavar='MINUTES', default=0); a.add_argument('--first', action='store_true'); a = a.parse_args()
    _, p = profiles.by_title(int(a.title_id, 16))
    if not p: sys.exit(f'{a.title_id} has no Android profile')
    adb = Adb(str(find_adb() or 'adb'), a.device, log=lambda m: None); adb.serial = adb.pick(); c = Check(adb, a.package or p.package, p)
    if a.pacing or a.session:
        layer = lambda: frame_pacing.activity_layer(c.sh('dumpsys SurfaceFlinger --list'), c.pkg); runs = []
        for name, secs, cue in [(f'{a.session:g} minutes of play', a.session * 60, 'Press Enter when you play.')] if a.session else [(n, max(b.seconds, 45), b.cue) for n, b in p.benchmarks.items()]:
            input(f'{name}: {cue} '); at = layer(); runs.append((name, frame_pacing.capture(lambda: c.sh(f"dumpsys SurfaceFlinger --latency '{at}'"), secs)[1]))
        for k, (r, seen) in pacing_rows(runs, a.session, a.first).items(): c.row(k, r == 'pass', seen)
        return c.write()
    home = c.sh('cmd package resolve-activity --brief -c android.intent.category.HOME -a android.intent.action.MAIN').split('\n')[-1].split('/')[0]
    if home not in c.sh('dumpsys activity activities | grep -m1 topResumedActivity', check=False): sys.exit('the device is in use: leave it on its home screen')
    c.prepare()
    try:
        if c.launch(): c.touch(); c.controller(); c.background(a.long); c.config(); c.update(a.apk)
    finally: c.restore(); c.sh('input keyevent HOME'); c.write()   # also what was seen before a step failed


if __name__ == '__main__':
    try: main()
    except (AdbError, frame_pacing.CaptureError) as e: sys.exit(f'[RED] {e}')
