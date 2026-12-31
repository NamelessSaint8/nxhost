# The pictures an app needs, all made from its one icon (mkapk.py): the launcher's adaptive icon (the art over a blurred, darkened copy of itself), the colour and the
# picture of Android's start window, and the launch picture the runtime shows until the game's first frames (launch_screen.cpp). Standard library only, as mkapk.py.
# A picture is (width, height, bytearray of straight RGBA).
import colorsys, hashlib, math, struct, zlib


class ArtError(Exception): pass


def read_png(data):
    if data[:8] != b'\x89PNG\r\n\x1a\n': raise ArtError('not a PNG file')
    at, idat, plte, trns, head = 8, b'', b'', b'', None
    while at + 8 <= len(data):
        n, kind = struct.unpack_from('>I4s', data, at); body = data[at + 8:at + 8 + n]; at += 12 + n
        if kind == b'IHDR': head = struct.unpack('>IIBBBBB', body)
        elif kind == b'PLTE': plte = body
        elif kind == b'tRNS': trns = body
        elif kind == b'IDAT': idat += body
        elif kind == b'IEND': break
    if not head: raise ArtError('a PNG without a header')
    w, h, depth, colour, _, _, interlace = head
    if depth != 8 or interlace or colour not in (0, 2, 3, 4, 6): raise ArtError('only an 8-bit PNG without interlacing can be read')
    bpp = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[colour]; row = w * bpp
    try: raw = zlib.decompress(idat)
    except zlib.error as e: raise ArtError(f'damaged PNG ({e})') from e
    if not w or not h or len(raw) != h * (row + 1): raise ArtError('damaged PNG (its size and its data disagree)')
    out, prev = bytearray(w * h * 4), bytearray(row)
    for y in range(h):
        kind = raw[y * (row + 1)]; cur = bytearray(raw[y * (row + 1) + 1:(y + 1) * (row + 1)])
        if kind == 1:
            for i in range(bpp, row): cur[i] = (cur[i] + cur[i - bpp]) & 255
        elif kind == 2:
            for i in range(row): cur[i] = (cur[i] + prev[i]) & 255
        elif kind == 3:
            for i in range(row): cur[i] = (cur[i] + ((cur[i - bpp] if i >= bpp else 0) + prev[i] >> 1)) & 255
        elif kind == 4:
            for i in range(row):
                a, b, c = (cur[i - bpp], prev[i], prev[i - bpp]) if i >= bpp else (0, prev[i], 0)
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                cur[i] = (cur[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        elif kind: raise ArtError('damaged PNG (an unknown filter)')
        o = y * w * 4; px = memoryview(out)[o:o + w * 4]
        if colour == 3:
            for x, k in enumerate(cur):
                if 3 * k + 3 > len(plte): raise ArtError('damaged PNG (a colour outside its palette)')
                px[4 * x:4 * x + 4] = plte[3 * k:3 * k + 3] + bytes([trns[k] if k < len(trns) else 255])
        else:
            grey = colour in (0, 4)
            for c in range(3): px[c::4] = bytes(cur[0 if grey else c::bpp])
            px[3::4] = bytes(cur[bpp - 1::bpp]) if colour in (4, 6) else b'\xff' * w
        prev = cur
    return w, h, out


def write_png(pic):
    w, h, px = pic; raw = b''.join(b'\0' + bytes(px[y * w * 4:(y + 1) * w * 4]) for y in range(h))
    def chunk(kind, body): return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')


def resize(pic, w, h):   # the area average on the way down, bilinear on the way up, one axis at a time
    def axis(n, m):   # for each of m outputs its inputs and weights
        scale = n / m; reach = max(scale, 1); out = []
        for i in range(m):
            mid = (i + 0.5) * scale - 0.5; lo, hi = max(0, math.ceil(mid - reach)), min(n - 1, math.floor(mid + reach))
            ws = [max(0.0, 1 - abs(k - mid) / reach) for k in range(lo, hi + 1)]; t = sum(ws)
            out.append((lo, [v / t for v in ws]))
        return out
    sw, sh, px = pic
    if (sw, sh) == (w, h): return w, h, bytearray(px)
    cols, rows = axis(sw, w), axis(sh, h); mid = []
    for y in range(sh):
        line = px[y * sw * 4:(y + 1) * sw * 4]
        mid.append([sum(line[4 * (lo + k) + c] * v for k, v in enumerate(ws)) for lo, ws in cols for c in range(4)])
    out = bytearray(w * h * 4)
    for y, (lo, ws) in enumerate(rows):
        lines = mid[lo:lo + len(ws)]
        for i in range(w * 4): out[y * w * 4 + i] = min(255, int(sum(ln[i] * v for ln, v in zip(lines, ws)) + 0.5))
    return w, h, out


BACK = 96   # the blurred copy's size: there is nothing finer in it


def backdrop(art, light=0.42):   # the art blurred past recognition and darkened, so that the art itself stands out on it
    _, _, px = resize(art, 48, 48)
    for x in range(0, len(px), 4):   # over black where the art is transparent
        for c in range(3): px[x + c] = px[x + c] * px[x + 3] // 255
        px[x + 3] = 255
    src = [list(px[c::4]) for c in range(3)]
    kern = [math.exp(-k * k / (2 * 5.0 ** 2)) for k in range(-12, 13)]; t = sum(kern); kern = [k / t for k in kern]
    def blur(p, step, other):   # one axis; the edges repeat
        return [sum(p[min(47, max(0, i // step % 48 + k - 12)) * step + i // other % 48 * other] * v for k, v in enumerate(kern)) for i in range(48 * 48)]
    out = bytearray(b'\xff' * (48 * 48 * 4))
    for c in range(3): out[c::4] = bytes(min(255, int(v * light + 0.5)) for v in blur(blur(src[c], 1, 48), 48, 1))
    return resize((48, 48, out), BACK, BACK)


def mean(pic):   # its average colour, 0xAARRGGBB
    _, _, px = pic; n = len(px) // 4
    return 0xff000000 | sum(round(sum(px[c::4]) / n) << (16 - 8 * c) for c in range(3))


def rounded(pic, part):   # the corners cut round, with a smooth edge
    w, h, px = pic; r = min(w, h) * part; out = bytearray(px)
    for y in range(h):
        for x in range(w):
            dx, dy = max(r - x - 0.5, x + 0.5 - (w - r), 0), max(r - y - 0.5, y + 0.5 - (h - r), 0)
            if dx and dy: out[(y * w + x) * 4 + 3] = int(out[(y * w + x) * 4 + 3] * min(1, max(0, r + 0.5 - math.hypot(dx, dy))))
    return w, h, out


ART, CANVAS = 256, 460   # the art keeps the pixels of a Switch icon: 60 of the 108 dp of an adaptive icon's layer, of which a launcher shows the middle 72


def foreground(art):   # the adaptive icon's upper layer
    out = bytearray(CANVAS * CANVAS * 4); at = (CANVAS - ART) // 2; px = rounded(art, 0.12)[2]
    for y in range(ART): o = ((y + at) * CANVAS + at) * 4; out[o:o + ART * 4] = px[y * ART * 4:(y + 1) * ART * 4]
    return CANVAS, CANVAS, out


def premultiplied(pic):
    w, h, px = pic; out = bytearray(px)
    for i in range(0, len(px), 4):
        a = px[i + 3]
        if a != 255:
            for c in range(3): out[i + c] = (px[i + c] * a + 127) // 255
    return bytes(out)


def launch_bin(back, art):   # what launch_screen.cpp reads: "NXL1", the two sizes, the two pictures (premultiplied RGBA)
    top = rounded(art, 0.12)
    return b'NXL1' + struct.pack('<4H', back[0], back[1], top[0], top[1]) + premultiplied(back) + premultiplied(top)


def drawn(name):   # for a dump without an icon: a gamepad on a colour of the app's own (from its package), so that two such apps can be told apart
    hue = hashlib.sha256(name.encode()).digest()[0] / 256; n = ART; out = bytearray(b'\xff' * (n * n * 4))
    top, low = colorsys.hsv_to_rgb(hue, 0.55, 0.62), colorsys.hsv_to_rgb((hue + 0.08) % 1, 0.75, 0.24)
    def box(x, y, cx, cy, hw, hh, r): return math.hypot(max(abs(x - cx) - hw + r, 0), max(abs(y - cy) - hh + r, 0)) - r   # distance to a rounded box
    for y in range(n):
        for x in range(n):
            pad = min(box(x, y, 127.5, 122, 84, 42, 40), math.hypot(x - 66, y - 146) - 32, math.hypot(x - 189, y - 146) - 32)
            hole = min(box(x, y, 84, 120, 22, 7, 2), box(x, y, 84, 120, 7, 22, 2), *(math.hypot(x - 171 - dx, y - 120 - dy) - 8 for dx, dy in ((0, -17), (0, 17), (-17, 0), (17, 0))))
            a = min(1, max(0, 0.5 - pad)) * min(1, max(0, 0.5 + hole)); o = (y * n + x) * 4; k = y / (n - 1)
            for c in range(3): v = (top[c] * (1 - k) + low[c] * k) * 255; out[o + c] = int(v + (245 - v) * a + 0.5)
    return n, n, out


def pictures(icon, name):   # icon: the PNG's bytes or None → the art and its backdrop
    art = resize(read_png(icon), ART, ART) if icon else drawn(name)
    return art, backdrop(art)
