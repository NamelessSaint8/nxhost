# Mario Kart World (0400C3F00006E000), update 1.8.0. porttools/patch_nso.py applies these by the module's NSO build ID.
import re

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
    {'what': "FSR 1.0 in the scene's last step (`SHADER_GLSL`)", 'now': 'game', 'goal': 'game', 'purpose': 'rendering',
     'why': "the shader's own code hash; an update that changes the shader keeps the game's program, and the build says so"},
]

# cacbc7cf09dc4227 puts the finished scene on the 1920x1080 picture: one bilinear sample, then the tone curve. Wherever that enlarges the scene, FSR 1.0's EASU takes the sample's place.
# The game's own setting for this does nothing in races
def enlarge_with_fsr(source, easu):
    source, n = re.subn(r'( +)(\w+) = texture\(fp_t_tcb_8, (\w+)\);\n', r'''\g<0>\1ivec2 dm_n = textureSize(fp_t_tcb_8, 0).xy; vec2 dm_step = fwidth(\3.xy) * vec2(dm_n);
\1if (max(dm_step.x, dm_step.y) < 0.98) \2.rgb = dm_easu(\3.xy * vec2(dm_n) - 0.5, ivec2(0), dm_n - 1);
''', source)
    assert n == 1 and source.count('void main()\n{') == 1, 'not the program this was written for'
    return source.replace('void main()\n{', '#define DM_TEXEL(p) texelFetch(fp_t_tcb_8, ivec3(p, 0), 0).rgb\n' + easu + '\nvoid main()\n{')
SHADER_GLSL = {'cacbc7cf09dc4227': enlarge_with_fsr}
