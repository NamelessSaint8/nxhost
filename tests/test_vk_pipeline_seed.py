"""Compile the runtime recipe reader and exercise updates to its learned and shipped files."""
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest


DM = Path(__file__).resolve().parents[1] / 'nxnative/dm'
BUILD = '0123456789abcdef' * 2
HEADER = struct.pack('<4sI', b'PPE3', 1016)


def recipe(tag):
    # Same shader keys, different fixed-function state.
    return bytes(24) + bytes([tag]) + bytes(991)


@unittest.skipIf(os.name == 'nt', 'the recipe harness requires POSIX open flags and umask')
@unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
class VulkanPipelineSeed(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temp.cleanup)
        source = Path(cls.temp.name) / 'reader.c'
        cls.exe = source.with_suffix('')
        source.write_text(r'''
#include <errno.h>
#include <stdio.h>
#include <unistd.h>
#include "nvn_hmap.h"
#include <CommonCrypto/CommonDigest.h>
typedef struct { unsigned char bytes[1016]; unsigned char tess[72]; } pkey;
#define PIPE_MAGIC 0x33455050u
#define PIPE_RECORD_SIZE 1016
#define VKLOG(...) do {} while (0)
static const char *dm_main_build(void) { return "0123456789abcdef0123456789abcdef"; }
#include "gfx_vk_recipes.inc"
int main(int argc, char **argv) {
    pkey *keys = NULL;
    size_t n = 0;
    FILE *f = open_learned_recipes(argv[1], &keys, &n);
    if (!f) return 1;
    size_t prefix = prepend_profile_recipes(&keys, &n);
    printf("%zu", prefix);
    for (size_t i = 0; i < n; i++) {
        for (size_t j = 0; j < sizeof keys[i].tess; j++) if (keys[i].tess[j]) return 3;
        printf(" %u", keys[i].bytes[24]);
    }
    free(keys);
    // Model a different pipeline first drawn after prewarming.
    pkey draw = {0};
    draw.bytes[24] = 42;
    if (fwrite(&draw, PIPE_RECORD_SIZE, 1, f) != 1) return 2;
    return fclose(f) != 0;
}
''')
        subprocess.run(['cc', '-std=gnu11', '-O2', '-I', str(DM / 'android'),
                        '-I', str(DM / 'gfx/nvn'), '-I', str(DM / 'android/compat/include'),
                        str(source), str(DM / 'android/compat/sha256.c'), '-o', str(cls.exe)], check=True)

    def run_reader(self, directory, seed, *, build=BUILD, digest=None, umask=-1):
        path = directory / 'seed.ppe'
        path.write_bytes(seed)
        env = dict(os.environ, DM_VK_PIPE_SEED=str(path), DM_VK_PIPE_SEED_BUILD=build,
                   DM_VK_PIPE_SEED_SHA256=digest or hashlib.sha256(seed).hexdigest())
        result = subprocess.check_output([str(self.exe), str(directory / 'learned.bin')], env=env, text=True, umask=umask)
        self.assertEqual(path.read_bytes(), seed)
        return [int(value) for value in result.split()]

    def test_clean_install_and_update_preserve_learned_state(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            seed = HEADER + recipe(2) + recipe(3) + recipe(2)
            self.assertEqual(self.run_reader(folder, seed), [2, 2, 3])
            learned = folder / 'learned.bin'
            self.assertEqual(learned.read_bytes(), HEADER + recipe(42))
            # A previously learned state also appears in the profile; a torn
            # trailing write and an old duplicate are repaired independently.
            learned.write_bytes(HEADER + recipe(4) + recipe(2) + recipe(4) + b'x')
            self.assertEqual(self.run_reader(folder, seed), [2, 2, 3, 4])
            self.assertEqual(learned.read_bytes(), HEADER + recipe(4) + recipe(2) + recipe(42))

    def test_bad_seeds_do_not_hide_learning(self):
        data = HEADER + recipe(1)
        for label, seed, options in [('different build', data, {'build': 'a' * 32}),
                                     ('different digest', data, {'digest': '0' * 64}),
                                     ('torn tail', data + b'x', {}),
                                     ('different ABI', b'PPE2' + data[4:], {}),
                                     ('empty', HEADER, {}),
                                     ('oversized', HEADER + recipe(1) * 257, {})]:
            with self.subTest(label), tempfile.TemporaryDirectory() as tmp:
                folder = Path(tmp)
                learned = folder / 'learned.bin'
                learned.write_bytes(HEADER + recipe(7))
                self.assertEqual(self.run_reader(folder, seed, **options), [0, 7])
                self.assertEqual(learned.read_bytes(), HEADER + recipe(7) + recipe(42))

    def test_new_and_recovered_cache_permissions(self):
        for mask in (0o007, 0o027, 0o077):
            with self.subTest(mask=mask), tempfile.TemporaryDirectory() as tmp:
                directory = Path(tmp)
                cache = directory / 'learned.bin'
                self.run_reader(directory, HEADER, umask=mask)
                self.assertEqual(cache.stat().st_mode & 0o777, 0o666 & ~mask)
                with cache.open('ab') as f:
                    f.write(b'x')  # force atomic repair
                self.run_reader(directory, HEADER, umask=mask)
                self.assertEqual(cache.stat().st_mode & 0o777, 0o666 & ~mask)
