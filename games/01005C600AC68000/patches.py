# Valkyria Chronicles 4 (01005C600AC68000): the rewriter's patches of this game's own builds. engine/tools/patch_nso.py loads every profile's patches.py and applies those of a module's NSO build ID;
# CUTS, OBS and FRAME_STEP as described there ("Registered patches"). Patches of Nintendo SDK module builds are in engine/tools/sdk_patches.py
from nso_asm import ADRP, B

# Valkyria Chronicles 4 1.0.0: threads that have to do their work. The game's own thread layer (a Win32 _beginthreadex look-alike, main+0x591590) keeps a state per thread: 1 created, 2 started, 3 closed.
# Its join (main+0x591838) sets 3 first and waits for the thread after that, and a thread's entry runs its function only while the state is still 2. So a thread that is joined before it got going does
# nothing, and nobody notices. The start of the game mounts the add-on content with six such threads (main+0x73be8, thread n takes every sixth pack from n on) and joins them at once; on the Switch a
# started thread runs on a free core within microseconds, on Android its first run can take a millisecond. The first thread lost packs 1 and 7 in 2 of about 70 starts on the Legion Y700: the first
# loading picture then waits forever for DL001_book_page_info.mxe (main+0xc21c8). With every thread started 5 ms late, 4 of 4 starts hung without this cut. Both callers of the thread layer start
# their threads right after creating them (main+0x27b2f8, main+0x591120), so the check never keeps a thread from running that should not.
CUTS = {
  '3758602aa47add37a4a44b2ec770adce': [
    (0x591810, 'a1000054', '1f2003d5', 'thread entry: b.ne main+0x591824 → nop (a thread joined before its first run still does its work)'),
  ],
}

# Valkyria Chronicles 4 1.0.0: 30 fps on the Switch, with a step fixed at two 60 Hz vsyncs. main+0x21c82c(n) sets it: the base step (float main+0x1078478, int +0x1078474, main+0x4fd0dc), the
# current step (float main+0x107276c, which the game's scripts also set for slow motion, main+0x21c7f0), the step times its scale (float main+0x1072764, read at 385 places) and the present interval.
# Every scene calls it with 2, and nothing measures the frame. So the game's speed followed the frame rate: action points spent by running on the Legion Y700, 57.9 a second at 30 fps, 76 at 40 fps
# with the step at 2, 37.9 at 40 fps with the step at 1 (what the published 60 fps cheat sets), so 60 fps that did not hold was slow motion.
# With the stubs the host picks the step, the vsyncs the frame stays on screen. The first runs once a frame, where the application's update reads the step (main+0x400774): it scales the base, current
# and scaled steps from the old base to the host's, which keeps a script's slow motion in proportion, and counts the vsyncs stepped. The second gives a scene's call the host's step instead of its own.
# x9, x16, x17 and s0 to s2 are dead at the first site (the function's start; only x0 is an argument), x16 and x17 at the second.
def frame_step(ctx):
    here, emit, state = ctx.here, ctx.emit, ctx.state
    ctx.site(0x400788, '000140bd'); ctx.site(0x21c838, 'f303002a')
    start = here(); emit(ADRP(16, here(), state))
    for w in (0xb9400211,    # ldr w17,[x16]           target fps (float bits; 0 = off)
              0x340002b1,    # cbz w17,orig
              0xb9402211,    # ldr w17,[x16,#0x20]     step in vsyncs
              0x34000271,    # cbz w17,orig            not decided yet
              0xf9401a09,    # ldr x9,[x16,#0x30]
              0x8b110129,    # add x9,x9,x17
              0xf9001a09):   # str x9,[x16,#0x30]      vsyncs stepped
        emit(w)
    emit(ADRP(9, here(), 0x1078000))
    for w in (0xbd447921,    # ldr s1,[x9,#0x478]      the base step so far
              0x1e202028,    # fcmp s1,#0.0
              0x5400018d,    # b.le orig               no scene has set one yet
              0x1e230220,    # ucvtf s0,w17
              0xbd047920):   # str s0,[x9,#0x478]
        emit(w)
    emit(ADRP(9, here(), 0x1072000))
    for off in (0x76c, 0x764):   # the current step and the scaled one: times new / old (multiplied first: exact when the value is the base step)
        emit(0xbd400122 | off // 4 << 10)                                # ldr s2,[x9,#off]
        emit(0x1e200842); emit(0x1e211842)                               # fmul s2,s2,s0; fdiv s2,s2,s1
        emit(0xbd000122 | off // 4 << 10)                                # str s2,[x9,#off]
    emit(0xbd400100); emit(B(here(), 0x40078c))                          # orig: ldr s0,[x8]; back
    ctx.put(0x400788, [B(0x400788, start)], "frame step: once a frame, the game's steps follow the host's vsyncs (state page target fps; 0 = the game's own)")
    start = here(); emit(ADRP(16, here(), state))
    for w in (0xb9400211,    # ldr w17,[x16]
              0x34000091,    # cbz w17,orig
              0xb9402211,    # ldr w17,[x16,#0x20]
              0x34000051,    # cbz w17,orig
              0x2a1103e0,    # mov w0,w17
              0x2a0003f3):   # orig: mov w19,w0
        emit(w)
    emit(B(here(), 0x21c83c))
    ctx.put(0x21c838, [B(0x21c838, start)], "frame step: a scene's own step (2) gives way to the host's vsyncs")

FRAME_STEP = {'3758602aa47add37a4a44b2ec770adce': frame_step}

# How general each patch is and could be (engine/tools/docs_patches.py "Binding", listed in docs/engine/agents/game-patches.md): what, its binding now, the loosest it could have (goal),
# purpose, why; blocked or kept: why the gap stays open (cannot close yet, or left open on purpose); checked: what was checked on game files (else a judgement)
BINDING = [
    {'what': 'thread entry: the check that skips a thread already joined', 'now': 'build', 'goal': 'game', 'purpose': 'race',
     'why': "the game's own thread layer; a function-matched rule could carry it over updates (none exist)"},
    {'what': 'frame step', 'now': 'build', 'goal': 'game', 'purpose': 'frame rate',
     'why': "the game's own fixed step",
     'blocked': 'frame-step stubs have no function-matched form yet'},
]
