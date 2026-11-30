# USA test 02: native vs interpreter

The user reported that both modes exited normally at the 20-second limit. Native: 7.31 host seconds; interpreter: 41.16 host seconds. Both reached 1198 guest frames, completed 375 renders and read 4466 GD-ROM sectors. The previously missing entry at 0x0C01D532 is resolved: no untranslated call targets or unmapped accesses were reported.

The five compared captures (TA stream, associated VRAM and registers, final VRAM and registers) were byte-identical. The rolling write hashes diverged at frame 2; total writes differed by 15 and guest cycles by 2. Segment aliasing and timing are possible explanations, not yet established. The interpreter shares the same hardware model, so this is not a hardware correctness test.

The AICA mixer reported zero key-ons and silent samples in both modes. The next test will use a longer native run, scripted buttons, a bounded GD-ROM command histogram and capture. A separate short differential run will use segment masking. This changes diagnostics, not the guest logic.
