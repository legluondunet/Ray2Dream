# Ray2Dream — public local-recompilation prototype (Test 56 base)

Ray2Dream project code and dream-recomp are GPL-2.0-only; bundled dependencies retain their own licenses. See LICENSE, NOTICE.md and the vendor license files. No original Rayman 2 disc, BOOT.BIN, or generated game code is included. This is a preliminary source distribution candidate, not a completed licensing audit.

## Build and launch locally

Place the public `Ray2Dream` (Linux) or `Ray2Dream.exe` (Windows) next to this `native/` folder and exactly one original CHD. The launcher checks the disc and builds the game locally into `state/native-build/`, then starts `Ray2DreamGame` / `Ray2DreamGame.exe`. The playable executable is not a CI artifact. Keep it and generated files local. `portable.txt` beside the launcher enables portable storage. Existing saves are not overwritten by setup.

Linux: install CMake >= 3.24, Ninja, GCC with C++20, Python 3, pkg-config, Vulkan development libraries, glslc and SDL3 development libraries >= 3.4.18. For Manjaro, install the matching packages from the distribution. A Vulkan-capable driver is required for playing.

Windows: install MSYS2 (default `C:\msys64`, override with `MSYS2_ROOT`). In the UCRT64 terminal, update with `pacman -Syu`, then install `mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-python mingw-w64-ucrt-x86_64-pkgconf mingw-w64-ucrt-x86_64-SDL3 mingw-w64-ucrt-x86_64-vulkan-headers mingw-w64-ucrt-x86_64-vulkan-loader mingw-w64-ucrt-x86_64-shaderc`. SDL3 must be >= 3.4.18. The launcher adds the toolchain to its process PATH. These Windows steps have not yet been validated end-to-end.

Options: `--disc FILE`, `--build-only`, `--rebuild`, `--jobs N`. If no public launcher is installed yet, run `python3 native/build-local.py --root .` (Linux) or `python native/build-local.py --root .` in MSYS2 UCRT64. First build requires time and a local compiler; subsequent builds reuse Ninja outputs. No network downloads are performed by the launcher.

Supported original edition fingerprints: USA, EUR and JAP. This does not imply full playability of every edition; USA is the actively tested one. The Test 56 OIT optimization is not yet validated on the physical GPU.

The repository CI builds only the public launcher and verifies game-independent tools. Do not commit CHD files, original executables, generated C++, VMU files, or the local playable binary. For the public launcher itself, corresponding sources are included with the package.
