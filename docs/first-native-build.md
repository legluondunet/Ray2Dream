# First private Linux native build

The USA V1.003 executable supplied by the user was translated and compiled locally on Linux x86-64, using the pinned upstream revision. 4964 functions, 344103 instructions, 27 not lowered. The generated main unit was 39 MiB. No proprietary executable or generated code was uploaded to GitHub.

Two fixes were needed: a renderer-only command line option was referenced in a headless build, and the large generated C++ unit was split into sixteen units plus one function registry. Resume functions keep the same names but need external linkage for the registry. The development build uses -O0 for the generated units.

The Linux binary linked successfully and its help command ran. A one-second smoke test with the supplied boot binary and no disc image reached 59 frames of guest time, with unmapped accesses and no PVR rendering. This is not a real game boot validation. The first test using a complete USA CHD is still required. Windows native game compilation and the other editions remain unvalidated.