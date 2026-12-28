// The compact shadow pool evaluates a handle tape once per word of a storage buffer, plus the robust-access zero. A tape whose only load is that
// word gives the same handles for the same word, so each distinct word needs one evaluation: OoT's forest read ~49,000 words a draw, nearly all
// repeats. The list is exact or not used: past SHADOW_DISTINCT distinct words the caller evaluates every word. Plain C: tests compile it alone.
#include <stdint.h>
#include <string.h>
enum { SHADOW_DISTINCT = 4096, SHADOW_SEEN = 2 * SHADOW_DISTINCT };
// 1 when no load of the tape (gfx_vk_texture_expr_eval.inc: op 1001) reads anything but the parameter (kind 0)
static int shadow_parameter_only(const uint8_t *tape, size_t bytes) {
    uint32_t header[4];
    if (bytes < sizeof header) return 0;
    memcpy(header, tape, sizeof header);
    if (header[0] != 0x31505845u || !header[1] || header[1] > 512 || bytes != sizeof header + (size_t)header[1] * 24) return 0;
    for (uint32_t i = 0; i < header[1]; i++) {
        uint32_t node[2]; memcpy(node, tape + sizeof header + (size_t)i * 24, sizeof node);
        if (node[0] == 1001 && node[1]) return 0;
    }
    return 1;
}
// The distinct values of data[0..words) followed by the zero, in first-seen order, into out; SIZE_MAX when there are more than SHADOW_DISTINCT
static size_t shadow_distinct(const uint32_t *data, size_t words, uint32_t out[SHADOW_DISTINCT]) {
    static uint32_t value[SHADOW_SEEN], epoch[SHADOW_SEEN], now;
    if (!++now) { memset(epoch, 0, sizeof epoch); now = 1; }
    size_t n = 0; uint32_t previous = 0;
    for (size_t i = 0; i <= words; i++) {
        uint32_t w = i < words ? data[i] : 0;
        if (i && w == previous) continue;   // runs of one word are the common case
        previous = w;
        uint32_t h = w; h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15;
        unsigned k = h & (SHADOW_SEEN - 1);
        while (epoch[k] == now && value[k] != w) k = (k + 1) & (SHADOW_SEEN - 1);   // at most half full: always ends
        if (epoch[k] == now) continue;
        if (n == SHADOW_DISTINCT) return SIZE_MAX;
        epoch[k] = now; value[k] = w; out[n++] = w;
    }
    return n;
}
