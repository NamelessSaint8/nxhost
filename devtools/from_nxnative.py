#!/usr/bin/env python3
# Take work from seedds/nxnative, the project this one's engine started from. The two are no longer merged; their folders map to ours like this, and nothing here commits:
#   from_nxnative.py game <title ID>    copy a game's profile into games/, and name the settings this project has no code for
#   from_nxnative.py pick <commit>      apply one of their commits to the working tree; files that clash get conflict markers and are listed
# --from <URL or checkout> reads another copy of nxnative. Their commits stay in this repository's object store after the first fetch. The last full import was their 65501fbb (2026-11-02).
import argparse, gzip, os, posixpath, re, subprocess, sys, tempfile
from pathlib import Path, PurePosixPath

REPO = Path(__file__).resolve().parents[1]
URL = 'https://github.com/seedds/nxnative.git'
FOLDERS = (('dm/games/', 'games/'), ('dm/tools/tests/', 'porttools/tests/'), ('dm/gfx/tools/', 'porttools/shaders/'), ('dm/tools/', 'porttools/'), ('scripts/', 'porttools/'),
           ('dm/', 'engine/'), ('docs/', 'docs/engine/'), ('.github/', 'engine/.github/'))   # the first match counts
FILES = {'README.md': 'docs/engine/README.md', 'CONTRIBUTING.md': 'docs/engine/CONTRIBUTING.md', 'AGENTS.md': 'engine/AGENTS.md', 'LICENSE': 'engine/LICENSE',
         '.clang-tidy': 'engine/.clang-tidy', 'pyproject.toml': 'pyproject.toml'}
GENERATED = ('engine/gfx/nvn/dmsh_chain.h', 'porttools/shaders/dmsh_chain.lock', 'porttools/shaders/dmsh_xlate_bin/', 'docs/engine/agents/symptoms.md', 'docs/engine/agents/game-patches.md')
VERBATIM = re.compile(r'porttools/shaders/dmsh_xlate/|engine/third_party/|games/[0-9A-F]{16}/.*\.tsv$')   # hashed or vendored: their text stays as it is
NAMED = re.compile(r'(?<![\w./-])(?:dm|scripts|docs)/[\w./-]*\w')
LINK = re.compile(r'(\]\(|(?:src|href)=")([^)"\s#]+)')


def git(*args, data=None, env=None, ok=(0,)):
    r = subprocess.run(['git', '--literal-pathspecs', *args], cwd=REPO, input=data, capture_output=True, env=dict(os.environ, **(env or {})))
    if r.returncode not in ok: sys.exit(f'[RED] git {args[0]}: {r.stderr.decode(errors="replace").strip()}')
    return r.stdout


def files(rev, *where): return [f for f in git('ls-tree', '-r', '-z', '--name-only', rev, *where).decode().split('\0') if f]


class Map:
    """Their paths, and the paths inside their files, as they are here"""
    def __init__(self, rev):
        self.here = set(files('HEAD', 'devtools/')); self.here |= {posixpath.dirname(f) for f in self.here}
        theirs = files(rev); self.theirs = set(theirs) | {str(p) for f in theirs for p in PurePosixPath(f).parents if str(p) != '.'}

    def path(self, p):   # None: no home here
        if p in FILES: return FILES[p]
        for a, b in FOLDERS:
            if (p + '/').startswith(a):
                rest = p[len(a):]
                # their tool folders are split here by who runs a tool: one that devtools/ has stays there, a new one goes to porttools/ (arch_rules.py fails if no port uses it)
                if b in ('porttools/', 'porttools/shaders/') and 'devtools/' + rest.split('/')[0] in self.here and rest: b = 'devtools/'
                return (b + rest).rstrip('/')

    def text(self, p, data):
        new = self.path(p)
        if VERBATIM.match(new): return data
        try: s = data.decode('utf-8')
        except UnicodeDecodeError: return data
        def link(m):
            to = posixpath.normpath(posixpath.join(posixpath.dirname(p), m[2]))
            if '://' in m[2] or to not in self.theirs or not self.path(to): return m[0]
            return m[1] + posixpath.relpath(self.path(to), posixpath.dirname(new) or '.') + '/' * m[2].endswith('/')
        if p.endswith('.md'): s = LINK.sub(link, s)
        # dm/font is also a folder inside a packed app, which kept its name
        return NAMED.sub(lambda m: (self.path(m[0]) or m[0]) if m[0] in self.theirs and not m[0].startswith('dm/font') else m[0], s).encode()


def fetch(source, rev=None):   # a commit of theirs, by ID or as the tip of main
    if not rev or not (subprocess.run(['git', 'cat-file', '-e', rev + '^{commit}'], cwd=REPO, capture_output=True).returncode == 0):
        print(f'fetching {source} ...', flush=True); git('fetch', '--no-tags', source, 'main')
    return git('rev-parse', '--verify', (rev or 'FETCH_HEAD') + '^{commit}').decode().strip()


def game(tid, source):
    if (REPO / 'games' / tid).exists(): sys.exit(f'[RED] games/{tid} exists: this copies new profiles only')
    rev = fetch(source); m = Map(rev); got = files(rev, f'dm/games/{tid}/')
    if f'dm/games/{tid}/game.tsv' not in got: sys.exit(f'[RED] nxnative {rev[:12]} has no profile for {tid}' + (' (only a pipeline list for Metal)' if got else ''))
    for f in got:
        out = REPO / m.path(f); data = m.text(f, git('show', f'{rev}:{f}'))
        if out.name == 'pso_manifest.tsv.gz': out, data = out.with_suffix(''), gzip.decompress(data)   # read unpacked here
        out.parent.mkdir(parents=True, exist_ok=True); out.write_bytes(data)
    keys = {c for l in (REPO / f'games/{tid}/game.tsv').read_text(encoding='utf-8').splitlines() if l.strip() and not l.startswith('#') for c in [l.split('\t')[0].strip()]}
    # shortcut: a key counts as known when code here holds the word; replace this with a real key list if game.py ever gets one
    unknown = [k for k in sorted(keys) if not git('grep', '-lwF', '-e', k, '--', 'games/game.py', 'games/settings.py', 'games/settings.tsv', 'porttools', 'engine', 'porter', ok=(0, 1))]
    print(f'games/{tid}: {len(got)} files from nxnative {rev[:12]}, not committed')
    if unknown: print(f'[RED] settings nothing here reads: {", ".join(unknown)}')
    return 0


def tree(m, rev, paths):   # a git tree with only these files of theirs, under our paths
    with tempfile.TemporaryDirectory() as t:
        env = {'GIT_INDEX_FILE': str(Path(t) / 'index')}; rows = []
        for e in git('ls-tree', '-r', '-z', rev, '--', *paths).decode().split('\0'):
            if not e: continue
            (mode, kind, sha), p = e.split('\t', 1)[0].split(), e.split('\t', 1)[1]
            if kind != 'blob': continue
            if mode != '120000': sha = git('hash-object', '-w', '--stdin', data=m.text(p, git('cat-file', 'blob', sha))).decode().strip()
            rows.append(f'{mode} {sha}\t{m.path(p)}\0')
        if rows: git('update-index', '-z', '--index-info', data=''.join(rows).encode(), env=env)
        return git('write-tree', env=env).decode().strip()


def pick(commit, source):
    rev = fetch(source, commit); m = Map(rev)
    changed = [f for f in git('diff-tree', '-r', '-z', '--no-renames', '--name-only', rev + '^1', rev).decode().split('\0') if f]
    homeless = [f for f in changed if not m.path(f)]
    made = [f for f in changed if m.path(f) and m.path(f).startswith(GENERATED)]
    take = [f for f in changed if f not in homeless and f not in made]
    if take:
        out = git('merge-tree', '--write-tree', '--name-only', '-z', '--merge-base=' + tree(m, rev + '^1', take), 'HEAD^{tree}', tree(m, rev, take), ok=(0, 1)).decode()
        head = out.split('\0\0')[0].split('\0'); merged, clash = head[0], [f for f in head[1:] if f]
        write = [f for f in git('diff-tree', '-r', '-z', '--no-renames', '--name-only', 'HEAD^{tree}', merged).decode().split('\0') if f]
        new = set(write) - set(files('HEAD'))
        busy = [l[3:] for l in git('status', '--porcelain', '-z', '--no-renames', '--untracked-files=all', '--', *write).decode().split('\0') if l] if write else []
        busy += [f for f in new if (REPO / f).exists() and f not in busy]   # an ignored file
        if busy: sys.exit('[RED] uncommitted changes in files this commit touches, nothing written: ' + ', '.join(sorted(busy)))
        if write: git('restore', '--worktree', '--source=' + merged, '--', *write)
    else: write = clash = []
    print(f'{rev[:12]} {git("log", "-1", "--format=%s", rev).decode().strip()[:120]}\n{len(write)} files written, not committed')
    for title, l in (('[RED] conflicts, resolve these by hand', clash), ('generated, not taken: make them again here', [m.path(f) for f in made]), ('[RED] no folder here for', homeless)):
        if l: print(title + ':', *l, sep='\n  ')
    return 1 if clash or homeless else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description='Copy a game profile or apply a commit from seedds/nxnative'); ap.add_argument('--from', dest='source', default=URL, metavar='URL')
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('game', help='copy a game profile'); p.add_argument('title_id', type=str.upper)
    p = sub.add_parser('pick', help='apply one commit'); p.add_argument('commit')
    a = ap.parse_args(argv)
    if a.cmd == 'pick': return pick(a.commit, a.source)
    if not re.fullmatch(r'[0-9A-F]{16}', a.title_id): sys.exit(f'[RED] a title ID is 16 hexadecimal digits: {a.title_id}')
    return game(a.title_id, a.source)


if __name__ == '__main__': sys.exit(main())
