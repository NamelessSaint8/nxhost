#!/usr/bin/env bash
set -euo pipefail

usage() {
    printf 'Usage: %s <snapshot.nup> <work-directory> <output-directory>\n       %s --host-only <work-directory> <output-directory>\n' "$0" "$0" >&2
    exit 2
}

[[ $# -eq 3 ]] || usage
recipe=$(cd "$(dirname "$0")" && pwd)
checkout=$(cd "$recipe/../.." && pwd)
host_only=0
if [[ $1 == --host-only ]]; then
    host_only=1
else
    archive="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
    [[ -f "$archive" ]] || usage
fi
mkdir -p "$2" "$3"
work=$(cd "$2" && pwd)
output=$(cd "$3" && pwd)
[[ $work != "$output" ]] || usage
python="${NX2A_PYTHON:-$checkout/.venv/bin/python}"
export DM_GAME=0400B7A02454A000 DM_TARGET=android DM_GAMES_DIR="$checkout/games" DM_GAMES_FIRST=1
cd "$checkout"

build_apk() {
    local apk=$1 ndk signing_path sdk platform d8
    ndk=$("$python" -c 'from porter.toolchain import find_ndk; print(find_ndk()[0] or "")')
    [[ -n "$ndk" ]] || { printf 'Android NDK r27c is required\n' >&2; exit 1; }
    sdk=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$(dirname "$(dirname "$ndk")")}}
    platform="$sdk/platforms/android-36/android.jar"
    d8="$sdk/build-tools/36.0.0/d8"
    if [[ ! -f "$platform" || ! -x "$d8" ]] || ! command -v javac >/dev/null; then
        printf 'The Android SDK platform and build-tools 36.0.0 plus a JDK are required\n' >&2
        exit 1
    fi
    mkdir -p "$work/host/java" "$work/host/dex"
    javac --release 11 -classpath "$platform" -d "$work/host/java" \
        engine/android/apk/java/org/nx2a/NativeTextInput.java
    "$d8" --min-api 29 --lib "$platform" --output "$work/host/dex" \
        "$work/host/java/org/nx2a/NativeTextInput.class"
    "$python" engine/android/build.py --game "$DM_GAME" --ndk "$ndk" --out "$work/host" --lib
    signing_path=$("$python" -c 'from porter.paths import signing_key; print(signing_key())')
    local icon="$work/extract/v0/icon.jpg"   # the package's own, when it carries one; without it mkapk.py draws one
    if [[ -f "$icon" ]]; then
        "$python" -c 'import sys; from PIL import Image; Image.open(sys.argv[1]).convert("RGB").resize((256, 256), Image.LANCZOS).save(sys.argv[2])' "$icon" "$work/icon.png"
    else icon=; fi
    "$python" engine/android/apk/mkapk.py "$work/host/libdmhost.so" \
        "$apk" "$signing_path" ${icon:+--icon "$work/icon.png"} --dex "$work/host/dex/classes.dex" --package org.nx2a.fallout4.test \
        --label 'Fallout 4 Anniversary Edition' --version-name 1.11.290.0 --version-code 1 --lib dmhost --landscape
}

if (( host_only )); then
    "$python" - "$output/Fallout4AnniversaryEdition-data" <<'PY'
import json
from pathlib import Path
import sys

pack = Path(sys.argv[1])
required = ('nx2a-data.json', 'RomFS.img', 'shaders.dmsv', 'mods/main.fixups.tsv', 'mods/main.patched.bin')
for name in required:
    path = pack / name
    if not path.is_file() or path.stat().st_size == 0:
        sys.exit(f'Run the full recipe to build the data pack. Missing or empty {path}')
manifest = json.loads((pack / 'nx2a-data.json').read_text())
identity = (manifest.get('title_id'), manifest.get('display'), manifest.get('package'))
main_build = '# BUILD_ID\t310e4d1bee72165b607bb49b8a43630f'
if identity != ('0400B7A02454A000', '1.11.290.0', 'org.nx2a.fallout4.test') or main_build not in (
    pack / 'mods/main.fixups.tsv'
).read_text().splitlines():
    sys.exit('The data pack does not match the Fallout 4 Anniversary Edition 1.11.290.0 recipe')
PY
    build_apk "$output/Fallout4AnniversaryEdition.apk"
    exit
fi

mkdir -p "$work/logs" "$work/shader" "$output"
"$python" "$recipe/snapshot/read_snapshot.py" "$archive" "$work"
"$python" "$recipe/snapshot/read_snapshot.py" "$archive" "$work" --pack-image
"$python" porttools/shaders/shader_split.py "$work/shader-inputs" "$work/extract/v0/ExeFS/main" \
    "$work/shader/pkg" "$work/shader/shader_map.tsv" "$work/shader/shader_facts.tsv" "$work/shader/shader_pairs.tsv"

translator="${NX2A_TRANSLATOR_DLL:-}"
if [[ -z "$translator" ]]; then
    translator=$("$python" - "$work" <<'PY'
from pathlib import Path
import sys
from porter import childenv, config, toolchain
from porter.pipeline import Options, Port

work = Path(sys.argv[1])
cfg = config.load()
dotnet = toolchain.find_dotnet(cfg)
if not dotnet:
    sys.exit('.NET SDK 10 is required')
port = Port(Options(folder=work.parent))
port.tools = {'dotnet': dotnet}
port.env = childenv.dotnet(dotnet, port.o.jobs)
port.logs = work / 'logs'
translator, _ = port.translator()
print(translator)
PY
)
fi
"$python" porttools/android/shader_vk.py "$work/shader/pkg" "$work/shaders.dmsv" --xlate "$translator"
build_apk "$output/Fallout4AnniversaryEdition.apk"

"$python" - "$work" "$output" <<'PY'
from pathlib import Path
import os, sys
from porter import datapack
from porter.paths import SRC
from porter.upstream import android_profile, game, nsp

work, output = (Path(value) for value in sys.argv[1:])
title = os.environ['DM_GAME']
profile = android_profile.load(title)
g = game.load(title)
patched = work / 'patched_v0'
nsp.rewrite(sys.executable, SRC, work / 'extract/v0/ExeFS', patched, dict(os.environ), work / 'logs', g)
cheat = g.dir / 'cheats/310e4d1bee72165b.txt'
ini = work / 'Fallout4.ini'
overlay = work / 'romfs-overlay' / ini.name
overlay.parent.mkdir(exist_ok=True)
source = ini.read_bytes()
display_section = b'[Display]\r\n'
dlss_enabled = b'\r\nbDlssEnabled=1\r\n'
if source.count(display_section) != 1 or b'bNVGodraysEnable=' in source or source.count(dlss_enabled) != 1:
    sys.exit('Unexpected Display settings in the snapshot Fallout4.ini')
# Use the game's own anti-aliasing and scaler. The Vulkan DLSS substitute is spatial and leaves jitter in the image.
source = source.replace(dlss_enabled, b'\r\nbDlssEnabled=0\r\n', 1)
overlay.write_bytes(source.replace(display_section, display_section + b'bNVGodraysEnable=0\r\n'))
device_files = datapack.files_folder(profile.package)
shaders = work / 'shaders.dmsv'
seed = datapack.matching_pipeline_seed(g.dir, work / 'extract/v0/ExeFS/main', shaders)
datapack.build(output / 'Fallout4AnniversaryEdition-data', profile=profile,
               version='v0', display='1.11.290.0', patched=patched, romfs=work / 'extract/v0/RomFS.img',
               shaders=shaders, pipeline_seed=seed, files={f'cheats/{cheat.name}': cheat, f'romfs-overlay/{overlay.name}': overlay},
               env=(f'DM_CTL={device_files}/ctl.txt', 'DM_VK_METRICS=1',
                    f'DM_ROMFS_OVERLAY={device_files}/romfs-overlay'))
PY
