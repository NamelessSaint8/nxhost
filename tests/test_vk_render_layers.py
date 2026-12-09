"""Exercise the Vulkan replay's layer count with synthetic attachment views."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


EXEC = Path(__file__).resolve().parents[1] / 'nxnative/dm/android/gfx_vk_exec.c'


class RenderLayers(unittest.TestCase):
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
