"""Exercise byte-compatible DMSV v1 writing and lookups past 4 GiB."""
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ANDROID = Path(__file__).resolve().parents[1] / 'engine/android'
sys.path.insert(0, str(ANDROID.parents[1] / 'porttools/android'))
import shader_vk as shader

SPV = b'shader blob' + bytes(9)
REFLECTION = b'reflection' + bytes(10)
ENTRIES = [(0x24, 0, SPV, REFLECTION, 0), (0x87, 1, SPV, REFLECTION, 32)]


class ShaderBundles(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def test_small_bundle_is_byte_compatible(self):
        path = self.root / 'small.dmsv'
        size = shader.write_bundle(path, ENTRIES)
        expected = (struct.pack('<4sII', b'DMSV', 1, 2) +
                    struct.pack('<Q6I', 0x24, 0, 76, 20, 96, 20, 0) +
                    struct.pack('<Q6I', 0x87, 1, 116, 20, 136, 20, 32) +
                    (SPV + REFLECTION) * 2)
        self.assertEqual(path.read_bytes(), expected)
        self.assertEqual(size, len(expected))

    def test_v2_writer_widens_only_offsets(self):
        path = self.root / 'wide.dmsv'
        with patch.object(shader, 'DMSV_V1_LIMIT', 156):
            size = shader.write_bundle(path, ENTRIES)
        expected = (struct.pack('<4sII', b'DMSV', 2, 2) +
                    struct.pack('<QIQIQII', 0x24, 0, 92, 20, 112, 20, 0) +
                    struct.pack('<QIQIQII', 0x87, 1, 132, 20, 152, 20, 32) +
                    (SPV + REFLECTION) * 2)
        self.assertEqual(path.read_bytes(), expected)
        self.assertEqual(size, len(expected))

    def test_streaming_writer_takes_entries_in_any_order(self):
        path = self.root / 'streamed.dmsv'
        bundle = shader.BundleWriter(path)
        payloads = {key: (b'spv %x' % key, b'refl %x' % key) for key in (0x87, 0x24, 0x55)}
        for key, (spv, refl) in payloads.items(): bundle.add(key, 1, spv, refl, key & 3)
        size = bundle.close()
        data = path.read_bytes()
        self.assertEqual(size, len(data))
        self.assertEqual([p.name for p in self.root.iterdir()], ['streamed.dmsv'])   # the payload file is gone
        self.assertEqual(struct.unpack_from('<4sII', data), (b'DMSV', 1, 3))
        index = [shader.DMSV_ENTRY_V1.unpack_from(data, 12 + i * 32) for i in range(3)]
        self.assertEqual([e[0] for e in index], [0x24, 0x55, 0x87])
        for key, stage, spv_off, spv_len, refl_off, refl_len, flags in index:
            self.assertEqual((data[spv_off:spv_off + spv_len], data[refl_off:refl_off + refl_len], stage, flags), (*payloads[key], 1, key & 3))

    def test_spv_files_keep_one_file_per_key(self):
        spvs = shader.SpvFiles(self.root)
        spvs['a'] = b'first'; spvs['a'] = b'second'; spvs['b'] = b'other'
        self.assertEqual((spvs['a'], list(spvs), 'a' in spvs, 'c' in spvs), (b'second', ['a', 'b'], True, False))
        self.assertEqual(sorted(p.name for p in self.root.iterdir()), ['a.cur.spv', 'b.cur.spv'])
        self.assertEqual(spvs.pop('a'), b'second')
        del spvs['b']
        self.assertEqual((len(spvs), list(self.root.iterdir())), (0, []))

    @unittest.skipUnless(sys.platform != 'win32' and shutil.which('cc'), 'a POSIX host C compiler is required')
    def test_runtime_lookup_in_both_versions(self):
        small = self.root / 'small.dmsv'
        shader.write_bundle(small, ENTRIES)
        sparse = self.root / 'sparse.dmsv'
        spv_offset = (1 << 32) + 16
        with sparse.open('wb') as f:
            f.write(struct.pack('<4sII', b'DMSV', 2, 4))
            f.write(struct.pack('<QIQIQII', 0x24, 0, 172, 20, 192, 20, 0))
            f.write(struct.pack('<QIQIQII', 0x87, 1, spv_offset, 20, spv_offset + 20, 20, 32))
            f.write(struct.pack('<QIQIQII', 0x99, 1, (1 << 64) - 1, 20, 192, 20, 0))
            f.write(struct.pack('<QIQIQII', 0xa0, 1, spv_offset, 20, spv_offset + 21, 20, 0))
            f.write(SPV + REFLECTION)
            f.seek(spv_offset)
            f.write(SPV + REFLECTION)
        malformed = self.root / 'truncated.dmsv'
        malformed.write_bytes(struct.pack('<4sII', b'DMSV', 2, 2))

        source = (ANDROID / 'gfx_vk_shader.c').read_text()

        def function(signature):
            start = source.index(signature)
            return source[start:source.index('\n}', start) + 2]

        code = r'''
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#define VKLOG(...) ((void)0)
'''
        code += source[source.index('typedef struct __attribute__((packed))'):source.index('void vk_shader_atlas_info')]
        code += '\n'.join(function(signature) for signature in (
            'void vk_shaders_open', 'static int bundle_find', 'static int bundle_read_at')) + r'''
int main(int argc, char **argv) {
    assert(argc == 3);
    vk_shaders_open(argv[1]);
    assert(g_bundle_payload_fd == -1);
    bent entry;
    if (argv[2][0] == 'i') {
        assert(!g_bundle && !bundle_find(0x24, &entry));
        return 0;
    }
    assert(bundle_find(0x24, &entry) && entry.stage == 0 && entry.pad == 0);
    assert(bundle_find(0x87, &entry) && entry.stage == 1 && entry.pad == 32);
    assert((entry.spv_off >> 32) == (uint64_t)(argv[2][0] == 'w'));
    assert(!memcmp(g_bundle + entry.spv_off, "shader blob", 11));
    assert(!memcmp(g_bundle + entry.refl_off, "reflection", 10));
    int fd = open(argv[1], O_RDONLY);
    char payload[20];
    assert(fd >= 0 && bundle_read_at(fd, entry.spv_off, payload, sizeof payload));
    assert(!memcmp(payload, "shader blob", 11));
    assert(bundle_read_at(fd, entry.refl_off, payload, sizeof payload));
    assert(!memcmp(payload, "reflection", 10));
    assert(!bundle_read_at(fd, entry.refl_off + 1, payload, sizeof payload));
    close(fd);
    assert(!bundle_find(0x50, &entry) && !bundle_find(0x99, &entry) && !bundle_find(0xa0, &entry));
    return 0;
}
'''
        cfile, binary = self.root / 'reader.c', self.root / 'reader'
        cfile.write_text(code)
        subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(cfile), '-o', str(binary)], check=True)
        for path, format_name in ((small, 'small'), (sparse, 'wide'), (malformed, 'invalid')):
            subprocess.run([binary, path, format_name], check=True)


if __name__ == '__main__':
    unittest.main()
