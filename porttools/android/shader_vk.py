#!/usr/bin/env python3
# Android shader build: a game's Switch shaders (the package directory shader_split.py writes) → Vulkan SPIR-V + replay reflection, packed into one bundle.
# The same translator as the Apple chain (porttools/shaders/dmsh_xlate_bin, Ryujinx's translator with TargetApi.Vulkan) and the same jobs as dmsh_build.py
# (control section / code area / c1 split, the VertexA + VertexB merge, the profile's answer table), but no MSL: Vulkan takes the SPIR-V as it is.
# Geometry shaders are translated as Vulkan geometry shaders (the Apple chain emulates them in compute kernels).
#   DM_GAME=<id> shader_vk.py <package dir> <out bundle> [--jobs N] [--keys k1,k2] [--xlate <dmsh_xlate.dll>] [--capture <dir>]
# --capture: shaders whose code no game file holds, saved on the device by the Vulkan backend (gfx_vk_shader.c vk_shader_missing: <key>.bin = "DMSC", u32 control length, u32 code length,
#   control section, code area), translated beside the package's; a file whose content does not hash to its name, or whose key the package has, is left out
# Bundle (read by engine/android/gfx_vk_shader.c): "DMSV", u32 version, u32 count, then the key-sorted index and payloads.
# Each entry holds a u64 key, u32 stage, SPIR-V offset and u32 length, reflection offset and u32 length, and u32 flags.
# Version 1 has u32 offsets. Version 2 has u64 offsets for bundles of 4 GiB or more.
import argparse, collections, collections.abc, concurrent.futures as cf, hashlib, importlib.util, json, os, re, shutil, struct, subprocess, sys, tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
TOOLS = HERE.parent / 'shaders'
sys.path.insert(0, str(TOOLS)); sys.path.append(str(HERE.parent))   # porttools: what a profile's patches.py imports
import dmsh_chain, dmsh_ampere   # noqa: E402  (DM_GAME picks the profile; dmsh_ampere reads an NVN2 control section's lengths)
from dmsh_subgroup import spv_single_lane   # noqa: E402
import dmsv_pad   # noqa: E402  (the SPIR-V side of dmsh_build.py vs_pad: outputs a pixel stage reads that its vertex stage does not write)
import dmsh_nvn2_mesh, nvn2_mesh   # noqa: E402
import atlas_glsl   # noqa: E402
import hmma_spv   # noqa: E402
import texture_expr   # noqa: E402
import shadow_pool   # noqa: E402
import ampere_attribute_bridge   # noqa: E402
import layer_index_spv   # noqa: E402
import nvn2_ubo_handles   # noqa: E402
import not_compare_spv   # noqa: E402
import lane_reduce_spv   # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument('pkg'); ap.add_argument('out')
ap.add_argument('--jobs', type=int, default=os.cpu_count() or 8)
ap.add_argument('--keys', default='')
ap.add_argument('--dotnet', default=os.environ.get('DOTNET', 'dotnet'))
ap.add_argument('--capture', help='a folder of shaders captured at run time on the device (<key>.bin)')
ap.add_argument('--xlate', help="the translator (dmsh_xlate.dll) to run (default: the iOS chain's porttools/shaders/dmsh_xlate_bin; the porter builds one from the in-repo source)")
ap.add_argument('--virtual-atlas', action='store_true', help='opt-in checked 2D-array atlas sampling, including fragment implicit LOD and queries; unsupported accesses fail')
ap.add_argument('--ampere-attribute-bridge', action='store_true', help='carry NVN2 raw per-vertex attributes through a Vulkan geometry stage')
ap.add_argument('--nvn2-ubo-handles', action='store_true', help='NVN2: resolve fixed compute-pool handles through their uniform-buffer bindings, and read the 1D fetches of graphics handles in the uniform buffer as texel buffers')
ap.add_argument('--indexed-gmem-map', action='store_true', help='try bounds-checked host address buckets before the raw pool search')
ap.add_argument('--sparse-load-ir', action='store_true', help='lower verified read-only sparse bindings without recompiling the rest of the shader')
ap.add_argument('--optimize-large', action='store_true', help='optimize large translated SPIR-V modules while retaining their bindings and stage interfaces')
ap.add_argument('--mark-read-only', action='store_true', help='mark the storage buffers a program never stores to: what DM_VK_UBO_SNAP=2 may copy and need not count as a GPU write')
ap.add_argument('--reuse-translated', type=Path, help='reuse this build’s raw translator output directory')
STAGES = {'vs': 0, 'ps': 1, 'gs': 2, 'hs': 3, 'ds': 4, 'cs': 5, 'ts': 6, 'ms': 7}   # NVN stage numbers
DMSV_WIDE_GMEM_MAP = 16
DMSV_V1_LIMIT = 1 << 32
DMSV_ENTRY_V1 = struct.Struct('<QIIIIII')
DMSV_ENTRY_V2 = struct.Struct('<QIQIQII')
# Storage buffers are bound from a 256-byte boundary below their address (gfx_vk_exec.c SB_ALIGN, the same number): Vulkan's largest minStorageBufferOffsetAlignment, so a multiple of
# every device's; the translator offsets every storage access by the address's distance from that boundary (Program.cs QueryHostStorageBufferOffsetAlignment)
SB_ALIGN = 256

def records(d):
    r = [m.start() for m in re.finditer(b'BTCDBTCD', d)]
    return [d[x:(r[k + 1] if k + 1 < len(r) else len(d))] for k, x in enumerate(r)]

class BundleWriter:
    """Writes a DMSV bundle without holding its payloads: add() appends each entry's SPIR-V and reflection to a temporary file beside the bundle and keeps
    only the index; close() writes the header and the key-sorted index, copies the payloads after them and returns the bundle's size. Ocarina of Time's
    full cook (52,417 shaders, 4.9 GB) held every payload until the end. shortcut: the bundle's size is on disk twice while close() copies, until it is closed."""
    def __init__(self, path):
        self.path, self.index = Path(path), []
        self.payloads = tempfile.TemporaryFile(dir=self.path.resolve().parent)
    def add(self, key, stage, spv, refl, flags):
        offset = self.payloads.tell(); self.payloads.write(spv); self.payloads.write(refl)
        self.index.append((key, stage, offset, len(spv), len(refl), flags))
    def close(self):
        self.index.sort(key=lambda e: e[0])
        size = self.payloads.tell()
        version = 1 if 12 + DMSV_ENTRY_V1.size * len(self.index) + size < DMSV_V1_LIMIT else 2
        fmt = DMSV_ENTRY_V1 if version == 1 else DMSV_ENTRY_V2
        start = 12 + fmt.size * len(self.index)
        with open(self.path, 'wb') as f:
            f.write(struct.pack('<4sII', b'DMSV', version, len(self.index)))
            for key, stage, offset, spv_len, refl_len, flags in self.index:
                f.write(fmt.pack(key, stage, start + offset, spv_len, start + offset + spv_len, refl_len, flags))
            self.payloads.seek(0); shutil.copyfileobj(self.payloads, f, 16 << 20)
        self.payloads.close()
        return start + size

def write_bundle(path, entries):
    """Write a DMSV bundle from entries already sorted by key and return its size."""
    bundle = BundleWriter(path)
    for entry in entries: bundle.add(*entry)
    return bundle.close()

class SpvFiles(collections.abc.MutableMapping):
    """SPIR-V by key, one file each in a folder instead of in memory (a full cook's passes held every module: Ocarina of Time, 7.6 GB). The value of a key
    is the last one set; delete or pop removes its file."""
    def __init__(self, folder): self.folder, self.paths = Path(folder), {}
    def __getitem__(self, k): return self.paths[k].read_bytes()
    def __setitem__(self, k, v):
        p = self.folder / (k + '.cur.spv'); p.write_bytes(v); self.paths[k] = p
    def __delitem__(self, k): self.paths.pop(k).unlink(missing_ok=True)
    def __contains__(self, k): return k in self.paths   # without this, MutableMapping reads the file to answer
    def __iter__(self): return iter(self.paths)
    def __len__(self): return len(self.paths)

def vertex_base_instance(binary):
    """Use the actual draw's base instance for reads of NVN's c0 + 0x644."""
    if b'vp_c0\0' not in binary:
        return binary
    module = hmma_spv.Module(binary)
    c0 = next((var for var, name in module.names.items() if name == 'vp_c0'), None)
    if c0 is None or module.entry[1] != 0:
        return binary
    pointers = {x[2] for x in module.ins if x[0] & 65535 in (65, 66) and len(x) == 7 and x[3] == c0
                and [module.consts.get(index, (None, []))[1] for index in x[4:]] == [[0], [100], [1]]}
    reads = [x for x in module.ins if x[0] & 65535 == 61 and len(x) == 4 and x[3] in pointers
             and module.op(x[1]) == 22 and module.types[x[1]][2] == 32]
    if not reads:
        return binary

    instruction = texture_expr.instruction
    base = next((var for var, deco in module.decos.items() if deco.get(11) == [4425]), None)  # BuiltIn BaseInstance
    if base is None:
        int_type = module.add_type(21, 32, 1)
        pointer = module.add_type(32, 1, int_type)
        base = module.new_id()
        module._insert_decl(instruction(59, pointer, base, 1))
        first_type = next(i for i, x in enumerate(module.ins) if 19 <= x[0] & 65535 <= 39)
        module.ins.insert(first_type, instruction(71, base, 11, 4425))
        module.entry.append(base)
        module.entry[0] += 1 << 16
    else:
        int_type = module.pointee(module.vars[base][0])[1]
    if 4427 not in module.caps:   # DrawParameters
        module.ins.insert(0, instruction(17, 4427))

    replacements = {}
    for read in reads:
        value = module.new_id()
        replacements[read[2]] = (instruction(61, int_type, value, base),
                                 instruction(124, read[1], read[2], value))
    module.ins = [part for x in module.ins
                  for part in (replacements.get(x[2], (x,)) if x[0] & 65535 == 61 else (x,))]
    return module.data()

SPH_STAGE = {1: 'vs', 2: 'hs', 3: 'ds', 4: 'gs', 5: 'ps'}   # SPH word 0 bits 10..13 (shader_split.py sph_stage)
def captured(d):
    """The run-time captures in folder d (--capture): {key: (stage, record in the package's form)}"""
    out = {}
    for nm in sorted(os.listdir(d)) if d and os.path.isdir(d) else []:
        if not re.fullmatch(r'[0-9a-f]{16}\.bin', nm): continue
        b = Path(d, nm).read_bytes()
        if len(b) < 12 or b[:4] != b'DMSC': print(f'[RED] capture {nm}: not a captured shader', flush=True); continue
        nctl, ncode = struct.unpack_from('<2I', b, 4); ctl, code = b[12:12 + nctl], b[12 + nctl:12 + nctl + ncode]
        if len(code) != ncode or len(ctl) != nctl or ctl[:4] != bytes.fromhex('34127698'): print(f'[RED] capture {nm}: truncated', flush=True); continue
        key_control = bytearray(ctl[:0x48] if dmsh_ampere.is_nvn2(ctl) else ctl)
        if dmsh_ampere.is_nvn2(ctl): key_control[0x30:0x34] = bytes(4)
        if hashlib.sha256(key_control + code).hexdigest()[:16] != nm[:16]: print(f'[RED] capture {nm}: its content does not hash to its name', flush=True); continue
        st = 'cs' if code[:4] == bytes.fromhex('79563412') else SPH_STAGE.get(struct.unpack_from('<I', code, 0x30)[0] >> 10 & 0xf) if code[:4] == bytes.fromhex('78563412') and len(code) > 0x80 else None
        if dmsh_ampere.is_nvn2(ctl):
            try: native = dmsh_nvn2_mesh.metadata(ctl, code)
            except ValueError as e: print(f'[RED] capture {nm}: {e}', flush=True); continue   # one refused capture (Ocarina of Time: non-triangle mesh output) used to end the whole run, porter's re-port included
            st = 'cs' if native or len(ctl) > 0x56 and ctl[0x56] == 5 else SPH_STAGE.get(struct.unpack_from('<I', code)[0] >> 10 & 0xf) if len(code) >= 4 else None
        if not st: print(f'[RED] capture {nm}: no stage in its code area header', flush=True); continue
        rec = bytearray(b'BTCDBTCD' + bytes(0x30)); struct.pack_into('<2I', rec, 0x28, len(ctl), len(code)); rec += code + ctl
        if rec.find(bytes.fromhex('34127698')) != 0x38 + len(code): print(f'[RED] capture {nm}: the control magic appears in its code area', flush=True); continue   # job_for splits there
        out[nm[:16]] = (st, bytes(rec))
    return out

def vertex_ab(key, code, ctl):   # dmsh_build.py vertex_ab: a VertexA + VertexB program merged as Ryujinx does
    if len(code) < 0x80 or len(ctl) < 0x760 or code[:4] != bytes.fromhex('78563412'): return None
    w0 = struct.unpack_from('<I', code, 0x30)[0]
    if w0 & 0x1f != 1 or (w0 >> 10) & 0xf != 0: return None
    a_sph, a_len, _, b_sph, b_len, _ = struct.unpack_from('<6I', ctl, 0x748)
    if not any((a_sph, a_len, b_sph, b_len)): return None
    bw0 = struct.unpack_from('<I', code, b_sph)[0] if 0x80 <= b_sph <= len(code) - 0x50 else 0
    c1o = struct.unpack_from('<I', ctl, 0x700)[0]
    a_end, b_end = a_sph + a_len, b_sph + b_len
    if (a_sph != 0x30 or not a_end <= c1o <= b_sph or b_end > len(code)
            or bw0 & 0x1f != 1 or (bw0 >> 10) & 0xf != 1
            or a_len < 0x50 or b_len < 0x50 or (a_len - 0x50) % 32 or (b_len - 0x50) % 32):
        raise SystemExit(f'[RED] {key}: invalid VertexA/VertexB layout (control +0x748 '
                         f'{a_sph:#x} {a_len:#x} {b_sph:#x} {b_len:#x}, +0x700 {c1o:#x})')
    trailing = code[b_end:]
    if c1o + 0x30 == b_sph:
        c1 = trailing   # c1o points to B's 0x30-byte area header and the constants follow B
    else:
        if any(trailing):
            raise SystemExit(f'[RED] {key}: VertexA/VertexB shaders with constants on both sides of B cannot share one c1')
        c1 = code[c1o:b_sph]   # constants precede B, with zero padding after B's instructions
    sa, sb = list(struct.unpack_from('<20I', code, a_sph)), list(struct.unpack_from('<20I', code, b_sph))
    sph = [sb[0] | sa[0] & ~(0xf << 10)] + [max(sa[i] & 0xffffff, sb[i] & 0xffffff) | sb[i] & ~0xffffff for i in (1, 2, 3)] + [sb[4]] + [sa[i] | sb[i] for i in range(5, 20)]
    av = bytearray(code[a_sph + 0x50:a_end]); b = code[b_sph + 0x50:b_end]
    for o in range(0, len(av), 8):
        if o % 32 == 0: continue
        ins = struct.unpack_from('<Q', av, o)[0]
        if ins >> 52 == 0xe30 and ins & 0x1f == 0xf: struct.pack_into('<Q', av, o, 0xe24 << 52 | ((len(av) - (o + 8)) & 0xffffff) << 20 | ins & 0xfffff)
    return code[:0x30] + struct.pack('<20I', *sph) + bytes(av) + b, c1

def xfb_layout(key, ctl):
    """A vertex shader's transform feedback as its control section declares it (where the NVN driver reads it; dmsh_build.py tf_layout reads the one-output form): +0x6dc u16 stride of
    each buffer, +0x6e8 u8 number of outputs it captures, +0xdc + 0x80 b those outputs (0x20 + n = generic output n), +0x4dc + 0x80 b their component counts (u8 each); the outputs
    follow each other in the buffer (up to 9 outputs interleaved in one buffer, stride 144, in the game it was found with). → the translator's job "xfb": per buffer None or
    {stride, words}, words = the output word at each 4-byte position (Maxwell's numbering, 0x20 + 4 n + component); None without feedback or in a form not known"""
    strides = struct.unpack_from('<4H', ctl, 0x6dc)
    if not any(strides): return None
    out = []
    for b in range(4):
        if not strides[b]: out.append(None); continue
        n = ctl[0x6e8 + b]; outs, comps = ctl[0xdc + 0x80 * b:0xdc + 0x80 * b + n], ctl[0x4dc + 0x80 * b:0x4dc + 0x80 * b + n]
        words = [0x20 + 4 * (o - 0x20) + c for o, k in zip(outs, comps) for c in range(k)]
        if not n or any(not 0x20 <= o < 0x40 for o in outs) or any(not 1 <= k <= 4 for k in comps) or 4 * len(words) != strides[b]:
            print(f'[RED] {key}: transform feedback buffer {b} in a form not known (stride {strides[b]}, outputs {list(outs)}, components {list(comps)}): translated without capture', flush=True)
            return None
        out.append({'stride': strides[b], 'words': words})
    return out

def job_for(key, stage, rec, w):   # dmsh_build.py job_for; transform feedback is captured natively (xfb_layout)
    ci = rec.find(bytes.fromhex('34127698')); code = rec[0x38:ci]
    extra = {}
    if dmsh_ampere.is_nvn2(rec[ci:]):
        # NVN2 (Switch 2): Ampere code, a 0x80-byte SPH in front of a graphics stage's instructions and no 0x30 header, which the translator reads with
        # arch sm86; the c1 segment is control +0x40..+0x44 and compute lays its driver constants out per shader (the fields dmsh_build.py job_for reads).
        # NVN's transform feedback and vertex pairs are not in an NVN2 control section
        c1 = dmsh_ampere.c1_segment(rec[ci:], code)
        mesh = dmsh_nvn2_mesh.metadata(rec[ci:], code)
        code = code[:dmsh_ampere.inst_len(rec[ci:])]
        extra['arch'] = 'sm86'
        if mesh:
            stage = 'cs'   # translate the stage-buffer body as workgroup IR, then wrap as native EXT task/mesh
            extra.update(nvn2_mesh=mesh, nvn2_stage=[mesh['kind'], mesh['input_words'], mesh['attr_words'], mesh['map_words']], local=[mesh['threads'], 1, 1], shared=mesh['shared'])
        elif stage == 'cs':
            extra.update(dmsh_ampere.compute_state(rec[ci:]))
            extra['nvn2_cs'] = dmsh_ampere.compute_c0_layout(rec[ci:])
        xfb = None
    else:
        c1o, c1t = struct.unpack_from('<2I', rec, ci + 0x700)
        c1 = rec[0x38 + c1o:0x38 + c1t]
        ab = vertex_ab(key, code, rec[ci:]) if stage == 'vs' else None
        if ab: code, c1 = ab
        if stage != 'cs': code = code[0x30:]
        elif code[:4] == bytes.fromhex('79563412'): code = code[0x100:]
        xfb = xfb_layout(key, rec[ci:]) if stage == 'vs' else None
        if stage == 'ds':
            extra['tess_modes'] = tessellation_modes(rec[ci:])
    cp = os.path.join(w, key + '.bin'); Path(cp).write_bytes(code)
    # A logical NVIDIA warp is 32 lanes. The wide path selects its ballot word
    # and shuffle base from the physical lane, also working on wave32 devices.
    j = {'key': key, 'stage': stage, 'code': cp, 'tex': {}, 'img': {}, 'attr': {}, 'fout': {}, 'c1': c1.hex(), 'debug': False, 'reduced': True, 'sb_align': SB_ALIGN, 'subgroup_size': 128, 'gs_passthrough': False, **({'xfb': xfb} if xfb else {}), **extra}
    if key in FACTS: j.update(FACTS[key])
    else: j['no_facts'] = True
    return j, c1

# ---- SPIR-V reflection: descriptor bindings with the translator's names, decoded as dmsh_build.py reflect decodes the MSL names ----
OP_NAME, OP_DECORATE, OP_VARIABLE, OP_TYPE_POINTER, OP_TYPE_ARRAY, OP_TYPE_RUNTIME_ARRAY, OP_TYPE_IMAGE, OP_TYPE_SAMPLED_IMAGE, OP_TYPE_SAMPLER, OP_TYPE_STRUCT, OP_CONSTANT, OP_EXECUTION_MODE = 5, 71, 59, 32, 28, 29, 25, 27, 26, 30, 43, 16
DEC_BINDING, DEC_SET, DEC_BLOCK, DEC_BUFFER_BLOCK, DEC_NONWRITABLE = 33, 34, 2, 3, 24
SC_UNIFORM_CONSTANT, SC_UNIFORM, SC_STORAGE_BUFFER = 0, 2, 12


def tessellation_modes(control):
    """Read an NVN1 domain shader's primitive, spacing, and winding from its GLSLC control section."""
    if len(control) < 0x748:
        raise ValueError('truncated tessellation evaluation control section')
    primitive, spacing, _, winding = struct.unpack_from('<4I', control, 0x738)
    try:
        # The control section uses GL enums. Vulkan's origin is upper left, reversing the domain winding.
        return {4: 22, 7: 24, 0x8e7a: 25}[primitive], {0x202: 1, 0x8e7b: 3, 0x8e7c: 2}[spacing], {0x900: 5, 0x901: 4}[winding]
    except KeyError:
        raise ValueError(f'unknown tessellation evaluation mode {primitive:#x}/{spacing:#x}/{winding:#x}') from None


def set_tessellation_modes(spv, modes):
    """Replace the standalone translator's default execution modes, which do not affect its shader body."""
    words = list(struct.unpack(f'<{len(spv) // 4}I', spv))
    groups = {22: 0, 24: 0, 25: 0, 1: 1, 2: 1, 3: 1, 4: 2, 5: 2}
    seen = set()
    offset = 5
    while offset < len(words):
        size, opcode = words[offset] >> 16, words[offset] & 0xffff
        if not size or offset + size > len(words):
            raise ValueError('invalid tessellation evaluation SPIR-V')
        if opcode == OP_EXECUTION_MODE and size == 3 and words[offset + 2] in groups:
            group = groups[words[offset + 2]]
            words[offset + 2] = modes[group]
            seen.add(group)
        if opcode == 54:   # OpFunction: execution modes precede the function declarations
            break
        offset += size
    if len(seen) != 3:
        raise ValueError('missing primitive, spacing, or winding in tessellation evaluation SPIR-V')
    return struct.pack(f'<{len(words)}I', *words)


def formatless_image_capabilities(spv):
    """Declare capabilities required by actual Unknown-format image accesses."""
    if len(spv)<20 or len(spv)%4: raise ValueError('malformed SPIR-V length')
    w=list(struct.unpack(f'<{len(spv)//4}I',spv))
    if w[0]!=0x07230203: raise ValueError('malformed SPIR-V magic')
    instructions=[];i=5
    while i<len(w):
        n,op=w[i]>>16,w[i]&0xffff
        if not n or i+n>len(w): raise ValueError('malformed SPIR-V instruction')
        instructions.append((op,w[i:i+n]));i+=n
    unknown={ins[1] for op,ins in instructions if op==25 and len(ins)>=9 and ins[7]!=1 and ins[8]==0}
    if not unknown:return spv,[]
    # Opaque image values can be loaded, passed, selected or copied. Each of
    # these instructions names its result type explicitly; no pointer guesswork.
    values={ins[2]:ins[1] for op,ins in instructions if op in (45,46,55,57,61,83,100,169,245,400) and len(ins)>=3}
    needed=set();present={ins[1] for op,ins in instructions if op==17}
    for op,ins in instructions:
        if op not in (98,99):continue
        image=ins[3] if op==98 else ins[1]
        if image not in values:raise ValueError('unresolved storage image value')
        if values[image] in unknown:needed.add(55 if op==98 else 56)
    added=sorted(needed-present)
    if not added:return spv,[]
    end=5
    while end<len(w) and w[end]&0xffff==17:end+=w[end]>>16
    w[end:end]=[word for capability in added for word in ((2<<16)|17,capability)]
    return struct.pack(f'<{len(w)}I',*w),added

def spirv_bindings(spv):
    w = memoryview(spv).cast('I') if sys.byteorder == 'little' else struct.unpack(f'<{len(spv) // 4}I', spv)
    names, deco, types, consts, vars_ = {}, collections.defaultdict(dict), {}, {}, []
    local, scalars = None, {}
    i = 5
    while i < len(w):
        n, op = w[i] >> 16, w[i] & 0xffff; ins = w[i:i + n]
        if op == 54: break   # OpFunction: descriptors, stage interfaces and their types are all global
        if op == OP_NAME: names[ins[1]] = bytes(struct.pack(f'<{n - 2}I', *ins[2:])).split(b'\0')[0].decode()
        elif op == OP_DECORATE: deco[ins[1]][ins[2]] = ins[3] if n > 3 else 1
        elif op in (OP_TYPE_POINTER,): types[ins[1]] = ('ptr', ins[2], ins[3])
        elif op == OP_TYPE_ARRAY: types[ins[1]] = ('array', ins[2], ins[3])
        elif op == OP_TYPE_RUNTIME_ARRAY: types[ins[1]] = ('rarray', ins[2])
        elif op == OP_TYPE_IMAGE: types[ins[1]] = ('image', ins[3], ins[7], ins[5], ins[6], ins[8])   # dim, sampled (1 sampled, 2 storage), arrayed, multisampled, image format
        elif op == OP_TYPE_SAMPLED_IMAGE: types[ins[1]] = ('sampled', ins[2])
        elif op == OP_TYPE_SAMPLER: types[ins[1]] = ('sampler',)
        elif op == OP_TYPE_STRUCT: types[ins[1]] = ('struct',)
        elif op == OP_CONSTANT and n == 4: consts[ins[2]] = ins[3]
        elif op == OP_VARIABLE: vars_.append((ins[2], ins[1], ins[3]))   # id, pointer type, storage class
        elif op == OP_EXECUTION_MODE and ins[2] == 17: local = list(ins[3:6])   # LocalSize
        elif op == 21: scalars[ins[1]] = 'i' if ins[3] else 'u'      # OpTypeInt
        elif op == 22: scalars[ins[1]] = 'f'                        # OpTypeFloat
        elif op == 23: scalars[ins[1]] = scalars.get(ins[2], 'f')   # OpTypeVector
        i += n
    out = []
    for vid, pt, sc in vars_:
        d = deco.get(vid, {})
        if DEC_BINDING not in d: continue
        t = types.get(types[pt][2]) if pt in types else None; tid = types[pt][2] if pt in types else None
        count = 1
        while t and t[0] in ('array', 'rarray'):
            count = consts.get(t[2], 1) if t[0] == 'array' else 0; tid = t[1]; t = types.get(tid)
        if sc == SC_UNIFORM: dt = 'ssbo' if deco.get(tid, {}).get(DEC_BUFFER_BLOCK) else 'ubo'
        elif sc == SC_STORAGE_BUFFER: dt = 'ssbo'
        elif t and t[0] == 'sampled': dt = 'tbuf' if types.get(t[1], ('',))[1:2] == (5,) else 'sampled'   # Dim 5 = Buffer: a uniform texel buffer
        elif t and t[0] == 'image': dt = 'storage_tbuf' if t[1] == 5 and t[2] == 2 else 'storage' if t[2] == 2 else 'tbuf' if t[1] == 5 else 'image'
        elif t and t[0] == 'sampler': dt = 'sampler'
        else: dt = '?'
        img = t if t and t[0] == 'image' else types.get(t[1]) if t and t[0] == 'sampled' else None
        name = names.get(vid, '')
        if re.fullmatch(r'dm_atlasv_\d+', name): continue   # a second view of dm_atlas_<n>'s buffer (atlas_glsl.py)
        # spirv-cross names the block cp_c0 and its instance cp_c0_1. The
        # translator's ABI name belongs to the block after GLSL compilation.
        if dt in ('ubo', 'ssbo') and re.fullmatch(r'[a-z]+_[cs]\d+|support_buffer|dm_shadow_map', names.get(tid, '')): name = names[tid]
        out.append({'name': name, 'set': d.get(DEC_SET, 0), 'binding': d[DEC_BINDING], 'type': dt, 'count': count,
                    'dim': img[1] if img else None, 'arrayed': img[3] if img else 0, 'ms': img[4] if img else 0, 'fmt': img[5] if img else 0})
    # the stage's interface: Input (1) / Output (3) variables with a Location → masks of all, signed integer and unsigned integer locations
    io = {1: [0, 0, 0], 3: [0, 0, 0]}
    for vid, pt, sc in vars_:
        if sc not in io or 30 not in deco.get(vid, {}): continue   # 30 = Location
        loc = deco[vid][30]
        if loc >= 32: continue
        t = types.get(pt); tid = t[2] if t else None
        while tid in types and types[tid][0] in ('array', 'rarray'): tid = types[tid][1]
        k = scalars.get(tid, 'f')
        io[sc][0] |= 1 << loc
        if k == 'i': io[sc][1] |= 1 << loc
        if k == 'u': io[sc][2] |= 1 << loc
    return out, local, io

def stored_bindings(spv):
    """The bindings a program may store to. A pointer chosen at run time counts for every candidate."""
    w = struct.unpack(f'<{len(spv) // 4}I', spv); base, binding, stored, i = {}, {}, set(), 5
    while i < len(w):
        op, n = w[i] & 0xffff, w[i] >> 16
        if op == OP_DECORATE and w[i + 2] == DEC_BINDING: binding[w[i + 1]] = w[i + 3]
        elif op == OP_VARIABLE: base[w[i + 2]] = w[i + 2]
        elif op in (65, 66, 67, 70, 83): base[w[i + 2]] = base.get(w[i + 3])   # access chains, OpCopyObject
        elif op in (62, 63, 228): stored.add(base.get(w[i + 1]))   # OpStore, OpCopyMemory, OpAtomicStore
        elif 229 <= op <= 242: stored.add(base.get(w[i + 3]))   # the atomics that return a value
        elif op == 57: stored |= {base.get(x) for x in w[i + 4:i + n]}   # OpFunctionCall: an argument may be stored to
        elif op in (169, 245): base[w[i + 2]] = None; stored |= {base.get(x) for x in w[i + 3:i + n]}   # OpSelect, OpPhi
        i += n
    return {binding[v] for v in stored if v in binding}


def optimize_spirv(source, target):
    subprocess.run(['spirv-opt', '-O', '--preserve-bindings', '--preserve-interface', '--preserve-spec-constants',
                    str(source), '-o', str(target)], check=True, capture_output=True, timeout=180)
    subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(target)], check=True, capture_output=True, timeout=60)
    if spirv_bindings(source.read_bytes()) != spirv_bindings(target.read_bytes()):
        raise ValueError('optimizer changed shader reflection')

def trim_geometry_distances(spvs, stages, skip=()):
    """Drop the clip and cull distances no geometry shader instruction touches from its gl_in and output blocks; returns how many shaders changed.

    The translator declares eight clip and one cull distance in every per-vertex block. The runtime removes the unused ones from the vertex stage at load
    (gfx_vk_spv_limits.inc), and a geometry stage that still declares them in gl_in then misbehaves on the Adreno 840: Stellar Blade's point-light shadow
    pass (17 draws into a 512x512 cube) let triangles through its own per-face cull as sheets across whole faces, 400 ms of GPU time a pass and a lost
    device; 8 ms with gl_in trimmed and every instruction of the shader unchanged. 121 of that game's 122 geometry shaders carry the slots.
    """
    trimmed = 0
    for k in spvs:
        if stages[k] != 'gs' or k in skip: continue
        try: spvs[k] = layer_index_spv.trim_per_vertex(spvs[k], 'gs'); trimmed += 1
        except ValueError as error:   # distances the shader really uses stay; any other shape is reported, because it keeps the slow path
            if 'in use' not in str(error): print(f'[RED] {k} (gs): unused clip and cull distances not trimmed: {error}', flush=True)
    return trimmed

# Handle decoding: as dmsh_build.py decode_tex / decode_ubo_tex / reflect (names: <stage>_t<type>_cb<slot>_<handle>, <stage>_c<n>, <stage>_s<n>, <stage>_i…)
TEX_BASE, IMG_BASE, IMG_SLOTS, SEPTEX_BASE, SEPTEX_SLOT0, SAMP_BASE = 0x20, 0x120, 8, 0x168, 128, 0x568
SSBO = {'vs': 0x110, 'cs': 0x310, 'ps': 0x510, 'ts': 0x670, 'ms': 0x770}
def classify(stage, b, res):
    nm = b['name']; e = dict(b)
    if nm in res.get('texture_expressions', {}):
        offset, length = res['texture_expressions'][nm]
        e.update(kind='shadow_map' if nm == 'dm_shadow_map' else 'tex_expr', off=offset, expression_length=length)
        if e['kind'] == 'tex_expr': e['samp_tex'] = True
        return e
    if nm in ('dm_shadow_images', 'dm_shadow_samplers'):
        e.update(kind='shadow_images' if nm.endswith('images') else 'shadow_samplers')
        return e
    if re.fullmatch(r'dm_atlas_\d+', nm): e.update(kind='atlas_meta', off=int(nm.rsplit('_',1)[1])); return e
    m = re.fullmatch(r'[a-z]+_c(\d+)', nm)
    if m:
        n = int(m.group(1))
        e.update(kind='cbuf', reg=n - 3) if 3 <= n < 3 + 16 else e.update(kind='c1' if n == 1 else 'drvcb', bank=n); return e
    if nm == 'support_buffer': e.update(kind='support'); return e
    m = re.fullmatch(r'[a-z]+_s(\d+)', nm)
    if m:
        idx = int(m.group(1)); sb = sorted(res.get('sbufs', []), key=lambda x: x['binding'])
        s = sb[idx] if idx < len(sb) else None; off = s['cb_offset'] * 4 if s and s['cb_slot'] == 0 else None; base = SSBO.get(stage)
        e.update(kind='sbuf', rw=bool(s and s['flags'] & 1))   # BufferUsageFlags.Write
        if s and s['cb_slot'] == 0xff:
            if s['cb_offset'] not in (0, 1): raise ValueError('unknown reserved global-memory descriptor offset')
            e.update(kind='gmem_log' if s['cb_offset'] else 'gmem_map', reg=None)
        elif stage == 'cs' and off is not None and 0x210 <= off < 0x310 and (off - 0x210) % 16 == 0: e.update(kind='ubo_ptr', reg=(off - 0x210) // 16)
        elif s and 24 <= s['cb_slot'] < 32:
            e.update(kind='sbuf_push', reg=s['cb_slot'], off=s['cb_offset'] * 4)
            minimum = res.get('push_storage_extent', {}).get(f"{e['reg']}:{e['off']}")
            if minimum is not None:
                if type(minimum) is not int or not 4 <= minimum <= 0x7ffffffc or minimum % 4:
                    raise ValueError('invalid verified push storage extent')
                e['push_storage_extent'] = minimum
        elif s and s['cb_slot'] >= 3: e.update(kind='sbuf_ubo', reg=s['cb_slot'] - 3, off=s['cb_offset'] * 4)
        else: e['reg'] = (off - base) // 16 if off is not None and base is not None and 0 <= off - base < 0x100 and (off - base) % 16 == 0 else None
        return e
    # Textures and images, named by the translator <stage>_<t|i><type>_<cb<slots>|tcb>_<handle> (dmsh_build.py decode_tex / decode_ubo_tex): tcb = the driver's handle table c2;
    # cb<slots> = texture buffer slot in the low 16 bits, sampler buffer slot + 1 in the high 16 bits. Handle: word offsets o0 (bits 0-13), o1 (14-27), type (28-31):
    # 0 one combined handle (the sampler is the texture handle's high bits), 1 the sampler handle in another word, 3 a constant sampler ID in o1.
    # Vulkan binds each as a combined image sampler: 'tex' / 'tbuf' slots name the texture, samp_* where the sampler comes from.
    m = re.match(r'[a-z]+_([ti])\w*?_(?:cb(\d+)|tcb)_([0-9A-F]+)', nm)
    if m:
        kind = m.group(1); slots = int(m.group(2)) if m.group(2) else -1; h = int(m.group(3), 16)
        tb = (slots & 0xffff) if slots >= 0 else 2; sb = ((slots >> 16) - 1) if slots >= 0 and (slots >> 16) else tb
        o0, o1, ty = h & 0x3fff, (h >> 14) & 0x3fff, h >> 28
        if tb == 2:   # the driver's handle table c2
            def slot(word, base, cb_): return (word * 4 - base) // 8 if cb_ == 2 and word * 4 >= base and (word * 4 - base) % 8 == 0 else None
            words = [o0] + ([o1] if ty else [])
            if kind == 'i':
                e.update(kind='img', reg=next((slot(x, IMG_BASE, tb) for x in words if IMG_BASE <= x * 4 < IMG_BASE + 8 * IMG_SLOTS and slot(x, IMG_BASE, tb) is not None), None))
                if b['type'] == 'storage_tbuf': e['kind'] = 'img_tbuf'
                return e
            if b['count'] > 1 or b['count'] == 0:   # an array of c2 handles indexed at run time: element k = the handle at off + 8k
                e.update(kind='tex_c2a', off=o0 * 4 if ty == 0 else None); return e
            tw = [o0] if ty == 3 else words
            t = next((slot(x, TEX_BASE, tb) for x in tw if slot(x, TEX_BASE, tb) is not None and x * 4 < SEPTEX_BASE), None)
            if t is None: t = next((SEPTEX_SLOT0 + slot(x, SEPTEX_BASE, tb) for x in tw if slot(x, SEPTEX_BASE, tb) is not None and x * 4 < SAMP_BASE), None)
            e.update(kind='tbuf' if b['type'] == 'tbuf' else 'tex', reg=t)
            if ty == 3: e['samp_id'] = o1
            elif ty: e['samp'] = next((slot(x, SAMP_BASE, sb) for x in words if x * 4 >= SAMP_BASE and slot(x, SAMP_BASE, sb) is not None), None)
            else: e['samp_tex'] = True   # the sampler ID is in the same handle as the texture
            if t is not None and e['kind'] == 'tex' and t in set(res.get('fetch1d', ())): e['fetch1d'] = True
            return e
        if 3 <= tb <= 16 and ty in (0, 1, 3) and not (ty == 1 and not 3 <= sb <= 16):   # bindless: the handle is in the game's own uniform buffer
            e.update(kind=('img_ubo' if kind == 'i' else 'tbuf_ubo' if b['type'] == 'tbuf' else 'tex_ubo'), reg=tb - 3, off=o0 * 4)
            if ty == 3: e['samp_id'] = o1
            elif ty == 1: e['samp_ubo'] = [sb - 3, o1 * 4]
            return e
    e.update(kind='?'); return e

# Binary reflection (engine/android/gfx_vk.h dmsv_refl / dmsv_bind): header {u32 nbind, u32 c1_len, u32 local[3]}, nbind × 20-byte bindings, then c1.
# binding: u8 kind, u8 desc (descriptor type), u8 dim (SPIR-V Dim, 0xff none), u8 flags (1 arrayed, 2 multisampled, 4 written), u16 binding, u16 count,
#          i16 reg, u8 samp (sampler source), u8 fmt (SPIR-V image format), i32 off, i32 samp_arg
KIND = {'support': 0, 'cbuf': 1, 'c1': 2, 'drvcb': 3, 'sbuf': 4, 'ubo_ptr': 5, 'sbuf_ubo': 6, 'tex': 7, 'tbuf': 8, 'img': 9, 'img_tbuf': 10, 'tex_c2a': 11,
        'tex_ubo': 12, 'tbuf_ubo': 13, 'img_ubo': 14, 'atlas_meta': 15, 'gmem_map': 17, 'gmem_log': 18, 'tex_expr': 19,
        'shadow_map': 20, 'shadow_images': 21, 'shadow_samplers': 22, 'sbuf_push': 23, '?': 255}
DESC = {'ubo': 0, 'ssbo': 1, 'sampled': 2, 'storage': 3, 'tbuf': 4, 'storage_tbuf': 5, 'image': 6, 'sampler': 7, '?': 255}
SAMP_NONE, SAMP_TEX, SAMP_SLOT, SAMP_ID, SAMP_UBO = 0, 1, 2, 3, 4
kinds_all = collections.Counter()
def refl_bin(binds, c1, local):
    out = [struct.pack('<5I', len(binds), len(c1), *(list(local) + [1, 1, 1])[:3])]
    for e in binds:
        kind = KIND.get(e['kind'], 255)
        reg = e.get('reg'); reg = -1 if reg is None else reg
        if e['kind'] == 'drvcb': reg = e.get('bank', 0)
        off = e.get('off') if e.get('off') is not None else -1
        samp, sarg = SAMP_NONE, 0
        if e.get('samp_tex'): samp = SAMP_TEX
        elif e.get('samp') is not None: samp, sarg = SAMP_SLOT, e['samp']
        elif e.get('samp_id') is not None: samp, sarg = SAMP_ID, e['samp_id']
        elif e.get('samp_ubo'): samp, sarg = SAMP_UBO, e['samp_ubo'][0] | e['samp_ubo'][1] << 8
        if e['kind'] in ('tex_expr', 'shadow_map'): sarg = e['expression_length']
        if e['kind'] == 'sbuf_push': sarg = e.get('push_storage_extent', 0)
        flags = (1 if e.get('arrayed') else 0) | (2 if e.get('ms') else 0) | (4 if e.get('rw') else 0) | (8 if e.get('fetch1d') else 0) | (16 if e.get('atlas') else 0) | (32 if e.get('sparse_store') else 0) | (64 if e.get('read_only') else 0)
        out.append(struct.pack('<BBBBHHhBBii', kind, DESC.get(e['type'], 255), 0xff if e.get('dim') is None else e['dim'], flags, e['binding'], e['count'],
                               reg, samp, e.get('fmt') or 0, off, sarg))
    return b''.join(out) + bytes(c1)

def compile_atlas(spv, stage, path, reuse=False):
    """Compile the same optional sampling ABI used for captured game shaders."""
    path = Path(path)
    original = path.with_suffix('.input.spv'); original.write_bytes(spv)
    source = subprocess.run([str(TOOLS/'spirv_cross_bin/spirv-cross'), str(original), '--vulkan-semantics', '--version', '460'], check=True, capture_output=True, text=True).stdout
    source, bindings = atlas_glsl.compose(source, stage)
    if not bindings: return spv, []
    extension = {'vs':'vert','ps':'frag','gs':'geom','hs':'tesc','ds':'tese','cs':'comp','ts':'task','ms':'mesh'}[stage]
    glsl = path.with_suffix('.'+extension)
    # Explicit build reuse: identical generated text and compilation flags in
    # this work directory. Validate the cached binary before accepting it. The
    # timestamp also excludes an output left by an earlier failed compile.
    if reuse and path.exists() and glsl.exists() and path.stat().st_mtime_ns >= glsl.stat().st_mtime_ns and glsl.read_text() == source:
        subprocess.run(['spirv-val','--target-env','vulkan1.2',str(path)],check=True,capture_output=True)
        return path.read_bytes(), bindings
    glsl.write_text(source)
    subprocess.run(['glslangValidator','-V','--target-env','vulkan1.2','-Os','-S',extension,str(glsl),'-o',str(path)],check=True,capture_output=True)
    subprocess.run(['spirv-val','--target-env','vulkan1.2',str(path)],check=True,capture_output=True)
    return path.read_bytes(), bindings


def shader_reworks(folder):
    """SHADER_GLSL of a profile's patches.py: {shader key: function(the program as GLSL, easu.glsl) -> the GLSL to build}"""
    path = Path(folder) / 'patches.py'
    if not path.is_file(): return {}
    spec = importlib.util.spec_from_file_location('profile_patches', path); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
    return getattr(m, 'SHADER_GLSL', {})

def rework(spv, stage, path, change):
    """A translated program after its profile's change, with no binding added and the same stage interface."""
    path = Path(path); glsl = path.with_suffix({'vs': '.vert', 'ps': '.frag', 'cs': '.comp'}[stage]); original = path.with_suffix('.input.spv'); original.write_bytes(spv)
    source = subprocess.run([str(TOOLS/'spirv_cross_bin/spirv-cross'), str(original), '--vulkan-semantics', '--version', '460'], check=True, capture_output=True, text=True).stdout
    glsl.write_text(change(source, (HERE / 'easu.glsl').read_text(encoding='utf-8')), encoding='utf-8')
    subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', '-Os', '-S', glsl.suffix[1:], str(glsl), '-o', str(path)], check=True, capture_output=True)
    subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(path)], check=True, capture_output=True)
    new = path.read_bytes(); (a, al, aio), (b, bl, bio) = spirv_bindings(spv), spirv_bindings(new)
    if not {(x['set'], x['binding'], x['type']) for x in b} <= {(x['set'], x['binding'], x['type']) for x in a} or (al, aio) != (bl, bio): raise ValueError('the change moved a binding or the stage interface')
    return new

def replace_sparse_loads(source, access, function):
    pattern = re.compile(r'\b' + re.escape(access) + r'\[')
    parts, end = [], 0
    for match in pattern.finditer(source):
        if match.start() < end:
            raise ValueError('nested sparse loads are unsupported')
        depth = 1
        for close in range(match.end(), len(source)):
            depth += (source[close] == '[') - (source[close] == ']')
            if not depth:
                break
        else:
            raise ValueError('unterminated sparse storage access')
        before = source[source.rfind('\n', 0, match.start()) + 1:match.start()]
        after = source[close + 1:].lstrip(' \t')
        if re.search(r'\batomic\w*\s*\(', before) or re.match(r'(?:[+*/%&|^-]?=(?!=)|\+\+|--)', after):
            raise ValueError('sparse reader needs scalar loads and no writes')
        parts.extend((source[end:match.start()], function + '(uint(' + source[match.end():close] + '))'))
        end = close + 1
    if not parts:
        raise ValueError('sparse reader has no scalar loads')
    return ''.join(parts) + source[end:]


def compile_sparse_store(spv, bindings, path, stage='cs', loads=()):
    """Route verified scalar storage accesses through their mapped segments."""
    path = Path(path)
    original = path.with_suffix('.input.spv')
    original.write_bytes(spv)
    command = [str(TOOLS/'spirv_cross_bin/spirv-cross'), str(original), '--vulkan-semantics', '--version', '460']
    source = subprocess.run(command, check=True, capture_output=True, text=True).stdout
    for index, binding in enumerate([*bindings, *loads]):
        writable = index < len(bindings)
        block = re.escape(binding['name'])
        declaration = re.compile(r'layout\(([^\n]*)\)\s+(?:(?:readonly|writeonly)\s+)?buffer\s+'+block+
                                 r'\s*\{\s*uint (\w+)\[\];\s*\}\s*(\w+)\s*;')
        match = declaration.search(source)
        if not match:
            raise ValueError('sparse access needs a scalar u32 storage array')
        layout, member, name = match.groups()
        access = f'{name}.{member}'
        function = f'dm_sparse_access_{index}'
        if writable:
            store = re.compile(r'^(\s*)'+re.escape(access)+r'\[(.*)\]\s*=\s*(.*);[ \t]*$', re.MULTILINE)
            source, count = store.subn(r'\1'+function+r'(uint(\2),\3);', source)
            if not count:
                raise ValueError('sparse scatter needs scalar stores and no loads')
            signature = f'void {function}(uint index, uint value)'
            missing, access_word = 'return;', 'word.value = value; return;'
        else:
            source = replace_sparse_loads(source, access, function)
            signature = f'uint {function}(uint index)'
            missing, access_word = 'return 0u;', 'return word.value;'
        if re.search(r'\b'+re.escape(name)+r'\s*\.', source):
            raise ValueError('sparse scatter needs scalar stores and no loads' if writable else
                             'sparse storage binding has an unsupported access')
        replacement = f'''layout({layout}) readonly buffer {binding['name']} {{
    uvec4 header;
    DmSparseSegment segments[];
}} {name};
{signature} {{
    if (index > 0x3fffffffu) {missing}
    uint offset = index * 4u;
    for (uint i = 0; i < {name}.header.x; ++i) {{
        DmSparseSegment segment = {name}.segments[i];
        if (offset < segment.lo) {missing}
        if (offset < segment.hi) {{
            DmSparseWord word = DmSparseWord(segment.address + uint64_t(offset - segment.lo));
            {access_word}
        }}
    }}
    {missing}
}}
'''
        source = declaration.sub(lambda _: replacement, source, count=1)
    first_line = source.index('\n') + 1
    prefix = ('#extension GL_EXT_buffer_reference : require\n'
              '#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require\n')
    source = source[:first_line] + prefix + source[first_line:]
    first_declaration = re.search(r'\blayout\(', source).start()
    source = (source[:first_declaration] +
              'struct DmSparseSegment { uint64_t address; uint lo; uint hi; };\n'
              'layout(buffer_reference, std430, buffer_reference_align=4) buffer DmSparseWord { uint value; };\n' +
              source[first_declaration:])
    extension = {'cs': 'comp', 'vs': 'vert', 'ps': 'frag'}[stage]
    glsl = path.with_suffix('.' + extension)
    glsl.write_text(source)
    # Keep the large fragment address lookup out of line. Inlining it into
    # every translated load can exhaust the Adreno compiler's heap.
    optimization = '-Od' if stage == 'ps' else '-Os'
    subprocess.run(['glslangValidator','-V','--target-env','vulkan1.2',optimization,'-S',extension,str(glsl),'-o',str(path)],
                   check=True, capture_output=True)
    subprocess.run(['spirv-val','--target-env','vulkan1.2',str(path)],check=True,capture_output=True)
    return path.read_bytes()

def main():
    global a, GAME, FACTS, MAP, XLATE_DLL
    import dmsh_facts   # reads DM_GAME when the CLI runs; reflection helpers can be imported without a profile
    a = ap.parse_args()
    if a.reuse_translated and not a.reuse_translated.is_dir():
        ap.error(f'raw translation directory does not exist: {a.reuse_translated}')
    GAME = dmsh_chain.load_game(); FACTS = dmsh_facts.load()
    MAP = str(GAME.table('shader_map.tsv'))
    reworks = shader_reworks(GAME.dir)
    XLATE_DLL = a.xlate or str(TOOLS / 'dmsh_xlate_bin/dmsh_xlate.dll')
    loc = {}
    for ln in open(MAP, encoding='utf-8'):
        c = ln.rstrip('\n').split('\t')
        if len(c) > 4 and c[0].endswith('.bin'): loc.setdefault(c[3], (c[0], int(c[1])))
    cap = {k: v for k, v in captured(a.capture).items() if k not in loc}
    if cap: print(f'{len(cap)} shaders captured at run time: {" ".join(f"{k} ({st})" for k, (st, _) in sorted(cap.items()))}', flush=True)
    selected = a.keys.split(',') if a.keys else [*loc, *cap]
    keys = sorted(k for k in selected if k in loc or k in cap)
    try:
        layer_rules = layer_index_spv.read_rules(GAME.table('android-layer-varyings.tsv'))
    except ValueError as error:
        raise SystemExit(f'[RED] {error}') from error
    if a.keys:
        layer_rules = {k: layer_rules[k] for k in selected if k in layer_rules}
    for k in sorted(set(reworks) - set(loc)): print(f"[RED] {k}: the profile's patches.py changes this shader, and this version of the game does not have it", flush=True)
    packs = {}
    w = tempfile.mkdtemp(prefix='shvk_', dir=os.environ.get('WORK'))
    jobs, c1s, stages = {}, {}, {}
    unparseable = collections.Counter()
    for k in keys:
        if k in cap: stages[k], rec = cap[k]
        else:
            name, idx = loc[k]
            if name not in packs: packs[name] = records(open(os.path.join(a.pkg, name), 'rb').read())
            stages[k], rec = name[:2], packs[name][idx]
        try:
            jobs[k], c1s[k] = job_for(k, stages[k], rec, w)
        except ValueError as e:
            unparseable[f'{e}'] += 1
            print(f'[RED] {k}: {e}', flush=True)
            continue
        if 'nvn2_mesh' in jobs[k]: stages[k] = 'ts' if jobs[k]['nvn2_mesh']['kind'] == 6 else 'ms'
    keys = [k for k in keys if k in jobs]
    for job in jobs.values():
        job['wide_gmem_map'] = True
        job['uniform_image_handles'] = True
        job['gather_bias'] = 8   # 1/512 texel: Adreno rounds a gather exactly on a texel centre the other way than NVIDIA (dmsh_xlate QueryHostGatherBiasPrecision)
        if a.nvn2_ubo_handles and job.get('arch') == 'sm86':
            job['ubo_handles' if job['stage'] == 'cs' else 'ubo_texel_buffers'] = True
        if a.indexed_gmem_map:
            job['indexed_gmem_map'] = True
        if a.ampere_attribute_bridge and job.get('arch') == 'sm86' and job['stage'] == 'ps':
            job['ampere_attribute_bridge'] = True
    chunks = [keys[i::a.jobs] for i in range(a.jobs) if keys[i::a.jobs]]
    def xl(ch):
        jp = os.path.join(w, f'job_{abs(hash(ch[0]))}.json'); json.dump([jobs[k] for k in ch], open(jp, 'w'))
        return subprocess.run([a.dotnet, XLATE_DLL, jp, w], capture_output=True, text=True, errors='replace')
    translated = a.reuse_translated or Path(w)
    if a.reuse_translated:
        print(f'reusing raw translation from {translated}', flush=True)
        rs = []
    elif chunks:
        print(f'translating {len(keys)} shaders in {len(chunks)} batches ...', flush=True)
        with cf.ThreadPoolExecutor(len(chunks)) as ex: rs = list(ex.map(xl, chunks))
    else:
        ap.error('no shader records match the requested keys')
    errs = collections.Counter()
    for r in rs:
        for ln in r.stderr.splitlines():
            if ln.strip(): errs[ln.strip()[:120]] += 1
    bundle, fails = BundleWriter(a.out), collections.Counter()
    spvs, virtual_bindings = SpvFiles(w), {}
    raw_spv = {k: translated / (k + '.spv') for k in keys if (translated / (k + '.spv')).is_file()}
    if a.optimize_large:
        large = [k for k, path in raw_spv.items() if path.stat().st_size >= 256 << 10]
        print(f'optimizing {len(large)} large modules while preserving their bindings and interfaces ...', flush=True)
        def optimize(k):
            source, target = raw_spv[k], Path(w) / (k + '.opt.spv')
            try:
                optimize_spirv(source, target)
            except (ValueError, subprocess.SubprocessError) as error:
                return k, source, str(error)
            return k, target if target.stat().st_size < source.stat().st_size else source, None
        rejected = []
        with cf.ThreadPoolExecutor(a.jobs) as ex:
            for k, path, error in ex.map(optimize, large):
                raw_spv[k] = path
                if error: rejected.append((k, error))
        print(f'optimized {sum(path.name.endswith(".opt.spv") for path in raw_spv.values())} of {len(large)} large modules '
              f'({len(rejected)} rejected)', flush=True)
        for k, error in rejected[:8]: print(f'[RED] {k}: optimization skipped ({error})', flush=True)
    hmma_modules = hmma_calls = 0
    for k in keys:
        if k not in raw_spv: fails['no output'] += 1; continue
        spvs[k] = formatless_image_capabilities(raw_spv[k].read_bytes())[0]
        if 'tess_modes' in jobs[k]:
            spvs[k] = set_tessellation_modes(spvs[k], jobs[k]['tess_modes'])
        if stages[k] == 'cs':
            optimized, count = hmma_spv.lower(spvs[k])
            if count:
                checked = Path(w) / (k + '.hmma.spv');checked.write_bytes(optimized)
                subprocess.run(['spirv-val','--target-env','vulkan1.2',str(checked)],check=True,capture_output=True)
                spvs[k] = optimized;hmma_modules += 1;hmma_calls += count
    if hmma_modules: print(f'HMMA vector gathers: {hmma_calls} calls in {hmma_modules} compute modules (two retained tiles)',flush=True)
    # A vertex shader gets the outputs its paired pixel shaders read but it does not write: NVN lets the pixel stage read an unwritten attribute (it reads
    # 0,0,0,1), Vulkan refuses to link the pair. dmsh_build.py vs_pad does the same for the Mac chain on MSL text; here it is the SPIR-V (porttools/android/
    # dmsv_pad.py). The pairs are the profile's shader_pairs.tsv, which the split writes from each BNSH variation.
    pairs = collections.defaultdict(list)
    if GAME.table('shader_pairs.tsv').exists():
        for ln in open(GAME.table('shader_pairs.tsv'), encoding='utf-8'):
            c = ln.split()
            if len(c) >= 2 and not ln.startswith('#'): pairs[c[0]].append(c[1])
    def wrap_mesh(k):
        """Compose and compile one native task/mesh program. Independent per key, and slow (glslang optimizes the whole body), so the caller runs these in parallel."""
        info = jobs[k].get('nvn2_mesh')
        if info['kind'] == 7:
            read_mask = 0
            for pixel in pairs[k]:
                if pixel in spvs: read_mask |= spirv_bindings(spvs[pixel])[2][1][0]
            written = {(x-32)//4 for x in info['vertex_lines'] + info['primitive_lines'] if x >= 32}
            info['extra_outputs'] = [x for x in range(32) if read_mask >> x & 1 and x not in written]
        try:
            source = subprocess.run([str(TOOLS/'spirv_cross_bin/spirv-cross'), str(raw_spv[k]), '--vulkan-semantics', '--version', '460'], check=True, capture_output=True, text=True).stdout
            if a.virtual_atlas: source, virtual_bindings[k] = atlas_glsl.compose(source, stages[k])
            source = nvn2_mesh.compose(source, info, 0 if info['kind'] == 6 else 2)
            glsl = Path(w)/(k+('.task' if info['kind'] == 6 else '.mesh')); glsl.write_text(source)
            target = Path(w)/(k+'.native.spv')
            subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', '-Os', '-S', glsl.suffix[1:], str(glsl), '-o', str(target)], check=True, capture_output=True)
            subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(target)], check=True, capture_output=True)
            return k, target.read_bytes()
        except (subprocess.CalledProcessError, ValueError, OSError) as e:
            fails[f'mesh wrap: {e}'] += 1
            print(f'[RED] {k}: native task/mesh wrap failed ({e})', flush=True)
            return k, None
    mesh_keys = [k for k in spvs if 'nvn2_mesh' in jobs[k]]
    if a.virtual_atlas or len(mesh_keys) < 2:
        for k in mesh_keys:
            k, data = wrap_mesh(k)
            if data is None: spvs.pop(k, None)
            else: spvs[k] = data
    else:
        with cf.ThreadPoolExecutor(min(a.jobs, len(mesh_keys))) as ex:
            for k, data in ex.map(wrap_mesh, mesh_keys):
                if data is None: spvs.pop(k, None)
                else: spvs[k] = data
    padded, added, skipped = 0, 0, 0
    attribute_bridges = {}
    for k in list(spvs):
        if not jobs[k].get('ampere_attribute_bridge'): continue
        try:
            spvs[k], geometry = ampere_attribute_bridge.build(spvs[k], Path(w)/(k+'.bridge.spv'))
        except (ValueError, subprocess.CalledProcessError) as error:
            fails['raw vertex bridge'] += 1
            print(f'[RED] {k}: raw vertex bridge rejected ({error})', flush=True)
            del spvs[k]
            continue
        if geometry: attribute_bridges[k] = geometry
    if attribute_bridges: print(f'generated {len(attribute_bridges)} raw vertex geometry stages', flush=True)
    # Some devices expose no vertex subgroups. Only use singleton execution
    # where the profile has verified that the algorithm works with one lane.
    single_lane = set(GAME.words('shader_vertex_single_lane', ''))
    for k in sorted(single_lane.intersection(keys)):
        if stages.get(k) != 'vs' or k not in spvs:
            raise SystemExit(f'[RED] {k}: missing vertex shader for single-lane subgroup lowering')
        shader = Path(w) / (k + '.single-lane.spv')
        shader.write_bytes(spvs[k])
        if not spv_single_lane(shader):
            raise SystemExit(f'[RED] {k}: unsupported single-lane subgroup lowering')
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(shader)], check=True)
        spvs[k] = shader.read_bytes()
        print(f'{k}: lowered vertex subgroup operations to single lanes', flush=True)
    for k in list(spvs):
        if stages[k] != 'vs': continue
        spvs[k] = dmsv_pad.init_vertex_outputs(vertex_base_instance(spvs[k]))
        if k not in pairs: continue
        new, plus, skip = dmsv_pad.pad(spvs[k], [spvs[p] for p in pairs[k] if p in spvs and p not in attribute_bridges])
        if plus: spvs[k] = new; padded += 1; added += len(plus); skipped += len(skip)
    if padded: print(f'padded {padded} vertex shaders with {added} outputs their pixel stages read ({skipped} locations of a type not padded)', flush=True)
    for k, (stage, location, component) in layer_rules.items():
        if k not in spvs or stages.get(k) != stage:
            raise SystemExit(f'[RED] {k}: missing translated {stage} shader for layer varying {location}.{component}')
        try:
            lowered = layer_index_spv.lower(spvs[k], stage, location, component)
            spvs[k] = layer_index_spv.trim_per_vertex(lowered, stage)
        except ValueError as error:
            raise SystemExit(f'[RED] {k} ({stage}): {error}') from error
        print(f'{k}: carry layer varying {location}.{component} as a numeric float', flush=True)
    trimmed = trim_geometry_distances(spvs, stages, layer_rules)   # the layer rules above trimmed theirs already
    if trimmed: print(f'trimmed unused clip and cull distances from {trimmed} geometry shaders', flush=True)
    expression_blobs, expression_offsets, unread = {}, {}, {}
    for k in list(spvs):
        res_path=translated/(k+'.res.json')
        res=json.loads(res_path.read_text()) if res_path.exists() else {}
        # The translator removes a read whose handle it cannot trace and only notes it: two such reads took green and blue out of Stellar Blade's light on hair, unseen for weeks
        if n := sum('Failed to find handle source' in note for note in res.get('notes', ())): unread[k] = n
        resources={b['binding']:classify(stages[k],b,res) for b in spirv_bindings(spvs[k])[0]}
        try:
            if a.nvn2_ubo_handles and jobs[k].get('arch') == 'sm86' and stages[k] == 'cs':
                spvs[k] = nvn2_ubo_handles.lower(spvs[k], resources, c1s[k])
                resources = {b['binding']: classify(stages[k], b, res) for b in spirv_bindings(spvs[k])[0]}
            writable=any(x['flags']&1 for x in res.get('sbufs',[]))
            try:
                lowered,recipes=texture_expr.lower(spvs[k],resources,writable)
            except ValueError:
                if stages[k] != 'ps': raise
                lowered,recipes=shadow_pool.lower(spvs[k],resources,Path(w)/(k+'.shadow'),writable)
        except (ValueError,subprocess.CalledProcessError) as error:
            fails['uniform texture expression: '+str(error)]+=1
            print(f'[RED] {k}: texture handle extraction rejected ({error})',flush=True)
            del spvs[k];continue
        if recipes:
            spvs[k]=lowered;blob=b'';offsets={}
            for name,program in recipes.items():offsets[name]=[len(blob),len(program)];blob+=program
            expression_blobs[k]=blob;expression_offsets[k]=offsets
            checked=Path(w)/(k+'.expressions.spv');checked.write_bytes(lowered)
            subprocess.run(['spirv-val','--target-env','vulkan1.2',str(checked)],check=True,capture_output=True)
    if a.virtual_atlas:
        wrapped = [k for k in spvs if 'nvn2_mesh' not in jobs[k] and any(b['type']=='sampled' and b['dim']==1 for b in spirv_bindings(spvs[k])[0])]
        def wrap(k):
            try: return compile_atlas(spvs[k], stages[k], Path(w)/(k+'.atlas.spv'))
            except (ValueError, subprocess.CalledProcessError) as error: return error
        with cf.ThreadPoolExecutor(a.jobs) as ex:
            for k, done in zip(wrapped, ex.map(wrap, wrapped)):
                if isinstance(done, Exception):
                    fails['atlas wrap: '+str(done)] += 1
                    print(f'[RED] {k}: atlas wrap rejected ({done})', flush=True)
                    del spvs[k]
                else: spvs[k], virtual_bindings[k] = done
    negations = negated = walks = 0
    for k in keys:
        if k not in spvs: continue
        spv = formatless_image_capabilities(spvs.pop(k))[0]; res_p = translated / (k + '.res.json')
        res = json.load(open(res_p)) if os.path.exists(res_p) else {}
        res['push_storage_extent'] = FACTS.get(k, {}).get('push_storage_extent', {})
        res['texture_expressions']=expression_offsets.get(k,{})
        binds, local, io = spirv_bindings(spv)
        st = stages[k]
        cl = [classify(st, b, res) for b in binds]
        sparse_targets = []
        for kind, writable in [('push_sparse_store', True), ('push_sparse_load', False)]:
            configured = FACTS.get(k, {}).get(kind, [])
            offsets = {configured} if isinstance(configured, str) else set(configured)
            targets = [b for b in cl if b['kind'] == 'sbuf_push' and bool(b['rw']) == writable and
                       f"{b['reg']}:{b['off']}" in offsets and (b['off'] % 16 == 0 or b.get('push_storage_extent'))]
            if len(targets) != len(offsets):
                raise ValueError(f'{k}: verified sparse access binding is unavailable')
            sparse_targets.append(targets)
        stores, loads = sparse_targets
        if stores or loads:
            target = Path(w)/(k+'.sparse-store.spv')
            if a.sparse_load_ir and loads and not stores:
                import gmem_cache_spv
                target.write_bytes(spv)
                dump = subprocess.check_output(['spirv-dis', '--raw-id', '--no-header', str(target)], text=True)
                spv = gmem_cache_spv.lower_sparse_loads(spv, [b['binding'] for b in loads], dump)
                target.write_bytes(spv)
                subprocess.run(['spirv-val','--target-env','vulkan1.2',str(target)],check=True,capture_output=True)
            else:
                spv = compile_sparse_store(spv, stores, target, st, loads)
            if spirv_bindings(spv)[2] != io:
                raise ValueError(f'{k}: sparse access changed the stage interface')
            for target in stores + loads:
                target['sparse_store'] = True
        wide_gmem = res.get('wide_gmem_map', False) and any(b['kind']=='gmem_map' for b in cl)
        # Compute: helpers that read and write. Vertex, pixel and native mesh: read-only helpers (glslang compiles a mesh
        # helper with branches). Ocarina of Time on the Adreno 840: eight mesh shaders 13.55 -> 5.22 ms a frame,
        # 19.1 -> 22.8 fps; the pixel shaders of its 128x128 environment faces make 253 lookups a fragment, and a face
        # went 15.9 -> 6.4 ms. A helper the tool cannot prove closed keeps its uncached module.
        if st in ('vs','ps','cs','ms'):
            import gmem_cache_spv
            for binding in cl:
                if binding['kind']=='gmem_map':
                    try:
                        cached,count=gmem_cache_spv.cache_lookup(spv,binding['binding'],require_mixed=st=='cs',
                                                                map_log2=13 if wide_gmem else 12)
                    except ValueError as error:
                        if st=='cs': raise
                        print(f'{k}: raw pool lookups left uncached ({error})',flush=True);continue
                    if count:
                        checked=Path(w)/(k+'.gmem-cache.spv');checked.write_bytes(cached)
                        subprocess.run(['spirv-val','--target-env','vulkan1.2',str(checked)],check=True,capture_output=True)
                        spv=cached
                        print(f'{k}: cached raw pool lookups in {count} helpers',flush=True)
        for binding in cl:
            if binding['binding'] in virtual_bindings.get(k, []): binding['atlas'] = True
        if st in ('ts', 'ms') and any(e['kind'] == '?' for e in cl):
            raise ValueError(f'{k}: unclassified native task/mesh bindings: {cl}')
        for e in cl: kinds_all[e['kind']] += 1
        if k in reworks:
            # shortcut: the repository's spirv-cross is a macOS program; other hosts keep the game's own program until one is built there
            try: spv = rework(spv, st, Path(w) / (k + '.rework.spv'), reworks[k]); print(f"{k}: reworked by the profile's patches.py", flush=True)
            except (OSError, ValueError, AssertionError, subprocess.CalledProcessError) as e: print(f"[RED] {k}: the profile's change is left out, the game's own program stays ({str(e)[:200]})", flush=True)
        # After the last rebuild of a module (atlas wrap, sparse access, pool lookups), so that none brings the shape back, and before its reflection is read.
        # Not validated per module: the rewrite puts one instruction in another's place with the same result, and the 1,035 changed modules of a 1,513 sample
        # of Stellar Blade's all pass spirv-val.
        spv, flipped = not_compare_spv.lower(spv); negations += flipped; negated += bool(flipped)
        spv, reduced = lane_reduce_spv.lower(spv); walks += reduced
        if a.mark_read_only and any(e['type'] == 'ssbo' for e in cl):
            stored = stored_bindings(spv)
            for e in cl: e['read_only'] = e['type'] == 'ssbo' and e['binding'] not in stored
        # header words 2-4: a compute shader's local size; a vertex shader's input locations (all, signed int, unsigned int); a pixel shader's output locations
        hdr3 = (local or jobs[k].get('local') or [1, 1, 1]) if st in ('cs', 'ts', 'ms') else io[1] if st == 'vs' else io[3] if st == 'ps' else [0, 0, 0]
        info = jobs[k].get('nvn2_mesh')
        trailer = nvn2_mesh.reflection(info, spv) if info else b''
        flags = int(bool(info)) | (2 if jobs[k].get('arch') == 'sm86' else 0) | (4 if st == 'ps' and virtual_bindings.get(k) else 0)
        if wide_gmem: flags |= DMSV_WIDE_GMEM_MAP
        if k in expression_blobs: flags |= texture_expr.ENTRY_FLAG
        if any(e['kind']=='shadow_map' for e in cl): flags |= shadow_pool.ENTRY_FLAG
        if k in attribute_bridges: flags |= ampere_attribute_bridge.ENTRY_FLAG
        if stores or loads: flags |= 256  # direct sparse storage descriptor ABI
        try:
            refl = refl_bin(cl, c1s[k], hdr3) + trailer + expression_blobs.get(k,b'') + attribute_bridges.get(k,b'')
        except struct.error as e:
            fails[f'reflection does not fit the bundle ABI: {e}'] += 1
            print(f'[RED] {k}: reflection does not fit the bundle ABI ({e})', flush=True)
            continue
        bundle.add(int(k, 16), STAGES[st], spv, refl, flags)
    if unread: print(f'[RED] {sum(unread.values())} texture reads of {len(unread)} shaders have no handle the translator can trace and read 0: {" ".join(sorted(unread)[:20])}', flush=True)
    if negated: print(f'negations of a shared compare written as the opposite compare: {negations} in {negated} shaders', flush=True)
    if walks: print(f'lane walks written as clustered subgroup operations: {walks}', flush=True)
    size = bundle.close()
    print(f'{len(bundle.index)} of {len(keys)} shaders → {a.out} ({size / 2**20:.1f} MB); failed: {dict(fails)}; unparseable: {dict(unparseable)}; binding kinds: {dict(kinds_all)}')
    for e, n in errs.most_common(8): print(f'  translator: {n:5d}  {e}')

if __name__ == '__main__': main()
