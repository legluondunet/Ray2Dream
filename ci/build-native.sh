#!/usr/bin/env bash
# Manual, authorized build only. No original files, generated C++ or build logs are uploaded.
set -euo pipefail
target=${1:?target required}
case "$target" in linux|windows) ;; *) exit 2;; esac
[[ "$SOURCE_SHA" =~ ^[0-9a-fA-F]{64}$ ]]
[[ "$SOURCE_URL" == https://* && "$BOOT_URL" == https://* && ${#ARCHIVE_PASSWORD} -ge 24 ]]
root=$(pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"
download() {
  curl --proto '=https' --proto-redir '=https' --fail --silent --location --retry 2 --max-time 180 --output "$2" "$1" 2>/dev/null || {
    echo "::error::Private input download failed. Check the configured URL."; exit 2;
  }
}
download "$SOURCE_URL" source.tar.gz
download "$BOOT_URL" original.bin
unset SOURCE_URL BOOT_URL
printf '%s  source.tar.gz\n' "$SOURCE_SHA" | sha256sum -c -
printf '%s  original.bin\n' 9e34357880d5fbbca1559ce8797baed66c6b4370e967b2af23f07cba9b3a7099 | sha256sum -c -
mkdir src
tar xzf source.tar.gz -C src
[[ -f src/patches/multiregion.cmake && -f src/vendor/dream-recomp/CMakeLists.txt ]]
install -m 600 original.bin src/local/ray2dream_usa/BOOT.BIN
# Build the same SDL version on both platforms.
git clone --quiet --depth 1 --branch release-3.4.18 https://github.com/libsdl-org/SDL.git sdl
prefix="$work/sdk"
if [[ "$target" == windows ]]; then
  prefix=$(cygpath -m "$prefix")
fi
cmake -S sdl -B sdl-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_TEST_LIBRARY=OFF -DCMAKE_INSTALL_PREFIX="$prefix" >sdl.log 2>&1 || { echo "::error::SDL3 configuration failed"; exit 1; }
cmake --build sdl-build --parallel 3 >>sdl.log 2>&1 || { echo "::error::SDL3 compilation failed"; exit 1; }
cmake --install sdl-build >>sdl.log 2>&1 || { echo "::error::SDL3 installation failed"; exit 1; }
opts=()
if [[ "$target" == linux ]]; then
  opts+=('-DCMAKE_BUILD_WITH_INSTALL_RPATH=ON' '-DCMAKE_INSTALL_RPATH=$ORIGIN/lib')
  export LD_LIBRARY_PATH="$prefix/lib:$prefix/lib64:${LD_LIBRARY_PATH:-}"
else
  export PATH="$prefix/bin:$PATH"
fi
# Do not publish compilation output, which can contain game-derived code.
cmake -S src -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DDREAM_DEV_INTERPRETER=ON -DDREAM_RENDERER=ON -DDREAM_BUILD_TESTS=OFF -DDREAM_WERROR=OFF -DRAY2DREAM_MULTI_REGION=ON "-DCMAKE_PREFIX_PATH=$prefix" "${opts[@]}" >build.log 2>&1 || { echo "::error::Ray2Dream configuration failed"; exit 1; }
cmake --build build --target Ray2Dream --parallel 3 >>build.log 2>&1 || { echo "::error::Ray2Dream compilation failed"; exit 1; }
mkdir -p package "$root/out"
touch package/portable.txt
if [[ "$target" == windows ]]; then
  cp build/Ray2Dream.exe package/
  cp "$prefix/bin/SDL3.dll" package/
  # Include only non-system DLLs resolved from the UCRT64 toolchain.
  for pass in 1 2 3 4 5; do
    for bin in package/*.exe package/*.dll; do
      while IFS= read -r dll; do
        [[ -f "package/$dll" ]] && continue
        [[ ! -f "/ucrt64/bin/$dll" ]] || cp "/ucrt64/bin/$dll" package/
      done < <(objdump -p "$bin" | sed -n 's/^[[:space:]]*DLL Name: //p' | tr -d '\r')
    done
  done
  printf '%s\r\n' '@echo off' 'cd /d "%~dp0"' 'set RAY2DREAM_PIXEL_SORT=1' 'set RAY2DREAM_SHADOW_VOLUMES=1' 'set RAY2DREAM_STRICT_SCANOUT=1' 'set RAY2DREAM_GPU_PRESENT=1' 'set RAY2DREAM_COALESCE_PRESENT=1' 'set RAY2DREAM_DESKTOP_FULLSCREEN=1' 'Ray2Dream.exe --window --adaptive-resolution --display-aspect auto %*' >package/Ray2Dream.cmd
  package/Ray2Dream.exe --help >smoke.log 2>&1 || { echo "::error::Windows executable smoke test failed"; exit 1; }
else
  install -m 755 build/Ray2Dream package/
  mkdir package/lib
  find "$prefix" -name 'libSDL3.so.0' -exec cp -L '{}' package/lib/libSDL3.so.0 \;
  test -s package/lib/libSDL3.so.0
  cat >package/Ray2Dream.sh <<'EOF'
#!/usr/bin/env bash
set -e
cd -- "$(dirname -- "$0")"
export RAY2DREAM_PIXEL_SORT=1 RAY2DREAM_SHADOW_VOLUMES=1 RAY2DREAM_STRICT_SCANOUT=1 RAY2DREAM_GPU_PRESENT=1 RAY2DREAM_COALESCE_PRESENT=1 RAY2DREAM_DESKTOP_FULLSCREEN=1
exec ./Ray2Dream --window --adaptive-resolution --display-aspect auto "$@"
EOF
  chmod +x package/Ray2Dream.sh
  env -u LD_LIBRARY_PATH package/Ray2Dream --help >smoke.log 2>&1 || { echo "::error::Linux executable smoke test failed"; exit 1; }
fi
cp sdl/LICENSE.txt package/SDL3-LICENSE.txt
cp src/vendor/dream-recomp/LICENSE package/DREAM-RECOMP-LICENSE.txt
(cd package && sha256sum Ray2Dream* > SHA256SUMS.txt)
printf '%s\n' 'Native Ray2Dream x86-64. Place your original CHD beside the executable and run the platform launcher. Requires a Vulkan-capable driver. GPU execution not tested by CI.' >package/README.txt
# Public repository: encrypt the package before it ever leaves the ephemeral runner.
tar czf package.tar.gz -C package .
printf '%s\n' "$ARCHIVE_PASSWORD" | gpg --batch --yes --pinentry-mode loopback --passphrase-fd 0 --symmetric --cipher-algo AES256 --output "$root/out/Ray2Dream-$target-x86_64.tar.gz.gpg" package.tar.gz 2>/dev/null
echo "Native $target build and --help smoke test passed; encrypted package ready."
