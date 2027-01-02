// Android port: how a controller opens the pause menu and moves in it, whose controller it is, and the language to start in (front_android.c). Only decisions, no state and no Android types, so
// tests/test_pad_menu.py can run it on any machine.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "dm_input.h"
// − and + held together open the menu. With a controller attached the on-screen menu button is not drawn, and a pad's Mode key is no sure way in: some pads
// have none, some send a code Android does not map, and some devices keep it for themselves. Every pad has these two. held: the buttons already down on that
// controller; bit: the one going down now
static inline int pad_menu_chord(uint64_t held, uint64_t bit) {
    const uint64_t both = DM_BTN_PLUS | DM_BTN_MINUS;
    return (bit & both) && ((held | bit) & both) == both;
}
// Which player (0..DM_PLAYERS-1) the input device `dev` plays. own: each player's device, `none` for a free place; pads: bit p = player p + 1's is a controller.
// Places go by the first key pressed, not by the order of connecting: some devices list a gamepad nobody holds. Everything that is no controller (a keyboard, adb's
// input command) is player 1, and a controller takes player 1's place from such a device
static inline int pad_player(const int32_t own[DM_PLAYERS], uint32_t pads, int32_t dev, int is_pad, int32_t none) {
    for (int p = 0; p < DM_PLAYERS; p++) if (own[p] == dev) return p;
    if (!is_pad || !(pads & 1)) return 0;
    for (int p = 1; p < DM_PLAYERS; p++) if (own[p] == none) return p;
    return DM_PLAYERS - 1;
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
// The Switch's code for the device's language (lang, country: two letters each) when the game has it: list is the data pack's DM_LANGS, codes separated by commas. 0: none,
// the language the port was made with stays
static inline int pick_language(const char *list, const char *lang, const char *country, char *out, size_t cap) {
    const char *want = !strcmp(lang, "zh") ? !strcmp(country, "TW") || !strcmp(country, "HK") || !strcmp(country, "MO") ? "zh-Hant" : "zh-Hans"
                     : !strcmp(lang, "es") && strcmp(country, "ES") ? "es-419" : NULL;
    size_t best = 0, bn = 0; int rank = 0;
    for (size_t i = 0; list[i];) {
        size_t n = strcspn(list + i, ",");
        int r = want && strlen(want) == n && !strncmp(list + i, want, n) ? 3
              : n == 5 && !strncmp(list + i, lang, 2) && list[i + 2] == '-' && !strncmp(list + i + 3, country, 2) ? 3
              : strncmp(list + i, lang, 2) || (n > 2 && list[i + 2] != '-') || !strcmp(lang, "zh") ? 0 : n == 2 ? 2 : 1;   // zh-Hans is no stand-in for zh-Hant
        if (r > rank) { rank = r; best = i; bn = n; }
        i += n + (list[i + n] == ',');
    }
    if (!rank || bn >= cap) return 0;
    memcpy(out, list + best, bn); out[bn] = 0;
    return 1;
}
