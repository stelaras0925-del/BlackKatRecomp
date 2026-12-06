#!/usr/bin/env bash
# Headless Ghidra export of game/SLUS_203.65 and the inputs ps2_recomp needs.
#
#   tools/ghidra_export.sh              analyze, export, apply names, write the recomp TOML
#   tools/ghidra_export.sh --recompile  the same, then run ps2_recomp into build/generated
#
# Needs Ghidra 12.x with the ghidra-emotionengine-reloaded extension for that exact Ghidra
# version (https://github.com/chaoticgd/ghidra-emotionengine-reloaded/releases), unpacked into
# the user's Ghidra Extensions directory, and game/SLUS_203.65 from tools/extract_iso.sh.
#
# GHIDRA_HOME   Ghidra install (the directory that holds support/analyzeHeadless). Found
#               automatically for Homebrew (brew install ghidra) and when analyzeHeadless is on PATH.
# PS2_RECOMP    ps2_recomp binary for --recompile (default: build/macos-release or
#               build/linux-release, whichever exists).
#
# Writes (all gitignored):
#   config/ghidra/SLUS_203.65.csv / .toml       raw output of ExportPS2Functions.java
#   build/ghidra/slus_203.65_ghidra.csv         function map with config/sdk_names.csv and
#                                               config/missed_functions.csv applied
#   build/ghidra/slus_203.65_recomp.toml        the TOML to pass to ps2_recomp
# Sticks to bash 3.2 features so the /bin/bash that ships with macOS can run it.
set -euo pipefail

recompile=0
for a in "$@"; do
    case "$a" in
        --recompile) recompile=1 ;;
        -h|--help) sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "ghidra_export: unknown option '$a' (see --help)" >&2; exit 1 ;;
    esac
done

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"
die() { echo "ghidra_export: $*" >&2; exit 1; }

elf="game/SLUS_203.65"
[ -f "$elf" ] || die "missing $elf (run tools/extract_iso.sh <disc image> first)"

headless=""
if [ -n "${GHIDRA_HOME:-}" ]; then
    headless="$GHIDRA_HOME/support/analyzeHeadless"
elif command -v analyzeHeadless >/dev/null 2>&1; then
    headless="$(command -v analyzeHeadless)"
elif command -v brew >/dev/null 2>&1 && [ -x "$(brew --prefix ghidra 2>/dev/null)/libexec/support/analyzeHeadless" ]; then
    headless="$(brew --prefix ghidra)/libexec/support/analyzeHeadless"
fi
[ -n "$headless" ] && [ -x "$headless" ] || die "analyzeHeadless not found; set GHIDRA_HOME"

script_dir="$root/third_party/PS2Recomp/ps2xRecomp/tools/ghidra"
[ -f "$script_dir/ExportPS2Functions.java" ] || die "missing $script_dir/ExportPS2Functions.java (submodule not initialised?)"

mkdir -p build/ghidra/proj config/ghidra
raw_csv="$root/config/ghidra/SLUS_203.65.csv"
raw_toml="$root/config/ghidra/SLUS_203.65.toml"
# Headless askFile() takes the two paths from the script arguments and wants existing files.
: >"$raw_csv"
: >"$raw_toml"
rm -f build/ghidra/headless.log build/ghidra/script.log # Ghidra appends to existing logs

"$headless" "$root/build/ghidra/proj" BlackKat \
    -import "$root/$elf" -processor "r5900:LE:32:default" -overwrite \
    -scriptPath "$script_dir" \
    -postScript ExportPS2Functions.java "$raw_toml" "$raw_csv" \
    -log "$root/build/ghidra/headless.log" -scriptlog "$root/build/ghidra/script.log" \
    >"$root/build/ghidra/headless.out" 2>&1 \
    || die "analyzeHeadless failed (see build/ghidra/headless.log). Is the Emotion Engine extension installed for this Ghidra version?"
[ -s "$raw_csv" ] || die "the export wrote no CSV (see build/ghidra/headless.log)"
grep 'ExportPS2Functions.java>' build/ghidra/headless.log | sed 's/^.*ExportPS2Functions.java> /  /'

# Pipeline inputs with repository-relative paths. tools/apply_sdk_names.py always restarts from
# the .bak copies it makes on its first run, so drop stale ones from an earlier export.
rm -f build/ghidra/slus_203.65_ghidra.csv.bak build/ghidra/slus_203.65_recomp.toml.bak
cp "$raw_csv" build/ghidra/slus_203.65_ghidra.csv
python3 - "$raw_toml" build/ghidra/slus_203.65_recomp.toml <<'PY'
import re, sys
s = open(sys.argv[1]).read()
s = re.sub(r'(?m)^input = .*$', 'input = "game/SLUS_203.65"', s)
s = re.sub(r'(?m)^output = .*$', 'output = "build/generated"', s)
s = re.sub(r'(?m)^ghidra_output = .*$', 'ghidra_output = "build/ghidra/slus_203.65_ghidra.csv"', s)
if not re.search(r'(?m)^entry_points\s*=', s):  # apply_sdk_names.py adds resume labels here
    s = s.replace('skip = []\n', 'entry_points = [\n]\nskip = []\n', 1)
open(sys.argv[2], 'w').write(s)
PY
python3 tools/apply_sdk_names.py

if [ "$recompile" = 1 ]; then
    recomp="${PS2_RECOMP:-}"
    if [ -z "$recomp" ]; then
        for c in build/macos-release/bin/ps2_recomp build/linux-release/bin/ps2_recomp; do
            [ -x "$c" ] && recomp="$c" && break
        done
    fi
    [ -n "$recomp" ] && [ -x "$recomp" ] || die "ps2_recomp not built; build the preset first or set PS2_RECOMP"
    "$recomp" build/ghidra/slus_203.65_recomp.toml >build/ghidra/ps2_recomp.log 2>&1 \
        || die "ps2_recomp failed (see build/ghidra/ps2_recomp.log)"
    sed -n '/^========== PS2Recomp report/,/^Warnings:/p' build/ghidra/ps2_recomp.log
    echo "Generated C++ is in build/generated. Configure again so blackkat compiles it."
else
    echo "Next: ps2_recomp build/ghidra/slus_203.65_recomp.toml (or rerun with --recompile)"
fi
