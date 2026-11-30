# USA test 05 — AICA word write validation

The user's Linux Vulkan/SDL3 test used USA V1.003 and the AICA word-write fix. Both boot fingerprints passed. It reached the 90-second guest limit (5394 guest frames) in 107.19 host seconds and exited with status 0. No traps, untranslated call targets or unmapped accesses.

Compared with test 04:
| Metric | 04 | 05 |
|---|---:|---:|
| AICA key-ons | 0 | 217 |
| Active channels at exit | 0 | 5 |
| Nonzero samples | 0 | 3341646 |
| Total samples | 3969130 | 3969130 |
| GD-ROM sectors read | 10732 | 13935 |
| PVR completed renders | 3596 | 3852 |
| Presented frames | 5377 | 6033 |
| Host seconds | 89.97 | 107.19 |

The AICA fix resolves the demonstrated absence of key-ons in this run. Approximately 84.2% of generated samples are nonzero. SDL3 reports no dropped blocks. Listening quality and musical accuracy are not yet established. The DSP remains stopped. More sectors were read, but this alone cannot establish gameplay progression or attribute it exclusively to the audio fix.

The test created ten periodic screenshots and two diagnostic captures, packaged as Ray2Dream_screenshots.zip. The log alone does not establish the visible scene or fidelity. Inspect that existing archive before changing game or renderer behavior. No repeat test is needed to obtain these captures.

The higher wall time is not an isolated performance benchmark: actual audio mixing, capture overhead and different workload can all contribute. Keep test 05 as the baseline; do not make a speculative timing or rendering change before viewing its captures.

No proprietary binaries or captures committed.
