# Test 07 — three-region Linux prototype

All three original boot binaries were translated privately with the pinned translator. The main units produced:
| Edition | Functions | Instructions | Not lowered | Switch tables |
|---|---:|---:|---:|---:|
| USA | 5024 | 345505 | 27 | 37 |
| EUR | 5024 | 345505 | 27 | 37 |
| JAP | 4774 | 339855 | 29 | 37 |

Using the same game ID and discovery seeds (0x0C01D532, 0x0C038D20), all twenty emitted files (main and four relocation units; C++, headers, function JSON and reports) were byte-identical between EUR and USA. The main unit also matches the one used for the existing native executable. This supports reuse of the western executable, not an assertion of PAL gameplay correctness. Preserve the region-dependent byte in the original binary loaded into RAM. The upstream locale parser accepts Europe and Japan, not EUR and JAP; the preparation script now maps the names accordingly. The BIOS language remains English.

JAP compiled and linked on Linux x86-64, with the same Vulkan/SDL3/AICA fixes and its own shifted relocation sources. Its help invocation and dynamic dependency checks passed. A one-second smoke run without a disc exited normally, reported no missing call targets and four unmapped accesses at 0xffffffff. These must be checked with a real disc. No gameplay validation for JAP or EUR yet.

Test 07 uses a single test.sh entry point, recognizes both IP and boot fingerprints, uses the existing western native executable for USA and EUR, and selects lib/Ray2Dream-jap for JAP. Separate region TOMLs and VMU paths prevent accidental cross-region saves. Mock launch tests using each verified pair of boot fingerprints selected the intended binary, locale and VMU; these were launcher tests, not actual disc runs. The script retains the 180-second manual-input test from test 06. Final single-executable integration remains a separate goal.

No original binaries, generated game code, or private test executables are committed to GitHub.
