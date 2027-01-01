#!/usr/bin/env bash
# Ni no Kuni: Wrath of the White Witch 1.0.2 (0100E5600D446000, update v131072) for Android, from the player's own dump and the shader file of an earlier build. README.md beside this file has the requirements and the expected results.
set -euo pipefail

usage() { printf 'Usage: %s <prod.keys> <base.nsp> <update-v131072.nsp> <shaders.dmsv> <work-directory> <output-directory>\n' "$0" >&2; exit 2; }
[[ $# -eq 6 && -f $1 && -f $2 && -f $3 && -f $4 ]] || usage
recipe=$(cd "$(dirname "$0")" && pwd)
checkout=$(cd "$recipe/../.." && pwd)
whole() { printf '%s/%s' "$(cd "$(dirname "$1")" && pwd)" "$(basename "$1")"; }
keys=$(whole "$1"); base=$(whole "$2"); update=$(whole "$3"); shaders=$(whole "$4")
mkdir -p "$5" "$6"
work=$(cd "$5" && pwd)
output=$(cd "$6" && pwd)
[[ $work != "$output" ]] || usage
# Later steps clear folders in here, so only a new folder or one of this script's own is taken.
[[ -f $work/.ni-no-kuni || -z $(ls -A "$work") ]] || { printf '%s already holds other files: give a new folder\n' "$work" >&2; exit 1; }
python="${NX2A_PYTHON:-$checkout/.venv/bin/python}"
export DM_GAME=0100E5600D446000 DM_TARGET=android PYTHONUTF8=1
unset DM_GAMES_DIR DM_GAMES_FIRST   # the repository's own profile
cd "$checkout"
touch "$work/.ni-no-kuni"
mkdir -p "$work/logs"

step() { printf '%s  %s\n' "$(date +%T)" "$*"; }

step '1/3 unpack the game'
{ IFS= read -r ndk; IFS= read -r dotnet; IFS= read -r extractor; } < <("$python" - "$work" <<'PY'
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
print(ndk, dotnet, extractor.with_suffix('.dll'), sep='\n')
PY
)
[[ -n ${extractor:-} ]] || exit 1
rm -rf "$work/extract"
"$dotnet" "$extractor" "$keys" "$base" "$update" "$work/extract" --romfs-image > "$work/logs/extract.log" 2>&1 || { tail -5 "$work/logs/extract.log" >&2; exit 1; }
"$python" - "$work/extract" <<'PY'
import os, sys
from pathlib import Path
from porter.upstream import game, nsp

if bad := nsp.build_mismatch(Path(sys.argv[1]), 'v131072', game.load(os.environ['DM_GAME'])):
    sys.exit(f'not update v131072: {bad}')
PY

step '2/3 build the processor translator (Dynarmic)'
"$python" devtools/build_dynarmic.py --ndk "$ndk" --out "$work/dynarmic" --coalesce-vld1 > "$work/logs/dynarmic.log" 2>&1 ||
    { tail -5 "$work/logs/dynarmic.log" >&2; exit 1; }

step '3/3 the app and its data pack'
mkdir -p "$work/boot"
"$python" devtools/aarch32_boot.py "$work/extract" --ndk "$ndk" --dynarmic "$work/dynarmic/prefix" --out "$work/boot" \
    --romfs-image "$work/extract/RomFS.img" --shaders "$shaders" --release > "$work/logs/app.log" 2>&1 || { tail -5 "$work/logs/app.log" >&2; exit 1; }
rm -rf "$output/NiNoKuni.apk" "$output/NiNoKuni-data" "$output/dynarmic-notices"
mv "$work/boot/artifacts/AArch32Boot.apk" "$output/NiNoKuni.apk"
mv "$work/boot/artifacts/AArch32Boot-data" "$output/NiNoKuni-data"
mv "$work/boot/artifacts/dynarmic-notices" "$output/"
step "done: $output"
