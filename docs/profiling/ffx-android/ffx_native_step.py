"""Build the opt-in FFX Overpass timing experiment from the exact Android NRO."""
import argparse
import hashlib
import struct
import subprocess
from pathlib import Path


ORIGINAL_SHA = "b4f8f39e94e2270e2b470fd7779fda86fea883f033d6b6c0df4469ce75f7f59c"
BUILD = bytes.fromhex("ecf2b302c9dbba3f7ded988ff47d68d6")
CALL, ORIGINAL_PLT, STUB, TEXT_END = 0xdc0, 0x878048, 0x8e2c00, 0x8e3000


def branch(pc, dest, *, link):
    if (dest - pc) % 4 or not -(1 << 27) <= dest - pc < 1 << 27:
        raise ValueError("AArch64 branch out of range")
    return struct.pack("<I", ((0x94000000 if link else 0x14000000) |
                             (((dest - pc) >> 2) & 0x03ffffff)))


def make_stub():
    # Phyre supplies elapsed application time after the current update and its
    # delta. Differences of absolute 30 Hz tick indices carry fractional time
    # between renders without touching the app's state or introducing globals.
    # x19 is the FFXApplication object at this one verified call site. Only
    # caller-saved integer/vector registers and flags are used. LR passes
    # through to the ordinary callee (or returns to FFXApplication::animate).
    asm = f"""
        .text
        .balign 4
    stub:
        // SetFlipVSyncInterval writes the guest's requested interval.
        adrp x9, #{0x112a000-(STUB & ~4095)}
        ldr w10, [x9, #0xa0]
        cmp w10, #2
        b.ne original
        // Restrict this experiment to a controllable player on the field.
        adrp x9, #{0x39d63000-(STUB & ~4095)}
        ldr x10, [x9, #0x930]
        cbz x10, original
        adrp x9, #{0x1150000-(STUB & ~4095)}
        ldr w10, [x9, #0x344]
        cbz w10, original
        adrp x9, #{0x39adb000-(STUB & ~4095)}
        ldr w10, [x9, #0xcac]
        cbnz w10, original
        // Application-measured FPS distinguishes the standard 30 Hz path
        // from the Overpass host-60 experiment. PApplication::frame computes
        // this field from elapsed time and frame count.
        ldr s2, [x19, #0x40]
        mov w9, #0x42340000  // 45.0f
        fmov s3, w9
        fcmp s2, s3
        b.le original
        // Preserve pause and exceptional or long frame handling.
        fcmp s0, #0.0
        b.le original
        fmov s3, #0.25
        fcmp s0, s3
        b.hs original
        ldr s1, [x19, #0x28]
        fcmp s1, s0
        b.lt original
        // PApplication stores its last timestamp in float32 and forms the
        // current delta against it. Round the reconstructed prior timestamp
        // to that same precision before converting the two values to ticks.
        fsub s2, s1, s0
        fcvt d1, s1
        fcvt d2, s2
        fmov d3, #30.0
        fmul d1, d1, d3
        fmul d2, d2, d3
        fcvtzs x9, d1
        fcvtzs x10, d2
        subs x9, x9, x10
        b.le skipped
        scvtf d0, x9
        fdiv d0, d0, d3
        fcvt s0, d0
    original:
        b stub + ({ORIGINAL_PLT - STUB})
    skipped:
        mov w0, wzr
        ret
    """
    # Read the ELF object's text from stdout. Internal labels and the PC-relative
    # branch constant require no linked symbols or runtime relocations.
    obj = subprocess.run(
        ["clang", "-target", "aarch64-none-elf", "-x", "assembler", "-c", "-o", "-", "-"],
        input=asm.encode(), check=True, stdout=subprocess.PIPE,
    ).stdout
    if obj[:6] != b"\x7fELF\x02\x01":
        raise ValueError("expected little-endian ELF64 from clang")
    table = struct.unpack_from("<Q", obj, 40)[0]
    stride, count, names_index = struct.unpack_from("<HHH", obj, 58)
    sections = [struct.unpack_from("<IIQQQQIIQQ", obj, table + i * stride) for i in range(count)]
    names = sections[names_index]
    strings = obj[names[4]:names[4] + names[5]]
    text = None
    for name_offset, _, _, _, offset, size, *_ in sections:
        name = strings[name_offset:strings.index(0, name_offset)]
        if name == b".text":
            text = obj[offset:offset + size]
        if name in (b".rel.text", b".rela.text") and size:
            raise ValueError("unexpected assembler relocations")
    if not text or text[-12:-8] != branch(STUB + len(text) - 12, ORIGINAL_PLT, link=False):
        raise ValueError("generated stub does not tail-call the original updateFFX PLT")
    return text


def build(source, dest):
    data = bytearray(source.read_bytes())
    if hashlib.sha256(data).hexdigest() != ORIGINAL_SHA or data[0x40:0x50] != BUILD:
        raise ValueError("unrecognized FFX Android NRO 484")
    if data[0x10:0x14] != b"NRO0" or struct.unpack_from("<II", data, 0x20) != (0, TEXT_END):
        raise ValueError("unexpected executable mapping")
    if data[CALL-4:CALL+8] != bytes.fromhex("602e40bd a2dc2194 68725639"):
        raise ValueError("unexpected animate / updateFFX call or surrounding code")
    if data[CALL:CALL+4] != branch(CALL, ORIGINAL_PLT, link=True):
        raise ValueError("displaced instruction does not call updateFFX")
    text = make_stub()
    if STUB + len(text) > TEXT_END or any(data[STUB:TEXT_END]):
        raise ValueError("executable tail padding is occupied")
    if dest.resolve() == source.resolve():
        raise ValueError("the experimental module requires a separate output path")
    data[STUB:STUB+len(text)] = text
    data[CALL:CALL+4] = branch(CALL, STUB, link=True)
    with dest.open("xb") as output:
        output.write(data)
    print(f"{hashlib.sha256(data).hexdigest()}  {dest.name}")
    print(f"stub {STUB:#x}+{len(text):#x}, original call {CALL:#x} to {ORIGINAL_PLT:#x}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    try:
        build(args.source, args.out)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.error(str(error))
