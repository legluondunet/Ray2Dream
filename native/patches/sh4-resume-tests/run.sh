#!/usr/bin/env bash
set -euo pipefail
D=$(cd "${1:?Usage: run.sh /path/to/dream-recomp}" && pwd)
S=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CXX=${CXX:-g++}
"$CXX" -std=c++20 -O0 -I"$D/translator/include" "$S/generate.cpp" "$D/translator/src/emit/emit.cpp" "$D/translator/src/sh4/decoder.cpp" "$D/translator/src/analysis/constprop.cpp" "$D/translator/src/analysis/switch.cpp" -o "$T/generate"
"$T/generate" > "$T/generated.cpp"
"$CXX" -std=c++20 -O0 -I"$D/runtime/include" "$T/generated.cpp" "$S/check.cpp" "$D/runtime/src/sh4/abi_bare.cpp" -o "$T/check"
"$T/check"
