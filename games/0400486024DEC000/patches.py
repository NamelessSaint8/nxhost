# Patches for The Legend of Zelda: Ocarina of Time (Switch 2), update 1.1.1.
from nso_asm import ADRP, B

#
# Diagnostics, all read-only (engine/host/hle_svc.c).
#
#   main+0xf2722c  main's operator new (_Znwm at main+0xf271c0) failure path: x19 still holds the requested size there, and the next
#                  instructions tail-call the SDK's exception allocation with w0 = 16 (sizeof(std::bad_alloc)). This is the only place
#                  the size that could not be satisfied is readable — the throw itself carries an empty bad_alloc, and the abort that
#                  follows names neither the size nor the caller.
#   main+0x21f09b4 gRPC poll selection: "all" is the wildcard; EventFd availability decides whether its poll factory succeeds.
#   sdk+0x7780a4   the sdk's abort(): the dynsym's value 0x7780a0 is the entry the loader binds (the 0x778080 prologue before it
#                  belongs to a different function), so the gate sits on the `mov w0,w19` inside that entry. It reports the caller and,
#                  with DM_ABORT_CONT, parks the thread instead of letting the host's bionic abort end the process.
#   sdk+0x84f668   __cxa_throw's `mov x20,x1`: x1 is the type_info, whose +8 names the type, so the callback prints only the
#                  allocation failure (*St9bad_alloc) with the x29 chain of the thrower. main has no __throw_bad_alloc of its own.
#   sdk+0xba124    the message-less nn::diag abort entry: the x29 chain plus a stack scan names the code that gave up.
OBS = {
    'e0f3ccfaf50065ae4ea01eb5aeb13b1a': [   # main, update 1.1.1 (main.fixups.tsv)
        # main's malloc (main+0x14c6c90): 0x14c6cc8 is its failure path — it sets errno = 0xc (ENOMEM) and returns null — and 0x14c6ca8
        # is the normal path with the size still in x0. main's operator new[] (main+0xf204a0) is five instructions that move the size
        # from x0 to x1 before tail-calling 0x3ea70, so 0xf204a4 is its entry with the request in x0.
        (0x14c6cc8, 29 | 3 << 8, '52800189', 'malloc failure: errno = ENOMEM, returns null'),
        (0x14c6ca8, 29 | 4 << 8, 'aa0003e1', 'malloc entry: x0 is the requested size'),
        (0xf204a4, 29 | 5 << 8, 'aa0003e1', 'operator new[] entry: x0 is the requested size'),
        (0xf2722c, 29, 'aa1303e1', "operator new: x19 is the requested size, the caller is the gate's saved x30"),
        (0x21f09b4, 19, 'aa1503e0', 'gRPC poll selection: x21 is the requested strategy, x20 the all wildcard'),
    ],
}


def render_scale(ctx):
    # The scene view update has selected and clamped its scale in s1, before it rounds
    # the view dimensions. Apply the host factor here so the game's resolution controller
    # still owns the base scale. x9 and s2 are scratch here, and the next tst sets the flags.
    site = 0x31d3ff0
    ctx.site(site, '0a6d40f909a4805248314039')
    start = ctx.here()
    ctx.emit(ADRP(9, start, ctx.state))
    for word in (
        0xb9401129,  # ldr w9, [x9, #0x10]   host scale
        0x34000069,  # cbz w9, original        state not initialized
        0x1e270122,  # fmov s2, w9
        0x1e220821,  # fmul s1, s1, s2
        0xf9406d0a,  # original: ldr x10, [x8, #0xd8]
    ):
        ctx.emit(word)
    ctx.emit(B(ctx.here(), site + 4))
    ctx.put(site, [B(site, start)], 'multiply the scene view scale by DM_RENDER_SCALE')
    ctx.render_scale = 1
    ctx.frame_step = False


FRAME_STEP = {'e0f3ccfaf50065ae4ea01eb5aeb13b1a': render_scale}

BINDING = [
    {'what': 'Read-only allocator and gRPC observation gates', 'now': 'build', 'goal': 'build', 'purpose': 'runtime',
     'why': 'diagnostics at exact instructions in main 1.1.1; SDK observations live in sdk_patches.py'},
    {'what': 'Scene render scale', 'now': 'build', 'goal': 'game', 'purpose': 'rendering',
     'why': 'the scene scale and scratch registers at the view resize site in main 1.1.1'},
]
