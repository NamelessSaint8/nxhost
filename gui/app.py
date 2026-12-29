# The nxhost desktop app: three tabs over porter.
#   Port   pick the game folder (porter inspect), options, Port (porter port --progress json): the stage list, the current stage's bar, the log; then open or install the result
#   Setup  the tools a port needs (porter setup; gui/firstrun.py draws its banner and wizard), downloading the missing ones (porter tools --download), and the saved settings (porter.config): prod.keys, the NDK,
#          dotnet, adb, the output folder, the device
#   Games  the game profiles (porter profiles --all)
import html, json, subprocess, sys, time
from pathlib import Path

from PySide6.QtCore import Qt, QTimer, QUrl
from PySide6.QtGui import QColor, QDesktopServices, QFontDatabase
from PySide6.QtWidgets import (QApplication, QCheckBox, QComboBox, QDialog, QDialogButtonBox, QFileDialog, QFormLayout, QFrame, QGridLayout, QGroupBox, QHBoxLayout, QHeaderView, QLabel, QLineEdit,
                               QMainWindow, QMessageBox, QPlainTextEdit, QProgressBar, QPushButton, QSplitter, QTableWidget, QTableWidgetItem, QTabWidget,
                               QTreeWidget, QTreeWidgetItem, QVBoxLayout, QWidget)

from porter import config, paths
from gui import firstrun
from gui.runner import Porter, call_json

STATUS_COLOUR = {'playable': '#2e7d32', 'wip': '#ef6c00', 'boots': '#ef6c00', 'experimental': '#ef6c00', 'ios only': '#757575'}
MAC_BUNDLE = sys.platform == 'darwin' and paths.FROZEN   # the downloaded Mac app: it carries neither fontTools nor the Metal shader translator (packaging/build_bundle.py SKIP)
MAC_HOST = sys.platform == 'darwin' and not paths.FROZEN   # the view's one host fact (D-02, D-03): it decides whether a box is offered, never whether a game can be ported
TARGET_LABEL = {'android': 'Android APK', 'mac-app': 'Mac app'}   # D-06, UI-SPEC rules 12-19: the noun a result row, the stage prefix and the status line reuse
STATUS_WORD = {'ok': 'built', 'failed': 'failed', 'skipped': 'skipped'}   # rule 18: the run's own vocabulary, lower case, never computed here (T-11-10)
STATUS_GLYPH = {'ok': '✓', 'failed': '✗', 'skipped': '–'}
STATUS_KEY = {'ok': 'ok', 'failed': 'bad', 'skipped': 'note'}   # every row has a glyph and a word: colour is never the only signal


def hms(s):
    s = int(s or 0); return f'{s // 3600}:{s // 60 % 60:02d}:{s % 60:02d}' if s >= 3600 else f'{s // 60}:{s % 60:02d}'


def size(b):
    for u, d in (('GB', 2**30), ('MB', 2**20), ('KB', 2**10)):
        if b >= d: return f'{b / d:.1f} {u}'
    return f'{b} B'


def cause(fail):   # a failed one-shot porter call (gui/runner.call_json) in one line
    if fail.get('timeout'): return f"porter didn't answer in {fail['timeout']} s"
    return fail.get('error') or (fail.get('stderr') or '').strip().rpartition('\n')[2] or 'porter gave no answer'


def failed(fail):   # the same as red rich text: the cause, the last lines of stderr, and a Retry link (href "retry"); porter's text is escaped
    head = cause(fail) if fail.get('timeout') or fail.get('error') or not fail.get('stderr') else 'porter failed'
    tail = html.escape(fail.get('stderr') or '', quote=False).replace('\n', '<br>')
    return f'<span style="color:#c62828">{html.escape(head, quote=False)}' + (f'<br>{tail}' if tail else '') + '</span> &nbsp;<a href="retry">Retry</a>'


def path_row(edit, pick):   # a line edit with a Browse button
    w = QWidget(); h = QHBoxLayout(w); h.setContentsMargins(0, 0, 0, 0)
    b = QPushButton('Browse…'); b.clicked.connect(pick)
    h.addWidget(edit, 1); h.addWidget(b)
    return w


class TargetChoice(QWidget):   # the Targets row (D-02, D-03, QUAL-07): two boxes, the host's default, the refusal, and the one note under them (UI-SPEC rules 1-7)
    ANDROID_TIP = 'The APK and the data pack for your Android device'
    MAC_TIP = 'A double-clickable Mac app, built on this Mac with Xcode'
    MAC_OFF_TIP = 'A Mac app is built on a Mac: this host builds the Android APK'
    REFUSED = 'Keep at least one target ticked.'
    OFF_MAC = 'A Mac app is built on a Mac. This host builds the Android APK.'
    OFF_BUNDLE = 'The downloaded app builds the Android APK. To build a Mac app, run nxhost from its source (README.md).'
    NO_ANDROID = 'Install on the device and the device list apply to the Android APK.'

    def __init__(self, port):
        super().__init__()
        self.port, self.refused = port, False
        self.android_box = QCheckBox('Android APK'); self.android_box.setToolTip(self.ANDROID_TIP)
        self.mac_box = QCheckBox('Mac app'); self.mac_box.setToolTip(self.MAC_TIP if MAC_HOST else self.OFF_BUNDLE if MAC_BUNDLE else self.MAC_OFF_TIP); self.mac_box.setEnabled(bool(MAC_HOST))
        h = QHBoxLayout(); h.setContentsMargins(0, 0, 0, 0); h.setSpacing(8); h.addWidget(self.android_box); h.addWidget(self.mac_box); h.addStretch(1)
        self.targets_note = QLabel(''); self.targets_note.setTextFormat(Qt.PlainText); self.targets_note.setWordWrap(True)
        self.targets_note.setStyleSheet(f'color: {firstrun.colour(self, "note")}')
        v = QVBoxLayout(self); v.setContentsMargins(0, 0, 0, 0); v.setSpacing(4); v.addLayout(h); v.addWidget(self.targets_note)
        for box in (self.android_box, self.mac_box): box.blockSignals(True)   # rule 4, option-a: the Mac app alone on macOS from source, the APK everywhere else
        saved = config.load().get('gui_target')
        target = saved if MAC_HOST and saved in ('android', 'mac-app', 'both') else ('mac-app' if MAC_HOST else 'android')
        self.android_box.setChecked(target in ('android', 'both')); self.mac_box.setChecked(target in ('mac-app', 'both'))
        for box in (self.android_box, self.mac_box): box.blockSignals(False)
        self.android_box.toggled.connect(self.changed); self.mac_box.toggled.connect(self.changed)
        self.refresh()

    def changed(self, _checked=False):   # rule 5: a change that would leave neither box ticked is reverted here (signals blocked), so a run is never targetless
        if not (self.android_box.isChecked() or self.mac_box.isChecked()):
            box = self.sender() or (self.mac_box if MAC_HOST else self.android_box)
            box.blockSignals(True); box.setChecked(True); box.blockSignals(False); self.refused = True
        else: self.refused = False
        self.refresh(); self.port.on_targets_changed()

    def refresh(self, clear=False):   # rule 6: one note, first match wins; it is the only label, so the three can never stack
        if clear: self.refused = False
        text = self.REFUSED if self.refused else self.OFF_BUNDLE if MAC_BUNDLE else self.OFF_MAC if not MAC_HOST else self.NO_ANDROID if not self.android_box.isChecked() else ''
        self.targets_note.setText(text); self.targets_note.setVisible(bool(text))

    def boxes_enabled(self, on):   # rule 11: both boxes off for a run, back afterwards with the Mac box only where it is offered
        self.android_box.setEnabled(on); self.mac_box.setEnabled(on and MAC_HOST)


class TargetRow(QWidget):   # one target's outcome (D-06, rules 17-19): glyph, `Target · word`, its package, its own Reveal, and porter's reason on a second line
    def __init__(self, platform, status, out='', reason=''):
        super().__init__()
        self.platform, self.status, self.out = platform, status, out or ''
        name, word = TARGET_LABEL.get(platform, platform), STATUS_WORD.get(status, status)
        head = QHBoxLayout(); head.setContentsMargins(0, 0, 0, 0); head.setSpacing(8)
        self.glyph = QLabel(STATUS_GLYPH.get(status, '')); self.glyph.setStyleSheet(f'color: {firstrun.colour(self, STATUS_KEY.get(status, "note"))}')
        self.glyph.setFixedWidth(self.glyph.fontMetrics().horizontalAdvance('✗') + 4)
        self.name = QLabel(f'{name} · {word}'); self.name.setTextFormat(Qt.PlainText)
        self.path = firstrun.Elided(self.out); self.path.setVisible(bool(self.out))   # no package: no path (rule 17)
        self.reveal = QPushButton('Reveal'); self.reveal.setEnabled(status == 'ok' and bool(self.out)); self.reveal.clicked.connect(self.open)
        self.reveal.setToolTip(f'Show the {name} in your file manager'); self.reveal.setAccessibleName(f'Reveal the {name}')
        head.addWidget(self.glyph, 0, Qt.AlignTop); head.addWidget(self.name, 0, Qt.AlignTop); head.addWidget(self.path, 1); head.addWidget(self.reveal)
        if platform == 'mac-app' and status == 'ok' and self.out:
            launch = QPushButton('Open game'); launch.clicked.connect(lambda: QDesktopServices.openUrl(QUrl.fromLocalFile(self.out)))
            head.addWidget(launch)
        self.reason = QLabel(reason or ''); self.reason.setTextFormat(Qt.PlainText); self.reason.setWordWrap(True)   # T-11-09: text, never markup
        self.reason.setStyleSheet(f'color: {firstrun.colour(self, STATUS_KEY.get(status, "note"))}')
        self.reason.setVisible(bool(reason) and status != 'ok')
        v = QVBoxLayout(self); v.setContentsMargins(0, 0, 0, 0); v.setSpacing(4); v.addLayout(head); v.addWidget(self.reason)

    def open(self):   # rule 19: the folder holding that target's package, exactly today's open_out once per row
        if self.out: QDesktopServices.openUrl(QUrl.fromLocalFile(str(Path(self.out).parent)))


# ---------------- Port ----------------
class PortTab(QWidget):
    def __init__(self, win):
        super().__init__()
        self.win, self.info, self.result, self.items, self.rows, self.t0 = win, None, None, {}, [], 0
        self.inspection = 0
        self.report = None
        self.recipe = None
        self.red, self.cancelled = '', False   # run() resets them; on_finished reads them, so they exist before a run too
        self.porter = Porter(self); self.porter.event.connect(self.on_event); self.porter.finished.connect(self.on_finished)
        v = QVBoxLayout(self)

        self.folder = QLineEdit(); self.folder.setPlaceholderText('the folder with the game\'s NSP / XCI files (base game, update, DLC)')
        self.folder.editingFinished.connect(self.inspect)
        g = QGroupBox('Game'); gl = QVBoxLayout(g)
        gl.addWidget(path_row(self.folder, self.pick_folder))
        self.card = QLabel('Choose a game folder.'); self.card.setWordWrap(True); self.card.setTextFormat(Qt.RichText); self.card.setMinimumHeight(60)
        self.card.linkActivated.connect(self.card_link)
        gl.addWidget(self.card)
        v.addWidget(g)

        o = QGroupBox('Options'); f = QFormLayout(o)
        self.app_name = QLineEdit(); self.app_name.setPlaceholderText('the game\'s name')
        self.language = QComboBox(); self.language.addItem('English (default)', '')   # no --language: porter's default; on_inspect adds the game's languages
        self.version = QComboBox(); self.version.addItem('Newest in the folder', '')
        self.out = QLineEdit(); self.out.setPlaceholderText('the game folder')
        self.install = QCheckBox('Install on the device when done')
        self.install.toggled.connect(self.update_port_button)
        self.device = QComboBox(); self.device.setMinimumWidth(260)
        refresh = QPushButton('Refresh'); refresh.clicked.connect(self.refresh_devices)
        dev = QWidget(); dh = QHBoxLayout(dev); dh.setContentsMargins(0, 0, 0, 0); dh.addWidget(self.install); dh.addWidget(self.device, 1); dh.addWidget(refresh)
        self.install_row = dev   # rule 10: its checkbox, the device combo and Refresh live or die with the Android target
        self.debug = QCheckBox('Development build (debuggable, debug information, DM_CTL key presses)')
        self.experimental = QCheckBox('Experimental: try a game that is not ported to Android yet (it may not start)')
        self.experimental.toggled.connect(lambda _: self.update_port_button())
        self.targets = TargetChoice(self)   # rules 1-7: the form's first row
        self.android_box, self.mac_box, self.targets_note = self.targets.android_box, self.targets.mac_box, self.targets.targets_note
        f.insertRow(0, 'Play on', self.targets)
        f.addRow('Game version', self.version)
        f.addRow('App name', self.app_name); f.addRow('Game language', self.language)
        f.addRow('Output folder', path_row(self.out, self.pick_out)); f.addRow('Device', dev); f.addRow('', self.debug); f.addRow('', self.experimental)
        v.addWidget(o)

        bar = QHBoxLayout()
        self.port_btn = QPushButton('Port'); self.port_btn.setEnabled(False); self.port_btn.setMinimumHeight(36)
        f2 = self.port_btn.font(); f2.setPointSize(f2.pointSize() + 2); f2.setBold(True); self.port_btn.setFont(f2)
        self.port_btn.clicked.connect(self.start)
        self.cancel_btn = QPushButton('Cancel'); self.cancel_btn.setEnabled(False); self.cancel_btn.clicked.connect(self.cancel)
        self.log_btn = QPushButton('Open log'); self.log_btn.setEnabled(False); self.log_btn.clicked.connect(self.open_log); self.log_path = self.error = None; self.args = []
        self.inst_btn = QPushButton('Install on device'); self.inst_btn.setEnabled(False); self.inst_btn.clicked.connect(self.install_now)
        self.benchmark_btn = QPushButton('Run benchmark…'); self.benchmark_btn.setEnabled(False); self.benchmark_btn.clicked.connect(self.run_benchmark)
        self.export_btn = QPushButton('Save benchmark report…'); self.export_btn.hide(); self.export_btn.clicked.connect(self.export_benchmark)
        for b in (self.port_btn, self.cancel_btn): bar.addWidget(b)
        bar.addStretch(1)
        for b in (self.log_btn, self.inst_btn, self.benchmark_btn, self.export_btn): bar.addWidget(b)
        v.addLayout(bar)

        self.step = QLabel(''); self.step.setTextFormat(Qt.PlainText); self.step.setWordWrap(True); self.prog = QProgressBar(); self.prog.setTextVisible(True); self.prog.setRange(0, 1000); self.prog.setValue(0)
        v.addWidget(self.step); v.addWidget(self.prog)
        self.results = QWidget(); self.results_layout = QVBoxLayout(self.results)   # rules 15-19: one row per target, hidden until a result arrives
        self.results_layout.setContentsMargins(0, 16, 0, 0); self.results_layout.setSpacing(8); self.results.setVisible(False); v.addWidget(self.results)
        split = QSplitter(Qt.Vertical)
        self.stages = QTreeWidget(); self.stages.setHeaderLabels(['', 'Stage', 'Result', 'Time']); self.stages.setRootIsDecorated(False)
        hh = self.stages.header(); hh.setSectionResizeMode(0, QHeaderView.ResizeToContents); hh.setSectionResizeMode(1, QHeaderView.ResizeToContents); hh.setSectionResizeMode(2, QHeaderView.Stretch)
        self.log = QPlainTextEdit(); self.log.setReadOnly(True); mono = QFontDatabase.systemFont(QFontDatabase.FixedFont); mono.setPointSize(9); self.log.setFont(mono); self.log.setMaximumBlockCount(20000)
        split.addWidget(self.stages); split.addWidget(self.log); split.setSizes([180, 220])
        v.addWidget(split, 1)
        self.tick = QTimer(self); self.tick.timeout.connect(self.on_tick); self.tick.start(1000)
        self.refresh_devices()
        self.on_targets_changed()

    # ---- the game folder ----
    def pick_folder(self):
        d = QFileDialog.getExistingDirectory(self, 'Game folder', self.folder.text() or str(Path.home()))
        if d: self.folder.setText(d); self.inspect()

    def pick_out(self):
        d = QFileDialog.getExistingDirectory(self, 'Output folder', self.out.text() or self.folder.text() or str(Path.home()))
        if d: self.out.setText(d)

    def use_recipe(self, row):
        if self.porter.running(): return
        folder = QFileDialog.getExistingDirectory(self, 'Game folder', self.folder.text() or str(Path.home()))
        if not folder: return
        self.recipe = row
        self.android_box.setChecked(True); self.mac_box.setChecked(False)
        self.folder.setText(folder)
        self.inspect()

    def card_link(self, link):
        if link == 'clear-recipe':
            self.recipe = None
        self.inspect()

    def inspect(self):
        d = self.folder.text().strip()
        self.inspection += 1
        inspection = self.inspection
        self.info = None
        self.version.clear(); self.version.addItem('Newest in the folder', '')
        self.update_port_button()
        if self.recipe:
            name, version = (html.escape(value) for value in (self.recipe['name'], self.recipe['recipe']['version']))
            self.version.clear(); self.version.addItem(f'{version} (build recipe)', '')
            self.card.setText(f'<b>{name}</b> &nbsp; {version} &nbsp; <a href="clear-recipe">Clear recipe</a>')
            self.update_port_button()
            return
        if not d: self.card.setText('Choose a game folder.'); return
        if not Path(d).is_dir(): self.card.setText(f'<span style="color:#c62828">Not a folder: {html.escape(d, quote=True)}</span>'); return
        self.card.setText('Reading the game folder…')
        def got(info, code, fail):
            if inspection == self.inspection and d == self.folder.text().strip():
                self.on_inspect(info, code, fail)
        call_json(self, ['inspect', d, '--json'], got)

    def on_inspect(self, info, code, fail):
        self.info = info
        if fail: self.card.setText(failed(fail)); return   # porter's own error names the cause (no NSP or XCI, a bad file); a crash or a hang shows stderr
        cur = self.language.currentData(); self.language.clear(); self.language.addItem('English (default)', '')   # porter inspect's languages (D-12), the choice kept
        for x in info.get('languages') or []: self.language.addItem(x['name'], x['code'])
        self.language.setCurrentIndex(max(self.language.findData(cur), 0))
        self.version.clear()
        self.version.addItem('Newest in the folder', '')
        for version in info.get('versions') or []:
            display = (info.get('registered') or {}).get(version)
            self.version.addItem(f'{display} ({version})' if display else version, version)
        a = info.get('android') or {}; e = lambda x: html.escape(str(x), quote=True)   # the game's, the profile's and porter's strings are text, not markup
        st = a.get('status', 'ios only' if info.get('profile') else 'not supported')
        col = STATUS_COLOUR.get(st, '#c62828')
        rows = [(f'<b>{e(info["name"])}</b> &nbsp; <span style="color:#757575">{e(info["title_id"])}</span>' if info.get('name') else f'<b>{e(info["title_id"])}</b>') + ' &nbsp; '
                f'<span style="background:{col};color:white;padding:1px 6px">&nbsp;{st}&nbsp;</span>']
        files = [f'base game' ] + [f'update {e(u["version"])}' for u in info['updates']] + ([f'{len(info["dlc"])} DLC'] if info['dlc'] else [])
        rows.append('In the folder: ' + ', '.join(files) + (f' — packs <b>{e(info["pack"])}</b>' if info.get('pack') else ''))
        if a.get('tested'): rows.append(f'Tested: {e(a["tested"])}')
        if info.get('reason'): rows.append(f'<span style="color:{"#ef6c00" if info["supported"] else "#c62828"}">{e(info["reason"])}</span>')
        self.card.setText('<br>'.join(rows))
        self.app_name.setPlaceholderText(info.get('name') or 'the game\'s name')
        self.update_port_button()

    def update_port_button(self):   # a supported game, or any game with Experimental ticked
        i = self.info or {}
        idle = not self.porter.running()
        install = self.android_box.isChecked() and self.install.isChecked()
        self.port_btn.setText('Build and install' if install else 'Build' if self.recipe else 'Port')
        folder = self.folder.text().strip()
        ready = bool(folder) and Path(folder).is_dir() if self.recipe else (
            i.get('supported') or (i.get('experimental') and self.experimental.isChecked()))
        self.port_btn.setEnabled(bool(ready) and idle)
        self.version.setEnabled(self.version.count() > 1 and idle)
        self.benchmark_btn.setEnabled(bool(i.get('benchmarks')) and idle)
        self.debug.setEnabled(not self.recipe and idle); self.experimental.setEnabled(not self.recipe and idle)
        self.targets.boxes_enabled(not self.recipe and idle)

    def on_targets_changed(self):   # rule 10: the Install row belongs to the Android APK, and only while nothing runs
        self.install_row.setEnabled(self.android_box.isChecked() and not self.porter.running())
        self.update_port_button()
        self.update_install_button()   # rule 20: and so does the bar's Install button, once a row says the APK built

    def platform_arg(self) -> str:   # rule 8, QUAL-07: the one place the two boxes become porter's --platform token
        a, m = self.android_box.isChecked(), self.mac_box.isChecked()
        return 'both' if a and m else 'android' if a else 'mac-app'

    def refresh_devices(self):
        cur = self.device.currentData() or config.load().get('device')
        def got(rows, code, fail):
            self.device.clear()
            if fail:   # the cause in the combo (players never see the word porter: UI-SPEC Copywriting), stderr as its tooltip; the Refresh button beside it is the retry
                self.device.addItem(firstrun.cause(fail), ''); self.device.setItemData(0, fail['stderr'] or cause(fail), Qt.ToolTipRole); return
            for r in rows or []:
                if r['state'] == 'device': self.device.addItem(f'{r["serial"]}  {r["info"]}', r['serial'])
            if not self.device.count(): self.device.addItem('no device connected', '')
            i = self.device.findData(cur)
            if i >= 0: self.device.setCurrentIndex(i)
        call_json(self, ['devices', '--json'], got)

    # ---- the port ----
    def start(self):
        cfg = config.load()
        if not cfg.get('keys'):
            QMessageBox.warning(self, 'prod.keys', 'Set the path of your prod.keys on the Setup tab first.'); self.win.tabs.setCurrentIndex(1); return
        platform = self.platform_arg()
        if cfg.get('gui_target') != platform:
            cfg['gui_target'] = platform
            try: config.save(cfg)
            except OSError as error: self.append(f'Could not save where you play ({error}).')
        args = ['port', self.folder.text().strip(), '--progress', 'json', '--platform', platform]
        if self.recipe: args += ['--recipe', self.recipe['id']]
        if self.version.currentData(): args += ['--version', self.version.currentData()]
        if self.app_name.text().strip(): args += ['--app-name', self.app_name.text().strip()]
        if self.language.currentData(): args += ['--language', self.language.currentData()]
        if self.out.text().strip(): args += ['--out', self.out.text().strip()]
        if self.android_box.isChecked() and self.install.isChecked():   # rule 9: a Mac-only run installs nothing
            args.append('--install')
            if self.device.currentData(): args += ['--device', self.device.currentData()]
        if not self.recipe:
            if self.debug.isChecked(): args.append('--debug')
            if self.experimental.isChecked() and not self.info.get('supported'): args.append('--experimental')
        self.run(args)

    def install_now(self):
        if not self.result: return
        args = ['install', self.result['data'], '--apk', self.result['apk'], '--progress', 'json']
        if self.device.currentData(): args += ['--device', self.device.currentData()]
        self.run(args)

    def run_benchmark(self):
        dialog = QDialog(self)
        dialog.setWindowTitle('Run an Android benchmark')
        dialog.setMinimumWidth(450)
        form = QFormLayout(dialog)
        scenes = QComboBox()
        for benchmark in self.info['benchmarks']:
            scenes.addItem(benchmark['name'].replace('-', ' ').capitalize(), benchmark)
        form.addRow('Scene', scenes)
        cue = QLabel(); cue.setTextFormat(Qt.PlainText); cue.setWordWrap(True)
        form.addRow(cue)
        title = self.info['title_id']
        link = QLabel(f'<a href="https://github.com/NamelessSaint8/nxhost/tree/main/games/{title}">Game setup and reference results</a>')
        link.setOpenExternalLinks(True); form.addRow(link)

        def update_cue():
            scene = scenes.currentData()
            settings = scene['settings']
            defaults = []
            if 'docked' in settings: defaults.append('Resolution' if settings['docked'] == '1' else 'Performance')
            if 'rate60' in settings: defaults.append('60 FPS' if settings['rate60'] == '1' else '30 FPS')
            profile_defaults = f'\nProfile defaults: {", ".join(defaults)}.' if defaults else ''
            text = scene['cue'].replace('press Enter', 'click Start capture').replace('Press Enter', 'Click Start capture')
            cue.setText(f'Open update {scene["version"]} on the Android device and follow the game setup for this scene. '
                        f'The capture lasts {scene["seconds"]} seconds.{profile_defaults}\n\n{text}')

        scenes.currentIndexChanged.connect(update_cue); update_cue()
        buttons = QDialogButtonBox(QDialogButtonBox.Ok | QDialogButtonBox.Cancel)
        buttons.button(QDialogButtonBox.Ok).setText('Start capture')
        buttons.accepted.connect(dialog.accept); buttons.rejected.connect(dialog.reject); form.addRow(buttons)
        if dialog.exec() != QDialog.Accepted: return
        args = ['benchmark', '--profile', title, '--benchmark', scenes.currentData()['name'], '--now', '--progress', 'json']
        if self.device.currentData(): args += ['--device', self.device.currentData()]
        self.run(args)

    def export_benchmark(self):
        name = (self.report.get('benchmark') or {}).get('name', 'benchmark')
        path, _ = QFileDialog.getSaveFileName(self, 'Save benchmark report', f'{name}.json', 'JSON (*.json)')
        if not path: return
        try: Path(path).write_text(json.dumps(self.report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
        except OSError as error: QMessageBox.warning(self, 'Save benchmark report', str(error))

    def run(self, args):
        self.stages.clear(); self.items = {}; self.log.clear(); self.prog.setValue(0); self.step.setText('starting…'); self.clear_results()   # rule 15: no previous run's rows survive
        self.result = self.report = None; self.t0 = time.time(); self.cancelled = False; self.log_path = self.error = None; self.args = args; self.red = ''
        self.export_btn.hide()
        for b in (self.port_btn, self.log_btn, self.inst_btn, self.benchmark_btn, self.version): b.setEnabled(False)
        self.cancel_btn.setEnabled(True)
        self.targets.boxes_enabled(False); self.install_row.setEnabled(False); self.targets.refresh(clear=True)   # rule 11: no target changes mid-run
        self.append('$ porter ' + ' '.join(f'"{a}"' if ' ' in a else a for a in args))
        self.porter.start(args)

    def cancel(self):
        self.cancelled = True; self.porter.stop(); self.step.setText('stopping…'); self.cancel_btn.setEnabled(False)   # "cancelled" once finished says the tree is gone

    def append(self, msg):
        red = msg.startswith('[RED] ')
        self.log.appendHtml(f'<span style="color:{"#c62828" if red else "inherit"}">{msg.removeprefix("[RED] ").replace("&", "&amp;").replace("<", "&lt;").replace(chr(10), "<br>")}</span>')

    def item(self, k, name, platform=''):
        it = self.items.get((platform, k))   # rules 12-13, Pitfall 5: the Mac chain's k=1..n appends after the Android chain's instead of overwriting it
        if not it:
            it = QTreeWidgetItem(['…', f'{TARGET_LABEL.get(platform, platform)} · {name}' if platform else name, '', '']); self.stages.addTopLevelItem(it); self.items[(platform, k)] = it
        return it

    def target_prefix(self, ev):   # rule 13: `<Target> · ` only when the event carries a platform, so a single-target run reads exactly as today
        p = ev.get('platform'); return f'{TARGET_LABEL.get(p, p)} · ' if p else ''

    def on_event(self, ev):
        e = ev.get('ev')
        if e == 'stage':
            self.cur = ev; it = self.item(ev['k'], ev['name'], ev.get('platform', '')); it.setText(0, '▶'); it.setData(0, Qt.UserRole, time.time())
            self.step.setText(self.target_prefix(ev) + f'[{ev["k"]}/{ev["n"]}] {ev["name"]}' + (f' · {ev["step"]}' if ev.get('step') else '')); self.prog.setRange(0, 0)
        elif e == 'step':
            self.step.setText(self.target_prefix(ev) + f'{ev["name"]} · {ev["step"]}'); self.prog.setRange(0, 0)
        elif e == 'progress':
            done, total = ev.get('done'), ev.get('total')
            count = '' if done is None else (f'{size(done)} / {size(total)}' if ev.get('unit') == 'B' and total else f'{done:,}' + (f' / {total:,}' if total else '') + (f' {ev["unit"]}' if ev.get('unit') else ''))
            self.step.setText(self.target_prefix(ev) + f'{ev["name"]}' + (f' · {ev["step"]}' if ev.get('step') else '') + (f' · {count}' if count else '') + (f' · {ev["note"]}' if ev.get('note') else '')
                              + (f' · ETA {hms(ev["eta"])}' if ev.get('eta') else ''))
            if ev.get('frac') is not None: self.prog.setRange(0, 1000); self.prog.setValue(int(ev['frac'] * 1000))
            else: self.prog.setRange(0, 0)
        elif e == 'stage_end':
            it = self.item(ev['k'], ev['name'], ev.get('platform', '')); ok = ev.get('ok', True)
            it.setText(0, '✓' if ok else '✗'); it.setForeground(0, QColor('#2e7d32' if ok else '#c62828'))
            it.setText(2, ev.get('summary', '')); it.setText(3, hms(ev.get('elapsed')))
            self.prog.setRange(0, 1000); self.prog.setValue(1000 if ok else 0)
        elif e == 'say':
            self.append(ev.get('msg', ''))
            if ev.get('msg', '').startswith('[RED] '): self.red = ev['msg'].removeprefix('[RED] ')
        elif e == 'log':
            self.log_path = ev.get('path'); self.log_btn.setEnabled(bool(self.log_path))
        elif e == 'error':
            self.error = ev
        elif e == 'result' and self.args[:1] == ['benchmark']:
            self.report = ev.get('report')
        elif e == 'result':
            self.result = ev; self.log_path = ev.get('log') or self.log_path; self.log_btn.setEnabled(bool(self.log_path)); self.show_results(ev)   # rules 15-16

    def on_tick(self):   # the running stage's elapsed time
        if not self.porter.running(): return
        for it in self.items.values():
            t = it.data(0, Qt.UserRole)
            if it.text(0) == '▶' and t: it.setText(3, hms(time.time() - t))

    def on_finished(self, code):
        self.cancel_btn.setEnabled(False)
        self.update_port_button()
        self.targets.boxes_enabled(True); self.targets.refresh(clear=True); self.on_targets_changed()   # rule 11: back, never leaving zero ticked
        took = hms(time.time() - self.t0)
        built = [r for r in self.rows if r.status == 'ok']; failed = [r for r in self.rows if r.status == 'failed']
        if code == 130 or self.cancelled:   # rule 24: today's line, no dialog
            self.step.setText('cancelled'); self.append('[RED] cancelled'); self.prog.setRange(0, 1000); self.prog.setValue(0)
        elif code == 0:   # rule 21: every target built, or another was skipped — a skip is not a failure
            message = f'done in {took}'
            if self.report:
                message = (f'{self.report["displayed_fps"]:.2f} displayed FPS. '
                           f'99th-percentile interval {self.report["p99_ms"]:.2f} ms. Longest gap {self.report["max_ms"]:.2f} ms.')
                self.export_btn.show()
            elif self.args[:1] == ['install'] or '--install' in self.args and any(r.platform == 'android' for r in built):
                message = 'Installed. Tap the game’s icon on your Android device.'
            self.step.setText(message); self.prog.setRange(0, 1000); self.prog.setValue(1000)
        elif built and failed:   # rule 22: porter exits non-zero when a target failed, but something was produced, so the bar stays full
            self.step.setText(f'finished in {took}: ' + ' and '.join(f'the {TARGET_LABEL.get(r.platform, r.platform)}' for r in failed) + ' failed')
            self.prog.setRange(0, 1000); self.prog.setValue(1000)
        else:   # rule 23: nothing built — today's line, the cause the error event or the last [RED] said
            cause = (self.error or {}).get('msg') or self.red
            self.step.setText(f'failed after {took}' + (f': {cause}' if cause else ''))
            self.prog.setRange(0, 1000); self.prog.setValue(0)

    def clear_results(self):   # rule 15: no rows and nothing to say before a run; no heading, no placeholder
        while self.results_layout.count():
            w = self.results_layout.takeAt(0).widget()
            if w: w.setParent(None); w.deleteLater()
        self.rows = []; self.results.setVisible(False)

    def show_results(self, res):   # rules 16-19: one row per target in the run's order; a single-target result draws one row from its flat fields (today's shape)
        self.clear_results()
        rows = res.get('targets') or [{'platform': res.get('platform') or 'android', 'status': 'ok', 'out': res.get('apk') or res.get('data') or res.get('app') or '', 'reason': ''}]
        for r in rows:
            row = TargetRow(r.get('platform') or 'android', r.get('status') or 'ok', r.get('out') or '', r.get('reason') or '')
            self.results_layout.addWidget(row); self.rows.append(row)
        self.results.setVisible(bool(self.rows)); self.update_install_button()

    def update_install_button(self):   # rule 20: the bar's Install button exists only for a built Android row, while the player still asks for the APK
        self.inst_btn.setEnabled(self.android_box.isChecked() and any(r.platform == 'android' and r.status == 'ok' for r in self.rows))

    def open_log(self):
        if self.log_path: QDesktopServices.openUrl(QUrl.fromLocalFile(self.log_path))


# ---------------- Setup ----------------
class SetupTab(QWidget):
    FIELDS = [('keys', 'prod.keys', 'file'), ('ndk', 'Android NDK folder', 'dir'), ('dotnet', 'dotnet', 'file'), ('adb', 'adb', 'file'),
              ('out', 'Default output folder', 'dir'), ('device', 'Device (adb serial)', 'text')]

    def __init__(self, win):
        super().__init__()
        self.win = win
        v = QVBoxLayout(self)
        g = QGroupBox('Requirements'); gl = QVBoxLayout(g)
        top = QHBoxLayout(); self.run_btn = QPushButton('Run setup'); self.run_btn.clicked.connect(lambda: firstrun.open_setup(self.win)); top.addStretch(1); top.addWidget(self.run_btn); gl.addLayout(top)
        self.table = QTableWidget(0, 3); self.table.setHorizontalHeaderLabels(['', 'Requirement', 'Found']); self.table.verticalHeader().setVisible(False)
        self.table.setEditTriggers(QTableWidget.NoEditTriggers); self.table.setSelectionMode(QTableWidget.NoSelection)
        hh = self.table.horizontalHeader(); hh.setSectionResizeMode(0, QHeaderView.ResizeToContents); hh.setSectionResizeMode(1, QHeaderView.ResizeToContents); hh.setSectionResizeMode(2, QHeaderView.Stretch)
        gl.addWidget(self.table)
        self.check_msg = QLabel(''); self.check_msg.setWordWrap(True); self.check_msg.setTextFormat(Qt.RichText)   # a failed check, with Retry
        self.check_msg.linkActivated.connect(lambda _link: self.check()); gl.addWidget(self.check_msg)
        note = QLabel('A port needs the <b>Android NDK r27c</b>, the <b>.NET SDK 10</b> and, to install from here, Android <b>platform-tools</b>. '
                      '<b>Download missing tools</b> fetches them from Google and Microsoft (about 1 GB) into your settings folder; or install them yourself and set their paths below. '
                      'Your <b>prod.keys</b> must come from your own Switch. Keys and game files never leave your computer except to your own device.')
        note.setWordWrap(True); note.setTextFormat(Qt.RichText); gl.addWidget(note)
        dl = QHBoxLayout(); self.dl_btn = QPushButton('Download missing tools'); self.dl_btn.clicked.connect(self.download)
        self.dl_step = QLabel(''); self.dl_step.setWordWrap(True); self.dl_prog = QProgressBar(); self.dl_prog.setRange(0, 1000); self.dl_prog.setVisible(False)
        dl.addWidget(self.dl_btn); dl.addWidget(self.dl_step, 1); dl.addWidget(self.dl_prog, 1); gl.addLayout(dl)
        self.fetch = Porter(self); self.fetch.event.connect(self.on_fetch); self.fetch.finished.connect(self.fetched); self.fetch.started.connect(self.show_run)
        self.dl_errors, self.dl_log, self.dl_error, self.dl_kn = [], None, None, ''; self.dl_step.linkActivated.connect(self.open_dl_log)
        v.addWidget(g)
        s = QGroupBox('Settings'); f = QFormLayout(s); self.edits = {}
        for key, label, kind in self.FIELDS:
            e = QLineEdit(); self.edits[key] = e
            e.setPlaceholderText({'ndk': 'found automatically', 'dotnet': 'found automatically', 'adb': 'found automatically', 'out': 'the game folder', 'device': 'the only connected device'}.get(key, ''))
            f.addRow(label, e if kind == 'text' else path_row(e, lambda _=False, k=key, kd=kind: self.pick(k, kd)))
        row = QHBoxLayout(); save = QPushButton('Save and check'); save.clicked.connect(self.save); row.addStretch(1); row.addWidget(save)
        f.addRow('', row)
        v.addWidget(s); v.addStretch(1)
        self.loaded, self.checking, self.again = {}, False, False   # the config values last copied into the edits; a setup --json out, another asked meanwhile
        self.load()

    # ---- downloading the missing tools ----
    def download(self):
        if self.fetch.running(): self.fetch.stop(); self.dl_step.setTextFormat(Qt.PlainText); self.dl_step.setText('stopping…'); return   # Cancel (D-21)
        self.dl_btn.setEnabled(False); self.dl_step.setText('reading the download lists…')
        call_json(self, ['tools', '--json'], self.confirm_download)

    def confirm_download(self, items, code, fail):
        if self.fetch.running(): self.show_run(); return   # the wizard started a run while tools --json was answering: that run is the one to show and cancel
        self.dl_btn.setEnabled(True); self.dl_step.setText('')
        if fail: self.dl_step.setTextFormat(Qt.RichText); self.dl_step.setText(firstrun.failed(fail)); return   # nxhost's wording (UI-REVIEW top fix 2); the real cause: a "check the connection" dialog hid a missing lz4
        if not items: QMessageBox.information(self, 'Download', 'Nothing to download: every tool is there.'); return
        e = lambda x: html.escape(str(x), quote=True)   # index strings are text; quote=True for the href
        rows = ''.join(f'<li><b>{e(it["name"])}</b> {e(it["version"])}{" (untested)" if it.get("untested") else ""}, {size(it["size"])}, from {e(it["url"].split("/")[2])}'
                       f' (<a href="{e(it["license"])}">license</a>)</li>' for it in items)
        box = QMessageBox(QMessageBox.Question, 'Download missing tools', f'<p>Download and unpack into your settings folder:</p><ul>{rows}</ul>',   # D-07: the legal notice covers the licenses
                          QMessageBox.Yes | QMessageBox.No, self)
        box.setTextFormat(Qt.RichText)
        if box.exec() != QMessageBox.Yes: return
        if self.fetch.running(): self.show_run(); return   # a run began while the dialog was open: Porter.start would refuse this one (WR-04)
        self.dl_btn.setEnabled(False); self.dl_prog.setVisible(True); self.dl_prog.setRange(0, 0); self.dl_errors, self.dl_log, self.dl_error = [], None, None
        self.dl_step.setTextFormat(Qt.PlainText)
        self.fetch.start(['tools', '--download', '--progress', 'json'])

    def show_run(self):   # from Porter.started and each event: a run the wizard's tools page started shows here too; its button cancels it (D-21)
        if self.fetch.running():
            self.dl_btn.setText('Cancel .NET preparation' if firstrun.run_kind(self.fetch) == 'prepare' else 'Cancel download'); self.dl_btn.setEnabled(True); self.dl_prog.setVisible(True)

    def on_fetch(self, ev):
        e = ev.get('ev'); self.show_run()
        if e in ('stage', 'progress') and self.fetch.stopping: return   # stopping… stays until finished
        if e == 'stage': self.dl_kn = f'[{ev["k"]}/{ev["n"]}]'; self.dl_step.setTextFormat(Qt.PlainText); self.dl_step.setText(f'{self.dl_kn} {ev["name"]}'); self.dl_prog.setRange(0, 0)
        elif e == 'progress':
            self.dl_step.setTextFormat(Qt.PlainText); self.dl_step.setText(firstrun.progress_line(ev, self.dl_kn))
            if ev.get('frac') is not None: self.dl_prog.setRange(0, 1000); self.dl_prog.setValue(int(ev['frac'] * 1000))
            else: self.dl_prog.setRange(0, 0)
        elif e == 'say' and ev.get('msg', '').startswith('[RED] '): self.dl_errors.append(ev['msg'].removeprefix('[RED] '))
        elif e == 'log': self.dl_log = ev.get('path')
        elif e == 'error': self.dl_error = ev

    def fetched(self, code):
        self.dl_btn.setEnabled(True); self.dl_btn.setText('Download missing tools'); self.dl_prog.setVisible(False); self.dl_kn = ''
        if code in (0, 130):   # a Prepare's done line is the wizard's (UI-REVIEW top fix 2); fetch.p is None when finished comes with no run
            prep = self.fetch.p is not None and '--prepare' in self.fetch.p.arguments()
            self.dl_step.setText('cancelled' if code else firstrun.PREPARED if prep else 'the tools are ready')
        else:   # the cause inline, escaped like the Port tab's log pane, with the saved log one click away (no dialog)
            msg = (self.dl_error or {}).get('msg') or '\n'.join(self.dl_errors) or 'the download failed'
            self.dl_step.setTextFormat(Qt.RichText)
            self.dl_step.setText('<span style="color:#c62828">' + msg.replace('&', '&amp;').replace('<', '&lt;').replace('\n', '<br>') + '</span>'
                                 + (' &nbsp;<a href="log">Open log</a>' if self.dl_log else ''))
        self.load()

    def open_dl_log(self, link):   # dl_step's links: the failed download's log, or Retry of the download lists
        if link == 'retry': self.download()
        elif self.dl_log: QDesktopServices.openUrl(QUrl.fromLocalFile(self.dl_log))

    def pick(self, key, kind):
        e = self.edits[key]
        p = QFileDialog.getExistingDirectory(self, key, e.text()) if kind == 'dir' else QFileDialog.getOpenFileName(self, key, e.text())[0]
        if p: e.setText(p)

    # 03-VERIFICATION gap 1: the edits were filled at start-up only, so after the wizard saved prod.keys through porter config, Save and check wrote '' over it.
    # Now every load refreshes the fields the player has not typed into, and a save writes only the fields changed since the last load
    def load(self):
        c = config.load()
        for k, e in self.edits.items():
            if e.text().strip() == self.loaded.get(k, ''): e.setText(c[k])
        self.loaded = {k: c[k] for k in self.edits}; self.check()

    def save(self):   # an emptied field is a change and is written
        c = config.load()
        for k, e in self.edits.items():
            if e.text().strip() != self.loaded.get(k, ''): c[k] = e.text().strip()
        config.save(c); self.load()

    # one setup --json at a time; one asked while it is out runs once after the answer (03-REVIEW WR-03: SetupTab.fetched and the wizard's
    # ToolsPage.on_finished both re-check when a download ends, and the two runs probed the same new NDK at once)
    def check(self):
        if self.checking: self.again = True; return
        self.checking = True; self.check_msg.setText('')   # a Retry link is gone before the new call
        def got(doc, code, fail):   # setup --json exits 1 when not ready: its document is still the answer
            self.checking = False; self.table.setRowCount(0); self.check_msg.setText(firstrun.failed(fail) if fail else '')   # players never see the word porter
            if fail: self.win.set_ready(False)
            else: firstrun.fill_checks(self.table, doc); self.table.resizeRowsToContents(); self.win.set_ready(bool(doc.get('ready')), doc)
            if self.again: self.again = False; self.check()
        call_json(self, ['setup', '--json'], got)


# ---------------- Games ----------------
class GamesTab(QWidget):
    def __init__(self, use_recipe):
        super().__init__()
        self.use_recipe = use_recipe
        v = QVBoxLayout(self)
        self.table = QTableWidget(0, 4); self.table.setHorizontalHeaderLabels(['Status', 'Game', 'Title ID', 'Tested on'])
        self.table.verticalHeader().setVisible(False); self.table.setEditTriggers(QTableWidget.NoEditTriggers); self.table.setSortingEnabled(True)
        hh = self.table.horizontalHeader(); hh.setSectionResizeMode(1, QHeaderView.Stretch); hh.setSectionResizeMode(2, QHeaderView.ResizeToContents); hh.setSectionResizeMode(3, QHeaderView.Stretch)
        lab = QLabel('Games ported to Android. <b>playable</b>, <b>wip</b> (plays, with parts missing) and <b>boots</b> ones can be ported; any other game can still be tried with Experimental on the Port tab.')
        lab.setWordWrap(True); lab.setTextFormat(Qt.RichText); self.note, self.about = lab, lab.text()
        lab.linkActivated.connect(lambda _link: self.load())   # Retry
        self.recipe_btn = QPushButton('Use build recipe…'); self.recipe_btn.setEnabled(False)
        self.table.currentCellChanged.connect(self.changed)
        self.table.cellDoubleClicked.connect(lambda *_: self.choose_recipe())
        self.recipe_btn.clicked.connect(self.choose_recipe)
        v.addWidget(lab); v.addWidget(self.table); v.addWidget(self.recipe_btn)
        self.load()

    def selected(self):
        item = self.table.item(self.table.currentRow(), 1)
        return item.data(Qt.UserRole) if item else None

    def changed(self, *_):
        row = self.selected() or {}
        recipe = row.get('recipe') or {}
        self.recipe_btn.setEnabled(bool(recipe))

    def choose_recipe(self):
        if self.recipe_btn.isEnabled(): self.use_recipe(self.selected())

    def load(self):
        self.note.setText(self.about); call_json(self, ['profiles', '--json'], self.got)

    def got(self, rows, code, fail):
        if fail: self.note.setText(self.about + '<br>' + failed(fail)); return
        rows = sorted(rows or [], key=lambda r: r['name'].lower())
        self.table.setSortingEnabled(False); self.table.setRowCount(len(rows))
        for i, r in enumerate(rows):
            st = QTableWidgetItem(r['status']); st.setForeground(QColor(STATUS_COLOUR.get(r['status'], '#000')))
            name = QTableWidgetItem(r['name']); name.setData(Qt.UserRole, r)
            for j, it in enumerate((st, name, QTableWidgetItem(r['id']), QTableWidgetItem(r['tested']))): self.table.setItem(i, j, it)
        self.table.setSortingEnabled(True)
        self.changed()


class Window(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle('nxhost'); self.resize(980, 820)
        self.tabs = QTabWidget()
        self.port = PortTab(self); self.setup = SetupTab(self); self.games = GamesTab(self.use_recipe)
        self.tabs.addTab(self.port, 'Port'); self.tabs.addTab(self.setup, 'Setup'); self.tabs.addTab(self.games, 'Games')
        self.setCentralWidget(self.tabs)
        self.first = True; self.quitting = False
        self.fetch = self.setup.fetch; firstrun.attach(self)   # the window protocol gui/firstrun.py draws on
        for p in (self.port.porter, self.setup.fetch): p.finished.connect(self.run_ended)

    def runs(self): return [p for p in (self.port.porter, self.setup.fetch) if p.running()]

    def run_ended(self, _code):   # Stop and quit: the window closes itself once nothing runs
        if self.quitting and not self.runs(): self.close()

    def ask_stop(self, installing):
        box = QMessageBox(QMessageBox.Warning, 'nxhost', 'A task is still running. Stop it and quit?'
                          + (' The app on the device may be left half-installed.' if installing else ''), parent=self)
        stop = box.addButton('Stop and quit', QMessageBox.DestructiveRole); keep = box.addButton('Keep running', QMessageBox.RejectRole)
        box.setDefaultButton(keep); box.exec()
        return box.clickedButton() is stop

    def closeEvent(self, e):   # D-06, D-07: never orphan a port, an install or a download
        runs = self.runs()
        if not runs: e.accept(); return
        e.ignore()
        if self.quitting: return   # already stopping
        a = self.port.args
        if not self.ask_stop(self.port.porter.running() and (a[:1] == ['install'] or '--install' in a)): return
        self.quitting = True
        for p in runs: p.stop()
        self.port.step.setText('stopping…')

    def recheck(self): self.setup.load()   # the Setup tab's untouched fields from config.json (the wizard saves through porter config), then setup --json; its answer reaches firstrun.on_ready through set_ready

    def port_a_game(self): self.tabs.setCurrentWidget(self.port); self.port.pick_folder()

    def use_recipe(self, row):
        self.tabs.setCurrentWidget(self.port); self.port.use_recipe(row)

    def set_ready(self, ok, doc=None):   # a failed first check opens the Setup tab (its Retry in view); porter's answer goes to the banner and the wizard
        if self.first and not ok and doc is None: self.tabs.setCurrentWidget(self.setup)
        self.first = False; firstrun.on_ready(self, doc)


def main(argv):
    app = QApplication(argv); app.setApplicationName('nxhost'); app.setStyle('Fusion')
    w = Window(); w.show()
    return app.exec()
