# SH-4 / Cranelift feasibility experiment 04

Independent synthetic proof of concept on Windows and Linux x64. No game image, no network at execution, no changes to the existing game engine, no claim of playability.

Translate 24 register-only, 12 load/store, 11 branch and 2 PR transfer SH-4 instruction forms into Cranelift IR and execute native machine code in memory. Compare all 16 general registers, cached T, PC, PR, 64-bit cycles and 64 bytes of test RAM against the actual Dream-Recomp development interpreter, including boundary values, register aliases, deterministic pseudo-random states and multi-instruction sequences. Reject unknown instructions. The probe does not modify the existing C++ generator. JIT is used to demonstrate direct machine-code execution, not a final AOT design.

The initial pin 0.116.1 is an experiment API baseline, not a claim that it is the latest or a production security recommendation. Review a maintained version, lock dependencies, and audit all transitive licenses for GPL-2.0-only compatibility before combining/distributing binaries. CI publishes reports only until the audit.

Prototype 02 passed 10,624 differential cases per OS. Prototype 03 passed 15,616 cases per OS, including 4,992 memory cases per OS: signed byte/word loads, long loads, stores, postincrement and predecrement including register aliasing and mixed sequences. Bounds-checked callbacks are a synthetic RAM model, not the production memory bus; ten negative tests verify block exit on invalid accesses.

Prototype 04 adds 34 control/PR blocks (4,352 cases), testing taken/not-taken branches, signed displacements, indirect targets, PR write/read order and captured conditions/targets through delay slots, with all earlier cases now also comparing PC, PR and 64-bit cycle count. It compiles a single basic block, not yet a multi-block dispatcher. RTE, interrupts, exception semantics and production memory are not included.

Next gates: instruction coverage, production memory/MMIO helpers, multi-block dispatch, IRQs, FPU, nonlocal returns, cache invalidation, C ABI integration without C++ exceptions crossing Rust frames, synthetic tests and game compatibility. Static SDL3/libchdr and precompiled shaders are separate packaging work; Vulkan system driver remains required. No dependency-free game executable exists yet.
