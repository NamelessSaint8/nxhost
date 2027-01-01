#!/usr/bin/env python3
"""The movie player's shaders of Luigi's Mansion 2 HD 1.0.0, from the player's own dump.

The game compiles them when a movie starts, with the compiler in its own files. This runs that compiler on the Mac in Unicorn and keeps its four outputs,
which shader_split.py then reads through DM_GLSLC_CAPTURE. The addresses belong to this one build of main (game.tsv has its ID, build.sh checks it).
Usage: movie_shaders.py <ExeFS folder> <output folder> [0|1]   (no last argument: both kinds of movie)
"""
from pathlib import Path
import struct
import subprocess
import sys
from collections import Counter

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'devtools'))
from aarch32_sdk_hooks import CODE_BASE, MODULE_NAMES, ELF32_SYMBOL, module_layout, read_module
from unicorn import Uc, UcError, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_INVALID, UC_HOOK_INTR
from unicorn.arm_const import *

exefs, result_dir = Path(sys.argv[1]), Path(sys.argv[2])
if len(sys.argv) == 3:   # one process for each kind: a run ends inside the compiler
    for mode in '01': subprocess.run([sys.executable, __file__, *sys.argv[1:], mode], check=True)
    sys.exit()
movie_mode = int(sys.argv[3])
cpu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
cpu.ctl_set_cpu_model(UC_CPU_ARM_MAX)
modules, global_symbols, debug_symbols = [], {}, {}
next_module = CODE_BASE

def unpack(fmt, data, off):
    return struct.unpack_from('<' + fmt, data, off)

for name in MODULE_NAMES:
    path = exefs / name
    if not path.exists(): continue
    mod, next_module = module_layout(path, next_module)
    image = bytearray(read_module(mod))
    mod0, = unpack('I', image, 4)
    dyn = mod0 + unpack('i', image, mod0 + 4)[0]
    tags = {}
    while (pair := unpack('II', image, dyn))[0]:
        tags[pair[0]] = pair[1]
        dyn += 8
    h, strs, sym = (tags[k] for k in (4, 5, 6))
    symbols = []
    _, count = unpack('II', image, h)
    for i in range(count):
        no, value, size, flags, visibility, section = ELF32_SYMBOL.unpack_from(image, sym + 16 * i)
        nm = bytes(image[strs + no:image.index(0, strs + no)]).decode()
        symbols.append((nm, value, section, flags >> 4))
        if i and nm and section and flags >> 4:
            address = mod.address + value if section != 0xfff1 else value
            debug_symbols[(name, nm)] = address
            if nm not in global_symbols or global_symbols[nm][1] == 2:
                global_symbols[nm] = address, flags >> 4
    modules.append((mod, image, tags, symbols))

for mod, image, tags, symbols in modules:
    for ot, nt in ((17, 18), (23, 2)):
        if ot not in tags: continue
        for off, info in struct.iter_unpack('<II', image[tags[ot]:tags[ot] + tags[nt]]):
            nm, value, section, binding = symbols[info >> 8]
            a, = unpack('I', image, off)
            ty = info & 255
            address = (mod.address + value if section != 0xfff1 else value) if section else global_symbols.get(nm, (0, 0))[0]
            if ty == 23: new = mod.address + a
            elif ty == 2: new = address + a
            elif ty in (21, 22): new = address
            else: raise ValueError((mod.path.name, ty, nm))
            struct.pack_into('<I', image, off, new & 0xffffffff)
    for segment in mod.segments:
        relative = segment.address - mod.address
        cpu.mem_map(segment.address, segment.memory_size, segment.permissions)
        if segment.file_size:
            cpu.mem_write(segment.address, bytes(image[relative:relative + segment.file_size]))

stack_begin, stack_size = 0x60000000, 0x01000000
arena_start, arena_size = 0x62000000, 0x11000000
obj, tls = 0x61000000, 0x61100000
cpu.mem_map(stack_begin, stack_size, 3)
cpu.mem_map(arena_start, arena_size, 3)
cpu.mem_map(obj, 0x10000, 3)
cpu.mem_map(tls, 0x1000, 3)

regs = [UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3]
read_reg = lambda i: cpu.reg_read(regs[i])
def get_word(at):
    return struct.unpack('<I', cpu.mem_read(at, 4))[0]
def put_word(at, word):
    cpu.mem_write(at, struct.pack('<I', word))

trace_count = Counter()
allocations = {}
free_spans = {}
heap_next = arena_start
def alloc(size, alignment=16):
    global heap_next
    if alignment < 8: alignment = 8
    assert alignment.bit_count() == 1 and alignment <= 65536, alignment
    if size <= 0: size = 1
    span = (size + alignment - 1) & -alignment
    available = free_spans.get((span, alignment))
    if available:
        at = available.pop()
    else:
        at = (heap_next + alignment - 1) & -alignment
        if at + span > arena_start + arena_size:
            raise MemoryError((hex(heap_next), size, trace_count))
        heap_next = at + span
    allocations[at] = (size, span, alignment)
    return at
def free(ptr):
    sizes = allocations.pop(ptr, None)
    if sizes is not None: free_spans.setdefault(sizes[1:], []).append(ptr)
def reallocate(ptr, size):
    if not size:
        free(ptr)
        return 0
    new = alloc(size)
    if ptr:
        old, _, _ = allocations[ptr]
        cpu.mem_write(new, bytes(cpu.mem_read(ptr, min(old, size))))
        free(ptr)
    return new

def native_hook(uc, pc, length, kind):
    trace_count[kind] += 1
    x, y, z, w = (read_reg(i) for i in range(4))
    if kind in ('malloc','new'): result = alloc(x)
    elif kind == 'aligned_alloc': result = alloc(x, y)
    elif kind in ('delete','free'): result = free(x) or 0
    elif kind == 'resize': result = reallocate(x, y)
    elif kind == 'mutex_create':
        put_word(x, alloc(32)); result = 0
    elif kind in ('mutex_lock','mutex_unlock','mutex_destroy'): result = 0
    elif kind == 'env': result = 0
    elif kind == 'errno': result = tls + 0x800
    else: raise ValueError(kind)
    lr = cpu.reg_read(UC_ARM_REG_LR)
    uc.reg_write(UC_ARM_REG_R0, result)
    uc.reg_write(UC_ARM_REG_PC, lr)

hooks = {
    0x8a0b0c: 'aligned_alloc', 0x8a0b24: 'free', 0x8a0b38: 'resize',
    **{debug_symbols[key]: kind for key, kind in [
        (('main','malloc'),'malloc'), (('main','free'),'free'), (('main','realloc'),'resize'),
        (('main','_Znwj'),'new'), (('main','_ZdlPv'),'delete'),
        (('sdk','NvOsMutexCreate'),'mutex_create'), (('sdk','NvOsMutexLock'),'mutex_lock'),
        (('sdk','NvOsMutexUnlock'),'mutex_unlock'), (('sdk','NvOsMutexDestroy'),'mutex_destroy'),
        (('sdk','getenv'),'env'), (('sdk','__errno_location'),'errno'),
    ]}
}
for at, kind in hooks.items():
    cpu.hook_add(UC_HOOK_CODE, native_hook, user_data=kind, begin=at, end=at)

def on_compile_return(uc, pc, length, slot):
    status = read_reg(0)
    sp = cpu.reg_read(UC_ARM_REG_SP)
    results = get_word(sp + 0x28)
    chk = get_word(results) if results else 0
    out = get_word(results + 8) if results else 0
    print(f'compile {slot}: return={status} results={results:#x} status={chk:#x} output={out:#x}', flush=True)
    if not status or not out:
        if chk: print('compile status memory', cpu.mem_read(chk, 32).hex(), flush=True)
        cpu.emu_stop()
        return
    assert get_word(out) == 0x19866891, f'output magic {get_word(out):#x}'
    size = get_word(out + 0x44)
    assert 0x48 < size < 0x4000000
    result = result_dir / f'movie-{movie_mode}-{slot}.glslc'
    result.write_bytes(bytes(cpu.mem_read(out, size)))
    print(f'captured {size} bytes in {result}', flush=True)
    if slot == 1: cpu.emu_stop()

for stage, address in enumerate((0x8a1040, 0x8a1158)):
    cpu.hook_add(UC_HOOK_CODE, on_compile_return, user_data=stage, begin=address, end=address)

def on_bad(uc, kind, addr, size, value, ctx):
    pc = uc.reg_read(UC_ARM_REG_PC)
    lr = uc.reg_read(UC_ARM_REG_LR)
    print(f'memory error {kind} address={addr:#x} size={size} PC={pc:#x} LR={lr:#x} r0-r3={list(map(hex,(read_reg(i) for i in range(4))))}', flush=True)
    return False

def on_intr(uc, number, _):
    pc = uc.reg_read(UC_ARM_REG_PC)
    print(f'interrupt {number} pc={pc:#x}', flush=True)
    uc.emu_stop()

cpu.hook_add(UC_HOOK_MEM_INVALID, on_bad)
cpu.hook_add(UC_HOOK_INTR, on_intr)
cpu.reg_write(UC_ARM_REG_CPSR, 0x10)
cpu.cpr_write(15,0,13,0,3,0,False,tls)
cpu.cpr_write(15,0,13,0,2,0,False,tls)
cpu.cpr_write(15,0,1,0,2,0,False,0xf00000)
cpu.reg_write(UC_ARM_REG_FPEXC, 0x40000000)
sp = stack_begin + stack_size - 0x2000
cpu.reg_write(UC_ARM_REG_SP, sp)
cpu.reg_write(UC_ARM_REG_FP, sp + 0x190)
cpu.reg_write(UC_ARM_REG_R4, obj)
put_word(obj + 0xe44, movie_mode)
try:
    cpu.emu_start(0x8a0fcc, 0xffffffff, timeout=24_000_000, count=400_000_000)
except UcError as exc:
    print(exc, flush=True)
finally:
    print('stop', hex(cpu.reg_read(UC_ARM_REG_PC)), 'allocator', hex(heap_next), trace_count, flush=True)
if not all((result_dir / f'movie-{movie_mode}-{slot}.glslc').is_file() for slot in (0, 1)): sys.exit(f'no output for movie kind {movie_mode}')
