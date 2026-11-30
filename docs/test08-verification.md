# Test 08 local source-build verification

The CMake target Ray2Dream compiled all 42 generated source units (21 per translation set), the common boot code and registry and linked successfully on Linux x86-64 with Vulkan and SDL3. No ELF symbol rewriting was used in the distributed executable.

The three one-second no-disc tests of the source-built executable matched the former separate binaries' reports after excluding host timing and the new selection line. USA and EUR each registered 5030 entries, JAP 4780. Unknown product rejected with exit 2. All three tests created a formatted 131072-byte VMU and successfully reloaded it with --no-create-vmu. No guest VMU reads/writes were observed in the smoke runs; this does not establish in-game saving.

The private archive contains one native game executable (plus the CHD probe and SDL3 shared library), a portable marker, three runtime TOMLs, the test script, and source/notice documentation. Its ELF RUNPATH is $ORIGIN/lib. Packaged --help and missing-CHD error path were checked. No full-disc tests of this build, Windows game build or gameplay validation yet.
