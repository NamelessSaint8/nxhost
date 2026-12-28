# devtools/from_nxnative.py on two throwaway repositories: "theirs" in nxnative's folders, "ours" in this project's
import contextlib, gzip, io, os, shutil, subprocess, sys, tempfile, unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from devtools import from_nxnative as tool  # noqa: E402

TID = '0100000000AAA000'
ENV = {**os.environ, 'GIT_CONFIG_GLOBAL': os.devnull, 'GIT_CONFIG_SYSTEM': os.devnull}


class FromNxnative(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp()); self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.theirs, self.ours = self.tmp / 'theirs', self.tmp / 'ours'
        for p in (mock.patch.object(tool, 'REPO', self.ours), mock.patch.dict(os.environ, ENV, clear=True)): p.start(); self.addCleanup(p.stop)
        for r in (self.theirs, self.ours): r.mkdir(); self.git(r, 'init', '-q', '-b', 'main')
        body = ''.join(f'line {i}\n' for i in range(20))
        self.commit(self.theirs, {'dm/tools/x.py': body + '# see dm/tools/x.py\n', 'dm/tools/hand.py': body, 'dm/gfx/nvn/dmsh_chain.h': 'old\n', 'docs/a.md': '[x](../dm/tools/x.py)\n'})
        self.commit(self.ours, {'porttools/x.py': 'ours\n' + body + '# see porttools/x.py\n', 'devtools/hand.py': body, 'engine/gfx/nvn/dmsh_chain.h': 'old\n', 'games/game.py': "get('name')\n",
                                'docs/engine/a.md': '[x](../../porttools/x.py)\n'})
        self.body = body

    def git(self, repo, *a): return subprocess.run(['git', '-c', 'user.name=test', '-c', 'user.email=test@example.invalid', '-c', 'commit.gpgSign=false', *a], cwd=repo, check=True,
                                                   capture_output=True, text=True).stdout

    def commit(self, repo, files):
        for f, s in files.items(): (repo / f).parent.mkdir(parents=True, exist_ok=True); (repo / f).write_bytes(s if isinstance(s, bytes) else s.encode())
        self.git(repo, 'add', '-A'); self.git(repo, 'commit', '-qm', 'change'); return self.git(repo, 'rev-parse', 'HEAD').strip()

    def run_tool(self, *a):
        with contextlib.redirect_stdout(io.StringIO()) as o: code = tool.main(['--from', str(self.theirs), *a])
        return code, o.getvalue()

    def read(self, f): return (self.ours / f).read_text()

    def test_pick_lands_in_our_folders(self):
        rev = self.commit(self.theirs, {'dm/tools/x.py': self.body.replace('line 9\n', 'line nine\n') + '# see dm/tools/x.py\n', 'dm/tools/hand.py': self.body + 'more\n', 'dm/gfx/nvn/dmsh_chain.h': 'new\n',
                                        'docs/a.md': '[x](../dm/tools/x.py), [hand](../dm/tools/hand.py)\n'})
        code, out = self.run_tool('pick', rev)
        self.assertEqual(code, 0, out)
        self.assertEqual(self.read('porttools/x.py'), 'ours\n' + self.body.replace('line 9\n', 'line nine\n') + '# see porttools/x.py\n')
        self.assertTrue(self.read('devtools/hand.py').endswith('more\n'))   # a tool devtools/ has stays there
        self.assertEqual(self.read('docs/engine/a.md'), '[x](../../porttools/x.py), [hand](../../devtools/hand.py)\n')
        self.assertEqual(self.read('engine/gfx/nvn/dmsh_chain.h'), 'old\n'); self.assertIn('make them again here:\n  engine/gfx/nvn/dmsh_chain.h', out)
        self.assertEqual(self.git(self.ours, 'rev-list', '--count', 'HEAD').strip(), '1')   # never commits

    def test_pick_lists_conflicts(self):
        self.commit(self.ours, {'porttools/x.py': self.body.replace('line 9\n', 'our nine\n')})
        code, out = self.run_tool('pick', self.commit(self.theirs, {'dm/tools/x.py': self.body.replace('line 9\n', 'their nine\n')}))
        self.assertEqual(code, 1); self.assertIn('conflicts, resolve these by hand:\n  porttools/x.py', out)
        self.assertIn('<<<<<<<', self.read('porttools/x.py'))

    def test_pick_removes_and_adds(self):
        (self.theirs / 'dm/tools/hand.py').unlink()
        code, out = self.run_tool('pick', self.commit(self.theirs, {'dm/host/new.c': '// dm/host/new.c\n'}))
        self.assertEqual(code, 0, out); self.assertFalse((self.ours / 'devtools/hand.py').exists()); self.assertEqual(self.read('engine/host/new.c'), '// engine/host/new.c\n')

    def test_pick_names_a_path_without_a_home(self):
        code, out = self.run_tool('pick', self.commit(self.theirs, {'web/index.html': 'x'}))
        self.assertEqual(code, 1); self.assertIn('no folder here for:\n  web/index.html', out)

    def test_pick_keeps_uncommitted_work(self):
        rev = self.commit(self.theirs, {'dm/tools/hand.py': self.body + 'more\n', 'dm/host/new.c': 'x\n'})
        for f in ('devtools/hand.py', 'engine/host/new.c'):   # an edited file, then an untracked one
            (self.ours / f).parent.mkdir(parents=True, exist_ok=True); (self.ours / f).write_text('mine\n')
            with self.assertRaises(SystemExit) as e: self.run_tool('pick', rev)
            self.assertIn(f, str(e.exception)); self.assertEqual(self.read(f), 'mine\n')
            self.git(self.ours, 'checkout', '-q', '--', 'devtools/hand.py')

    def test_game(self):
        d = f'dm/games/{TID}/'
        self.commit(self.theirs, {d + 'game.tsv': '# c\nname\tdm/tools/x.py\nnew_key\t1\n', d + 'pso_manifest.tsv.gz': gzip.compress(b'S\t1\n'), d + 'README.md': '[x](../../tools/x.py)\n'})
        code, out = self.run_tool('game', TID.lower())
        self.assertEqual(code, 0); self.assertIn('nothing here reads: new_key\n', out)
        self.assertEqual(self.read(f'games/{TID}/game.tsv'), '# c\nname\tdm/tools/x.py\nnew_key\t1\n')   # tables are hashed: kept as they are
        self.assertEqual((self.read(f'games/{TID}/pso_manifest.tsv'), self.read(f'games/{TID}/README.md')), ('S\t1\n', '[x](../../porttools/x.py)\n'))
        with self.assertRaises(SystemExit) as e: self.run_tool('game', TID)
        self.assertIn('exists', str(e.exception))
        with self.assertRaises(SystemExit) as e: self.run_tool('game', '0100000000BBB000')
        self.assertIn('no profile', str(e.exception))


if __name__ == '__main__': unittest.main()
