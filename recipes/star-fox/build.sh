#!/usr/bin/env bash
# Star Fox (0400E88025B1A000, update v131072) for Android, from the player's own dump folder (base/ and updates/131072/). README.md beside this file has the requirements and the expected results.
set -euo pipefail

usage() { printf 'Usage: %s <dump-folder> <work-directory> <output-directory> [icon-image]\n' "$0" >&2; exit 2; }
[[ $# -ge 3 && $# -le 4 && -d $1/updates/131072/exefs ]] || usage
[[ $# -eq 3 || -f $4 ]] || usage
recipe=$(cd "$(dirname "$0")" && pwd)
checkout=$(cd "$recipe/../.." && pwd)
dump=$(cd "$1" && pwd)
icon=${4:+"$(cd "$(dirname "$4")" && pwd)/$(basename "$4")"}
mkdir -p "$2" "$3"
work=$(cd "$2" && pwd)
output=$(cd "$3" && pwd)
[[ $work != "$output" ]] || usage
# Later steps clear folders in here, so only a new folder or one of this script's own is taken.
[[ -f $work/.star-fox || -z $(ls -A "$work") ]] || { printf '%s already holds other files: give a new folder\n' "$work" >&2; exit 1; }
python="${NX2A_PYTHON:-$checkout/.venv/bin/python}"
version=v131072
export DM_GAME=0400E88025B1A000 DM_TARGET=android
unset DM_GAMES_DIR DM_GAMES_FIRST   # the repository's own profile
cd "$checkout"
for tool in glslangValidator spirv-opt spirv-val; do
    command -v "$tool" >/dev/null || { printf "%s is required (brew install glslang spirv-tools)\n" "$tool" >&2; exit 1; }
done
touch "$work/.star-fox"
mkdir -p "$work/logs"
game="$work/extract/$version"
profile="games/$DM_GAME"

step() { printf '%s  %s\n' "$(date +%T)" "$*"; }

step '1/6 pack the dump'
"$python" porttools/pack_dump.py "$dump" --version "${version#v}" --work-dir "$work" > "$work/logs/pack.log" 2>&1 || { tail -5 "$work/logs/pack.log" >&2; exit 1; }
"$python" - "$game" "$version" <<'PY'
import os, sys
from porter.upstream import game, nsp
from pathlib import Path

if bad := nsp.build_mismatch(Path(sys.argv[1]), sys.argv[2], game.load(os.environ['DM_GAME'])):
    sys.exit(f'not update {sys.argv[2]}: {bad}')
PY

step '2/6 split the shaders'
rm -rf "$work/shader"; mkdir "$work/shader"
[[ -n $icon || ! -f $game/icon.jpg ]] || icon="$game/icon.jpg"
[[ -n $icon || -n ${NX2A_ICON:-} ]] || { printf '[RED] this dump holds no icon: name a square picture of the game as the fourth argument\n' >&2; exit 1; }
"$python" porttools/shaders/shader_split.py "$game/RomFS.img" "$game/ExeFS/main" "$work/shader/pkg" \
    "$work/shader/shader_map.tsv" "$work/shader/shader_facts.tsv" "$work/shader/shader_pairs.tsv" > "$work/logs/split.log" 2>&1 ||
    { tail -5 "$work/logs/split.log" >&2; exit 1; }
# not shader_pairs: today's splitter lists more pairs than the repository's table, and the shaders come from the repository's
for table in shader_map shader_facts; do
    cmp -s "$work/shader/$table.tsv" "$profile/$table.tsv" ||
        { printf "%s.tsv differs from the repository's: another dump, or a changed shader reader\n" "$table" >&2; exit 1; }
done

step '3/6 rewrite the program'
"$python" - "$work" "$version" <<'PY'
import os, sys
from pathlib import Path
from porter.paths import SRC
from porter.upstream import game, nsp

work, version = Path(sys.argv[1]), sys.argv[2]
nsp.rewrite(sys.executable, SRC, work / f'extract/{version}/ExeFS', work / f'patched_{version}', dict(os.environ), work / 'logs', game.load(os.environ['DM_GAME']))
PY

step '4/6 translate the shaders'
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
    rm -rf "$work/tmp"; mkdir "$work/tmp"
    WORK="$work/tmp" "$python" porttools/android/shader_vk.py "$work/shader/pkg" "$work/shaders.partial.dmsv" \
        --dotnet "$dotnet" --xlate "$translator" 2>&1 | tee "$work/logs/shaders.log"
    # shader_vk.py ends without an error when a batch of shaders dies; its last line has the count. Three debug-view pixel shaders are not translated (the profile's README names them).
    grep -q '^2853 of 2856 shaders ' "$work/logs/shaders.log" || { printf 'the shader count is not the known one: see %s\n' "$work/logs/shaders.log" >&2; exit 1; }
    mv "$work/shaders.partial.dmsv" "$work/shaders.dmsv"
    rm -rf "$work/tmp"
fi

step '5/6 the app'
ndk=$("$python" -c 'from porter import config, toolchain; print(toolchain.find_ndk(config.load())[0] or "")')
[[ -n $ndk ]] || { printf 'Android NDK r27c is required\n' >&2; exit 1; }
"$python" engine/android/build.py --game "$DM_GAME" --ndk "$ndk" --out "$work/host" --lib
if [[ -n $icon ]]; then
    "$python" -c 'import sys; from PIL import Image; Image.open(sys.argv[1]).convert("RGB").resize((256, 256), Image.LANCZOS).save(sys.argv[2])' "$icon" "$work/icon.png"
fi
"$python" engine/android/apk/mkapk.py "$work/host/libdmhost.so" "$output/StarFox.apk" \
    "$("$python" -c 'from porter.paths import signing_key; print(signing_key())')" --package org.nx2a.starfox \
    --label 'Star Fox' --version-name v131072 --version-code 131073 --lib dmhost --landscape ${icon:+--icon "$work/icon.png"}

step '6/6 the data pack'
"$python" - "$work" "$output" "$version" <<'PY'
import os, sys
from pathlib import Path
from porter import datapack
from porter.paths import ENGINE, SRC
from porter.upstream import android_profile

work, output, version = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3]
game = work / 'extract' / version
seed, = (SRC / 'games' / os.environ['DM_GAME'] / 'android-pipelines').glob('*/*.ppe')
datapack.build(output / 'StarFox-data', profile=android_profile.load(os.environ['DM_GAME']), version=version, display='v131072',
               patched=work / f'patched_{version}', romfs=game / 'RomFS.img', shaders=work / 'shaders.dmsv',
               fonts=(ENGINE / 'font/standard.ttf', ENGINE / 'font/nintendo_ext.ttf'),
               files=datapack.matching_cheat_files(None, game / 'ExeFS/main', SRC / 'games' / os.environ['DM_GAME']),
               pipeline_seed=(seed.parent.name, seed))
PY
step "done: $output"
