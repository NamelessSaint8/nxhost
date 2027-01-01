# The pause menu under a 32-bit game (gfx_vk_present.c vk_present_hold): the guest's thread stays in it while the menu is open, does the redraws, and leaves when it closes.
import shutil, subprocess, sys, tempfile, unittest
from pathlib import Path

SOURCE = Path(__file__).resolve().parent.parent / 'engine/android/gfx_vk_present.c'
HARNESS = r'''
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
typedef struct { int id; } vkimg_t;
extern struct { vkimg_t *im; int crop[4], has_crop; uint64_t n; double period; } g_pq[4];   // only its type is read: a static one is a warning in clang
static pthread_mutex_t g_present_mu = PTHREAD_MUTEX_INITIALIZER, g_pq_mu = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_pq_cv = PTHREAD_COND_INITIALIZER;
static _Atomic int g_redraw, menu, window = 1, drawn, inside, out;
static int swap_make(void) { return atomic_load(&window); }
static void present_window(vkimg_t *im, const int *crop, double period, uint64_t ticket) { assert(im->id == 7 && crop && crop[2] == 1280 && period < 0 && !ticket && atomic_load(&inside) == 1); atomic_fetch_add(&drawn, 1); }
void nvn_replay_drain(void) {}
void dm_gfx_enter(void) { atomic_fetch_add(&inside, 1); }
void dm_gfx_leave(void) { atomic_fetch_sub(&inside, 1); }
static void redraw(void) { atomic_store(&g_redraw, 1); pthread_mutex_lock(&g_pq_mu); pthread_cond_broadcast(&g_pq_cv); pthread_mutex_unlock(&g_pq_mu); }
static int held(void) { return atomic_load(&menu); }
@SECTION@
static void *guest(void *a) { (void)a; vk_present_hold(held); atomic_store(&out, 1); return NULL; }
static void until(_Atomic int *v, int n) { for (int i = 0; atomic_load(v) != n; i++) { assert(i < 5000); usleep(1000); } }
int main(void) {
    vkimg_t im = {7}; pthread_t t;
    atomic_store(&menu, 1); vk_present_hold(held);             // a present without a picture holds nothing
    g_held_pic.im = &im; g_held_pic.has_crop = 1; g_held_pic.crop[2] = 1280;
    atomic_store(&menu, 0); vk_present_hold(held); assert(!atomic_load(&drawn));   // no menu: straight on
    atomic_store(&menu, 1); redraw(); pthread_create(&t, NULL, guest, NULL);        // as menu_open does it
    until(&drawn, 1); redraw(); until(&drawn, 2);                                   // the selection moved
    atomic_store(&window, 0); redraw(); usleep(20000); assert(atomic_load(&drawn) == 2 && !atomic_load(&out));   // no window: nothing drawn, still held
    atomic_store(&window, 1); redraw(); until(&drawn, 3); usleep(20000); assert(atomic_load(&drawn) == 3 && !atomic_load(&out) && !atomic_load(&inside));   // it sleeps outside the gate dm_gfx_suspend waits on
    atomic_store(&menu, 0); redraw(); until(&out, 1); pthread_join(t, NULL); assert(atomic_load(&drawn) == 3);   // closed: the game's next frame clears the panel
    return 0;
}
'''


@unittest.skipUnless(shutil.which('cc') and sys.platform != 'win32', 'needs a C compiler')
class Hold(unittest.TestCase):
    def test_held_until_the_menu_closes(self):
        s = SOURCE.read_text(encoding='utf-8'); a = s.index('static typeof(g_pq[0]) g_held_pic;'); section = s[a:s.index('#endif', a)]
        with tempfile.TemporaryDirectory() as t:
            src, exe = Path(t) / 'h.c', Path(t) / 'h'; src.write_text(HARNESS.replace('@SECTION@', section), encoding='utf-8')
            r = subprocess.run(['cc', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-pthread', src, '-o', exe], capture_output=True, text=True); self.assertEqual(r.returncode, 0, r.stderr)
            r = subprocess.run([exe], capture_output=True, text=True, timeout=60); self.assertEqual(r.returncode, 0, r.stderr)


if __name__ == '__main__': unittest.main()
