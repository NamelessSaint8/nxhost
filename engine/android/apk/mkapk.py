#!/usr/bin/env python3
# mkapk.py: build and sign a NativeActivity APK using the Python standard library.
#   binary AndroidManifest.xml (AXML) -> stored ZIP with the .so page-aligned -> APK Signature Scheme v2 (RSA-2048, SHA-256) with a self-signed cert.
# Usage: mkapk.py <lib.so> <out.apk> [key.json] [--package P] [--label L] [--lib NAME] [--landscape] [--icon icon.png] [--release] [--version-code N] [--version-name V]   (the key is created on first use, whole and readable only by its owner, and reused, so reinstalls keep the same signer;
#   a key that exists but cannot be read stops the build instead of being replaced). Every way of building an app ends here, so docs/PORT_STANDARDS.md is checked here (porttools/android/standards.py). The launcher icon, the start window and the launch picture come from --icon (launch_art.py)
import hashlib, json, os, secrets, struct, sys, tempfile, time, zlib
import launch_art
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../../porttools/android'))
import standards   # noqa: E402

import argparse as _ap
_p = _ap.ArgumentParser(); _p.add_argument('so'); _p.add_argument('out'); _p.add_argument('key', nargs='?'); _p.add_argument('--package', default='org.nx2a.probe')
_p.add_argument('--label', default='NX2A Probe'); _p.add_argument('--lib', default='probe'); _p.add_argument('--landscape', action='store_true')
_p.add_argument('--extra-so', action='append', default=[], help='another arm64 library packed beside the main one (a Vulkan validation layer)')
_p.add_argument('--dex', help='optional classes.dex for Java UI helpers')
_p.add_argument('--icon', help='the app\'s icon, a square 8-bit PNG: the launcher icon, the start window and the launch picture are made from it (launch_art.py); without one NX2A_ICON\'s file, and only a test build (package org.nx2a.<name>.test) may have neither: it gets a drawn gamepad')
_p.add_argument('--release', action='store_true', help='not debuggable')
_p.add_argument('--version-code', type=int, default=1, help='versionCode: a later port of the game must have a higher one to install over it')
_p.add_argument('--version-name', default='1.0', help='versionName: the version the player sees (the game\'s display version)'); ARGS = _p.parse_args()
PKG, LIB, LABEL = ARGS.package, ARGS.lib, ARGS.label; ARGS.icon = ARGS.icon or os.environ.get('NX2A_ICON')
MIN_SDK, TARGET_SDK = 29, 36
ANDROID_NS = 'http://schemas.android.com/apk/res/android'

# ---------------- binary XML ----------------
ATTR_IDS = {  # android: attribute resource IDs (frameworks/base/core/res/res/values/public.xml)
    'theme': 0x01010000, 'label': 0x01010001, 'icon': 0x01010002, 'name': 0x01010003, 'hasCode': 0x0101000c, 'debuggable': 0x0101000f, 'exported': 0x01010010,
    'configChanges': 0x0101001f, 'screenOrientation': 0x0101001e, 'value': 0x01010024, 'minSdkVersion': 0x0101020c, 'versionCode': 0x0101021b,
    'versionName': 0x0101021c, 'drawable': 0x01010199, 'targetSdkVersion': 0x01010270, 'isGame': 0x010103f4, 'extractNativeLibs': 0x010104ea, 'appCategory': 0x01010545,
    'enableOnBackInvokedCallback': 0x0101066c}
T_REF, T_STRING, T_INT_DEC, T_INT_HEX, T_BOOL, T_COLOR = 0x01, 0x03, 0x10, 0x11, 0x12, 0x1c
BACK_ID, FORE_ID, ICON_ID, THEME_ID = 0x7f010000, 0x7f010001, 0x7f020000, 0x7f030000   # drawable/icon_back, drawable/icon_fore, mipmap/icon, style/Launch in resources.arsc (res_table)

# Every configuration change the system can make is the app's own to handle: for one left out it destroys the activity and starts it again, and this app ends with its
# activity (front_android.c on_destroy), so the game would close under the player. A controller is such a change: one that reports a D-pad sets `navigation`, one that
# reports a keyboard too sets `keyboard` (Android 16's DisplayContent.computeScreenConfiguration), and both were missing here. So were a foldable opened
# (smallestScreenSize, screenLayout), dark mode (uiMode), the language and the font size. The low 16 bits are mcc to grammaticalGender; above them
# resourcesUnused (from Android 16: never restarted), fontWeightAdjustment, fontScale and assetsPaths.
CONFIG_CHANGES = 0xffff | 0x08000000 | 0x10000000 | 0x40000000 | 0x80000000

# (tag, [(ns_android?, name, value)], children)
MANIFEST = ('manifest', [(False, 'package', PKG), (True, 'versionCode', ARGS.version_code), (True, 'versionName', ARGS.version_name)], [
    ('uses-sdk', [(True, 'minSdkVersion', MIN_SDK), (True, 'targetSdkVersion', TARGET_SDK)], []),
    ('uses-permission', [(True, 'name', 'android.permission.VIBRATE')], []),   # rumble and the touch gamepad's taps (a normal permission: granted at install)
    ('application', [(True, 'theme', ('ref', THEME_ID)), (True, 'label', LABEL), (True, 'icon', ('ref', ICON_ID)), (True, 'hasCode', bool(ARGS.dex)), (True, 'debuggable', not ARGS.release), (True, 'isGame', True), (True, 'extractNativeLibs', True),
        (True, 'appCategory', 0),   # a game (appCategory game = 0, and the older isGame): Android's game mode and game dashboard, and the device maker's game tools, apply to it
        # no predictive back: from target SDK 36 the system takes the back gesture itself and finishes the activity, which ends the game (front_android.c on_destroy), without
        # dispatching KEYCODE_BACK; opted out, the gesture comes as the Back key, which opens the front end's menu
        (True, 'enableOnBackInvokedCallback', False)], [
        ('activity', [(True, 'name', 'android.app.NativeActivity'), (True, 'exported', True), (True, 'configChanges', ('hex', CONFIG_CHANGES))] + ([(True, 'screenOrientation', 6)] if ARGS.landscape else []), [
            ('meta-data', [(True, 'name', 'android.app.lib_name'), (True, 'value', LIB)], []),
            ('intent-filter', [], [
                ('action', [(True, 'name', 'android.intent.action.MAIN')], []),
                ('category', [(True, 'name', 'android.intent.category.LAUNCHER')], [])])])])])

def axml(root):
    # string pool: attribute names that carry resource IDs come first, in resource-map order
    res_names = sorted({n for _, n, _ in walk_attrs(root) if n in ATTR_IDS}, key=lambda n: ATTR_IDS[n])
    strings = list(res_names)
    def s(x):
        if x not in strings: strings.append(x)
        return strings.index(x)
    s('android'); s(ANDROID_NS)
    body = []
    def chunk(t, hsize, payload): return struct.pack('<HHI', t, hsize, 8 + len(payload)) + payload
    def node(n, line=[1]):
        tag, attrs, kids = n
        enc = []
        for is_ns, name, v in attrs:
            ns = s(ANDROID_NS) if is_ns else 0xffffffff
            if isinstance(v, bool): raw, dt, data = 0xffffffff, T_BOOL, 0xffffffff if v else 0
            elif isinstance(v, int): raw, dt, data = 0xffffffff, T_INT_DEC, v
            elif isinstance(v, tuple): raw, dt, data = 0xffffffff, T_REF if v[0] == 'ref' else T_INT_HEX, v[1]
            else: raw, dt, data = s(v), T_STRING, s(v)
            enc.append((ATTR_IDS.get(name, 0xffffffff) if is_ns else 0xffffffff, struct.pack('<IIIHBBI', ns, s(name), raw, 8, 0, dt, data)))
        enc.sort(key=lambda a: a[0])   # resource-ID attributes ascending, plain ones (package) last
        a = b''.join(e for _, e in enc)
        body.append(chunk(0x0102, 16, struct.pack('<II', line[0], 0xffffffff) + struct.pack('<IIHHHHHH', 0xffffffff, s(tag), 20, 20, len(attrs), 0, 0, 0) + a))
        line[0] += 1
        for k in kids: node(k)
        body.append(chunk(0x0103, 16, struct.pack('<IIII', line[0], 0xffffffff, 0xffffffff, s(tag)))); line[0] += 1
    ns = struct.pack('<IIII', 1, 0xffffffff, s('android'), s(ANDROID_NS))
    node(root)
    nodes = chunk(0x0100, 16, ns) + b''.join(body) + chunk(0x0101, 16, ns)
    # UTF-16 string pool
    offs, data = [], b''
    for x in strings:
        offs.append(len(data)); u = x.encode('utf-16-le'); data += struct.pack('<H', len(x)) + u + b'\0\0'
    data += b'\0' * (-len(data) % 4)
    hdr = struct.pack('<IIIII', len(strings), 0, 0, 28 + 4 * len(strings), 0)
    pool = chunk(0x0001, 28, hdr + b''.join(struct.pack('<I', o) for o in offs) + data)
    rmap = chunk(0x0180, 8, b''.join(struct.pack('<I', ATTR_IDS[n]) for n in res_names))
    return chunk(0x0003, 8, pool + rmap + nodes)

# ---------------- resources.arsc: the icon's two layers, the adaptive icon, and the theme of the start window ----------------
# mipmap/icon is an adaptive icon (every Android this app runs on has them): a launcher cuts its own shape out of two layers, where it would shrink a plain picture onto a white plate.
ICON_XML = ('adaptive-icon', [], [('background', [(True, 'drawable', ('ref', BACK_ID))], []), ('foreground', [(True, 'drawable', ('ref', FORE_ID))], [])])
FILES = ['res/drawable-nodpi-v4/icon_back.png', 'res/drawable-nodpi-v4/icon_fore.png', 'res/mipmap-anydpi-v26/icon.xml']   # the table's global strings
PARENT_THEME = 0x0103012a   # android:style/Theme.DeviceDefault.NoActionBar.Fullscreen
WINDOW_BACKGROUND, SPLASH_BACKGROUND = 0x01010054, 0x0101062c   # android:windowBackground, android:windowSplashScreenBackground (API 31)
def rchunk(t, hsize, header, body=b''): return struct.pack('<HHI', t, hsize, hsize + len(body)) + header + body
def string_pool(strings):   # UTF-16 string pool chunk
    offs, data = [], b''
    for x in strings:
        offs.append(len(data)); data += struct.pack('<H', len(x)) + x.encode('utf-16-le') + b'\0\0'
    data += b'\0' * (-len(data) % 4)
    return rchunk(0x0001, 28, struct.pack('<IIIII', len(strings), 0, 0, 28 + 4 * len(strings), 0), b''.join(struct.pack('<I', o) for o in offs) + data)
def res_table(splash):   # splash: the start window's colour from Android 12 on, where the system draws the icon over it; before that the window shows its background, the backdrop
    types, keys = string_pool(['drawable', 'mipmap', 'style']), string_pool(['icon_back', 'icon_fore', 'icon', 'Launch'])
    def value(key, kind, data): return struct.pack('<HHI', 8, 0, key) + struct.pack('<HBBI', 8, 0, kind, data)
    def style(key, parent, items): return struct.pack('<HHIII', 16, 1, key, parent, len(items)) + b''.join(struct.pack('<IHBBI', a, 8, 0, k, d) for a, k, d in sorted(items))
    def spec(t, flags): return rchunk(0x0202, 16, struct.pack('<BBHI', t, 0, 0, len(flags)), b''.join(struct.pack('<I', f) for f in flags))   # flags: what its values differ by
    def typ(t, entries, density=0, sdk=0):   # one configuration's values. ResTable_config, 64 bytes: density at 14, sdkVersion at 24, the rest any
        config = struct.pack('<I10xH8xHH36x', 64, density, sdk, 0); at, offs = 0, []
        for e in entries: offs.append(at); at += len(e)
        return rchunk(0x0201, 20 + 64, struct.pack('<BBHII', t, 0, 0, len(entries), 20 + 64 + 4 * len(entries)) + config, struct.pack(f'<{len(offs)}I', *offs) + b''.join(entries))
    window = (WINDOW_BACKGROUND, T_REF, BACK_ID)
    body = (types + keys
            + spec(1, [0x100, 0x100]) + typ(1, [value(0, T_STRING, 0), value(1, T_STRING, 1)], density=0xffff)      # nodpi: a picture at its own size
            + spec(2, [0x100 | 0x400]) + typ(2, [value(2, T_STRING, 2)], density=0xfffe, sdk=26)                  # anydpi
            + spec(3, [0x400]) + typ(3, [style(3, PARENT_THEME, [window])]) + typ(3, [style(3, PARENT_THEME, [window, (SPLASH_BACKGROUND, T_COLOR, splash)])], sdk=31))
    name = PKG.encode('utf-16-le')[:254].ljust(256, b'\0')
    pkg = rchunk(0x0200, 288, struct.pack('<I', 0x7f) + name + struct.pack('<IIIII', 288, 3, 288 + len(types), 4, 0), body)
    return rchunk(0x0002, 12, struct.pack('<I', 1), string_pool(FILES) + pkg)

def art_entries():   # everything made from the icon, as APK entries
    icon = None
    if ARGS.icon:
        with open(ARGS.icon, 'rb') as f: icon = f.read()
    try: art, back = launch_art.pictures(icon, PKG)
    except launch_art.ArtError as e:
        print(f'[RED] {ARGS.icon}: {e}: the app gets the drawn gamepad as its icon'); art, back = launch_art.pictures(None, PKG)
    return [('resources.arsc', res_table(launch_art.mean(back)), 4), (FILES[0], launch_art.write_png(back), 4), (FILES[1], launch_art.write_png(launch_art.foreground(art)), 4),
            (FILES[2], axml(ICON_XML), 4), ('assets/launch.bin', launch_art.launch_bin(back, art), 4)]

def walk_attrs(n):
    for a in n[1]: yield a
    for k in n[2]: yield from walk_attrs(k)

# ---------------- RSA, DER, self-signed certificate ----------------
def is_prime(n):
    if n < 2: return False
    for p in (2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37):
        if n % p == 0: return n == p
    d, r = n - 1, 0
    while d % 2 == 0: d //= 2; r += 1
    for _ in range(40):
        x = pow(secrets.randbelow(n - 3) + 2, d, n)
        if x in (1, n - 1): continue
        for _ in range(r - 1):
            x = pow(x, 2, n)
            if x == n - 1: break
        else: return False
    return True
def gen_prime(bits):
    while True:
        p = secrets.randbits(bits) | (3 << (bits - 2)) | 1
        if p % 65537 != 1 and is_prime(p): return p
def gen_key():
    p, q = gen_prime(1024), gen_prime(1024)
    n, e = p * q, 65537
    return {'n': n, 'e': e, 'd': pow(e, -1, (p - 1) * (q - 1))}

def der(tag, body):
    l = len(body)
    ln = bytes([l]) if l < 0x80 else (lambda b: bytes([0x80 | len(b)]) + b)(l.to_bytes((l.bit_length() + 7) // 8, 'big'))
    return bytes([tag]) + ln + body
def der_int(v): return der(0x02, v.to_bytes(v.bit_length() // 8 + 1, 'big'))
def der_seq(*xs): return der(0x30, b''.join(xs))
def der_oid(s):
    a = [int(x) for x in s.split('.')]; out = bytes([a[0] * 40 + a[1]])
    for v in a[2:]:
        b = [v & 0x7f]; v >>= 7
        while v: b.append(0x80 | (v & 0x7f)); v >>= 7
        out += bytes(reversed(b))
    return der(0x06, out)
NULL = b'\x05\x00'
ALG_SHA256_RSA = der_seq(der_oid('1.2.840.113549.1.1.11'), NULL)
def spki(k): return der_seq(der_seq(der_oid('1.2.840.113549.1.1.1'), NULL), der(0x03, b'\0' + der_seq(der_int(k['n']), der_int(k['e']))))
def rsa_sign(k, msg):
    di = bytes.fromhex('3031300d060960864801650304020105000420') + hashlib.sha256(msg).digest()
    kl = (k['n'].bit_length() + 7) // 8
    em = b'\x00\x01' + b'\xff' * (kl - len(di) - 3) + b'\x00' + di
    return pow(int.from_bytes(em, 'big'), k['d'], k['n']).to_bytes(kl, 'big')
def cert(k):
    name = der_seq(der(0x31, der_seq(der_oid('2.5.4.3'), der(0x0c, b'nx2a probe'))))
    validity = der_seq(der(0x17, b'260101000000Z'), der(0x18, b'20560101000000Z'))
    tbs = der_seq(der(0xa0, der_int(2)), der_int(secrets.randbits(62) | 1), ALG_SHA256_RSA, name, validity, name, spki(k))
    return der_seq(tbs, ALG_SHA256_RSA, der(0x03, b'\0' + rsa_sign(k, tbs)))

# ---------------- ZIP (stored) ----------------
def build_zip(entries):   # entries: [(name, data, align)]
    out, cd = bytearray(), bytearray()
    dos_time, dos_date = 0, (2026 - 1980) << 9 | 1 << 5 | 1
    for name, data, align in entries:
        nb = name.encode(); crc = zlib.crc32(data)
        pad = -(len(out) + 30 + len(nb)) % align
        if 0 < pad < 4: pad += align   # too small for an extra field header: go to the next alignment step
        extra = struct.pack('<HH', 0xd935, pad - 4) + b'\0' * (pad - 4) if pad else b''   # 0xd935: zipalign's alignment extra field
        off = len(out)
        out += struct.pack('<IHHHHHIIIHH', 0x04034b50, 10, 0, 0, dos_time, dos_date, crc, len(data), len(data), len(nb), len(extra)) + nb + extra + data
        cd += struct.pack('<IHHHHHHIIIHHHHHII', 0x02014b50, 10, 10, 0, 0, dos_time, dos_date, crc, len(data), len(data), len(nb), 0, 0, 0, 0, 0, off) + nb
    eocd = struct.pack('<IHHHHIIH', 0x06054b50, 0, 0, len(entries), len(entries), len(cd), len(out), 0)
    return bytes(out), bytes(cd), eocd

# ---------------- APK Signature Scheme v2 ----------------
def lp(b): return struct.pack('<I', len(b)) + b
def chunked_sha256(sections):
    digests = []
    for sec in sections:
        for i in range(0, len(sec), 1 << 20):
            c = sec[i:i + (1 << 20)]
            digests.append(hashlib.sha256(b'\xa5' + struct.pack('<I', len(c)) + c).digest())
    return hashlib.sha256(b'\x5a' + struct.pack('<I', len(digests)) + b''.join(digests)).digest()
def sign_v2(zip_entries, cd, eocd, k, crt):
    ALG = 0x0103   # RSASSA-PKCS1-v1_5 with SHA2-256
    digest = chunked_sha256([zip_entries, cd, eocd])   # EOCD's CD offset still points at the CD start = where the signing block will begin
    signed = lp(lp(struct.pack('<I', ALG) + lp(digest))) + lp(lp(crt)) + lp(b'')
    signer = lp(signed) + lp(lp(struct.pack('<I', ALG) + lp(rsa_sign(k, signed)))) + lp(spki(k))
    value = lp(lp(signer))
    pair = struct.pack('<QI', 4 + len(value), 0x7109871a) + value
    size = len(pair) + 8 + 16
    block = struct.pack('<Q', size) + pair + struct.pack('<Q', size) + b'APK Sig Block 42'
    new_eocd = eocd[:16] + struct.pack('<I', len(zip_entries) + len(block)) + eocd[20:]
    return zip_entries + block + cd + new_eocd

def save_key(keyf, text):   # whole and 0600 (mkstemp's mode), or not at all; mode bits mean nothing on Windows, where %APPDATA%'s ACL protects the key
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(os.path.abspath(keyf)), prefix='.signing-key-')
    try:
        with os.fdopen(fd, 'w') as f:
            f.write(text); f.flush()
            if sys.platform == 'darwin': import fcntl; fcntl.fcntl(f.fileno(), fcntl.F_FULLFSYNC)   # macOS fsync does not reach the disk
            else: os.fsync(f.fileno())
        try: os.link(tmp, keyf)   # never over a key another first port published a moment ago: two keys would fork the signer
        except FileExistsError: return False
        return True
    finally:
        if os.path.exists(tmp): os.unlink(tmp)


def load_key(keyf):   # (k, crt); an unreadable key stops the build: a new one would change the signer and no update of any port would install
    if os.name != 'nt':
        try:
            if os.stat(keyf).st_mode & 0o077: os.chmod(keyf, 0o600)   # an older key made readable by others: tighten it
        except OSError: pass   # only the tightening is skipped; the read below reports the problem
    try:
        with open(keyf, encoding='utf-8') as f: d = json.load(f)
        return {a: int(v) for a, v in d.items() if a != 'cert'}, bytes.fromhex(d['cert'])
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as e:
        sys.exit(f'[RED] {keyf}: the signing key cannot be read ({e}). Restore it from a backup; or remove it on purpose and reinstall every port with '
                 f'--replace-signer (their saves on the device go with them)')


def main():
    so, out = ARGS.so, ARGS.out
    if faults := standards.app_faults(PKG, LABEL, ARGS.icon): sys.exit('[RED] not a finished app (docs/PORT_STANDARDS.md): ' + '; '.join(faults))
    keyf = ARGS.key if ARGS.key else os.path.join(os.path.dirname(os.path.abspath(out)), 'probe-signing-key.json')
    if os.path.exists(keyf): k, crt = load_key(keyf)
    else:
        t = time.time(); k = gen_key(); crt = cert(k)
        if save_key(keyf, json.dumps({**{a: str(v) for a, v in k.items()}, 'cert': crt.hex()})): print(f'new signing key {keyf} ({time.time() - t:.1f} s)')
        else: k, crt = load_key(keyf)   # another first port won the race: sign with its key
    entries = [('AndroidManifest.xml', axml(MANIFEST), 4), (f'lib/arm64-v8a/lib{LIB}.so', open(so, 'rb').read(), 16384)]
    entries += [(f'lib/arm64-v8a/{os.path.basename(x)}', open(x, 'rb').read(), 16384) for x in ARGS.extra_so]
    if ARGS.dex:
        with open(ARGS.dex, 'rb') as f: entries.append(('classes.dex', f.read(), 4))
    entries += art_entries()
    z, cd, eocd = build_zip(entries)
    apk = sign_v2(z, cd, eocd, k, crt)
    with open(out + '.partial', 'wb') as f: f.write(apk)
    os.replace(out + '.partial', out)   # an install never pushes a half-written APK
    print(f'{out}: {len(apk)} bytes, signer SHA-256 {hashlib.sha256(crt).hexdigest()[:16]}...')
    if p := standards.by_package(PKG): print(standards.summary(p))

if __name__ == '__main__': main()
