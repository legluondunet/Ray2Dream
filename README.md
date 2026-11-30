# Ray2Dream

Experimental native static recompilation of Rayman 2: The Great Escape (Dreamcast) for Windows and Linux x86-64. The current milestone is a developer diagnostic tool, not a playable port.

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
