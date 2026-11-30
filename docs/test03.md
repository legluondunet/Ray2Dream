# USA test 03 and first Vulkan build

Test 03 reached 60 guest seconds (3596 SPG frames) in 18.63 host seconds, with 10732 GD-ROM sectors read, 1798 completed renders, zero traps and zero unmapped accesses. The run used scripted Start/A presses. A single additional missing call target, 0x0C038D20, was reached three times. It is now a USA discovery seed. The two candidate runtime copies in the report are not added as relocations until execution there is established.

Matching observed FADs to the supplied USA inventory (LBA = FAD - 150) shows reads of the Manatee sound driver, BNK_0.DAT/OSB, UBISOFT.IMG, RAY2DEMONTSC.IMG and FIX.DAT/TEX/TMP. This establishes file reads, not correct rendering or audio. AICA still reports zero key-ons, no nonzero samples. The masked differential run diverges at frame 7 rather than frame 2, so segment aliasing does not fully explain the difference.

The Linux Vulkan SDK workflow completed successfully. A private game build with Vulkan and SDL3 3.2.28 enabled linked successfully, and the newly seeded entry is in its generated registry. The main unit reports 5024 functions and 345505 instructions; the four relocation units are counted separately. No gameplay or renderer output has been validated: the local build environment has no usable Vulkan ICD. The first windowed test retains the development interpreter and uses the user's original USA CHD, a 90-second limit, scripted presses, automatic screenshot/capture and user input. There is no VMU in this baseline. SDL3 is bundled, the host Vulkan loader and driver are required.

No game assets or translated game code are uploaded to GitHub.
