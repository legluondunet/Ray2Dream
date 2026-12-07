#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# CI-only packaging of the tested headless executable and corresponding source.
set -euo pipefail
root="$(git rev-parse --show-toplevel)"
cd "$root"
test "$(git rev-parse HEAD)" = "$GITHUB_SHA"
binary="$root/oracle-build/ray2dream-cranelift-boot"
exe=Ray2DreamDiagnostic
if [[ "${RUNNER_OS:-}" == Windows ]]; then
  binary="$root/static-build/Release/ray2dream-cranelift-boot.exe"
  exe=Ray2DreamDiagnostic.exe
fi
test -f "$binary"
grep -Fx 'Host missing notices: none collected as missing' dependency-licenses.txt
grep -Fx 'Other-target missing notices: none collected as missing' dependency-licenses.txt
# Reject tracked original media or private save/capture paths before archiving.
python - <<'PY'
import subprocess
from pathlib import PurePosixPath
paths = subprocess.check_output(['git', 'ls-files', '-z']).decode().split('\0')
for path in filter(None, paths):
    p = PurePosixPath(path)
    if p.suffix.lower() in {'.chd', '.gdi', '.cdi', '.iso', '.vmu', '.r2state', '.state'} or p.name.lower() in {'1st_read.bin', 'ip.bin'}:
        raise SystemExit(f'Unexpected tracked disc/save file: {path}')
    if p.parts[0] in {'state', 'saves', 'savestates', 'out'}:
        raise SystemExit(f'Unexpected tracked local output: {path}')
PY
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
source="$work/source"
mkdir -p "$source" diagnostic-package
git archive --format=tar HEAD | tar -xf - -C "$source"
# Exact registry sources for all resolved targets, not only a dependency list.
# A separate directory keeps the original build tree unmodified.
test ! -e "$source/.cargo/config.toml"
mkdir -p "$source/.cargo"
(
  cd "$source"
  cargo +1.100.1 vendor --locked --versioned-dirs --manifest-path experiments/cranelift/Cargo.toml vendor > .cargo/config.toml
  # Prove Cargo can resolve the locked source snapshot without registry access.
  cargo_home="$work/empty-cargo-home"
  if [[ "${RUNNER_OS:-}" == Windows ]]; then cargo_home="$(cygpath -w "$cargo_home")"; fi
  CARGO_HOME="$cargo_home" cargo +1.100.1 metadata --offline --locked \
    --manifest-path experiments/cranelift/Cargo.toml --format-version 1 > /dev/null
)
cp -a dependency-notices "$source/dependency-notices"
cp dependency-licenses.txt cargo-tree.txt cargo-host-packages.txt "$source/"
# No SDL3 or Vulkan is linked in the headless build.
cp "$binary" "diagnostic-package/$exe"
cp LICENSE diagnostic-package/LICENSE
cp dependency-licenses.txt cargo-host-packages.txt diagnostic-package/
cp -a dependency-notices diagnostic-package/
{
  printf 'git_commit=%s\n' "$GITHUB_SHA"
  rustc +1.100.1 -Vv
  cmake --version
  if [[ "${RUNNER_OS:-}" == Windows ]]; then
    cat windows-headless-linkage.txt
  else
    c++ --version
    uname -m
    ldd "diagnostic-package/$exe"
  fi
} > diagnostic-package/build-info.txt
if grep -Ei '(lib)?SDL3[.]|vulkan-1[.]dll|libvulkan|ray2dream_cranelift_bridge[.]dll|libray2dream_cranelift_bridge|not found' diagnostic-package/build-info.txt; then
  echo 'Unexpected headless runtime linkage'; exit 1
fi
# Verify the actual packaged executable, not just the build-tree target.
(cd diagnostic-package && "./$exe" --self-test-runtime && "./$exe" --self-test-ta && "./$exe" --self-test-budget) > diagnostic-package/self-test.txt
grep -F 'FULL_RUNTIME_SYNTHETIC=PASS' diagnostic-package/self-test.txt
grep -F 'FULL_RUNTIME_TA=PASS' diagnostic-package/self-test.txt
grep -F 'FULL_RUNTIME_BUDGET=PASS' diagnostic-package/self-test.txt
grep -F 'VOLATILE_VMU=PASS' diagnostic-package/self-test.txt
tar -czf diagnostic-package/corresponding-source.tar.gz -C "$source" .
if [[ "${RUNNER_OS:-}" == Windows ]]; then
cat > diagnostic-package/README.txt <<'EOF'
Ray2Dream — experimental Windows x64 headless diagnostic
========================================================
Extract this archive. Put one original Rayman 2 CHD beside the executable.
Open PowerShell in that directory and run:
  .\Ray2DreamDiagnostic.exe --check-disc
  .\Ray2DreamDiagnostic.exe --diagnose-boot --report boot.log
  $LASTEXITCODE
Send only boot.log and the exit code. No original data or saves.
A first-TA stop is a boot milestone, not proof of playability.
No developer tools or Vulkan needed; the standard x64 Visual C++
runtime may be required if it is not already installed.
Source: corresponding-source.tar.gz. See BUILD-DIAGNOSTIC.md in
experiments/cranelift in that archive. GPLv2 and upstream notices included.
EOF
else
cat > diagnostic-package/README.txt <<'EOF'
Ray2Dream — experimental Linux x86-64 headless diagnostic
========================================================
No original game data included. No compiler, Rust, SDL3 or Vulkan required
on the test machine; compatible system libraries are still required.
Extract this archive. In a terminal, enter its directory:
  chmod +x Ray2DreamDiagnostic
  ./Ray2DreamDiagnostic --help
  ./Ray2DreamDiagnostic --check-disc --disc "/path/to/Rayman 2.chd"
  ./Ray2DreamDiagnostic --diagnose-boot --disc "/path/to/Rayman 2.chd" --report boot.log
Return only boot.log and the exit code. Do not send the CHD or saved games.
A first-TA stop is a boot milestone, not proof that the game is playable.
The diagnostic uses a temporary in-memory VMU and no persistent native cache.
Source: corresponding-source.tar.gz (exact Git tree, locked Rust registry
sources, build scripts and notices). For build instructions see
experiments/cranelift/BUILD-DIAGNOSTIC.md within that archive.
GPLv2 and upstream license notices accompany this build.
EOF
fi
(cd diagnostic-package && sha256sum "$exe" corresponding-source.tar.gz > SHA256SUMS)
