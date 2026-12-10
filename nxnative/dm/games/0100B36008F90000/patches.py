# INAZUMA ELEVEN: Victory Road 5.0.0
from nso_asm import ADRP, B, NOP


def frame_target(ctx):
    # The game measures elapsed ticks, then optionally sleeps to enforce its own
    # cap. Ignore the sleep flag at 60 FPS and let the host pace presentation.
    lock = 0xc62ed8
    ctx.site(lock, 'c8f64039')
    start = ctx.here()
    ctx.emit(ADRP(8, start, ctx.state))
    ctx.emit(0xb9400108)  # ldr w8, [x8]
    ctx.emit(0x36c80068)  # tbz w8, #25, original (bit set only in float 60 among 0/30/60)
    ctx.emit(0x2a1f03e8)  # mov w8, wzr
    ctx.emit(B(ctx.here(), lock + 4))
    ctx.emit(0x3940f6c8)  # ldrb w8, [x22, #0x3d]
    ctx.emit(B(ctx.here(), lock + 4))
    ctx.put(lock, [B(lock, start)], 'Skip the engine sleep at a host target of 60 FPS')

    # The dynamic-resolution controller normally divides the nominal 60 FPS
    # by the interval passed to the renderer. Use 60 when host pacing takes over.
    drs = 0xc67584
    resume = drs + 12
    ctx.site(drs, '730000346202231e2118221e')
    start = ctx.here()
    ctx.emit(ADRP(9, start, ctx.state))
    ctx.emit(0xb9400129)  # ldr w9, [x9]
    ctx.emit(0x36c80089)  # tbz w9, #25, original
    ctx.emit(0x52a84e09)  # mov w9, #0x42700000
    ctx.emit(0x1e270121)  # fmov s1, w9
    ctx.emit(B(ctx.here(), resume))
    ctx.emit(0x35000053)  # cbnz w19, divide
    ctx.emit(B(ctx.here(), resume))
    ctx.emit(0x1e230262)  # ucvtf s2, w19
    ctx.emit(0x1e221821)  # fdiv s1, s1, s2
    ctx.emit(B(ctx.here(), resume))
    ctx.put(drs, [B(drs, start), NOP, NOP], 'Use the host 60 FPS target for dynamic resolution')


FRAME_STEP = {'06da764115889906075fe72eac690639': frame_target}

CUTS = {
    '06da764115889906075fe72eac690639': [
        # The storage-buffer binder uses the element size as its range. The
        # exposure kernels address 64 floats directly. Use one 256-byte
        # element so allocation and initialization both still cover 256 bytes.
        (0xf2bbd8, '020880524300805285008052', '220080524300805205208052',
         'Expose all 64 luminance samples in the exposure scratch buffer'),
    ],
}

BINDING = [{
    'what': 'Use the host 60 FPS target for the game timer and dynamic resolution',
    'now': 'build',
    'goal': 'unreviewed',
    'purpose': 'frame rate',
    'why': 'the two instruction sites were verified in the 5.0.0 main',
}, {
    'what': 'Bind the full exposure scratch buffer',
    'now': 'build',
    'goal': 'build',
    'purpose': 'rendering',
    'why': 'the 5.0.0 allocation and reduction shaders establish the exact range',
}]
