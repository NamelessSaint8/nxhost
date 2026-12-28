#!/usr/bin/env bash
# Stellar Blade Complete Edition 1.0.0 (0400341027E14000) for Android, from the player's own snapshot. README.md beside this file has the requirements and the expected results.
set -euo pipefail

usage() { printf 'Usage: %s <snapshot.nup> <work-directory> <output-directory>\n' "$0" >&2; exit 2; }
[[ $# -eq 3 && -f $1 ]] || usage
recipe=$(cd "$(dirname "$0")" && pwd)
checkout=$(cd "$recipe/../.." && pwd)
archive="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
mkdir -p "$2" "$3"
work=$(cd "$2" && pwd)
output=$(cd "$3" && pwd)
[[ $work != "$output" ]] || usage
# Later steps clear folders in here, so only a new folder or one of this script's own is taken.
[[ -d $work/no-romfs || -z $(ls -A "$work") ]] || { printf '%s already holds other files: give a new folder\n' "$work" >&2; exit 1; }
python="${NX2A_PYTHON:-$checkout/.venv/bin/python}"
export DM_GAME=0400341027E14000 DM_TARGET=android DM_GAMES_DIR="$work/profile" DM_GAMES_FIRST=1
cd "$checkout"
mkdir -p "$work/logs" "$work/no-romfs" "$work/profile"
for tool in glslangValidator spirv-opt spirv-val; do
    command -v "$tool" >/dev/null || { printf "%s is required (brew install glslang spirv-tools)\n" "$tool" >&2; exit 1; }
done

step() { printf '%s  %s\n' "$(date +%T)" "$*"; }

step '1/7 unpack the snapshot'
"$python" "$recipe/prepare.py" "$archive" "$work"
game="$work/extract/v0"

step '2/7 shader archives and tables'
"$python" nxnative/dm/gfx/tools/uepak.py job "$game/RomFS.img" "$game/ExeFS/main" "$work/ue"
rm -rf "$DM_GAMES_DIR/$DM_GAME"
cp -R "nxnative/dm/games/$DM_GAME" "$DM_GAMES_DIR/"
profile="$DM_GAMES_DIR/$DM_GAME"
# The profile keeps its own shader_pairs.tsv, the table of the played set; the splitter's goes beside the packages and is not used.
# The archives hold every shader, so the splitter gets an empty RomFS: it would otherwise search 24 GB for more.
DM_UE_SHADERS="$work/ue/archives" "$python" nxnative/dm/gfx/tools/shader_split.py "$work/no-romfs" "$game/ExeFS/main" \
    "$work/shader/pkg" "$profile/shader_map.tsv" "$profile/shader_facts.tsv" "$work/shader/split_pairs.tsv"

step '3/7 rewrite the program'
"$python" - "$work" <<'PY'
import os, sys
from pathlib import Path
from porter.paths import NXNATIVE
from porter.upstream import game, nsp

work = Path(sys.argv[1])
g = game.load(os.environ['DM_GAME'])
if bad := nsp.build_mismatch(work / 'extract/v0', 'v0', g):
    sys.exit(f'not version 1.0.0: {bad}')
nsp.rewrite(sys.executable, NXNATIVE, work / 'extract/v0/ExeFS', work / 'patched_v0', dict(os.environ), work / 'logs', g)
PY

step '4/7 translate the shaders (the long step)'
if [[ -f "$work/shaders.dmsv" ]]; then
    printf 'keeping %s; delete it to translate again\n' "$work/shaders.dmsv"
else
    { IFS= read -r dotnet; IFS= read -r translator; } < <("$python" - "$work" <<'PY'
import contextlib, sys
from pathlib import Path
from porter import childenv, config, toolchain
from porter.pipeline import Options, Port

work = Path(sys.argv[1])
dotnet = toolchain.find_dotnet(config.load())
if not dotnet:
    sys.exit('.NET SDK 10 is required')
port = Port(Options(folder=work))
port.tools = {'dotnet': dotnet}
port.env = childenv.dotnet(dotnet, port.o.jobs)
port.logs = work / 'logs'
with contextlib.redirect_stdout(sys.stderr):
    translator, _ = port.translator()
print(dotnet, translator, sep='\n')
PY
)
    rm -rf "$work/tmp"; mkdir "$work/tmp"   # a stopped translation leaves up to 7 GB
    WORK="$work/tmp" "$python" nxnative/dm/android/tools/shader_vk.py "$work/shader/pkg" "$work/shaders.partial.dmsv" \
        --dotnet "$dotnet" --xlate "$translator" --nvn2-ubo-handles 2>&1 | tee "$work/logs/shaders.log"
    # shader_vk.py ends without an error when a batch of shaders dies; its last line has the count.
    made=$(sed -n 's/^\([0-9]*\) of [0-9]* shaders .*/\1/p' "$work/logs/shaders.log")
    [[ ${made:-0} -ge 98300 ]] || { printf 'only %s of 98,344 shaders were translated: see %s\n' "${made:-0}" "$work/logs/shaders.log" >&2; exit 1; }
    mv "$work/shaders.partial.dmsv" "$work/shaders.dmsv"
    rm -rf "$work/tmp"   # 7 GB of single shaders
fi

step '5/7 the app'
ndk=$("$python" -c 'from porter import config, toolchain; print(toolchain.find_ndk(config.load())[0] or "")')
[[ -n $ndk ]] || { printf 'Android NDK r27c is required\n' >&2; exit 1; }
"$python" nxnative/dm/android/build.py --game "$DM_GAME" --ndk "$ndk" --out "$work/host" --lib
"$python" -c 'import sys; from PIL import Image; Image.open(sys.argv[1]).convert("RGB").resize((256, 256), Image.LANCZOS).save(sys.argv[2])' \
    "$game/icon.jpg" "$work/icon.png"
"$python" nxnative/dm/android/apk/mkapk.py "$work/host/libdmhost.so" "$output/StellarBladeCompleteEdition.apk" \
    "$("$python" -c 'from porter.paths import signing_key; print(signing_key())')" --package org.nx2a.stellarblade.test \
    --label 'Stellar Blade Complete Edition' --version-name 1.0.0 --version-code 1 --lib dmhost --landscape --icon "$work/icon.png"

step '6/7 the settings pak'
rm -rf "$work/settings"
"$python" "$recipe/settings_pak.py" "$game/RomFS.img" "$work/settings"

step '7/7 the data pack'
"$python" - "$work" "$output" <<'PY'
import os, sys
from pathlib import Path
from porter import datapack
from porter.paths import DM
from porter.upstream import android_profile

work, output = (Path(value) for value in sys.argv[1:])
profile = android_profile.load(os.environ['DM_GAME'])
settings = work / 'settings'
datapack.build(output / 'StellarBladeCompleteEdition-data', profile=profile, version='v0', display='1.0.0',
               patched=work / 'patched_v0', romfs=work / 'extract/v0/RomFS.img', shaders=work / 'shaders.dmsv',
               fonts=(DM / 'font/standard.ttf', DM / 'font/nintendo_ext.ttf'),
               files={f'play-settings/{p.relative_to(settings)}': p for p in settings.rglob('*.pak')},
               env=(f'DM_ROMFS_OVERLAY={datapack.files_folder(profile.package)}/play-settings',))
PY
step "done: $output"
