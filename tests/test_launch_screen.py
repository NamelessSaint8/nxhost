# The launch picture and the launcher icon: launch_art.py's PNG reader and pictures, what mkapk.py packs of them, and launch_screen.cpp's life (compiled as it is
# against stand-ins for the few NDK calls it makes).
import os, re, shutil, struct, subprocess, sys, tempfile, unittest, zipfile, zlib
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / 'engine/android/apk'))
import launch_art

FAKE_NDK = r'''
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
struct ANativeWindow { int w, h; }; struct ASurfaceControl { int up; }; struct ASurfaceTransaction { int n; }; struct AAssetManager { const void *data; size_t size; }; typedef AAssetManager AAsset;
typedef struct { int32_t left, top, right, bottom; } ARect;
typedef struct { uint32_t width, height, layers, format; uint64_t usage; uint32_t stride, rfu0; uint64_t rfu1; } AHardwareBuffer_Desc;
struct AHardwareBuffer { AHardwareBuffer_Desc d; uint8_t *px; };
enum { AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM = 1, AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY = 0x20, AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE = 0x100, AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY = 0x800,
       AASSET_MODE_BUFFER = 3, ASURFACE_TRANSACTION_TRANSPARENCY_TRANSLUCENT = 1, ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE = 2, ASURFACE_TRANSACTION_VISIBILITY_SHOW = 1 };
extern int controls, buffers, assets; extern ARect src[2], dst[2]; extern int no_layer;
static inline int ANativeWindow_getWidth(ANativeWindow *w) { return w->w; }
static inline int ANativeWindow_getHeight(ANativeWindow *w) { return w->h; }
static inline AAsset *AAssetManager_open(AAssetManager *m, const char *, int) { if (!m->data) return nullptr; assets++; return m; }
static inline const void *AAsset_getBuffer(AAsset *a) { return a->data; }
static inline int64_t AAsset_getLength64(AAsset *a) { return (int64_t)a->size; }
static inline void AAsset_close(AAsset *) { assets--; }
static inline int AHardwareBuffer_allocate(const AHardwareBuffer_Desc *d, AHardwareBuffer **b) { *b = new AHardwareBuffer{*d, nullptr}; (*b)->d.stride = d->width + 16; (*b)->px = (uint8_t *)calloc((*b)->d.stride * d->height, 4); buffers++; return 0; }
static inline void AHardwareBuffer_describe(const AHardwareBuffer *b, AHardwareBuffer_Desc *d) { *d = b->d; }
static inline int AHardwareBuffer_lock(AHardwareBuffer *b, uint64_t, int, const ARect *, void **p) { *p = b->px; return 0; }
static inline int AHardwareBuffer_unlock(AHardwareBuffer *, int *) { return 0; }
static inline void AHardwareBuffer_release(AHardwareBuffer *b) { free(b->px); delete b; buffers--; }
static inline ASurfaceControl *ASurfaceControl_createFromWindow(ANativeWindow *, const char *) { if (no_layer) return nullptr; controls++; return new ASurfaceControl{0}; }
static inline void ASurfaceControl_release(ASurfaceControl *c) { delete c; controls--; }
static inline ASurfaceTransaction *ASurfaceTransaction_create() { return new ASurfaceTransaction{0}; }
static inline void ASurfaceTransaction_delete(ASurfaceTransaction *t) { delete t; }
static inline void ASurfaceTransaction_apply(ASurfaceTransaction *) {}
static inline void ASurfaceTransaction_reparent(ASurfaceTransaction *, ASurfaceControl *, ASurfaceControl *) {}
static inline void ASurfaceTransaction_setBuffer(ASurfaceTransaction *, ASurfaceControl *, AHardwareBuffer *, int) {}
static inline void ASurfaceTransaction_setBufferTransparency(ASurfaceTransaction *, ASurfaceControl *, int8_t) {}
static inline void ASurfaceTransaction_setGeometry(ASurfaceTransaction *t, ASurfaceControl *, const ARect &s, const ARect &d, int32_t) { src[t->n] = s; dst[t->n++] = d; }
static inline void ASurfaceTransaction_setZOrder(ASurfaceTransaction *, ASurfaceControl *, int32_t) {}
static inline void ASurfaceTransaction_setVisibility(ASurfaceTransaction *, ASurfaceControl *, int8_t) {}
'''
HARNESS = r'''
#include "launch_screen.cpp"
#include <assert.h>
int controls, buffers, assets, no_layer; ARect src[2], dst[2];
extern "C" void dm_guest_overlay_request() {}
static void gone() { assert(!dm_launch_shown() && !controls && !buffers && !assets); }
int main(int argc, char **argv) {
    static uint8_t file[1 << 20]; FILE *f = fopen(argv[1], "rb"); AAssetManager m = {file, fread(file, 1, sizeof file, f)}, none = {nullptr, 0}, cut = {file, m.size - 1}; fclose(f);
    ANativeWindow wide = {2560, 1600}, tall = {1080, 2400}, unknown = {0, 0}; const int end = atoi(argv[2]); assert(argc == 3);
    dm_launch_window(&wide, &none); gone();      // an APK without the picture, a damaged one, no layer to be had: no picture, and nothing kept
    dm_launch_window(&wide, &cut); gone();
    no_layer = 1; dm_launch_window(&wide, &m); gone(); no_layer = 0;
    dm_launch_window(&wide, &m); assert(dm_launch_shown() && controls == 3 && buffers == 3 && !assets);
    assert(dst[BACK].right == 2560 && dst[BACK].bottom == 1600 && src[BACK].left == 0 && src[BACK].right == 96 && src[BACK].top == 18 && src[BACK].bottom == 78);
    assert(dst[ART].right - dst[ART].left == 672 && dst[ART].left == 944 && dst[ART].top == 464);
    wide.w = 1600; wide.h = 2560; dm_launch_window(&wide, &m); assert(controls == 3 && src[BACK].left == 18 && src[BACK].right == 78 && dst[ART].left == 464);   // turned
    dm_launch_window(nullptr, nullptr); gone();   // the app left while the game loads, and entered again
    dm_launch_window(&unknown, &m); assert(dm_launch_shown()); dm_launch_window(&tall, &m); assert(dm_launch_shown() && controls == 3 && dst[BACK].bottom == 2400);
    place_sign(&tall, 0); int from = dst[0].left; place_sign(&tall, SIGN_STEPS); int to = dst[0].right; place_sign(&tall, 2 * SIGN_STEPS);   // the sign of work: under the art, from its one side to the other and back
    assert(from == (1080 - 453) / 2 && to == from + 453 && dst[0].left == from && dst[0].top > (2400 + 453) / 2 && dst[0].bottom < 2400);
    for (int i = 1; i < end; i++) { dm_launch_frame(0); assert(dm_launch_shown()); }
    if (end > 1) { dm_launch_frame(1); gone(); }   // the menu is open: at once
    else { dm_launch_frame(0); gone(); }
    dm_launch_frame(0); dm_launch_frame(1); dm_launch_window(&wide, &m); gone();   // never again in this run
    return 0;
}
'''


class Art(unittest.TestCase):
    @staticmethod
    def png(w, h, colour, rows, extra=b''):
        def chunk(k, b): return struct.pack('>I', len(b)) + k + b + struct.pack('>I', zlib.crc32(k + b))
        return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, colour, 0, 0, 0)) + extra + chunk(b'IDAT', zlib.compress(b''.join(rows))) + chunk(b'IEND', b'')

    def test_every_row_filter(self):   # the same two pixels, (10, 20, 30) and (13, 24, 35), in five rows, each stored with another filter
        px = bytes([10, 20, 30, 13, 24, 35]); up = bytes(6)
        avg = bytes([5, 10, 15] + [(px[i] - ((px[i - 3] + px[i]) >> 1)) & 255 for i in range(3, 6)])
        rows = [b'\0' + px, b'\1' + px[:3] + bytes([3, 4, 5]), b'\2' + up, b'\3' + avg, b'\4' + up]
        w, h, out = launch_art.read_png(self.png(2, 5, 2, rows))
        self.assertEqual((w, h, bytes(out)), (2, 5, bytes([10, 20, 30, 255, 13, 24, 35, 255]) * 5))

    def test_palette_and_round_trip(self):
        def chunk(k, b): return struct.pack('>I', len(b)) + k + b + struct.pack('>I', zlib.crc32(k + b))
        pic = launch_art.read_png(self.png(2, 1, 3, [b'\0\1\0'], chunk(b'PLTE', bytes([1, 2, 3, 4, 5, 6])) + chunk(b'tRNS', b'\x80')))
        self.assertEqual(bytes(pic[2]), bytes([4, 5, 6, 255, 1, 2, 3, 128])); self.assertEqual(launch_art.read_png(launch_art.write_png(pic)), pic)

    def test_unreadable_files_are_refused(self):
        good = self.png(1, 1, 2, [b'\0abc'])
        for bad in (b'\xff\xd8\xff a JPEG', good[:24] + b'\x10' + good[25:], self.png(2, 2, 2, [b'\0abc']), self.png(1, 1, 3, [b'\0\7'])):
            with self.assertRaises(launch_art.ArtError): launch_art.read_png(bad)

    def test_backdrop_is_dark_and_opaque(self):
        _, _, px = launch_art.backdrop(launch_art.resize((1, 1, bytearray([255, 255, 255, 255])), 256, 256))
        self.assertEqual(set(px[3::4]), {255}); self.assertLess(max(px[0::4]), 128)


class Apk(unittest.TestCase):
    def build(self, *extra):
        d = Path(self.enterContext(tempfile.TemporaryDirectory())); (d / 'lib.so').write_bytes(b'\x7fELF' + bytes(60))
        shutil.copy(self.key, d / 'k.json')
        r = subprocess.run([sys.executable, REPO / 'engine/android/apk/mkapk.py', d / 'lib.so', d / 'a.apk', d / 'k.json', '--package', 'org.nx2a.test', *extra], capture_output=True, text=True, timeout=300)
        self.assertEqual(r.returncode, 0, r.stderr); return r.stdout, zipfile.ZipFile(self.enterContext(open(d / 'a.apk', 'rb')))

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix='nx2a_art_'); t = Path(cls.tmp); (t / 'lib.so').write_bytes(bytes(64)); cls.key = t / 'key.json'; cls.icon = t / 'icon.png'
        subprocess.run([sys.executable, REPO / 'engine/android/apk/mkapk.py', t / 'lib.so', t / 'a.apk', cls.key], check=True, capture_output=True, timeout=300)
        cls.icon.write_bytes(launch_art.write_png((256, 256, bytearray([200, 40, 40, 255] * 256 * 256))))

    @classmethod
    def tearDownClass(cls): shutil.rmtree(cls.tmp, ignore_errors=True)

    def refs(self, z):   # (type, entry) -> the value of its last configuration, from resources.arsc; the manifest's icon and theme must be among them
        t = z.read('resources.arsc'); names = [f for f in z.namelist() if f.startswith('res/')]; out = {}
        at = 12 + struct.unpack_from('<I', t, 16)[0]; end = at + struct.unpack_from('<I', t, at + 4)[0]; at += 288
        while at < end:
            kind, head, size = struct.unpack_from('<HHI', t, at)
            if kind == 0x0201:
                n = struct.unpack_from('<I', t, at + 12)[0]; start = struct.unpack_from('<I', t, at + 16)[0]
                for i in range(n): e = at + start + struct.unpack_from('<I', t, at + head + 4 * i)[0]; out[t[at + 8], i] = struct.unpack_from('<I', t, e + 12)[0] if not struct.unpack_from('<H', t, e + 2)[0] & 1 else 'style'
            at += size
        self.assertEqual(at, end); self.assertEqual(struct.unpack_from('<I', t, 4)[0], len(t)); return out, names

    def test_no_change_of_configuration_restarts_the_app(self):   # a controller, a fold, dark mode: a restart ends the game (mkapk.py CONFIG_CHANGES)
        man = self.build()[1].read('AndroidManifest.xml'); self.assertIn(struct.pack('<HBBI', 8, 0, 0x11, 0xd800ffff), man)

    def test_icon_theme_and_launch_picture(self):
        for args in ((), ('--icon', self.icon)):
            with self.subTest(args=args):
                said, z = self.build(*args); self.assertNotIn('[RED]', said); refs, names = self.refs(z)
                self.assertEqual(refs, {(1, 0): 0, (1, 1): 1, (2, 0): 2, (3, 0): 'style'}); self.assertEqual(len(names), 3)
                man = z.read('AndroidManifest.xml'); self.assertIn(struct.pack('<HBBI', 8, 0, 1, 0x7f020000), man); self.assertIn(struct.pack('<HBBI', 8, 0, 1, 0x7f030000), man)
                b = z.read('assets/launch.bin'); w = struct.unpack_from('<4H', b, 4); self.assertEqual((b[:4], len(b)), (b'NXL1', 12 + 4 * (w[0] * w[1] + w[2] * w[3])))

    def test_an_unreadable_icon_is_said_and_replaced(self):
        bad = Path(self.tmp) / 'bad.png'; bad.write_bytes(b'\xff\xd8\xff'); said, z = self.build('--icon', bad)
        self.assertIn('[RED]', said); self.assertIn('assets/launch.bin', z.namelist())


@unittest.skipUnless(shutil.which('c++') and sys.platform != 'win32', 'needs a C++ compiler')
class Layer(unittest.TestCase):
    def test_shown_from_the_window_to_the_first_frames(self):
        with tempfile.TemporaryDirectory() as t:
            t = Path(t); (t / 'android').mkdir()
            for h in ('asset_manager', 'hardware_buffer', 'native_window', 'surface_control'): (t / f'android/{h}.h').write_text(FAKE_NDK if h == 'native_window' else '#include <android/native_window.h>\n', encoding='utf-8')
            (t / 'h.cpp').write_text(HARNESS, encoding='utf-8'); art = launch_art.pictures(None, 'org.nx2a.test'); (t / 'launch.bin').write_bytes(launch_art.launch_bin(art[1], art[0]))
            for flags, frames in (([], 3), (['-DDM_GUEST_VULKAN=1'], 1)):
                r = subprocess.run(['c++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread', *flags, '-I', t, '-I', REPO / 'engine/android', t / 'h.cpp', '-o', t / 'h'], capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, r.stderr)
                r = subprocess.run([t / 'h', t / 'launch.bin', str(frames)], capture_output=True, text=True, timeout=60)
                self.assertEqual(r.returncode, 0, r.stderr); self.assertEqual(len(re.findall(r'the launch picture is up', r.stderr)), 3)   # one for each window


if __name__ == '__main__': unittest.main()
