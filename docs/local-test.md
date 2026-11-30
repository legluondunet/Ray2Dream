# Local development boot test

This is a developer package, not the finished Ray2Dream release. No game code or assets are included. The native executable is generated privately from the user's CHD and the pinned open-source toolchain.

Requirements: Python 3, CMake 3.24+, a C++20 compiler (MSVC 2022 on Windows, modern GCC/Clang on Linux), and the platform's usual build tools. A window additionally requires Vulkan, SDL3 and glslc. On Linux, restore execute permission on the CHD probe after extracting the archive.

Place one original CHD next to the extracted package's Ray2DreamCHDProbe executable. Then run:

    python3 tools/build_and_boot.py

On Windows use py -3 instead of python3. If multiple CHDs are present, pass a CHD path. The script runs the probe, checks both fingerprints, generates the configuration, translates and builds a native executable, then attempts a 20-second deterministic headless boot. Share Ray2Dream_build.log and the *_boot.txt and *_suggest.toml reports if produced, not the generated code or extracted binaries.

The optional --window flag enables graphical compilation and boot. It is not the first baseline test. Runtime accuracy, Japanese relocation destinations and actual gameplay remain unverified.
