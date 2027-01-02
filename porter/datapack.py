# The data pack: everything the app reads from its files folder on the device (/sdcard/Android/data/<package>/files, front_android.c), as a folder beside the APK:
#   mods/          the rewritten code modules (patch_nso.py's outputs)
#   RomFS/         the game's files (the packed version's merged RomFS)
#   aoc/           the player's DLC, as <index>.img files or <index>/ folders
#   program-romfs/ sibling programs' RomFS images, named <program index>.img
#   shaders.dmsv   the Vulkan shaders (porttools/android/shader_vk.py)
#   guest-vulkan-shaders/ optional replacement modules for the direct Vulkan debug host
#   vk_pipeline_seed.ppe   optional first-use pipeline states for this main build
#   env.txt        host switches: the game language, the DLC folder, the profile's env rows
#   settings.txt   the pause menu's first-launch defaults (the profile's setting rows); the installer never replaces the player's own
#   nx2a-data.json what the pack is: the game, the package, the version, the device features the profile requires (android.tsv requires), which the installer checks
# Beside the pack on the host only, never pushed: <name>-data.build, the build folder it was made from, whose lock `porter install` takes (D-07, D-14).
# Big trees are hard links into the extraction when the volume allows, so the pack takes no extra space; the pack is rebuilt whole when anything in it changes
# and swapped in by renaming the old one aside first (<name>-data.old), so a crash at any point leaves a working pack (HARD-07).
import hashlib, json, os, re, shutil, struct, time
from pathlib import Path

MANIFEST = 'nx2a-data.json'
KEEP_ON_DEVICE = ('settings.txt',)          # the player's choices win over the pack's defaults
PIPELINE_SEED = 'vk_pipeline_seed.ppe'
PROGRAM_ROMFS = 'program-romfs'
GUEST_VULKAN_SHADERS = 'guest-vulkan-shaders'
OWNED = ('mods', 'RomFS', 'aoc', PROGRAM_ROMFS, GUEST_VULKAN_SHADERS, 'font', PIPELINE_SEED)   # pack-owned entries: remove stale versions on install
SIDECAR = '.build'                          # <pack>.build beside the pack: the build folder's absolute path (D-14)


def link_or_copy(src, dst):
    dst.parent.mkdir(parents=True, exist_ok=True)
    try: os.link(src, dst)
    except OSError: shutil.copy2(src, dst)


def link_tree(src, dst):   # (files, bytes)
    n = b = 0
    for root, _, files in os.walk(src):
        for f in files:
            s = Path(root) / f
            link_or_copy(s, dst / s.relative_to(src)); n += 1; b += s.stat().st_size
    return n, b


def files_folder(package): return f'/sdcard/Android/data/{package}/files'


def guest_shader_files(directory):
    from porter.upstream import BuildError
    directory = Path(directory).expanduser().resolve()
    if not directory.is_dir(): raise BuildError(f'guest Vulkan shader directory does not exist: {directory}')
    entries = sorted(directory.iterdir())
    if not entries: raise BuildError(f'empty guest Vulkan shader directory: {directory}')
    for path in entries:
        if not re.fullmatch(r'[0-9a-f]{64}\.spv', path.name) or not path.is_file():
            raise BuildError(f'replacement shader must be a file named <lowercase original SHA-256>.spv: {path}')
        read_guest_shader(path)
    return entries


def read_guest_shader(path):
    from porter.upstream import BuildError
    # Match the debug host's size limit. The hash in the filename identifies the ORIGINAL module.
    size = path.stat().st_size
    if not 20 < size <= 16 * 1024 * 1024 or size % 4:
        raise BuildError(f'invalid SPIR-V module size ({size}): {path}')
    with path.open('rb') as stream:
        data = stream.read(size + 1)
    if len(data) != size:
        raise BuildError(f'replacement shader changed while reading: {path}')
    magic, version, _, bound, schema = struct.unpack_from('<5I', data)
    if magic != 0x07230203 or (version & 0xffff00ff) != 0x10000 or (version >> 8 & 255) > 6 or not bound or schema:
        raise BuildError(f'invalid SPIR-V header: {path}')
    offset = 20
    has_entry = False
    while offset < size:
        word, = struct.unpack_from('<I', data, offset)
        count = word >> 16
        if not count or offset + 4 * count > size:
            raise BuildError(f'invalid SPIR-V instruction at byte {offset}: {path}')
        if (word & 0xffff) == 15 and count >= 4:
            has_entry = True
        offset += 4 * count
    if not has_entry: raise BuildError(f'SPIR-V module lacks an entry point: {path}')
    return data


def program_images(entries, current_index):
    from porter.upstream import BuildError, nsp
    images = {}
    for entry in entries:
        index_text, _, filename = entry.partition('=')
        if not re.fullmatch(r'[0-9]{1,3}', index_text) or int(index_text) > 255 or not filename:
            raise BuildError(f'--program-romfs expects INDEX=IMAGE with a program index from 0 to 255: {entry}')
        index = int(index_text)
        if index == current_index: raise BuildError(f'program {index} already supplies the main RomFS; select a sibling with --program-romfs')
        if index in images: raise BuildError(f'duplicate --program-romfs index: {index}')
        image = Path(filename).expanduser().resolve()
        if not image.is_file(): raise BuildError(f'program {index} RomFS image is not a file: {image}')
        try:
            nsp.rfs.Image(image)  # validate the index and file bounds without loading the payload
        except (OSError, ValueError) as e:
            raise BuildError(f'program {index} requires a valid DMROMFS1 image: {e}') from e
        images[index] = image
    return images


def dlc_indices(aoc):
    """The DLC indices the host can mount, including packs with both layouts for one index."""
    indices = set()
    for entry in aoc.iterdir():
        match = re.fullmatch(r'([1-9][0-9]{0,3})(\.img)?', entry.name)
        if not match:
            continue
        index = int(match[1])
        if index <= 2000 and (entry.is_file() if match[2] else entry.is_dir()):
            indices.add(index)
    return sorted(indices)


def matching_pipeline_seed(profile_dir, main_nso, shaders):
    """Find host pipeline states recorded with this exact game binary."""
    if shaders is None:    # guest Vulkan submits its shaders at runtime
        return None
    seeds = profile_dir / 'android-pipelines'
    if not seeds.is_dir():
        return None
    from porter.upstream import nsp
    build = nsp.build_id(main_nso)
    if len(build) != 32:
        return None
    # The states name shaders by the hash of their Switch code, so a list outlives changes of the translator's output, and the app skips a state whose shader is
    # missing. The file name only records the shaders.dmsv of the recording: matched as well, it silently dropped every list on 2026-12-22 (aa2882ea).
    seed = next((seeds / build).glob('*.ppe'), None)
    return (build, seed) if seed else None


def matching_fpslock(main_nso, *profile_dirs):
    """Find the profile's verified frame-rate settings for this exact executable."""
    roots = [p / 'android-fpslock' for p in dict.fromkeys(profile_dirs) if p is not None]
    roots = [root for root in roots if root.is_dir()]
    if not roots:
        return None
    from porter.upstream import nsp

    build = nsp.build_id(main_nso)
    if not re.fullmatch(r'[0-9a-f]{32}', build):
        return None
    return next((path for root in roots if (path := root / f'{build}.tsv').is_file()), None)


def matching_cheat_files(game_folder, main_nso, *profile_dirs):
    from porter.upstream import BuildError, nsp

    folders = [root / 'cheats' for root in dict.fromkeys((game_folder, *profile_dirs)) if root is not None]
    folders = [folder for folder in folders if folder.is_dir()]
    if not folders:
        return {}
    build = nsp.build_id(main_nso)[:16].lower()
    if not re.fullmatch(r'[0-9a-f]{16}', build):
        return {}

    # A player's file replaces the profile's file and metadata as a pair.
    for folder in folders:
        matches = {}
        for path in sorted(folder.iterdir()):
            name = path.name.lower()
            if name not in (f'{build}.txt', f'{build}.meta.tsv') or not path.is_file():
                continue
            if name in matches:
                raise BuildError(f'duplicate cheat file for build {build}: {path}')
            if path.stat().st_size > 4 * 1024 * 1024:
                raise BuildError(f'cheat file exceeds 4 MB: {path}')
            matches[name] = path
        if f'{build}.txt' in matches:
            return {f'cheats/{name}': path for name, path in matches.items()}
    return {}


def build(dst, *, profile, version, display, patched, romfs, shaders, aoc=None, language='en-US', package=None, build=None, env=(), files=None, progress=None, fonts=(), pipeline_seed=None, program_images=None, guest_vulkan_shaders=(), languages=()):
    romfs = Path(romfs) if romfs else romfs   # romfs.py's Path subclass answers is_file() with False; a real pathlib.Path here
    """Write the pack to dst (replacing it). profile: the AndroidProfile; package: the app's, when not the profile's; build: the build folder, named in the sidecar;
    languages: the game's, when the player chose none: the app then starts in the device's if it is one of them;
    env: more env.txt rows, after the profile's; files: {relative path in the pack: source}. Returns the manifest"""
    package = package or profile.package
    recover(dst)
    tmp = dst.with_name(dst.name + '.partial')
    if tmp.exists(): shutil.rmtree(tmp)
    tmp.mkdir(parents=True)
    n = b = 0
    for what, src, sub in (('the rewritten modules', patched, 'mods'), ('the RomFS', romfs, 'RomFS'), ('the DLC', aoc, 'aoc')):
        if not src: continue
        if progress: progress(what)
        if sub == 'RomFS' and src.is_file():   # upstream's RomFS image: one file the host reads in place of the folder (hle_fs.c)
            link_or_copy(src, tmp / 'RomFS.img'); n += 1; b += src.stat().st_size; continue
        dn, db = link_tree(src, tmp / sub); n += dn; b += db
    for index, image in sorted((program_images or {}).items()):
        if progress: progress(f'program {index} RomFS')
        link_or_copy(image, tmp / PROGRAM_ROMFS / f'{index}.img')
        n += 1
        b += image.stat().st_size
    if shaders is not None:
        link_or_copy(shaders, tmp / 'shaders.dmsv'); n += 1; b += shaders.stat().st_size
    if guest_vulkan_shaders:
        (tmp / GUEST_VULKAN_SHADERS).mkdir()
        for source in guest_vulkan_shaders:
            data = read_guest_shader(source)
            (tmp / GUEST_VULKAN_SHADERS / source.name).write_bytes(data)
            n += 1
            b += len(data)
    for f in fonts:   # the shared-font stand-ins the host needs on Android (the device's own Roboto is Latin-only: a game that measures JIS text dies on it, engine/font/)
        if Path(f).is_file(): link_or_copy(f, tmp / 'font' / Path(f).name); n += 1; b += Path(f).stat().st_size
    for name, src in (files or {}).items():
        target = tmp / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, target)
        n += 1
        b += target.stat().st_size
    rows = [f'# Written by nx2android\'s porter for {profile.name} ({profile.id}); KEY=VALUE per line, read by the app at launch',
            f'DM_LANG={language}']
    if languages: rows.append('DM_LANGS=' + ','.join(languages))
    if pipeline_seed:
        main_build, source = pipeline_seed
        contents = source.read_bytes()
        (tmp / PIPELINE_SEED).write_bytes(contents)
        n += 1
        b += len(contents)
        rows += [f'DM_VK_PIPE_SEED={files_folder(package)}/{PIPELINE_SEED}',
                 f'DM_VK_PIPE_SEED_BUILD={main_build}',
                 f'DM_VK_PIPE_SEED_SHA256={hashlib.sha256(contents).hexdigest()}']
    if aoc: rows.append(f'DM_AOC_DIR={files_folder(package)}/aoc')
    if fonts:
        rows.append(f'DM_SHARED_FONT={files_folder(package)}/font/standard.ttf')
        rows.append(f'DM_SHARED_FONT_EXT={files_folder(package)}/font/nintendo_ext.ttf')   # the host takes these over its device fallbacks
    if romfs and Path(romfs).is_file(): rows.append(f'DM_ROMFS={files_folder(package)}/RomFS.img')   # the host's default is the RomFS folder beside env.txt
    rows += profile.env + list(env)
    if program_images: rows.append(f'DM_ROMFS_PROGRAMS={files_folder(package)}/{PROGRAM_ROMFS}')
    if guest_vulkan_shaders: rows.append(f'DM_GUEST_VK_SPV_DIR={files_folder(package)}/{GUEST_VULKAN_SHADERS}')
    (tmp / 'env.txt').write_text('\n'.join(rows) + '\n', encoding='utf-8', newline='\n')
    if profile.settings: (tmp / 'settings.txt').write_text(''.join(f'{k}={v}\n' for k, v in profile.settings.items()), encoding='utf-8', newline='\n')
    man = dict(title_id=profile.id, name=profile.name, package=package, version=version, display=display, language=language, requires=profile.requires,
               files=n, bytes=b, dlc=dlc_indices(aoc) if aoc else [], made=time.strftime('%Y-%m-%d %H:%M:%S'))
    (tmp / MANIFEST).write_text(json.dumps(man, indent=2), encoding='utf-8')
    from porter.upstream import nsp
    old = dst.with_name(dst.name + '.old')
    if old.exists(): shutil.rmtree(old)   # an earlier finished swap's leftover: recover() above already put back one that was the only pack
    if dst.exists(): dst.rename(old)      # aside, not removed: the old pack goes only once the new one is in
    nsp.swap_in(tmp, dst)                 # dst is gone, so this is the rename, with its retry while a Windows virus scanner holds a new file
    shutil.rmtree(old, ignore_errors=True)   # a leftover goes with the next build
    if build:   # the build folder whose lock `porter install` takes (D-07): beside the pack, never in it, because the pack is pushed and no host path may reach the device (D-14)
        s = dst.with_name(dst.name + SIDECAR + '.tmp'); s.write_text(str(Path(build).resolve()), encoding='utf-8'); os.replace(s, dst.with_name(dst.name + SIDECAR))
    return man


def recover(dst):   # a crash mid-swap: the old pack is aside and none is in place, so the aside copy comes back
    dst = Path(dst); old = dst.with_name(dst.name + '.old')
    if old.is_dir() and not dst.exists(): old.rename(dst)


def build_dir(dst):   # the build folder the pack's sidecar names, or None (a pack made before the sidecar, or copied without it)
    try: return Path(Path(dst).with_name(Path(dst).name + SIDECAR).read_text(encoding='utf-8').strip())
    except OSError: return None


def read_manifest(d):
    try: return json.loads((Path(d) / MANIFEST).read_text(encoding='utf-8'))
    except (OSError, ValueError): return None
