import os


# Final Mix copies a slot into the in-memory save archive and marks it dirty.
# Its save worker (main+0x132f0) polls every second and flushes a dirty archive
# after 601 seconds. The Android test displayed the new Awakening slot, then
# lost it when the app was force-stopped before the worker committed KHFM.png.
# Check for dirty data on each poll. The original encoder and commit still run.
CUTS = {
    'badf2faf580b712464365c4d529d92c9': [
        (0x13354, '1f650971', '1f050071', 'Save worker dirty-archive interval: 601 seconds to 1 second'),
    ],
} if os.environ.get('DM_TARGET') == 'android' else {}

BINDING = [
    {'what': 'Save worker dirty-archive interval: 601 seconds to 1 second', 'now': 'build', 'goal': 'build',
     'purpose': 'runtime', 'why': 'The Android app can be stopped before the deferred archive flush. The interval is tied to the reviewed save worker in Final Mix 1.0.0.'},
]
