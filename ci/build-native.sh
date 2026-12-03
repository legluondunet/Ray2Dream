#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Public CI: only game-independent software is built and packaged.
set -euo pipefail
target=${1:?target required}
case "$target" in linux) ext=;; windows) ext=.exe;; *) exit 2;; esac
if [[ ! -f native/CMakeLists.txt || ! -f native/launcher/main.cpp ]]; then
  echo "::error::Import the public native source tree before running this workflow."
  exit 2
fi
# Check the tracked sources, before configuring or archiving anything.
python_cmd=python3
[[ "$target" != windows ]] || python_cmd=python
"$python_cmd" - <<'PY'
import subprocess
from pathlib import PurePosixPath
files=subprocess.check_output(['git','ls-files','-z','--','native/']).decode('utf-8').split('\0')
bad=[]
for name in filter(None,files):
    p=PurePosixPath(name)
    if p.suffix.lower() in {'.chd','.iso','.gdi','.cdi','.bin','.rom','.vmu','.r2state','.exe','.dll','.so','.o','.a','.elf','.spv','.zip','.gz'} or any(x.lower()=='gen' or x.lower().startswith('build-') for x in p.parts[:-1]):
        bad.append(name)
if bad:
    raise SystemExit('Forbidden tracked original/generated/binary inputs: '+', '.join(bad))
PY
# An untouched checkout has no original game image, and no secret is needed.
cmake -S native -B build-public -G Ninja -DCMAKE_BUILD_TYPE=Release -DDREAM_RENDERER=OFF -DRAY2DREAM_MULTI_REGION=OFF -DDREAM_BUILD_TESTS=OFF -DDREAM_WERROR=OFF
cmake --build build-public --target Ray2DreamLauncher Ray2DreamExtractBoot dream-translate --parallel 3
build-public/public/Ray2Dream"$ext" --help
build-public/vendor/dream-recomp/translator/dream-translate"$ext" --version
printf 'not a CHD' > build-public/invalid.chd
if build-public/Ray2DreamExtractBoot"$ext" build-public/invalid.chd build-public/BOOT.BIN; then
  echo 'Invalid disc accepted'; exit 1
fi
test ! -e build-public/BOOT.BIN
out="out/Ray2Dream-$target-x86_64"
mkdir -p "$out"
# Archive tracked corresponding source, not a local build tree.
git archive HEAD native | tar -xf - -C "$out"
cp build-public/public/Ray2Dream"$ext" "$out/"
touch "$out/portable.txt"
(cd "$out" && sha256sum "Ray2Dream$ext" > SHA256SUMS.txt)
printf '%s\n' 'Public Ray2Dream launcher. See native/README.md for the required local toolchain. Original CHD is supplied by the user. No game code is included. Linux: chmod +x Ray2Dream after extracting the Actions ZIP.' > "$out/README.txt"
echo "Public $target launcher and corresponding sources ready."
