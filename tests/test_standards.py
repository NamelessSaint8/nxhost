# docs/PORT_STANDARDS.md, its data (porttools/android/standards.py) and the games held to it
import re, shutil, subprocess, sys, tempfile, unittest, unittest.mock
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / 'porttools/android'))
import android_profile, standards   # noqa: E402

DOC = (REPO / 'docs/PORT_STANDARDS.md').read_text(encoding='utf-8')
BEFORE = {l.split()[0] for l in (REPO / 'tests/fixtures/standards_before.txt').read_text(encoding='utf-8').splitlines() if l and not l.startswith('#')}


def doc_rules():   # {tag: (section, must)} as the document has them: a tag belongs to the last must or should before it in its line, a table's row is a must
    out, loose, section = {}, [], 0
    for line in DOC.splitlines():
        if m := re.match(r'## (\d+)\.', line): section = int(m.group(1))
        elif line.startswith('## '): section = 0
        if not 1 <= section <= 11 or not line.startswith(('- ', '|')): continue
        words = [(m.start(), m.group(1).lower() == 'must') for m in re.finditer(r'\*\*(must|should)\*\*', line, re.I)]
        tags = [(m.start(), m.group(1)) for m in re.finditer(r'`([a-z0-9-]+)`(?= \||$)', line)]
        if words and not tags: loose.append(line)
        for at, tag in tags:
            if line.startswith('|') and tag not in standards.RULES: continue   # `pass`, `open`: a table of results
            out[tag] = (section, next((w for p, w in reversed(words) if p < at), True))
    return out, loose


class Standards(unittest.TestCase):
    def test_document_and_data_agree(self):
        rules, loose = doc_rules()
        self.assertEqual(loose, [], 'a rule without its name')
        self.assertEqual(rules, {k: (r.section, r.must) for k, r in standards.RULES.items()})
        self.assertEqual({r.proof for r in standards.RULES.values()}, {'build', 'device', 'person'})

    def test_every_game_holds_its_status(self):   # the heart of it: no game gets a status its records do not carry
        bad, ready = [], []
        for g, p in android_profile.all_profiles():
            if not p: continue
            left = standards.gaps(p)
            if left and g.id not in BEFORE: bad.append(f'{g.id} {p.name}: {p.status} without ' + ', '.join(k for k, _ in left))
            if not left and g.id in BEFORE: ready.append(g.id)
        self.assertEqual(bad, [], 'add the records (docs/PORT_STANDARDS.md, Evidence) or lower the status')
        self.assertEqual(ready, [], 'these games hold their status now: take them out of tests/fixtures/standards_before.txt')

    def test_the_old_list_only_gets_shorter(self): self.assertLessEqual(len(BEFORE), 53)

    def game(self, android, readme='', rows=None, cheats=()):   # a made-up profile
        d = Path(self.enterContext(tempfile.TemporaryDirectory())) / '0100000000ABC000'; d.mkdir()
        (d / 'game.tsv').write_text('title_id\t0100000000ABC000\nprogram_id\t0100000000ABC000\nname\tA Game\nmodules\tmain\n', encoding='utf-8')
        (d / 'android.tsv').write_text(android, encoding='utf-8'); (d / 'README.md').write_text(readme, encoding='utf-8')
        for c in cheats: (d / 'cheats').mkdir(exist_ok=True); (d / 'cheats' / c).write_text('', encoding='utf-8')
        if rows: (d / 'standards.tsv').write_text(''.join('\t'.join(r) + '\n' for r in rows), encoding='utf-8')
        class G: dir, id = d, d.name; get = staticmethod(lambda k, v='': 'A Game'); builds = staticmethod(lambda: {'v0': {}})
        return android_profile.AndroidProfile(G)

    def test_gate(self):
        row = lambda k, res='pass': (k, res, '2027-01-01', 'Legion Y700', 'abc1234', 'seen')
        musts = [k for k, r in standards.RULES.items() if r.must and r.proof != 'build']
        play = 'status\tplayable\ntested\tv0 x\npackage\torg.nx2a.agame\nbenchmark\ttown v0 45 start\n'; readme = '7 GB, 9 GB free; microSD card: yes. Cheats: none found on 2027-01-01.'
        self.assertEqual(standards.gaps(self.game(play, readme, [row(k) for k in musts])), [])
        self.assertEqual([k for k, _ in standards.gaps(self.game(play, readme, [row(k) for k in musts[1:]]))], musts[:1])
        self.assertEqual([k for k, _ in standards.gaps(self.game(play, readme, [row(musts[0], 'open')] + [row(k, 'n/a') for k in musts[1:]]))], musts[:1])
        self.assertEqual([k for k, _ in standards.gaps(self.game(play.replace('benchmark\ttown v0 45 start\n', '').replace('agame', 'agame.test'), '', [row(k) for k in musts]))], ['update', 'cheats-none', 'readme-size', 'benchmark'])
        mid = [k for k in musts if 3 <= standards.RULES[k].section <= 7]   # wip: a row each, open ones included
        self.assertEqual(standards.gaps(self.game('status\twip\ntested\tv0 x\n', '', [row(k, 'open') for k in mid])), [])
        self.assertEqual([k for k, _ in standards.gaps(self.game('status\twip\ntested\tv0 x\n'))], mid)
        self.assertEqual(standards.gaps(self.game('status\tboots\n')), [])
        self.assertEqual([k for k, _ in standards.gaps(self.game('status\tboots\nenv\tDM_MENU_CHORD=0\nsetting\toverlay=0\n', cheats=['infinite health.txt']))], ['cheats-form', 'menu-chord', 'pad-controls'])
        with self.assertRaisesRegex(android_profile.ProfileError, 'counter on'): self.game('status\tplayable\nsetting\tfps=1\n')

    def test_a_row_is_a_record(self):
        for bad in (('fps-30', 'pass', '2027-01-01', '', '', ''), ('fps-30', 'yes', '2027-01-01', 'd', 'b', 'x'), ('fps-30', 'pass', 'today', 'd', 'b', 'x'), ('no-rule', 'pass', '2027-01-01', 'd', 'b', 'x'),
                    ('icon', 'pass', '2027-01-01', 'd', 'b', 'x'), ('fps-30', 'open', '2027-01-01', '', '', ''), ('fps-30', 'pass')):
            with self.assertRaises(android_profile.ProfileError, msg=bad): standards.evidence(self.game('status\tboots\n', rows=[bad]).game.dir)
        p = self.game('status\tboots\n', rows=[('speed', 'open', '2027-01-01', '', '', 'not timed')])
        standards.record(p.game.dir, {'fps-30': standards.Row('pass', '2027-01-02', 'd', 'b', '30.0'), 'speed': standards.Row('pass', '2027-01-02', 'd', 'b', '100%')})
        self.assertEqual([(k, r.result) for k, r in standards.evidence(p.game.dir).items()], [('fps-30', 'pass'), ('speed', 'pass')])

    def test_an_app_without_the_games_picture_is_refused(self):   # every way of building an app ends in mkapk.py
        with tempfile.TemporaryDirectory() as t:
            t = Path(t); (t / 'lib.so').write_bytes(bytes(64))
            def make(*a): return subprocess.run([sys.executable, REPO / 'engine/android/apk/mkapk.py', t / 'lib.so', t / 'a.apk', t / 'k.json', *a], capture_output=True, text=True, timeout=300)
            r = make('--package', 'org.nx2a.agame', '--label', 'A Game'); self.assertNotEqual(r.returncode, 0); self.assertIn('NX2A_ICON', r.stderr); self.assertFalse((t / 'a.apk').exists() or (t / 'k.json').exists())



class DeviceCheck(unittest.TestCase):   # devtools/standards_check.py without a device
    def setUp(self):
        self.enterContext(unittest.mock.patch.object(sys, 'path', [str(REPO / 'devtools'), *sys.path])); import standards_check; self.c = standards_check

    @unittest.skipUnless(shutil.which('cc') and sys.platform != 'win32', 'needs a C compiler')
    def test_a_finger_finds_every_menu_row(self):
        items = self.c.ROWS[:-1]
        with tempfile.TemporaryDirectory() as t:
            t = Path(t); (t / 'android_profile.h').write_text('#define DM_AOV_TABLE {OV_MENU, 0.5f, 0.05f, 0.03f, 0, ""}\n', encoding='utf-8')
            points = ''.join('{%d, %d, %d, %d, %s},' % (w, h, *self.c.menu_row(k, w, h), k) for w, h in ((3040, 1904), (2400, 1080)) for k in items)
            (t / 't.c').write_text('#include <stdio.h>\n#include "overlay_layout.h"\nfloat dm_overlay_scale(void) { return 1; } float dm_overlay_size(void) { return 1; } void dm_overlay_menu_xy(float *x, float *y) { *x = *y = 0; }\n'
                                   'int main(void) { int p[][5] = {' + points + '}, bad = 0; for (unsigned i = 0; i < sizeof p / sizeof *p; i++) bad += ov_menu_row_at(p[i][2], p[i][3], p[i][0], p[i][1]) != p[i][4]; return bad; }\n', encoding='utf-8')
            r = subprocess.run(['cc', '-I', t, '-I', REPO / 'engine/android', '-I', REPO / 'engine/host', t / 't.c', '-o', t / 't', '-lm'], capture_output=True, text=True); self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(subprocess.run([t / 't']).returncode, 0)

    def test_pacing_is_judged_by_its_worst_scene(self):
        even = [i * 33_333_333 for i in range(45 * 30 + 1)]; hitch = even[:600] + [s + 60_000_000 for s in even[600:]]
        rows = self.c.pacing_rows([('town', even)]); self.assertEqual({k: r for k, (r, _) in rows.items()}, {'fps-30': 'pass', 'fps-60': 'open', 'smooth-warm': 'pass'})
        rows = self.c.pacing_rows([('town', even), ('fight', hitch)]); self.assertEqual(rows['smooth-warm'][0], 'open'); self.assertIn('fight: 45 s', rows['smooth-warm'][1])
        self.assertEqual(self.c.pacing_rows([('play', even)], 5)['smooth-30min'][0], 'open')   # five minutes prove nothing about thirty
        self.assertEqual(self.c.pacing_rows([('play', hitch)], 30)['smooth-30min'][0], 'pass')

    def test_recorded_keys(self):
        self.assertEqual(self.c.recorded('f10:A~f3,\nf20:Plus+Minus~f2,\nf30:B+L1.00/0.00~f5,\n'), {'A', 'B', 'Plus', 'Minus'})

    def test_silence_is_measured_at_the_output(self):   # Link's Awakening on the Legion Y700: playing, then 4.6 s into the pause menu, whose stream stays open
        history = lambda *rows: 'Signal power history (resolution: 50.0 ms):\n' + ''.join(f'       01-01 {r}\n' for r in rows) + '    -78.4 -|  *\n'
        self.assertLess(self.c.silent_for('01-01 11:30:41.973123456\n' + history('11:30:41.482:    -85.5  -74.4  -73.1  -74.4  -74.7  -76.8  -77.6  -80.5  -80.8  -76.6')), 1)
        quiet = '01-01 11:30:49.893123456\n      Signal power history: (none)\n' + history('11:30:44.282:    -81.6  -91.3', '11:30:44.782:    -88.8  -80.9  -84.7  -86.3  -83.6  -78.3  -78.4  -77.9  -77.6  -82.3 ] sum(-15.0)')
        self.assertAlmostEqual(self.c.silent_for(quiet), 4.6, 1)
        self.assertEqual(self.c.silent_for('01-01 11:30:49.893123456\n      Signal power history: (none)\n'), float('inf'))


if __name__ == '__main__': unittest.main()
