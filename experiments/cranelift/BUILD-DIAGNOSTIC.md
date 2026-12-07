# Rebuilding the Linux headless diagnostic

This is a build/developer procedure, not required to use the compiled diagnostic.
The source archive contains the exact Git tree, its GPLv2 and upstream notices,
Cargo.lock, Cargo's vendored registry sources, and the original CI workflow.
No original disc or game-derived compiled code is needed to build.

On Linux x86-64 with Rust 1.100.1, a C/C++20 compiler, CMake >= 3.24, Ninja and
Python 3, from the extracted source directory:

```bash
cargo +1.100.1 build --offline --locked --release --manifest-path experiments/cranelift/Cargo.toml
cargo +1.100.1 rustc --offline --locked --release --manifest-path experiments/cranelift/Cargo.toml --lib -- --print native-static-libs 2>&1 | tee rust-static-libs.txt
native_libs=$(python3 -c 'import re; from pathlib import Path; s=Path("rust-static-libs.txt").read_text(); m=re.findall(r"native-static-libs: ([^\r\n]+)",s); assert m; print(";".join(m[-1].split()))')
cmake -S experiments/cranelift -B oracle-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DRAY2DREAM_CRANELIFT_RENDERER=OFF \
  -DRAY2DREAM_BRIDGE_STATIC_LIBRARY="$PWD/experiments/cranelift/target/release/libray2dream_cranelift_bridge.a" \
  -DRAY2DREAM_BRIDGE_NATIVE_LIBS="$native_libs"
cmake --build oracle-build --target ray2dream-cranelift-boot --parallel 3
./oracle-build/ray2dream-cranelift-boot --self-test-runtime
./oracle-build/ray2dream-cranelift-boot --self-test-ta
./oracle-build/ray2dream-cranelift-boot --self-test-budget
```

The packaged binary is the tested headless target renamed Ray2DreamDiagnostic.
The build-info.txt adjacent to the binary records the tested toolchain and
linkage. Different hosts need not produce byte-identical binaries. The Rust
vendor snapshot supports offline Cargo builds with the already installed toolchain.

## Windows x64

Use the MSVC x64 Rust toolchain 1.100.1, Visual Studio 2022 C++ tools, CMake and Python. Follow the Windows `Static Rust backend on Windows (MSVC)` step in `.github/workflows/cranelift-probe.yml` for Cargo's native import library resolution and CMake configuration. Run the same offline Cargo commands from this source snapshot. The packaged executable comes from `static-build/Release/ray2dream-cranelift-boot.exe` before enabling the graphical frontend. `build-info.txt` records the PE import dependencies. The regular Visual C++ x64 runtime may be necessary on the test machine.
