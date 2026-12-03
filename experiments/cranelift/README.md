# SH-4 / Cranelift feasibility experiment 03

Independent synthetic proof of concept on Windows and Linux x64. No game image, no network at execution, no changes to the existing game engine, no claim of playability.

Translate 24 register-only and 12 load/store SH-4 instruction forms into Cranelift IR and execute native machine code in memory. Compare all 16 general registers, cached T and 64 bytes of test RAM against the actual Dream-Recomp development interpreter, including boundary values, register aliases, deterministic pseudo-random states and multi-instruction sequences. Reject unknown instructions. The probe does not modify the existing C++ generator. JIT is used to demonstrate direct machine-code execution, not a final AOT design.

The initial pin 0.116.1 is an experiment API baseline, not a claim that it is the latest or a production security recommendation. Review a maintained version, lock dependencies, and audit all transitive licenses for GPL-2.0-only compatibility before combining/distributing binaries. CI publishes reports only until the audit.

Prototype 02 passed 10,624 differential cases per OS. Prototype 03 adds 4,992 memory cases per OS: signed byte/word loads, long loads, stores, postincrement and predecrement including register aliasing and mixed sequences. Bounds-checked callbacks are a synthetic RAM model, not the production memory bus; ten negative tests verify block exit on invalid accesses.

Next gates: instruction coverage, production memory/MMIO helpers, delay slots and control flow, cycles and IRQs, FPU, nonlocal returns, cache invalidation, C ABI integration without C++ exceptions crossing Rust frames, synthetic tests and game compatibility. Static SDL3/libchdr and precompiled shaders are separate packaging work; Vulkan system driver remains required. No dependency-free game executable exists yet.
