#!/usr/bin/env bash
# Luigi's Mansion 2 HD 1.0.0 (010048701995E000, v0) for Android, from the player's own dump. README.md beside this file has the requirements and the expected results.
set -euo pipefail

usage() { printf 'Usage: %s <prod.keys> <base.nsp> <work-directory> <output-directory>\n' "$0" >&2; exit 2; }
[[ $# -eq 4 && -f $1 && -f $2 ]] || usage
recipe=$(cd "$(dirname "$0")" && pwd)
checkout=$(cd "$recipe/../.." && pwd)
whole() { printf '%s/%s' "$(cd "$(dirname "$1")" && pwd)" "$(basename "$1")"; }
keys=$(whole "$1"); base=$(whole "$2")
mkdir -p "$3" "$4"
work=$(cd "$3" && pwd)
output=$(cd "$4" && pwd)
[[ $work != "$output" ]] || usage
# Later steps clear folders in here, so only a new folder or one of this script's own is taken.
[[ -f $work/.luigis-mansion-2 || -z $(ls -A "$work") ]] || { printf '%s already holds other files: give a new folder\n' "$work" >&2; exit 1; }
python="${NX2A_PYTHON:-$checkout/.venv/bin/python}"
export DM_GAME=010048701995E000 DM_TARGET=android PYTHONUTF8=1
unset DM_GAMES_DIR DM_GAMES_FIRST   # the repository's own profile
cd "$checkout"
"$python" -c 'import unicorn' 2>/dev/null || { printf 'the movie shaders need Unicorn: %s -m pip install unicorn==2.1.4\n' "$python" >&2; exit 1; }
touch "$work/.luigis-mansion-2"
mkdir -p "$work/logs"
profile="games/$DM_GAME"

step() { printf '%s  %s\n' "$(date +%T)" "$*"; }

step '1/5 unpack the game'
{ IFS= read -r ndk; IFS= read -r dotnet; IFS= read -r extractor; IFS= read -r translator; } < <("$python" - "$work" <<'PY'
import contextlib, sys
from pathlib import Path
from porter import childenv, config, toolchain
from porter.paths import SRC
from porter.pipeline import Options, Port
from porter.upstream import nsp

work, cfg = Path(sys.argv[1]), config.load()
ndk, dotnet = toolchain.find_ndk(cfg)[0], toolchain.find_dotnet(cfg)
if not ndk or not dotnet:
    sys.exit('Android NDK r27c and .NET SDK 10 are required: python -m porter tools --download')
port = Port(Options(folder=work))
port.tools, port.logs = {'dotnet': dotnet}, work / 'logs'
port.env = childenv.dotnet(dotnet, port.o.jobs)
with contextlib.redirect_stdout(sys.stderr):
    extractor = nsp.build_nx_extract(SRC, work, port.logs, port.env)
    translator, _ = port.translator()
print(ndk, dotnet, extractor.with_suffix('.dll'), translator, sep='\n')
PY
)
[[ -n ${translator:-} ]] || exit 1
rm -rf "$work/extract"
"$dotnet" "$extractor" "$keys" "$base" - "$work/extract" --romfs-image > "$work/logs/extract.log" 2>&1 || { tail -5 "$work/logs/extract.log" >&2; exit 1; }
"$python" - "$work/extract" <<'PY'
import os, sys
from pathlib import Path
from porter.upstream import game, nsp

if bad := nsp.build_mismatch(Path(sys.argv[1]), 'v0', game.load(os.environ['DM_GAME'])):
    sys.exit(f'not version 1.0.0: {bad}')
PY

step '2/5 compile the movie shaders and split the rest'
rm -rf "$work/shader" "$work/movie"; mkdir "$work/shader" "$work/movie"
"$python" "$recipe/movie_shaders.py" "$work/extract/ExeFS" "$work/movie" > "$work/logs/movie.log" 2>&1 || { tail -5 "$work/logs/movie.log" >&2; exit 1; }
DM_GLSLC_CAPTURE="$work/movie" "$python" porttools/shaders/shader_split.py "$work/extract/RomFS.img" "$work/extract/ExeFS/main" "$work/shader/pkg" \
    "$work/shader/"{shader_map,shader_facts,shader_pairs,pso_pairs}.tsv > "$work/logs/split.log" 2>&1 || { tail -5 "$work/logs/split.log" >&2; exit 1; }
# not shader_pairs: the repository's names the two pixel shaders the movie player really uses with its vertex shader, the splitter guesses another one
for table in shader_map shader_facts pso_pairs; do
    cmp -s "$work/shader/$table.tsv" "$profile/$table.tsv" ||
        { printf "%s.tsv differs from the repository's: another dump, or a changed shader reader\n" "$table" >&2; exit 1; }
done

step '3/5 translate the shaders'
rm -rf "$work/tmp"; mkdir "$work/tmp"
WORK="$work/tmp" "$python" porttools/android/shader_vk.py "$work/shader/pkg" "$work/shaders.dmsv" \
    --dotnet "$dotnet" --xlate "$translator" > "$work/logs/shaders.log" 2>&1 || { tail -5 "$work/logs/shaders.log" >&2; exit 1; }
# shader_vk.py ends without an error when a batch of shaders dies; its last line has the count.
grep '^988 of 988 shaders ' "$work/logs/shaders.log" || { printf 'not every shader was translated: see %s\n' "$work/logs/shaders.log" >&2; exit 1; }

step '4/5 build the processor translator (Dynarmic)'
"$python" devtools/build_dynarmic.py --ndk "$ndk" --out "$work/dynarmic" --coalesce-vld1 > "$work/logs/dynarmic.log" 2>&1 ||
    { tail -5 "$work/logs/dynarmic.log" >&2; exit 1; }

step '5/5 the app and its data pack'
mkdir -p "$work/boot"
"$python" devtools/aarch32_boot.py "$work/extract" --ndk "$ndk" --dynarmic "$work/dynarmic/prefix" --out "$work/boot" \
    --romfs-image "$work/extract/RomFS.img" --shaders "$work/shaders.dmsv" --release > "$work/logs/app.log" 2>&1 || { tail -5 "$work/logs/app.log" >&2; exit 1; }
rm -rf "$output/LuigisMansion2HD.apk" "$output/LuigisMansion2HD-data" "$output/dynarmic-notices"
mv "$work/boot/artifacts/AArch32Boot.apk" "$output/LuigisMansion2HD.apk"
mv "$work/boot/artifacts/AArch32Boot-data" "$output/LuigisMansion2HD-data"
mv "$work/boot/artifacts/dynarmic-notices" "$output/"
step "done: $output"
