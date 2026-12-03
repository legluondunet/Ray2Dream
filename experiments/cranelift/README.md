# SH-4 / Cranelift feasibility experiment 01

Independent synthetic proof of concept on Windows and Linux x64. No game image, no network at execution, no changes to the existing game engine, no claim of playability.

Translate 24 selected register-only SH-4 instruction forms into Cranelift IR and execute native machine code in memory. Compare all 16 general registers and cached T against the actual Dream-Recomp development interpreter, including boundary values, register aliases, deterministic pseudo-random states and multi-instruction sequences. Reject unknown instructions. The probe does not modify the existing C++ generator. JIT is used to demonstrate direct machine-code execution, not a final AOT design.

The initial pin 0.116.1 is an experiment API baseline, not a claim that it is the latest or a production security recommendation. Review a maintained version, lock dependencies, and audit all transitive licenses for GPL-2.0-only compatibility before combining/distributing binaries. CI publishes reports only until the audit.

Next gates: instruction coverage, memory/MMIO helpers, delay slots and control flow, cycles and IRQs, FPU, nonlocal returns, cache invalidation, C ABI integration without C++ exceptions crossing Rust frames, synthetic tests and game compatibility. Static SDL3/libchdr and precompiled shaders are separate packaging work; Vulkan system driver remains required. No dependency-free game executable exists yet.
