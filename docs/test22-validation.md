# Test 22 — controlled GPU presentation validation

USA V1.003, Windows x64, Ryzen 7 PRO 8840U / Radeon Graphics, driver 32.0.21032.4002. Same test 22 executable (SHA256 c168f6bca3bacf80913074860a43ba6723709c24ff7ce607fff5e567d281793a), FIFO and coalescing enabled for both runs; 20 guest seconds, no audio output, captures, pacing or player input, fresh isolated VMUs.

| Counter | CPU upload | GPU copy |
|---|---:|---:|
| Host seconds | 13.806 | 9.565 |
| Speed reported | 144.9% | 209.2% |
| Render wall seconds | 0.620 | 2.006 |
| Presentation wall seconds | 4.814 | 0.247 |
| Upload wall seconds | 4.551 | 0.020 |
| GPU upload attempts | 0 | 374 |
| CPU upload attempts | 385 | 11 |
| Presentations | 385 | 385 |
| Coalesced presentations | 796 | 796 |

Both runs completed normally with identical guest cycles (4000011882), 1198 guest frames, 375 completed renders, 4996 sectors, 6187 interrupts, 882031 audio sample frames, 37 key-ons, zero traps/untranslated/unmapped accesses. Approximately 44.3% greater throughput and 94.9% less presentation wall time. Render wall time increased, consistent with work or waiting being shifted across the host timing boundaries; the counters are not GPU timestamps. No claim of identical visual output, sustained gameplay performance or audio quality: the benchmark intentionally disabled audio playback and captures, and covers only initial boot/menu scenes.

Next validation uses the unmodified test 22 executable and existing test.cmd (GPU direct and coalescing on, FPS overlay off, audio and bounded pacing on, up to 300 guest seconds, original VMU protected). Verify smooth gameplay, correct window margins on maximize/resize, controller-menu behavior, no persistent freeze, audio drops and pacing counters. F10 currently activates the CPU overlay path, so leave it off for the normal performance run. No new executable necessary for this validation. The renderer still synchronously reads back the offscreen pixels each render; eliminating unnecessary readback remains a possible later optimization, to be considered after gameplay validation. No new code or proprietary game data committed.
