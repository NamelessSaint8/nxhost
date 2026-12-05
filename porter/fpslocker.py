# 60 fps from the community's FPSLocker configs (`porter port --fps60`): masagrator's FPSLocker-Warehouse keeps, per game build, the memory writes that lift a game's
# own frame limit on a Switch (FORMAT.md there). The port fetches the one config of the build it packs, and converts it for the host:
#   ALL_FPS write / evaluate_write / compare / evaluate_compare at MAIN addresses → fpslock.tsv in the data pack, which hle_fpslock.c reads at launch (DM_FPS_LOCKS) and
#     writes into game memory on every present, as it does its own rows. The expressions depend only on the frame rate target, so they are evaluated here for 30 and 60
#   MASTER_WRITE bytes → CUTS of a patches file for the rewriter (patch_nso.py DM_PATCHES_EXTRA), with the original bytes taken from the game's main
#   refresh_rate compare forcing 30 fps → a conditional 30-fps hold on the host's 60-Hz display
#   block timing: dropped (it switches off FPSLocker's own frame delay, which the host does not have)
# A config that uses anything else (asm_a64, DECLARATIONS, VARIABLE / HEAP / ALIAS addresses, other refresh rates) is refused whole: its entries work together, and half of them
# can leave the game worse off than at 30 fps. Of the 1,462 configs on 2026-10-28, 1,160 convert.
# Configs come from one warehouse commit pinned in porter/pins.py (FPSLOCKER); a build newer than it falls back to v4's head, which the port log marks untested.
# The warehouse has no license: its configs are fetched for the player's own build at port time and never kept in the repository.
import ast, math, re, struct, urllib.error, urllib.request
from pathlib import Path

from porter import pins, tls

RAW = 'https://raw.githubusercontent.com/masagrator/FPSLocker-Warehouse/{ref}/SaltySD/plugins/FPSLocker/patches/{tid}/{bid}.yaml'
HEAD_API = 'https://api.github.com/repos/masagrator/FPSLocker-Warehouse/commits/v4'
TARGETS = (30, 60)
REFRESH = 60   # the display rate FPS_LOCK_TARGET compares with (the host presents at 60 Hz)
TYPES = {'int8': 'b', 'int16': 'h', 'int32': 'i', 'int64': 'q', 'uint8': 'B', 'uint16': 'H', 'uint32': 'I', 'uint64': 'Q', 'float': 'f', 'double': 'd'}
OPS = ('<', '<=', '>', '>=', '==', '!=')


class Refused(Exception): pass


def url(title_id, build_id, ref=None): return RAW.format(ref=ref or pins.FPSLOCKER, tid=title_id.upper(), bid=build_id[:16].upper())


def _get(u, timeout, **headers):
    with urllib.request.urlopen(urllib.request.Request(u, headers={'User-Agent': 'nx2android', **headers}), timeout=timeout, context=tls.context()) as r: return r.read().decode('utf-8-sig')


def head(timeout=30):
    """v4's head commit from the GitHub API. Anything but 40 hex digits (a rate-limit page) raises OSError, as no network does"""
    sha = _get(HEAD_API, timeout, Accept='application/vnd.github.sha').strip()
    if not re.fullmatch(r'[0-9a-f]{40}', sha): raise OSError(f'{HEAD_API} answered {sha[:80]!r}, not a commit')
    return sha


def _at(title_id, build_id, ref, timeout):
    try: return _get(url(title_id, build_id, ref), timeout)
    except urllib.error.HTTPError as e:
        if e.code == 404: return None
        raise


def fetch(title_id, build_id, timeout=30):
    """(config text, commit) of this build: at the pinned commit, else at v4's head; None when neither has one (HTTP 404). Other errors (no network) raise OSError"""
    text = _at(title_id, build_id, pins.FPSLOCKER, timeout)
    if text is not None: return text, pins.FPSLOCKER
    h = head(timeout)
    if h == pins.FPSLOCKER: return None
    text = _at(title_id, build_id, h, timeout)
    return None if text is None else (text, h)


def nso_image(path):
    """Main's image and build ID, including BSS where the rewriter stores it in the output."""
    import lz4.block
    d = Path(path).read_bytes()
    if d[:4] != b'NSO0': raise Refused(f'{path} is not an NSO')
    flags = struct.unpack_from('<I', d, 0xc)[0]; segs = [struct.unpack_from('<III', d, 0x10 + i * 0x10) for i in range(3)]; csz = struct.unpack_from('<III', d, 0x60)
    data_end = segs[2][1] + segs[2][2]
    bss_end = data_end + struct.unpack_from('<I', d, 0x3c)[0]
    near_patch_off = (((bss_end + 0x3fff) & ~0x3fff) + 0x4000 + 0xffff) & ~0xffff
    img = bytearray(bss_end if near_patch_off <= 0x7000000 else data_end)
    for i, (fo, mo, sz) in enumerate(segs):
        raw = d[fo:fo + csz[i]]
        img[mo:mo + sz] = lz4.block.decompress(raw, uncompressed_size=sz) if flags >> i & 1 else raw
    return bytes(img), d[0x40:0x50].hex()


# ---- expressions (TinyExpr's syntax: ^ is a power) over FORMAT.md's globals ----
def globals_for(t):
    return {'FPS_TARGET': t, 'FRAMETIME_TARGET': 1000 / t, 'VSYNC_TARGET': max(1, int(REFRESH / t)), 'FPS_LOCK_TARGET': t + 2 if t == REFRESH else t}
FUNCS = {'TruncDec': lambda v, d: math.trunc(v * 10 ** int(d)) / 10 ** int(d), 'floor': math.floor, 'ceil': math.ceil, 'abs': abs, 'sqrt': math.sqrt, 'pow': math.pow,
         'fmod': math.fmod, 'log': math.log, 'log10': math.log10, 'exp': math.exp}


def evaluate(expr, t):
    if isinstance(expr, bool): raise Refused(f'not a number: {expr!r}')
    if isinstance(expr, (int, float)): return expr
    g = globals_for(t)
    def ev(n):
        if isinstance(n, ast.Constant) and isinstance(n.value, (int, float)) and not isinstance(n.value, bool): return n.value
        if isinstance(n, ast.Name) and n.id in g: return g[n.id]
        if isinstance(n, ast.UnaryOp) and isinstance(n.op, (ast.USub, ast.UAdd)): v = ev(n.operand); return -v if isinstance(n.op, ast.USub) else v
        if isinstance(n, ast.BinOp):
            a, b = ev(n.left), ev(n.right)
            for k, f in ((ast.Add, lambda: a + b), (ast.Sub, lambda: a - b), (ast.Mult, lambda: a * b), (ast.Div, lambda: a / b), (ast.Pow, lambda: a ** b), (ast.Mod, lambda: math.fmod(a, b))):
                if isinstance(n.op, k): return f()
        if isinstance(n, ast.Call) and isinstance(n.func, ast.Name) and n.func.id in FUNCS and not n.keywords: return FUNCS[n.func.id](*[ev(x) for x in n.args])
        raise Refused(f'expression {expr!r}: {ast.unparse(n)} is not supported')
    try: tree = ast.parse(str(expr).replace('^', '**'), mode='eval')
    except SyntaxError: raise Refused(f'expression {expr!r} does not parse') from None
    return ev(tree.body)


def values(v, kind, t, evaluated):   # the value list of an entry at target t, as numbers of its type
    out = []
    for x in (v if isinstance(v, list) else [v]):
        n = evaluate(x, t) if evaluated else x
        if isinstance(n, bool) or not isinstance(n, (int, float)): raise Refused(f'value {x!r} is not a number')
        n = float(n) if kind in ('float', 'double') else int(n)   # FPSLocker converts the double to the type as C does: integers truncated
        try: struct.pack('<' + TYPES[kind], n)
        except struct.error: raise Refused(f'value {x!r} = {n} does not fit {kind}') from None
        out.append(n)
    return out


def fmt(vals, kind): return ','.join(repr(v) if kind in ('float', 'double') else str(v) for v in vals)


def chain(a, what):   # [MAIN, off, …]: every offset but the last names a pointer (FORMAT.md)
    if not isinstance(a, list) or len(a) < 2: raise Refused(f'{what} {a!r}: not [MAIN, offset, …]')
    if a[0] != 'MAIN': raise Refused(f'{what} in region {a[0]}: only MAIN addresses are supported')
    if not all(isinstance(o, int) and not isinstance(o, bool) for o in a[1:]) or a[1] < 0: raise Refused(f'{what} {a!r}: offsets must be numbers, the first not negative')
    return ','.join(f'{o:#x}' if o >= 0 else f'-{-o:#x}' for o in a[1:])   # after a pointer an offset may be negative ([MAIN, …, -4]: 15 configs on 2026-10-28)


def parse(text):
    import yaml
    text = re.sub(r'(?m)([\[,]\s*):([A-Za-z_]\w*)', r'\1":\2"', text)   # asm labels (:goto1) are plain scalars to FPSLocker's parser, a syntax error to PyYAML
    try: y = yaml.safe_load(text)
    except yaml.YAMLError as e: raise Refused(f'the config does not parse: {str(e).splitlines()[0]}') from None
    if not isinstance(y, dict): raise Refused('the config is not a YAML mapping')
    return y


def convert(text, image, build_id, source=''):
    """The config → (fpslock.tsv text, CUTS rows [(offset, original hex, new hex, reason)]). Raises Refused naming what the host cannot do"""
    y = parse(text)
    unknown = set(y) - {'ALL_FPS', 'MASTER_WRITE', 'DECLARATIONS', 'unsafeCheck', 'Addons'}
    if unknown: raise Refused(f'unknown sections {", ".join(sorted(map(str, unknown)))}')
    if y.get('DECLARATIONS'): raise Refused('it declares variables or code (DECLARATIONS), which the host has no buffer for')
    if y.get('Addons'): raise Refused('it needs extra files (Addons)')
    rows, cuts = [], []
    for i, e in enumerate(y.get('ALL_FPS') or []):
        what = f'ALL_FPS entry {i + 1}'
        if not isinstance(e, dict): raise Refused(f'{what} is not a mapping')
        t = e.get('type')
        if t == 'block':
            if e.get('what') != 'timing': raise Refused(f'{what}: block {e.get("what")!r}')
            continue
        if t not in ('write', 'evaluate_write', 'compare', 'evaluate_compare'): raise Refused(f'{what}: type {t!r}')
        kind = e.get('value_type')
        if kind not in TYPES and kind != 'refresh_rate': raise Refused(f'{what}: value type {kind!r}')
        ev = t.startswith('evaluate')
        cmp = '-'
        if t.endswith('compare'):
            op, ck = e.get('compare_type'), e.get('compare_value_type')
            if op not in OPS or ck not in TYPES: raise Refused(f'{what}: compare {op!r} {ck!r}')
            cv = values(e.get('compare_value'), ck, 60, False)
            if len(cv) != 1: raise Refused(f'{what}: compare value {e.get("compare_value")!r}')
            cmp = f'{ck} {chain(e.get("compare_address"), what)} {op} {fmt(cv, ck)}'
        if kind == 'refresh_rate':
            if t != 'compare' or e.get('value') != 30:
                raise Refused(f'{what}: only a conditional 30 fps display hold is supported')
            rows.append(f'{what}\trefresh_rate\t-\t30\t30\t{cmp}')
            continue
        v = {tg: fmt(values(e.get('value'), kind, tg, ev), kind) for tg in TARGETS}
        rows.append(f'{what}\t{kind}\t{chain(e.get("address"), what)}\t{v[30]}\t{v[60]}\t{cmp}')
    for i, e in enumerate(y.get('MASTER_WRITE') or []):
        what = f'MASTER_WRITE entry {i + 1}'
        if not isinstance(e, dict) or e.get('type') != 'bytes': raise Refused(f'{what}: type {e.get("type") if isinstance(e, dict) else e!r} (only bytes)')
        off, kind = e.get('main_offset'), e.get('value_type')
        if not isinstance(off, int) or off < 0 or kind not in TYPES: raise Refused(f'{what}: main_offset {off!r}, value type {kind!r}')
        new = b''.join(struct.pack('<' + TYPES[kind], n) for n in values(e.get('value'), kind, 60, False))
        if off + len(new) > len(image): raise Refused(f'{what}: main+{off:#x} is past main\'s image')
        old = image[off:off + len(new)]
        if old != new: cuts.append((off, old.hex(), new.hex(), f'FPSLocker-Warehouse {what}'))
    if not rows and not cuts: raise Refused('it writes nothing the host would apply')
    head = [f'# Written by nx2android\'s porter from the FPSLocker-Warehouse config {source} (masagrator and contributors); read by hle_fpslock.c (DM_FPS_LOCKS)',
            '# entry <TAB> value type <TAB> main offsets (all but the last name a pointer) <TAB> values at 30 fps <TAB> at 60 fps <TAB> compare (type, offsets, operator, value; - = always)',
            f'build\t{build_id}']
    return '\n'.join(head + rows) + '\n', cuts


def patches_py(build_id, cuts, source=''):   # the CUTS as a patches file for patch_nso.py (DM_PATCHES_EXTRA)
    body = ''.join(f'    ({o:#x}, {a!r}, {b!r}, {w!r}),\n' for o, a, b, w in cuts)
    return f'# Written by nx2android\'s porter from the FPSLocker-Warehouse config {source}: its MASTER_WRITE bytes (porter/fpslocker.py)\nCUTS = {{{build_id!r}: [\n{body}]}}\n'
