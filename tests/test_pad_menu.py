# engine/android/pad_menu.h: how a controller opens the pause menu and moves in it. The header is compiled as it is.
import shutil, subprocess, sys, tempfile, unittest
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
HARNESS = r'''
#include <assert.h>
#include "pad_menu.h"
#define STEP(hx, hy, sx, sy) pad_menu_step(hx, hy, sx, sy, d)
int main(void) {
    // − and + open the menu in either order, with other buttons held too; one alone, or a third button pressed while both are held, does not
    assert(pad_menu_chord(DM_BTN_MINUS, DM_BTN_PLUS) && pad_menu_chord(DM_BTN_PLUS | DM_BTN_A, DM_BTN_MINUS));
    assert(!pad_menu_chord(0, DM_BTN_PLUS) && !pad_menu_chord(DM_BTN_L | DM_BTN_R, DM_BTN_MINUS));
    assert(!pad_menu_chord(DM_BTN_PLUS | DM_BTN_MINUS, DM_BTN_A));
    int d[2] = {0, 0};
    // the hat: one step for a press, none while it is held, one for each axis of a diagonal
    assert(STEP(0, -1, 0, 0) == DM_BTN_UP && STEP(0, -1, 0, 0) == 0 && STEP(0, 0, 0, 0) == 0 && STEP(0, 1, 0, 0) == DM_BTN_DOWN && STEP(0, 0, 0, 0) == 0);
    assert(STEP(1, 1, 0, 0) == (DM_BTN_RIGHT | DM_BTN_DOWN) && STEP(0, 0, 0, 0) == 0);
    // the stick: 0.6 enters, a tremble around it does not step again, under 0.4 leaves
    assert(STEP(0, 0, 0, 0.55f) == 0 && STEP(0, 0, 0, 0.65f) == DM_BTN_DOWN && STEP(0, 0, 0, 0.5f) == 0 && STEP(0, 0, 0, 0.65f) == 0);
    assert(STEP(0, 0, 0, 0.3f) == 0 && STEP(0, 0, 0, 0.7f) == DM_BTN_DOWN);
    // straight from one side to the other is a new step; a push down that drifts sideways stays a push down
    assert(STEP(0, 0, 0, -1) == DM_BTN_UP && STEP(0, 0, 0, 0) == 0);
    assert(STEP(0, 0, 0.3f, 0.8f) == DM_BTN_DOWN && STEP(0, 0, 0.75f, 0.7f) == 0 && STEP(0, 0, 0, 0) == 0);
    assert(STEP(0, 0, -0.9f, 0.2f) == DM_BTN_LEFT && STEP(0, 0, -0.9f, 0.8f) == 0 && STEP(0, 0, 0, 0) == 0);
    // the hat wins over a stick at rest or drifting
    assert(STEP(-1, 0, 0.1f, -0.1f) == DM_BTN_LEFT);
    return 0;
}
'''


@unittest.skipUnless(shutil.which('cc') and sys.platform != 'win32', 'needs a C compiler')
class PadMenu(unittest.TestCase):
    def test_chord_and_directions(self):
        with tempfile.TemporaryDirectory() as t:
            src, exe = Path(t) / 'h.c', Path(t) / 'h'; src.write_text(HARNESS, encoding='utf-8')
            r = subprocess.run(['cc', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-I', REPO / 'engine/android', '-I', REPO / 'engine/host', src, '-o', exe, '-lm'], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            r = subprocess.run([exe], capture_output=True, text=True, timeout=30); self.assertEqual(r.returncode, 0, r.stderr)


if __name__ == '__main__': unittest.main()
