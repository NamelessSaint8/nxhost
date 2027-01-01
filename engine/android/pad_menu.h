// Android port: how a controller opens the pause menu and moves in it (front_android.c). Only decisions, no state and no Android types, so
// tests/test_pad_menu.py can run it on any machine.
#pragma once
#include <math.h>
#include <stdint.h>
#include "dm_input.h"
// − and + held together open the menu. With a controller attached the on-screen menu button is not drawn, and a pad's Mode key is no sure way in: some pads
// have none, some send a code Android does not map, and some devices keep it for themselves. Every pad has these two. held: the buttons already down on that
// controller; bit: the one going down now
static inline int pad_menu_chord(uint64_t held, uint64_t bit) {
    const uint64_t both = DM_BTN_PLUS | DM_BTN_MINUS;
    return (bit & both) && ((held | bit) & both) == both;
}
// The directions newly entered (DM_BTN_ bits) from the d-pad's hat (hx, hy) and the left stick (sx, sy), Android's signs: y grows downward. dir keeps the last
// ones (-1, 0, 1). The stick counts on its longer axis only, takes 0.6 to enter a direction and 0.4 to leave it, so a thumb resting at an edge steps once
static inline int pad_menu_axis(float hat, float stick, int was) {
    if (hat < -0.5f || hat > 0.5f) return hat < 0 ? -1 : 1;
    float edge = was ? 0.4f : 0.6f;
    return stick < -edge ? -1 : stick > edge ? 1 : 0;
}
static inline uint64_t pad_menu_step(float hx, float hy, float sx, float sy, int dir[2]) {
    float ax = fabsf(sx), ay = fabsf(sy);
    int vertical = dir[1] ? ay * 2 > ax : dir[0] ? ay > ax * 2 : ay > ax;
    int x = pad_menu_axis(hx, vertical ? 0 : sx, dir[0]), y = pad_menu_axis(hy, vertical ? sy : 0, dir[1]);
    uint64_t bits = (x && x != dir[0] ? x < 0 ? DM_BTN_LEFT : DM_BTN_RIGHT : 0) | (y && y != dir[1] ? y < 0 ? DM_BTN_UP : DM_BTN_DOWN : 0);
    dir[0] = x; dir[1] = y;
    return bits;
}
