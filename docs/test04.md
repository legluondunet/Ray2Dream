# USA test 04 and AICA fix

User log: Vulkan/SDL3 opened on AMD Radeon RX 6600M, RADV NAVI23, at 640x480. 90 guest seconds in 89.97 host seconds, 3596 rendered frames and 5377 presentations, 133 decoded textures, zero decode failures, untranslated calls, traps or unmapped accesses. Actual image correctness is not established (no screenshots supplied). SDL3 audio playback opened, but all 3969130 guest samples were zero; mixer key-ons were zero. Disk sectors read remained at 10732.

AICA register slots are 16 bits wide, but the upstream channel register write path passed the original 32-bit access size to a mixer expecting 1 or 2. A targeted regression test using ARM word writes failed before the patch (key_ons == 0), and passes after it. All five mixer test cases passed, 11019 assertions. This fixes a demonstrated runtime defect, but the game's audio is not yet validated. The native Vulkan executable was rebuilt successfully.

Test 05 preserves the 90-second scripted-input sequence and collects a screenshot every 600 presented frames (when RAY2DREAM_PERIODIC_SCREENSHOTS is set). The Python standard-library collector packages screenshots as PNG. Synthetic pixel conversion was verified. No changes to the game code, renderer geometry, or VMU policy; no raw game data published in this repository.
