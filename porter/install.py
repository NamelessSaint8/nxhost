# Installing a port on a device over adb: the APK, then the data pack into the app's files folder (porter/adb.py pushes it in resumable pieces).
# The player's own files there are kept: the pause menu's settings.txt, the logs, the Vulkan pipeline caches; saves are in the app's internal storage, which an update keeps.
import shlex
from pathlib import Path

from porter import datapack
from porter.adb import Adb, AdbError
from porter.upstream import BuildError, PROG, say


def check_device(adb, name, requires):
    serial = adb.pick()
    model = adb.prop('ro.product.model') or serial
    gpu = adb.gpu()
    say(f'device: {model} ({serial}), GPU {gpu or "unknown"}')
    if 'bcn' in requires:
        bc = adb.bc_textures()
        if bc is False:
            raise BuildError(f'{name} needs BC-compressed textures, which this device\'s GPU ({gpu}) cannot read')
        if bc is None:
            say(f'Could not verify BC texture support on {gpu or "this GPU"}. {name} needs it to run.')
    return model


def preflight(adb_exe, serial, profile, input_bytes):
    """Check the selected device before the build. The finished pack is sized at install."""
    adb = Adb(adb_exe, serial, log=say)
    try:
        check_device(adb, profile.name, profile.requires)
        abis = adb.prop('ro.product.cpu.abilist')
        if abis and 'arm64-v8a' not in abis.split(','):
            raise BuildError(f'{profile.name} needs an Android device that can run 64-bit ARM apps')
        free = adb.free_bytes()
        if free is not None:
            say(f'{free / 2**30:.1f} GB free on the device. The selected game files total {input_bytes / 2**30:.1f} GB.')
            if free < input_bytes:
                say('The device may need more space. Install checks the finished data pack and can reuse files already on the device.')
    except AdbError as error:
        raise BuildError(str(error)) from error
    return adb.serial


def install(apk, data, adb_exe, serial=None, replace_signer=False, microsd=False):
    """microsd: the data goes to the microSD card's shared part, and the app with its saves to the card's adopted part when it has one"""
    apk, data = Path(apk), Path(data)
    man = datapack.read_manifest(data)
    if not man: raise BuildError(f'not a data pack (no {datapack.MANIFEST}): {data}')
    if not apk.is_file(): raise BuildError(f'no APK: {apk}')
    if not adb_exe: raise BuildError('adb not found: install Android platform-tools, or set its path with `porter config adb <path>`')
    adb = Adb(adb_exe, serial, log=say)
    PROG.stage('install', step='finding the device')
    pushing = False
    try:
        model = check_device(adb, man['name'], man.get('requires', []))
        files, volume = datapack.files_folder(man['package']), None
        if microsd:
            if adb.remote_sizes(f'{files}/mods').get('main.fixups.tsv') is not None:   # front_android.c app_files_root: such a pack wins over the card's
                raise BuildError(f'the app reads the pack that is already in main storage: move {files} away first')
            card, volume = adb.microsd()
            files = files.replace('/sdcard', f'/storage/{card}', 1)
        free = adb.free_bytes(f'/storage/{card}' if microsd else '/sdcard')
        have = adb.remote_sizes(files)
        need = man['bytes'] - sum(have.values())
        if free is not None and need > free: raise BuildError(f'the device has {free / 2**30:.1f} GB free; the game needs {need / 2**30:.1f} GB more')
        PROG.set(step=f'installing {apk.name}')
        adb.install(apk, man['package'], replace_signer=replace_signer, volume=volume)
        PROG.set(step='letting the app create its files folder')
        if adb.prepare_app_files(man['package'], files=files): say('started the app once so Android made its files folder (it stops at once without its data)')
        PROG.set(step='pushing the game data', done=0, total=man['bytes'], unit='B'); pushing = True
        adb.push_tree(data, files, keep=datapack.KEEP_ON_DEVICE, skip=(datapack.MANIFEST,), verify=lambda rel: rel.split('/', 1)[0] not in ('RomFS', 'RomFS.img', 'aoc'),   # the game's own files change only with their version
                      progress=lambda d, t, note: PROG.set(done=d, total=t, note=note))
        stale = [rel for rel in adb.remote_sizes(files) if rel.split('/', 1)[0] in datapack.OWNED and not (data / rel).is_file()]
        if stale:   # an older version's files, which the game would still find
            PROG.set(step=f'removing {len(stale):,} stale files')
            for i in range(0, len(stale), 64): adb.shell(f'cd {shlex.quote(files)} && rm -f ' + ' '.join(shlex.quote(r) for r in stale[i:i + 64]))
        adb.push_file(data / datapack.MANIFEST, f'{files}/{datapack.MANIFEST}')   # last: a pack on the device with its manifest is a complete one
    except AdbError as e:
        try: gone = pushing and adb.serial in [s for s, st, _ in adb.devices() if st == 'device'] and not adb.installed(man['package'])   # a device that went away is not an uninstall
        except AdbError: gone = False
        if gone:   # Android deletes an app's files folder with the app: a push into it then fails part-way (a size mismatch)
            raise BuildError(f'{man["package"]} was uninstalled on the device while its data was being pushed ({e})') from e
        raise BuildError(str(e)) from e
    PROG.end(f'{man["name"]} on {model}')
    say(f'installed: open "{man["name"]}" on the device')
