# masagrator's 60 FPS edits, adapted by cucholix for v2.0.0.
# Both original instructions were verified in this version's executable.
# https://github.com/cucholix/NX-IPS-romfs-compilation/blob/0a9c0acf98e2bc8a143a544b3b58864610361d97/M/Metal%20Gear%20Solid%202/2.0.0.pchtxt
CUTS = {
    '96fd1d180978c2ffedfbb7183ad38809': [
        (0x3645c, '1ff00071890080520801891a', '1f2003d5480080521f2003d5', '60 FPS gameplay timing'),
        (0x366f4, '610c40b9', '61008052', 'triple buffering'),
    ],
}

BINDING = [
    {'what': '60 FPS gameplay timing and triple buffering', 'now': 'build',
     'goal': 'unreviewed', 'purpose': 'frame rate',
     'why': 'The two offsets and original byte sequences were verified for this exact main NSO build.'},
]
