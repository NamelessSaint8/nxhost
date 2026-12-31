# Mario Kart World (0400C3F00006E000), update 1.8.0. porttools/patch_nso.py applies these by the module's NSO build ID.
CUTS = {
  # main: how many steps of 1/60 s the game takes for a picture (one or two) comes from the time its own threads computed ([x19+0x128]), not from the time the picture took
  # ([x19+0xe8]). The console holds a race at 60, where the two agree. Where the GPU is the limit they do not: at 28-30 pictures a second on a Y700 the race clock ran at 52-74 %
  # of real time, with the picture's time at 95-99 % (main+0x37c8438 counts the steps, 60 a second; 2026-12-29).
  'd00e4f399e411d0613aa8d26b1c02fef': [
    (0x69cc78, '699640f9', '697640f9', "steps per picture: ldr x9,[x19,#0x128] (computing time) → ldr x9,[x19,#0xe8] (the picture's time)"),
  ],
}

# How general each patch is and could be (devtools/docs_patches.py "Binding", listed in docs/engine/agents/game-patches.md)
BINDING = [
    {'what': "Steps per picture from the picture's own time", 'now': 'build', 'goal': 'unreviewed', 'purpose': 'frame rate',
     'why': 'the instruction sits in the game\'s own frame loop; no other build of the game has been looked at'},
]
