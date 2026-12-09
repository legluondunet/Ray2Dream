#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Preserve the tested headless executable; add a separate graphical preview to
# the SAME short-lived diagnostic artifact, without another copy of core source.
set -euo pipefail
root="$(git rev-parse --show-toplevel)"
cd "$root"
test "$(git rev-parse HEAD)" = "$GITHUB_SHA"
pkg="$root/diagnostic-package"
test -f "$pkg/corresponding-source.tar.gz"
test -f "$pkg/SHA256SUMS"
sdl_rev=829a65d769d935c4852f8159e964312c0957260a
test "$(git -C "$RUNNER_TEMP/sdl-source" rev-parse HEAD)" = "$sdl_rev"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/SDL3" "$work/vulkan-headers"
git -C "$RUNNER_TEMP/sdl-source" archive --format=tar "$sdl_rev" | tar -xf - -C "$work/SDL3"
test -f "$work/SDL3/LICENSE.txt"
exe=Ray2DreamPreview
binary="$root/oracle-build/ray2dream-cranelift-boot"
if [[ "${RUNNER_OS:-}" == Windows ]]; then
  exe=Ray2DreamPreview.exe
  binary="$root/static-build/Release/ray2dream-cranelift-boot.exe"
  prefix="$(cygpath -u "$RAY2DREAM_VULKAN_PREFIX")"
  headers="$prefix/include"
  export PATH="$prefix/bin:$PATH"
  test -f dependency-notices/vulkan-headers/copyright
  test -f dependency-notices/vulkan-loader/copyright
  cp dependency-notices/vulkan-headers/copyright "$work/vulkan-headers/LICENSES.txt"
  cp dependency-notices/vulkan-loader/copyright "$work/VULKAN-LOADER-NOTICE.txt"
  glslc="$(cygpath -u "$RAY2DREAM_GLSLC")"
else
  headers=/usr/include
  test -f /usr/share/doc/libvulkan-dev/copyright
  cp /usr/share/doc/libvulkan-dev/copyright "$work/vulkan-headers/LICENSES.txt"
  glslc="$(command -v glslc)"
  dpkg-query -W libvulkan-dev libvulkan1 > "$work/vulkan-packages.txt"
fi
test -f "$headers/vulkan/vulkan.h"
cp -R "$headers/vulkan" "$work/vulkan-headers/"
if [[ -d "$headers/vk_video" ]]; then cp -R "$headers/vk_video" "$work/vulkan-headers/"; fi
# The loader is an external system dependency. No vendor GPU driver or DLL
# is copied from the build machine to the user package.
{
  printf 'git_commit=%s\nSDL3_revision=%s\n' "$GITHUB_SHA" "$sdl_rev"
  "$glslc" --version
  printf 'Vulkan loader is externally provided, not bundled.\n'
} > "$work/BUILD-INFO.txt"
# GNU tar interprets a drive-letter colon as a remote archive host.
# Write through stdout so the shell, not tar, opens the local archive.
tar -czf - -C "$work" . > "$pkg/graphical-dependencies.tar.gz"
tar -tzf - < "$pkg/graphical-dependencies.tar.gz" > /dev/null
cp "$binary" "$pkg/$exe"
cp -a dependency-notices/. "$pkg/dependency-notices/"
# Test the actual staged preview, including its non-graphical synthetic path.
(cd "$pkg" && "./$exe" --help && "./$exe" --self-test-runtime) > "$pkg/preview-self-test.txt"
grep -F 'Vulkan/SDL3 frontend compiled in' "$pkg/preview-self-test.txt"
grep -F 'FULL_RUNTIME_SYNTHETIC=PASS' "$pkg/preview-self-test.txt"
cat >> "$pkg/README.txt" <<'EOF'

Graphical preview (experimental)
--------------------------------
Ray2DreamPreview[.exe] includes the SDL3/Vulkan frontend; use the existing
headless Ray2DreamDiagnostic[.exe] for diagnostics without a graphics stack.
The preview needs a compatible Vulkan driver/loader supplied by your OS or
graphics vendor. SDL3 and the Rust backend are statically linked.
The first visual test uses an independent test VMU and explicitly stops after
600 guest video frames. Do not expect real-time performance yet.

Windows (PowerShell):
  .\Ray2DreamPreview.exe --max-frames 600 --native-slices 524288 --no-audio --vmu preview-test.vmu --report preview.log
Linux:
  chmod +x Ray2DreamPreview
  ./Ray2DreamPreview --max-frames 600 --native-slices 524288 --no-audio --vmu preview-test.vmu --report preview.log

Send preview.log and screenshots of the window if appropriate.
No game assets, saves or GPU driver files are bundled. The preview shares the
same corresponding-source.tar.gz as the diagnostic; graphical-dependencies.tar.gz
adds the exact SDL3 source snapshot, Vulkan headers used for compilation and
dependency notices. See the graphical frontend steps in the archived GitHub
workflow for the renderer-enabled build. Shaders are compiled at build time.
EOF
(cd "$pkg" && sha256sum "$exe" graphical-dependencies.tar.gz >> SHA256SUMS)
