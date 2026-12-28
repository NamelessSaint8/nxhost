# Kingdoms of Amalur: Re-Reckoning (0100EF50132BE000): the rewriter's patches of this game's own builds. engine/tools/patch_nso.py loads every profile's patches.py and applies those of a module's NSO
# build ID; CUTS as described there ("Registered patches")

# Kingdoms of Amalur: Re-Reckoning 1.0.7: the GPU works through. The end of a frame (main+0x8b40b0) closes the frame's command buffer, waits for the fence of the frame before, and only then submits,
# presents, and waits for the window acquire's sync. The GPU is then idle in every frame from the end of one frame's work until the next one's first commands arrive, which the Switch's 33 ms hide.
# On the Legion Y700 the CPU sat in that wait for 6 to 7.5 ms a frame, the GPU stayed at 382 to 500 MHz of 826, and the first area ran at 52 to 56 fps at 1080p.
# The two waits change places: the acquire's sync before the submission, the frame before after the present. Both are still over when the function returns, before the game records into that frame's
# command memory and constants again. In between the function read the GPU time of the frame before into renderer+0x7ca8, which nothing reads: skipped, as that frame may still be running there.

# The same build: a draw's channel mask holds for all its colour targets. The function that makes a blend state (main+0x8b4430) turns blending on for targets 0 to 3 but gives the mask to target 0 only.
# The marks on the ground are drawn into the surface colour and the self-lit colour with "colour only, no alpha", so they blended into the self-lit alpha, which is a material number: the final shader
# of Reckoning mode (336324ad1a2cd88d) reads each material's tint from a small table with it. The glow under the player ran that number through other materials' values: hard red, yellow and black
# patches on the ground for as long as it lasted. The setter now runs for targets 7 to 0 in place of the call that sets the defaults (x30 points at the loop's head, so no word is needed after the call).
CUTS = {
  'fa48b344ed72f24d04d6e68aac012f76': [
    (0x8b4154, '0001098b', '1601098b', 'end of frame: add x0,x8,x9 → add x22,x8,x9 (the fence of the frame before, kept for after the present)'),
    (0x8b4158, '080340f9', '082c8b52', 'end of frame: ldr x8,[x24] → mov w8,#0x5960'),
    (0x8b415c, '00013fd6', '6002088b', "end of frame: blr x8 → add x0,x19,x8 (the acquire's sync, waited for here instead)"),
    (0x8b4160, 'e80280b9', '080340f9', 'end of frame: ldrsw x8,[x23] → ldr x8,[x24] (nvnSyncWait)'),
    (0x8b4164, '694e7ef9', '00013fd6', 'end of frame: ldr x9,[x19,#0x7c98] → blr x8'),
    (0x8b4168, 'f95e00f0', '18000014', 'end of frame: adrp x25 → b main+0x8b41c8 (past the GPU time of the frame before, which nothing reads)'),
    (0x8b4328, '082c8b52', '1f2003d5', 'end of frame: mov w8,#0x5960 → nop'),
    (0x8b432c, '6002088b', 'e00316aa', 'end of frame: add x0,x19,x8 → mov x0,x22 (wait for the frame before only after this one is submitted and presented)'),
    (0x8b4584, 'e80740f9', '14018052', 'blend state: ldr x8,[sp,#8] → mov w20,#8 (targets left)'),
    (0x8b4588, '00510091', '94060071', "blend state: add x0,x8,#0x14 → subs w20,w20,#1 (the loop's head)"),
    (0x8b458c, '085f0090', '04020054', 'blend state: adrp x8 → b.mi main+0x8b45cc (all targets done)'),
    (0x8b4590, '086143f9', 'deffff10', "blend state: ldr x8,[x8,#0x6c0] → adr x30,main+0x8b4588 (the setter returns to the loop's head)"),
    (0x8b4594, '080140f9', '02000014', 'blend state: ldr x8,[x8] → b main+0x8b459c (past the call that sets the defaults)'),
    (0x8b45c4, 'e1031f2a', 'e103142a', 'blend state: mov w1,wzr → mov w1,w20 (this target, not always 0)'),
    (0x8b45c8, '00013fd6', '00011fd6', 'blend state: blr x8 → br x8 (nvnChannelMaskStateSetChannelMask)'),
  ],
}

# How general each patch is and could be (engine/tools/docs_patches.py "Binding", listed in docs/engine/agents/game-patches.md): what, its binding now, the loosest it could have (goal),
# purpose, why; blocked or kept: why the gap stays open (cannot close yet, or left open on purpose); checked: what was checked on game files (else a judgement)
BINDING = [
    {'what': 'end of frame: the wait for the frame before moves behind the submission', 'now': 'build', 'goal': 'game', 'purpose': 'frame rate',
     'why': "the game's own renderer; a function-matched rule could carry it over updates (1.0.7 is the newest)"},
    {'what': "blend state: the channel mask goes to every colour target, not only the first", 'now': 'build', 'goal': 'game', 'purpose': 'rendering',
     'why': "the game's own renderer; a function-matched rule could carry it over updates (1.0.7 is the newest)"},
]
