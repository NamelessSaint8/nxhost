"""Capture diagnostics reject incomplete raw accesses and preserve read timing."""
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'probes'))
import raw_memory_guard


@unittest.skipUnless(all(shutil.which(t) for t in ('glslangValidator', 'spirv-val')),
                     'requires glslangValidator and spirv-val')
class RawGuard(unittest.TestCase):
    def compile(self, folder, body, extra=''):
        source = ('#version 460\n#extension GL_EXT_buffer_reference2 : require\n'
                  '#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require\n'
                  'layout(local_size_x=32) in;\n'
                  'layout(buffer_reference,buffer_reference_align=4) buffer Word { uint value; };\n'
                  'layout(binding=0) buffer Input { uint64_t address; } data;\n'
                  + extra + '\nvoid main(){Word word=Word(data.address);' + body + '}\n')
        path = folder / 'test.comp'
        path.write_text(source)
        target = folder / 'test.spv'
        subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', str(path),
                        '-o', str(target)], check=True, capture_output=True)
        return target.read_bytes()

    def test_physical_load_and_store_validate_with_guard(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            binary = self.compile(folder, 'word.value=word.value+17u;')
            guarded, sites = raw_memory_guard.guard(binary)
            self.assertEqual(sites, 2)
            target = folder / 'guarded.spv'
            target.write_bytes(guarded)
            subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(target)], check=True)
            with self.assertRaisesRegex(ValueError, 'binding 30'):
                raw_memory_guard.guard(guarded)

    def test_unrecognized_raw_module_is_unchanged_by_lookup_cache(self):
        import gmem_cache_spv
        with tempfile.TemporaryDirectory() as directory:
            binary=self.compile(Path(directory),'word.value=word.value+17u;')
            self.assertEqual(gmem_cache_spv.cache_lookup(binary),(binary,0))

    def test_lookup_cache_validates_and_respects_map_and_mixed_eligibility(self):
        import gmem_cache_spv
        import make_lookup_cache_proof
        with tempfile.TemporaryDirectory() as directory:
            folder=Path(directory)
            make_lookup_cache_proof.build(folder)
            binary=(folder/'baseline.spv').read_bytes()
            cached,count=gmem_cache_spv.cache_lookup(binary,0)
            self.assertEqual(count,1)
            self.assertEqual(cached,(folder/'cached.spv').read_bytes())
            self.assertEqual(gmem_cache_spv.cache_lookup(cached,0),(cached,0))
            self.assertEqual(gmem_cache_spv.cache_lookup(binary,9),(binary,0))
            self.assertEqual(gmem_cache_spv.cache_lookup(binary,0,require_mixed=True),(binary,0))

    def test_readonly_lookup_cache_accepts_wide_fragment_stage(self):
        import gmem_cache_spv
        import make_lookup_cache_proof
        with tempfile.TemporaryDirectory() as directory:
            folder=Path(directory)
            make_lookup_cache_proof.build(folder,13)
            source=(folder/'proof.comp').read_text().replace(
                'layout(local_size_x=32) in;', 'layout(origin_upper_left) in vec4 gl_FragCoord;').replace(
                'uint lane=gl_LocalInvocationIndex;', 'uint lane=uint(gl_FragCoord.x)&31u;')
            path=folder/'proof.frag';path.write_text(source)
            target=folder/'fragment.spv'
            subprocess.run(['glslangValidator','-V','--target-env','vulkan1.2',str(path),'-o',str(target)],
                           check=True,capture_output=True)
            original=target.read_bytes()
            cached,count=gmem_cache_spv.cache_lookup(original,0,map_log2=13)
            self.assertEqual(count,1)
            target.write_bytes(cached)
            subprocess.run(['spirv-val','--target-env','vulkan1.2',str(target)],check=True,capture_output=True)
            self.assertEqual(gmem_cache_spv.cache_lookup(original,0,require_mixed=True,map_log2=13),(original,0))

    def test_lookup_cache_accepts_a_branching_search_only_when_it_is_closed(self):
        # glslang gives a native mesh program's helper short-circuit compares (Ocarina of Time: all 27 mesh shaders).
        import gmem_cache_spv
        import make_lookup_cache_proof
        with tempfile.TemporaryDirectory() as directory:
            folder=Path(directory)
            make_lookup_cache_proof.build(folder,13,short_circuit=True)
            binary=(folder/'baseline.spv').read_bytes()
            cached,count=gmem_cache_spv.cache_lookup(binary,0,map_log2=13)
            self.assertEqual(count,1)
            self.assertEqual(cached,(folder/'cached.spv').read_bytes())
            subprocess.run(['spirv-val','--target-env','vulkan1.2',str(folder/'cached.spv')],check=True,capture_output=True)
            self.assertEqual(gmem_cache_spv.cache_lookup(cached,0,map_log2=13),(cached,0))
            source=(folder/'proof.comp').read_text()
            compare='bool below=sh<hi||(sh==hi&&sl<=lo);'
            for change,refusal in (
                    (lambda s:s.replace(compare,'if(sl==0xdeadbeefu)return 0u;'+compare,1),'not a closed binary search'),
                    (lambda s:s.replace('uint raw_read(','uint seen;uint raw_read(').replace(compare,'seen=sl;'+compare,1),
                     'stores outside its own locals'),
                    (lambda s:s.replace('return Word(address+delta).value;','return Word(address+delta).value+uint(index&0);'),
                     'a local the cached path does not write')):
                text=change(source);self.assertNotEqual(text,source)
                path=folder/'variant.comp';path.write_text(text);target=folder/'variant.spv'
                subprocess.run(['glslangValidator','-V','--target-env','vulkan1.2',str(path),'-o',str(target)],
                               check=True,capture_output=True)
                with self.assertRaisesRegex(ValueError,refusal):
                    gmem_cache_spv.cache_lookup(target.read_bytes(),0,map_log2=13)

    def test_direct_sparse_load_keeps_other_memory_operations(self):
        import gmem_cache_spv
        import hmma_spv
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            source = folder/'sparse.comp'
            target = folder/'sparse.spv'
            source.write_text('''#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
layout(local_size_x = 1) in;
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Raw { uint word; };
layout(std430, binding = 0) readonly buffer Input { uint words[]; } input_data;
layout(std430, binding = 1) buffer Output { uint words[]; } output_data;
void main() {
    uint i = gl_GlobalInvocationID.x;
    output_data.words[i] = input_data.words[i] ^ Raw(uint64_t(output_data.words[0])).word;
}
''')
            subprocess.run(['glslangValidator','-V','--target-env','vulkan1.2',str(source),'-o',str(target)],
                           check=True, capture_output=True)
            original = target.read_bytes()
            dump = subprocess.check_output(['spirv-dis','--raw-id','--no-header',str(target)], text=True)
            with self.assertRaisesRegex(ValueError, 'escapes'):
                gmem_cache_spv.lower_sparse_loads(original, [1], dump)
            updated = gmem_cache_spv.lower_sparse_loads(original, [0], dump)
            target.write_bytes(updated)
            subprocess.run(['spirv-val','--target-env','vulkan1.2',str(target)], check=True, capture_output=True)
            ops = hmma_spv.Module(updated).ins
            stores_before = sum(op[0] & 65535 == hmma_spv.OP_STORE for op in hmma_spv.Module(original).ins)
            self.assertEqual(sum(op[0] & 65535 == hmma_spv.OP_STORE for op in ops), stores_before)
            self.assertTrue(any(op[0] & 65535 == hmma_spv.OP_FUNCTION and op[3] == 2 for op in ops))

    def test_supported_physical_atomics_keep_their_return_values(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            binary = self.compile(folder, 'uint prior=atomicAdd(word.value,1u);'
                                  'uint previous=atomicMax(word.value,7u);'
                                  'data.address=uint64_t(prior+previous);')
            guarded, sites = raw_memory_guard.guard(binary)
            self.assertEqual(sites, 2)
            target = folder / 'guarded.spv'
            target.write_bytes(guarded)
            subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(target)], check=True)
            module = raw_memory_guard.spv.Module(guarded)
            operations = [x for x in module.ins if x[0] & 65535 in (234, 239)]
            results = {x[2] for x in operations}
            merged = {value for x in module.ins if x[0] & 65535 == 245 for value in x[3::2]}
            self.assertEqual(len(results & merged), 2)  # result from the valid branch

    def test_transaction_guard_exposes_writable_mask_and_sticky_fault(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            binary = self.compile(folder, 'uint old=atomicAdd(word.value,1u);'
                                  'word.value=old+word.value;')
            guarded, sites = raw_memory_guard.guard(binary, 32, restrict_writes=True)
            self.assertEqual(sites, 3)
            self.assertIn(raw_memory_guard.WRITE_MARKER.encode(), guarded)
            target = folder / 'transaction.spv'
            target.write_bytes(guarded)
            subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(target)], check=True)
            module = raw_memory_guard.spv.Module(guarded)
            self.assertEqual(sum(ins[0] & 65535 == 241 for ins in module.ins), 3)

    def test_unsupported_physical_atomic_is_rejected_instead_of_partly_guarded(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = self.compile(Path(directory), 'atomicExchange(word.value,1u);')
            with self.assertRaisesRegex(ValueError, 'physical atomic/copy'):
                raw_memory_guard.guard(binary)

    def test_existing_guard_binding_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = self.compile(Path(directory), 'word.value=other.value;',
                                  'layout(binding=30) buffer Other { uint value; } other;')
            with self.assertRaisesRegex(ValueError, 'binding 30'):
                raw_memory_guard.guard(binary)

    def test_guard_range_count_and_unrecognized_ablations_reject(self):
        import isolate_raw_store
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            binary = self.compile(folder, 'word.value=word.value+17u;')
            for ranges in (0,33):
                with self.assertRaisesRegex(ValueError, '1..32'):
                    raw_memory_guard.guard(binary,ranges)
            guarded, sites = raw_memory_guard.guard(binary, 32)
            self.assertEqual(sites, 2)
            target = folder / 'bounded-slices.spv'
            target.write_bytes(guarded)
            subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(target)], check=True)
            self.assertEqual(isolate_raw_store.isolate(binary)[0],binary)
            with self.assertRaises(ValueError):isolate_raw_store.isolate(binary,map_entry=1)
            with self.assertRaises(ValueError):isolate_raw_store.isolate(binary,log_binding=0)


@unittest.skipUnless(os.environ.get('DMSH_TEST_XLATE') and shutil.which('glslangValidator'),
                     'set DMSH_TEST_XLATE and install glslangValidator')
class MemorySnapshot(unittest.TestCase):
    def test_read_is_evaluated_before_overwrite_with_and_without_barrier(self):
        import make_memory_snapshot_proof
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            make_memory_snapshot_proof.build(folder, Path(os.environ['DMSH_TEST_XLATE']).resolve())
            for name in ('snapshot', 'snapshot-barrier'):
                source = (folder / (name + '.comp')).read_text()
                # The generated shader must snapshot the shared read in a local
                # before writing 99, and export that local after the overwrite.
                shared = re.search(r'shared uint (\w+)\[', source).group(1)
                read = re.search(r'(?:float|uint|int)\s+(\w+)\s*=\s*(?:uintBitsToFloat\()?'
                                 + re.escape(shared) + r'\[', source)
                self.assertIsNotNone(read, source)
                self.assertLess(read.start(), source.index(' = 99u;'), source)
                self.assertIn(read[1], source[source.index('result.words'):])


class CpuConvolution(unittest.TestCase):
    def test_asymmetric_channels_padding_bias_and_downsample(self):
        import check_conv_capture
        import numpy as np
        for stride in (1, 2):
            with self.subTest(stride=stride), tempfile.TemporaryDirectory() as directory:
                base = Path(directory) / 'capture'
                pool = bytearray(8192)
                source = np.arange(1, 5, dtype='f4').reshape(2, 2, 1) * np.arange(1, 17, dtype='f4') / 16
                pool[:128] = source.astype('<f2').tobytes()
                kernel = 3 if stride == 1 else 2
                weights = np.zeros((kernel * kernel, 16, 16), '<f2')
                for tap in range(kernel * kernel):
                    for k in range(16):
                        weights[tap, k, (k + 1) % 16] = tap + 1
                pool[128:128 + weights.nbytes] = weights.tobytes()
                bias = -np.arange(16, dtype='<f2')
                pool[4736:4768] = bias.tobytes()
                driver = bytearray(4096)
                for word, offset in ((196, 4800), (200, 0), (204, 128), (208, 4736)):
                    struct.pack_into('<Q', driver, word * 4, 0x100000000 + offset)
                Path(f'{base}.b1.before.bin').write_bytes(driver)
                Path(f'{base}.tsv').write_text('capture 2\npool 0 4294967296 8192\n')
                Path(f'{base}.p0.before.bin').write_bytes(pool)
                factors = np.array([[77, 67], [47, 37]], dtype='f4') if stride == 1 else np.array([[30]], dtype='f4')
                expected = np.maximum(factors[:, :, None] * np.r_[16, np.arange(1, 16)] / 16 + bias, 0).astype('<f2')
                pool[4800:4800 + expected.nbytes] = expected.tobytes()
                Path(f'{base}.p0.after.bin').write_bytes(pool)
                result = check_conv_capture.check(base, (2, 2, 16), 16, stride)
                self.assertEqual(result['max_absolute_error'], 0)


if __name__ == '__main__':
    unittest.main()
