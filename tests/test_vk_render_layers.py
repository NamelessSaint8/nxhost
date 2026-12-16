"""Exercise the Vulkan replay's layer count with synthetic attachment views."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


EXEC = Path(__file__).resolve().parents[1] / 'nxnative/dm/android/gfx_vk_exec.c'


class RenderLayers(unittest.TestCase):
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_scissor_probe_keeps_a_centered_nonempty_subset(self):
        source = EXEC.read_text()
        start = source.index('static VkRect2D probe_scissor(')
        end = source.index('static void set_dynamic(', start)
        code = r'''
#include <assert.h>
#include <stdint.h>
typedef struct { int32_t x, y; } VkOffset2D;
typedef struct { uint32_t width, height; } VkExtent2D;
typedef struct { VkOffset2D offset; VkExtent2D extent; } VkRect2D;
''' + source[start:end] + r'''
int main(void) {
    VkRect2D original = {{12, 20}, {896, 496}};
    VkRect2D half = probe_scissor(original, 2);
    assert(half.offset.x == 236 && half.offset.y == 144);
    assert(half.extent.width == 448 && half.extent.height == 248);
    VkRect2D quarter = probe_scissor(original, 4);
    assert(quarter.offset.x == 348 && quarter.offset.y == 206);
    assert(quarter.extent.width == 224 && quarter.extent.height == 124);
    VkRect2D narrow = probe_scissor((VkRect2D){{0, 4}, {1, 7}}, 8);
    assert(narrow.offset.x == 0 && narrow.offset.y == 7);
    assert(narrow.extent.width == 1 && narrow.extent.height == 1);
    VkRect2D empty = probe_scissor((VkRect2D){{5, 7}, {0, 11}}, 2);
    assert(empty.offset.x == 5 && empty.offset.y == 7 && empty.extent.height == 11);
}
'''
        with tempfile.TemporaryDirectory(prefix='vk-scissor-probe-') as temp:
            c_file = Path(temp) / 'scissor.c'
            binary = Path(temp) / 'scissor'
            c_file.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(c_file), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_depth_render_area_covers_scissors_without_changing_frame_extent(self):
        source = EXEC.read_text()
        start = source.index('static int rect_contains(')
        stop = source.index('// NVN can draw colour', start)
        code = r'''
#include <assert.h>
#include <stdint.h>
typedef struct { int32_t x, y; } VkOffset2D;
typedef struct { uint32_t width, height; } VkExtent2D;
typedef struct { VkOffset2D offset; VkExtent2D extent; } VkRect2D;
''' + source[start:stop] + r'''
int main(void) {
    const VkExtent2D frame = {2048, 2048}, tile = {32, 32};
    VkRect2D clip = {{0, 369}, {1340, 1679}};
    VkRect2D crop = depth_render_area(frame, clip, tile);
    assert(crop.offset.x == 0 && crop.offset.y == 352);
    assert(crop.extent.width == 1344 && crop.extent.height == 1696);
    assert(rect_contains(crop, clip));
    assert(!rect_contains(crop, (VkRect2D){{0, 360}, {1345, 1688}}));
    assert(!rect_contains(crop, (VkRect2D){{0, 351}, {1340, 1697}}));
    assert(rect_contains(crop, (VkRect2D){{1700, 0}, {0, 10}}));
    VkRect2D edge = depth_render_area((VkExtent2D){100, 84}, (VkRect2D){{70, 80},{30, 4}}, tile);
    assert(edge.offset.x == 64 && edge.offset.y == 64 && edge.extent.width == 36 && edge.extent.height == 20);
    VkRect2D invalid = depth_render_area(frame, (VkRect2D){{-2, 0}, {10, 10}}, tile);
    assert(invalid.offset.x == 0 && invalid.offset.y == 0 && invalid.extent.width == frame.width);
    VkRect2D empty = depth_render_area(frame, (VkRect2D){{3, 4}, {0, 0}}, tile);
    assert(empty.extent.width == frame.width && empty.extent.height == frame.height);
}
'''
        with tempfile.TemporaryDirectory(prefix='vk-depth-render-area-') as temp:
            c_file = Path(temp) / 'area.c'
            binary = Path(temp) / 'area'
            c_file.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(c_file), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_layered_pass_is_limited_to_layers_shared_by_bound_views(self):
        source = EXEC.read_text()
        start = source.index('    uint32_t layers = have', source.index('static int begin_pass_for_clear('))
        end = source.index('    P_da = da;', start)
        # Compile the production calculation without a Vulkan device. The
        # rendering setup passes it to both the classic and dynamic paths.
        self.assertRegex(source[end:], r'P_ri\s*=\s*\(VkRenderingInfo\)\{[^;]*,\s*layers\s*,\s*0\s*,')
        self.assertRegex(source, r'\bfk\.layers\s*=\s*P_ri\.layerCount\b')
        self.assertRegex(source, r'vkCmdBeginRendering\(vk_cmd\(\),\s*&P_ri\)')
        code = r'''
#include <assert.h>
#include <stdint.h>

static struct { struct { struct { uint32_t maxFramebufferLayers; } limits; } props; } V;
static struct { void *im; uint32_t layers; } P_att[9];

static uint32_t layer_count(int have) {
''' + source[start:end] + r'''
    return layers;
}

int main(void) {
    V.props.limits.maxFramebufferLayers = 256;
    assert(layer_count(0) == 1);

    /* One volume view exposing 32 depth slices, with an empty color slot. */
    P_att[0].im = &P_att[0];
    P_att[0].layers = 32;
    P_att[1].layers = 1;
    assert(layer_count(1) == 32);

    P_att[2].im = &P_att[2];
    P_att[2].layers = 8;
    assert(layer_count(1) == 8);
    P_att[8].im = &P_att[8];
    P_att[8].layers = 4;
    assert(layer_count(1) == 4);

    P_att[0].im = P_att[2].im = 0;
    assert(layer_count(1) == 4);
    V.props.limits.maxFramebufferLayers = 2;
    assert(layer_count(1) == 2);
    P_att[8].layers = 1;
    assert(layer_count(1) == 1);
}
'''
        with tempfile.TemporaryDirectory(prefix='vk-render-layers-') as temp:
            c_file = Path(temp) / 'layers.c'
            binary = Path(temp) / 'layers'
            c_file.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(c_file),
                            '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
