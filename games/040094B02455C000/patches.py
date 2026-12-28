# Patches for MOUSE: P.I. For Hire (Switch 2), v458752 (in-game 1.2.2.8822).
#
# One fix, a lock (engine/host/hle_svc.c OBS_LOCK / OBS_UNLOCK), no changed code bytes. The engine (Unity 6000.3.13f1, NVN2 device) keeps two global hash sets of resource IDs,
# one of IDs that got a new version (GOT main+0xb99a168) and one of IDs marked for deletion (GOT main+0xb99a170), with no lock. While a level loads, five job workers create
# textures at once, and each registers its texture in the first set. Two that grew the set together both freed the old table, and the next allocation or free in the game's heap
# crashed: about 1 level load in 10 to 25. In the crash log of 2026-12-26 the memory behind the block being freed held {hash, ID} entries of that very set.
# Only four functions change the sets while the game runs; each has one end.
MAIN = 'bf453c0d862d3629012d027e04c0957c'
OBS_LOCK, OBS_UNLOCK = 30, 31   # engine/host/dm.h
OBS = {
    MAIN: [
        (0x1207238, OBS_LOCK,   'aa0003e9', 'SetResource(id, resource, version): registers a new version of a resource'),
        (0x1207588, OBS_UNLOCK, 'a94c4ff4', 'SetResource: its only end'),
        (0x12076c8, OBS_LOCK,   '52800028', 'the cleanup at the start of a frame: retires old versions and deleted IDs'),
        (0x1207fa8, OBS_UNLOCK, 'a9564ff4', 'the cleanup: its only end'),
        (0x13b7b84, OBS_LOCK,   'aa0103f3', 'delete a texture: marks its ID'),
        (0x13b7bc4, OBS_UNLOCK, 'a9434ff4', 'delete a texture: its only end'),
        (0x13b8b84, OBS_LOCK,   'aa0103f3', 'delete a resource of the second kind: marks its ID'),
        (0x13b8bc8, OBS_UNLOCK, 'a9434ff4', 'delete a resource of the second kind: its only end'),
    ],
}

# How general the patch is and could be (engine/tools/docs_patches.py "Binding")
BINDING = [
    {'what': 'Unity NVN2 device: a lock around the four functions that change its two resource ID sets', 'now': 'build', 'goal': 'engine', 'purpose': 'race',
     'why': "the sets and the functions are Unity's (6000.3.13f1), so a function-matched rule could carry the lock to other Switch 2 games on that engine and to this game's updates",
     'blocked': 'one Unity 6000.3 Switch 2 main to look at so far'},
]
