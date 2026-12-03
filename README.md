# Ray2Dream

Experimental native static recompilation of Rayman 2: The Great Escape (Dreamcast) for Windows and Linux x86-64. The CHD probe below is the original prototype. The native runtime is being migrated to a public local-recompilation distribution.

## Public distribution (migration in progress)

Ray2Dream project code is GPL-2.0-only. Third-party components retain their own free-software licenses. The public Windows/Linux launcher is built without game data; the player supplies their own original CHD and performs static recompilation locally. No original game data or generated game executable should be committed or uploaded to Actions.

The [public native-build workflow](https://github.com/legluondunet/Ray2Dream/actions/workflows/native-build.yml) expects the `native/` source tree, currently prepared for import. It requires no private source or game secrets. It packages the launcher and corresponding source, not a precompiled copy of Rayman 2. First launch currently requires the local development toolchain. The old CHD probe remains available below.

## Goals

- CHD-only input, USA, Europe and Japan editions, automatic identification.
- Vulkan, SDL3, F3/F4 save states.
- Portable mode by default via portable.txt beside the executable. In portable mode, shaders/, textures/, saves/, savestates/, state/ and docs/ live directly in the executable directory. Standard mode uses Windows and XDG user paths.
- No copyrighted game assets, BIOS or disc images distributed.

## CHD Probe 0.1 (experimental)

The C++17 tool uses libchdr to extract IP.BIN and the boot executable (BOOT.BIN), list tracks and ISO9660 files, and calculate SHA-256 fingerprints of extracted files. CHD header hashes are reported, not independently verified. Disc input is read-only. Edition whitelisting and comparison follow sample reports.

Build with CMake, Git, a C++17 compiler and (Linux) OpenSSL development headers:

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --config Release --parallel

Windows PowerShell:

    .\Ray2DreamCHDProbe.exe "Rayman 2 (USA).chd" USA
    .\Ray2DreamCHDProbe.exe "Rayman 2 (Europe).chd" EUR

Linux: replace .\Ray2DreamCHDProbe.exe with ./Ray2DreamCHDProbe. Output directories must not exist. Share report.txt for initial diagnosis; keep extracted game binaries private. Non-ASCII Windows paths may require an ASCII-only location in this prototype.

No real CHD tests yet. Supports original GD-ROM metadata, mode-1 data and ISO9660 only. Region flags are reported, not a validated edition whitelist.

Original probe code: GPL-2.0-only with the OpenSSL linking exception in LICENSE-EXCEPTION.txt. Third-party dependencies retain their licenses.
