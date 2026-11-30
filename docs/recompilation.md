# First recompilation experiment

Status: configurations prepared; no translated Ray2Dream executable or gameplay validated yet.

## Observations

All six extracted binaries were independently hashed and match the observed identities in src/editions.hpp.

- EUR and USA: 935648 bytes each, differing at exactly one file offset (0xADBF0). EUR=1, USA=0. At standard load base 0x8C010000 the corresponding address is 0x8C0BDBF0. Three literal occurrences of that cached address were observed. Its semantic role is not established; preserve the original value.
- JAP: 932896 bytes. All three builds contain Shinobi 1.61 and ACP M5.8.4 identifiers.
- The four exception-vector relocation entries documented for USA by [Raymanian-2-recomp](https://github.com/phobos665/Raymanian-2-recomp/blob/main/game/rayman2.toml) match EUR byte-for-byte. The corresponding three source blocks in JAP were located at a -0xAC0 shift, with only two address literals adjusted in the two affected blocks. JAP destinations remain hypotheses until the boot trace confirms them.

## Reproduce locally (development only)

Prerequisites: CMake 3.24+, C++20 compiler, Git, Python 3; Vulkan/SDL3/glslc for graphics. The pinned upstream revision is the one used by the Raymanian-2-recomp reference. It is GPL-2.0. No disc data or generated code goes into Git.

From the repository root:

    git clone https://github.com/phobos665/dream-recomp.git recomp/vendor/dream-recomp
    git -C recomp/vendor/dream-recomp checkout aff4dcc2b44ef0f6a76767768804d7a3efa8a025
    git -C recomp/vendor/dream-recomp submodule update --init --recursive
    python3 tools/prepare_recomp.py "/path/to/USA.chd" "/path/to/USA-probe-output"
    cmake -S recomp -B recomp/build -DDREAM_DEV_INTERPRETER=ON
    cmake --build recomp/build --config Release --target ray2dream_usa_boot --parallel

Use the same CHD that produced the probe output. The script validates IP.BIN and BOOT.BIN fingerprints, not the pairing with the CHD itself. On Linux the first reference test is:

    recomp/build/local/ray2dream_usa/ray2dream_usa_boot --config recomp/local/ray2dream_usa/ray2dream_usa.toml --no-audio --rtc-seed 1 --max-seconds 20

On Windows the executable is normally in the Release subdirectory for multi-config generators. Repeat with the EU and JAP CHDs; the preparation tool recognizes their regions automatically. Run headless first, compare against the upstream baseline and only then enable the renderer. The development interpreter is intentionally enabled; removing fallback is a later milestone.

Separate temporary region targets are used for diagnostic isolation only. The final distribution remains one executable per OS, with shared western code if runtime verification supports it. Generated files, game data and upstream working trees are excluded from Git. A local build is currently needed: public CI must not receive proprietary game data.
