# Mario Tennis Aces 3.1.1, main. The NVN wrapper installs a callback even when its two event handlers are null.
# Host command records can fill a guest grant before the game expects an overflow. Let the wrapper return
# when the selected handler is absent so the host can lend a segment. Keep both handlers and the invalid-event path.
CUTS = {
    '52cc27e48904c4073907588df35c4347': [
        (0x79de4c, '8000005441010035686840f902000014686c40f9', '68010054684c218b086940f9a80000b41f2003d5',
         'NVN memory callback: reject events above 1, load the handler for event 0 or 1, and return if it is null'),
    ],
}

BINDING = [
    {'what': 'NVN memory callback null-handler guard', 'now': 'build', 'goal': 'build', 'purpose': 'runtime',
     'why': 'The engine wrapper and its event handler layout were verified in the 3.1.1 executable.'},
]
