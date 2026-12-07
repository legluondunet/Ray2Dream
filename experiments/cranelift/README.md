# SH-4 / Cranelift feasibility experiment 15

Independent synthetic proof of concept on Windows and Linux x64. No game image, no network at execution, no changes to the existing game engine, no claim of playability.

Translate 24 register-only, 12 load/store, 11 branch and 2 PR transfer SH-4 instruction forms into Cranelift IR and execute native machine code in memory. Compare all 16 general registers, cached T, PC, PR, 64-bit cycles and 64 bytes of test RAM against the actual Dream-Recomp development interpreter, including boundary values, register aliases, deterministic pseudo-random states and multi-instruction sequences. Reject unknown instructions. The probe does not modify the existing C++ generator. JIT is used to demonstrate direct machine-code execution, not a final AOT design.

The initial pin 0.116.1 is an experiment API baseline, not a claim that it is the latest or a production security recommendation. Review a maintained version, lock dependencies, and audit all transitive licenses for GPL-2.0-only compatibility before combining/distributing binaries. CI publishes reports only until the audit.

Prototype 02 passed 10,624 differential cases per OS. Prototype 03 passed 15,616 cases per OS, including 4,992 memory cases per OS: signed byte/word loads, long loads, stores, postincrement and predecrement including register aliasing and mixed sequences. Bounds-checked callbacks are a synthetic RAM model, not the production memory bus; ten negative tests verify block exit on invalid accesses.

Prototype 04 adds 34 control/PR blocks (4,352 cases), testing taken/not-taken branches, signed displacements, indirect targets, PR write/read order and captured conditions/targets through delay slots, with all earlier cases now also comparing PC, PR and 64-bit cycle count. It compiles a single basic block, not yet a multi-block dispatcher. RTE, interrupts, exception semantics and production memory are not included.

Next gates: instruction coverage, production memory/MMIO helpers, multi-block dispatch, IRQs, FPU, nonlocal returns, cache invalidation, C ABI integration without C++ exceptions crossing Rust frames, synthetic tests and game compatibility. Static SDL3/libchdr and precompiled shaders are separate packaging work; Vulkan system driver remains required. No dependency-free game executable exists yet.

## Prototype 05: compile once, reload in a fresh process

Prototype 04 passed 19,968 cases on both operating systems. Both backends now share the same lowering, and callbacks are passed through the native ABI at invocation instead of embedding process-specific addresses. The AOT test uses Cranelift Context directly, rejects all external relocations, writes a bounded cache of synthetic blocks, then launches a fresh process that validates the parent-provided SHA-256 and exact block keys and maps RW -> RX. All 19,968 reference cases must pass in both JIT and AOT modes. Four invalid-cache tests must fail before mapping. No external compiler/linker is called at reload.

This is strictly a CI proof of concept on the same host, not a production cache format. The digest is integrity only, not a defense against attacker-controlled cache and metadata. Production needs a secure cache policy, CPU-feature and build/patch/disc fingerprints, crash-safe publication, complete coverage, dispatch and runtime integration. Do not distribute or load arbitrary native caches. No original game code or cache is uploaded. Reports only pending dependency license review.

## Prototype 06: complete programs and patching

Prototype 05 passed 19,968 JIT and 19,968 AOT cases per OS, including cross-process cache reload. This experiment adds 512 full-program reference cases from the C++ interpreter: counted loop, call/return, load/store with indirect jump and an instruction patch. The static splitter handles direct branch targets and fallthrough; indirect destinations must already be known block entries. Native dispatch checks the guest PC and a block budget and does not compile during execution. Cache keys include all patched block words. The synthetic patch requires an exact original instruction and only accepts a supported non-branch replacement of identical width. This is not a game patch database or complete control-flow discovery. IRQs, FPU, real bus and runtime integration remain open. No original game content is required or uploaded.

## Prototype 07: initial FPU lowering

Prototype 06 passed 20,480 AOT comparisons per OS, including 512 complete programs. Prototype 07 adds 51 FPU blocks (6,528 differential cases): single-precision add/sub/mul/div/sqrt, ordered comparisons, moves, sign/absolute-value bit operations, constants and FPUL transfers. All tests now compare the exact 16 FR bit patterns and FPUL/FPSCR, as well as previous state. Finite arithmetic operands are bounded normal numbers or zero; comparisons and bitwise operations also cover signed zero, infinity and quiet NaN. This is intentionally restricted to FPSCR=0 with the default host floating-point environment. Seven unsupported FPSCR settings must stop without modifying the FPU state or executing subsequent instructions. Double precision, alternate banks, DN/RM, conversions, vector operations and exception flags are not implemented. The cache ABI version is bumped because the state layout changes. CI retains the previous full-program tests and both JIT/AOT comparisons. No game code involved.

## Prototype 08: conversions and vector math

Prototype 07b passed 27,008 AOT comparisons per OS. This adds 28 blocks (3,584 cases) for FLOAT, FTRC, FIPR and FTRV, including all 16 vector-index combinations for FIPR and all four FTRV destinations. The synthetic state adds the 16 XF registers and compares them bitwise. FTRC saturates signed conversion and explicitly handles NaN. Vector calculations use double products and left-to-right accumulation, then round to binary32 once, matching the existing interpreter helpers. Matrix inputs are column-major and snapshotted before any writes. Test vectors include signed integers around conversion limits, signed zero, infinity, NaN and deterministic finite vectors. FPSCR=0 remains mandatory; this does not implement full double precision SH-4, FMA, FSCA, FPSCR bank switching or exception semantics. Cache version bumped for the new ABI. Previous test programs remain enabled; no game code involved.

## Prototype 09: double precision

Prototype 08 passed 30,592 AOT comparisons per OS. Prototype 09 adds 34 test blocks (4,352 cases) with FPSCR.PR as the only enabled mode bit. The same lowered blocks choose single or double precision at runtime for supported instructions: FADD, FSUB, FMUL, FDIV, FCMP/EQ, FCMP/GT, FSQRT, FLOAT, FTRC. FCNVSD/FCNVDS require PR-only mode and even register numbers. Double register pairs use the high word first, as in Dream-Recomp. Tests cover register aliasing, signed zero, NaN comparison and conversion saturation, exact rounding boundaries, infinity and mixed sequences. Unsupported modes and odd-register double operations exit with a fault; eight negative guard cases are exercised. This is not full FPSCR support; mode switching, SZ pair moves, RM/DN and exception flags remain unimplemented. No change to the synthetic state layout or game engine.

## Prototype 10: integer instruction coverage

Prototype 09 passed 34,944 AOT comparisons per OS. Prototype 10 adds 25 integer instruction forms: SWAP.B/W, XTRCT, four signed/unsigned extensions, CMP/EQ immediate, CMP/PZ and CMP/PL, four immediate logical operations, six fixed shifts, SHAL and four rotates. 92 new blocks give 11,776 differential cases, for 46,208 individual blocks plus 512 full-program comparisons per OS. CI additionally compares the actual Rust decoder against the actual C++ decoder on all 65,536 possible words; expected results are 94/209 fully recognized SH-4 forms, 29,496/59,001 valid encodings, zero invalid or SH-4A-only encodings accepted. Decoder coverage is not execution coverage, does not account for unsupported CPU/FPU modes and is not a game-playability percentage. No change to the state layout or game engine.

## Prototype 11: integer memory addressing

Prototype 10 passed 46,720 AOT comparisons per OS and the exhaustive decoder audit (94/209 forms). Prototype 11 adds 20 forms: byte/word/long R0-indexed moves, long displacement moves, byte/word R0 displacement moves, six GBR-relative moves, STC GBR and LDC GBR. 116 new test blocks add 14,848 differential cases; all state comparisons now include GBR. Tests include register aliases, negative wrapping indexes, displacement boundaries, and combined store/load sequences. All guest data accesses still use the same checked synthetic RAM callbacks. PC-relative constant loads, real memory bus, alignment exceptions and MMIO remain outside this prototype. Expected coverage is 114/209 forms, 41,816/59,001 valid encodings, zero invalid accepted. The cache ABI changes because of the GBR field. No game code or production runtime changes.

## Prototype 12: literal loads, byte logic and stack transfers

Prototype 11 passed 61,568 AOT comparisons per OS, including 114/209 recognized forms. Prototype 12 adds 15 forms: MOV.W/MOV.L PC-relative, MOVA, four GBR-relative byte logical operations, general-register FPUL transfers, and six stack transfers for PR/GBR/FPUL. The 73 new blocks add 9,344 differential cases; total 70,400 block cases plus 512 full-program cases per OS. Literal load tests place synthetic code before test RAM and exercise the long-word PC alignment rule; PC-relative operations in delay slots are explicitly rejected until separately validated. Stack tests cover first/last word, R0/R7/R15, and combined push/pop. The synthetic memory callbacks remain bounded; real bus behavior, exceptions and TAS atomicity are not implemented. Expected decoder coverage: 129/209 forms, 51,416/59,001 valid encodings. No change to production runtime or state ABI.

## Prototype 13: arithmetic, carry and multiply registers

Prototype 12 passed 70,912 AOT comparisons per OS and 129/209 forms. Prototype 13 adds 22 forms: ADDC/SUBC/NEGC, ADDV/SUBV, SHAD/SHLD, CMP/STR, five multiply instructions, CLRMAC and eight MACH/MACL register/stack transfers. 79 new blocks add 10,112 differential cases, for 80,512 individual cases plus 512 program cases per OS. Tests include signed and unsigned boundaries, register aliases, negative shifts with zero low bits, and stack transfers. MACH/MACL are now explicit state fields; cache ABI bumped. Expected decoder coverage: 151/209 forms and 54,873/59,001 valid encodings. MAC.W/MAC.L, division step instructions, system registers and interrupts remain open. No original game content or production runtime change.

## Prototype 14: division steps and multiply-accumulate

Prototype 13 passed 81,024 AOT comparisons on Linux (Windows validation was still running when development started). Prototype 14 adds eight instruction forms: DIV0U, DIV0S, DIV1, CLRS, SETS, STC SR, MAC.W and MAC.L. The status register is stored without the separately cached T flag. The division implementation preserves Q/M and uses the existing interpreter truth table; MAC handles register aliasing and signed saturation. Tests include 25 new blocks (3,200 cases), status combinations, boundary operands, memory aliasing, and multi-instruction sequences. Expected coverage is 159/209 forms and 55,916/59,001 encodings. Cache ABI bumped. Full SR writes, bank switching, interrupt scheduling, exact memory fault semantics, and real hardware remain outside the experiment.

## Prototype 15: floating register banks and pair mode

Prototype 14 passed 84,224 AOT cases per OS, including the complete Prototype 13 regression suite. Prototype 15 adds FRCHG, FSCHG and four FPSCR register/stack transfers, and extends FMOV register-to-register to SZ=1 pair moves across FR/XF banks. Mode writes mask reserved bits and reject unsupported defined bits before committing the new mode; FR transitions swap the banks. Arithmetic precision selection is independent of SZ and FR. The 24 new blocks add 3,072 differential cases (86,784 individual plus 512 complete-program tests). All eight combinations of PR/SZ/FR are exercised for the register and mode operations; old unsupported-mode guards remain, updated for the supported bits. Expected coverage 165/209 forms, 55,982/59,001 words. RM/DN and exception flags remain unsupported, as do floating memory transfers and full interrupt handling. Cache version bumped for changed lowering; no game engine changes.

## Prototype 16: floating-point memory transfers

Six FMOV memory forms support direct, indexed, postincrement and predecrement accesses, selecting the transfer width from SZ and register bank from the encoded field. Paired loads fetch both words before updating the destination. Paired stores are not atomic; predecrement occurs before the store and a fault on the second word can leave a partial store. 44 added blocks (5,632 cases) exercise all eight PR/SZ/FR combinations, front/back banks, aliasing R0, end-of-RAM pairs, bit patterns and mixed sequences. Total 92,416 individual cases plus 512 program cases. Expected coverage 171/209 forms and 57,518/59,001 words. Cache version bumped; no production runtime integration or exact hardware fault semantics yet.

## Prototype 17: system register transfers and reciprocal square root

Prototype 16 passed 92,928 AOT comparisons on both systems. Prototype 17 adds 23 instruction forms: VBR/SSR/SPC/DBR register and stack transfers, read-only SGR transfers, four bank-register transfers, and FSRRA (reference float square root then reciprocal, not hardware approximation validation). The state layout now explicitly includes VBR, SSR, SPC, DBR, SGR and eight banked GPRs. The 75 additional blocks give 9,600 new cases, 102,016 individual block comparisons and 512 complete-program comparisons. Expected decoder coverage: 194/209 forms and 58,334/59,001 words. Privilege checks, SR bank switching, event scheduling and interrupt transitions are not implemented by these transfers; tests use synthetic supervisor contexts. SGR writes flagged SH-4A-only remain rejected. Cache ABI bumped. No game code or production runtime changes.

## Prototype 18: status transitions and TAS

Prototype 17 passed 102,528 AOT comparisons per OS. Prototype 18 adds LDC SR, LDC.L SR, STC.L SR and TAS.B. SR writes mask undefined bits, update cached T, swap the eight integer registers when RB changes and retain an explicit interrupt-poll request. The synthetic state compares that request against the reference next_event==0; the dispatcher does not yet deliver interrupts. LDC.L observes the reference postincrement of the active bank after a swap. TAS.B is only tested on single-threaded RAM, not on an atomic Dreamcast bus. 23 additional blocks (2,944 cases) cover bank transitions, reserved bits, stack and register aliases, and repeated TAS. Expected 104,960 individual plus 512 program cases; 198/209 recognized forms, 58,398/59,001 encodings. Cache ABI bumped. Privilege checks, RTE, TRAPA, bus atomicity and real IRQ scheduling remain open.

## Prototype 19: cache operations and MOVCA.L

Prototype 18 passed 105,472 AOT comparisons per OS. Prototype 19 adds five recognized forms: MOVCA.L, PREF, OCBI, OCBP and OCBWB. MOVCA.L writes R0 via the checked bus callback; the cache hints are no-ops matching the current interpreter. PREF outside the store queue window is a no-op, while PREF in that window explicitly faults before the following instruction, until real store queue flushing is available. The 21 added blocks provide 2,688 new comparisons, for 107,648 block and 512 program comparisons per OS. Four additional negative PREF tests check safe rejection. Expected decoder coverage: 203/209 forms and 58,478/59,001 words. This is not hardware cache-coherence or store-queue validation. Remaining forms: LDTLB, SLEEP, RTE, TRAPA, FMAC, FSCA. The next integration step must provide runtime services for store queues, event scheduling and exception transitions, along with a host-independent FMA and the existing FSCA table. Cache version bumped; no changes to main or original game content.

## Prototype 20: first runtime bridge

Prototype 19 passed 108,160 AOT comparisons per OS. Prototype 20 adds a C ABI between Cranelift and the actual Dream-Recomp DcMemory class, including state layout verification, relocation-free AOT compilation, reuse of a compiled block, checked C++ memory callbacks and exception containment. The integration fixture compares 128 executions against the reference interpreter on real RAM aliases, VRAM, sound RAM and a registered MMIO handler, plus negative tests. The CI-only shared library avoids linking incompatible Windows C++/Rust toolchains; it is not a proposed player dependency or distributed binary. No external cache is loaded by the bridge. The current bridge does not synchronize the live system context/scheduler at device access, deliver interrupts, flush store queues, or support the game's reset FPSCR (RM/DN). No game is launched. The next step is a production ABI with explicit runtime services and static linking, after license review. Main remains untouched.

## Prototype 21: store queue service

Prototype 20 passed on both platforms with 128 real-bus comparisons. A versioned write-callback service (width zero) routes store-queue PREF to DcMemory::sq_flush. The synthetic RAM callback continues to reject this service. 64 new differential cases cover both queues and 32-byte RAM bursts. Bridge ABI 2 and cache version 13. Scheduler/context synchronization and graphics device bursts remain to be tested separately. Main remains unchanged.

## Prototype 22: live system context and interrupt boundary

Prototype 21 passed all tests on both operating systems. Prototype 22 synchronizes the experimental NativeState to the real System::ctx before bus calls and after successful block completion. The callback rejects changes to guest registers or cycles made by a device, rather than silently overwriting them; deadline requests are preserved. Added 32 comparisons of timed MMIO and a real scheduler event against the interpreter, plus 16 boundary interrupt tests using the existing System IRQ controller and a reference-interpreted handler followed by native resumption. Polls occur outside Rust/native frames. This does not yet translate RTE/TRAPA, handle nonlocal task switches in a running block, or support every FPSCR mode. No game code or production main changes.

## Prototype 23: explicit CPU service ABI and remaining FPU math

Adds a fourth native ABI argument, a typed CPU service callback. FMAC uses fused single-precision multiplication/addition (Rust mul_add in the synthetic harness and the existing C++ fmac helper in the runtime bridge), with 13 added blocks / 1,664 oracle cases. FSCA calls the existing C++ hardware-coefficient lookup table, with a separate 65,536-angle differential test exercising every even destination register. Both require PR=0 and the currently supported FPSCR subset. No approximation or new FSCA table is introduced. Native cache version 14, bridge ABI 3; old caches are incompatible. Expected 109,312 individual plus 512 program AOT comparisons, 205/209 recognized forms, 58,742/59,001 words. FSCA is deliberately unsupported by the synthetic callback and tested through DcMemory instead. RTE, TRAPA, SLEEP and LDTLB remain unimplemented; reset FPSCR and scheduling details remain open. No original game content or production main changes.

## Prototype 24: guest floating-point environment

The generated x86-64 blocks now enter with guest FPSCR rounding and denormal controls, including Katana reset 0x00040001. A scoped guard restores MXCSR and the x87 control word on return; this does not preserve the entire x87 data/status stack. LDS FPSCR uses the CPU service callback to update rounding during a block. RM=2/3 follow the existing runtime's toward-zero behavior. FPU exception flags and traps remain unsupported. Added 22 differential blocks / 2,816 cases (112,128 block plus 512 program AOT comparisons expected), including single/double arithmetic, subnormals, integer conversions, and mode changes within blocks, plus 32 real-bridge reset FPSCR tests. All reference cases explicitly set the reference FP environment. Cache version 15 and bridge ABI 4. No change to instruction recognition count. This is still an experimental x86-64 backend, not a playable release.

## Prototype 25: control actions outside native frames

RTE (with its delay slot), TRAPA and SLEEP now lower to explicit block-exit control requests. The C++ bridge processes the request only after the native function and Rust wrapper return, so exception and nonlocal-return handling stays on the C++ stack. The synthetic dispatcher rejects these requests rather than silently continuing. Added 48 reference comparisons of trap entry, RTE bank/delay-slot ordering and sleep wakeup, plus 32 IRQ handler tests executing the handler itself natively, including 16 nonlocal task-switch resumes. The native handler is registered only in the CI fixture. Expected recognition 208/209 forms and 59,000/59,001 valid words; LDTLB remains explicitly unsupported because the existing runtime does not implement a real MMU/TLB. Cache version 16, bridge ABI 5 and explicit action/argument fields in Machine. No game-specific code, production dispatcher, or full hardware exception claim.

## Prototype 26: static Rust/C++ linkage and licensing inventory

Prototype 25 passed on both platforms. This experiment builds a static Rust archive and links the same full runtime integration suite directly into a C++ executable. Linux reuses its native toolchain; Windows tests the matching MSVC Rust/C++ ABI in a separate CI-only build, leaving the existing MinGW oracle untouched. The test runs from an isolated directory without a bridge DLL/SO; Linux also records dynamic dependencies. Native link flags are taken from rustc, not guessed. A generated dependency-license inventory and preliminary review are recorded; no combined binary is distributed. This proves linkage only if the workflow passes, not a fully self-contained game, static system CRT, or resolved license compliance. Main remains unchanged.

## Prototype 28: reusable runtime adapter

Separate the experimental C++/Rust bridge implementation and interface from the differential test executable. Both the dynamic and static CI fixtures link the same adapter source. The adapter exposes CPU state conversion, memory and CPU services, and live System block execution; it no longer depends on the reference interpreter header. API ownership is noncopyable. This is a preparatory refactor only: no production dispatcher, persistent cache loader, or game build is enabled, and no existing runtime hooks are changed. Prototype 27 resolves the MSVC Cargo import library via package metadata. All existing tests must pass unchanged.

## Prototype 29: explicit native block plan on live RAM

Prototype 28 passed both OSes. Adds an in-memory plan with explicit address/word-count registration, reusable compiled blocks, RAM instruction signature checks, a block budget and scheduler polling outside native frames. Changed instructions invalidate the entry; recompilation is explicit and never happens during dispatch. Failures never retry via the interpreter because writes may have already occurred. Tests run a synthetic loop, call/return, stale signature and replacement against the existing runtime and compare CPU state/cycles with the interpreter. This is intentionally restricted to canonical main RAM and known block starts. It is not game-wide discovery, a persistent native cache, HLE dispatch, or production boot integration. Main remains unchanged.

## Prototype 30: bounded static block discovery

Adds deterministic graph discovery from explicit entry seeds in a bounded SH-4 image. Direct branch destinations and call continuations become leaders, indirect targets and runtime controls remain explicit, and invalid or unsupported instructions are reported rather than silently scanned through. Delay slots are kept atomic, including when a later target would enter one. Blocks are capped at 64 instruction words. CI self-test covers control flow, late splits, limits, invalid input and compiles the discovered synthetic loop/call blocks. This is a Rust-only planning layer, not a proof of complete game discovery; HLE targets, RAM relocations/overlays, runtime-discovered indirect targets, and safe persistent cache handling remain to be integrated. No changes to the production runtime or original game content.

## Prototype 31: connect static discovery to the live C++ dispatcher

The versioned bridge ABI exposes a typed, bounded discovery report (blocks, external and indirect targets, unsupported addresses, runtime controls). C++ snapshots canonical main RAM, compiles discovered blocks into a temporary plan and replaces the previous plan only on success. A synthetic program now runs through the complete Rust discovery / native compilation / C++ dispatcher path without manual block registration; invalid discovery must leave the existing plan intact. Native block format is unchanged; C bridge ABI is 6. This is still experimental, does not resolve indirect targets or implement persistent cache loading, and does not boot the game. Main remains unchanged.

## Prototype 32: bounded resolution of indirect RAM targets

Adds an opt-in dispatcher loop that extends the discovery seed set when execution reaches a missing aligned PC within the supplied RAM image. The discovery graph is rebuilt transactionally, but identical existing blocks retain their compiled code. An explicit extension budget bounds the operation; outside-image targets, unsupported instructions and entries into known delay slots are reported, not executed. Faulted or changed blocks are never automatically retried. Tests cover an indirect JSR/RTS, reuse on repeated execution, reference CPU state/cycles and negative targets. This is a hybrid static/runtime discovery experiment, not yet a persistent AOT cache or a production boot path. Main remains unchanged.

## Prototype 33: explicit BIOS HLE service dispatch

The dispatcher can optionally call the six existing Dream-Recomp BIOS HLE entry points using the supplied Bios object, instead of treating pseudo-addresses as SH-4 RAM. Native blocks and BIOS services have separate counters and share a bounded dispatch budget. Unconfigured HLE calls stop explicitly; no arbitrary registered host function is invoked. The synthetic SYSINFO_ID test compares registers and cycles against the reference interpreter. GD-ROM callback re-entry, interrupt handler discovery, and real game boot remain future work; no game data is used. Main remains unchanged.

## Prototype 34: runtime exception-vector integration

An optional System callback selects the experimental block dispatcher at the existing C++ exception boundary. When disabled, the reference interpreter and old translated runtime remain unchanged. The dispatcher discovers and executes a handler from its guest vector, returns only on RTE, and propagates task-switch NonLocalReturn through the existing frame bookkeeping. Tests exercise dynamically discovered IRQ handlers (normal return and context switch), without manually registering a host handler. Execution and discovery budgets apply per handler. Arbitrary device-callback re-entry and vectors outside the supplied image are not implemented. The experiment branch uses its dedicated report-only CI instead of also generating public launcher artifacts on experimental runtime changes. No game data or combined binary is uploaded.

## Prototype 35: verified original CHD inspection and native boot fixture

The existing edition-aware CHD reader is linked into the experimental fixture. Local `--inspect-chd FILE` verifies the original disc and reports static discovery counts without writing game bytes, mapping compiled code or launching the game. A separate synthetic boot test initializes the actual Katana boot state through Bios::setup_boot, validates a bounded RAM image, discovers and executes its entry natively, and returns through the initial guest PR. The real-disc inspection currently seeds only the verified entry; region-specific extra seeds and relocations are not applied. The production renderer/audio/device boot sequence is not yet attached. The CI still uploads reports only, not the combined executable or original content.

## Prototype 36: explicit multi-range dispatch for relocated code

Adds a dispatcher over disjoint, bounded guest RAM regions. A secondary range is discovered lazily only when reached after the guest has populated it; the original compiled plan remains available. A shared block/service/discovery budget bounds transfers across regions. Tests copy a synthetic routine into the exception-vector RAM area using native guest stores, call it, return to the original range and compare against the interpreter; an unchanged routine is reused on the next run. Changed code stops explicitly, rather than retrying. This prepares the known Rayman 2 relocation regions, but does not yet configure them from the real edition metadata or run the game. Main remains unchanged.

Prototype 36 also tests IRQ entry at the separate canonical vector RAM address 0x8C000600, including RTE and nonlocal task-switch resume across independently discovered ranges.

## Prototype 37: reuse verified edition metadata

Validates the existing per-edition link/load addresses, extra discovery seeds, and relocation source/destination ranges. Main seeds are normalized to the loaded RAM address space; relocation ranges are registered but never copied or compiled before the guest reaches them. Read-only CHD inspection now uses the known extra seeds and reports the number of deferred relocation ranges. A synthetic fixture checks the mapping, lazy relocation policy, and six invalid metadata cases. The actual disc has not been tested in CI; this is not yet a full game boot or renderer integration.

## Prototype 38: bounded original-disc boot diagnostic

Adds local `--probe-boot FILE` to the experimental fixture. It accepts only the existing verified original CHD editions, attaches the disc to the current BIOS HLE, initializes the Katana state and registered RAM ranges, and runs a bounded native boot slice. The diagnostic reports the stop reason, PC/PR, cycles, compiled blocks, memory faults and interrupts without saving game bytes. Nonlocal returns are reported rather than silently retried; exception callbacks are scoped and removed on exit. The synthetic metadata test now exercises the same callback lifetime. This is intentionally headless with incomplete device mapping, not a playable release. Real-disc execution is not exercised by CI and the combined binary is not distributed pending licensing review.

## Prototype 39: remove unnecessary bridge compilation overhead

The bridge now compiles directly to checked relocation-free bytes using a thread-local reusable Cranelift target configuration, then maps them RW-to-RX as before. It no longer serializes, hashes and decodes a temporary single-block test cache for each compilation. The existing independent AOT cache regression path is unchanged. The new self-test compares 96 direct compilations byte-for-byte against the serialized AOT output and rejects three malformed blocks. Timings are diagnostic only; no real-game startup speed claim or persistent cache trust change.

## Prototype 40: preserve normal runtime stops across the Rust boundary

The existing runtime throws typed C++ stop events when a diagnostic limit or window-close event is reached. Live native memory callbacks now retain the exception in C++ storage, halt the block, and rethrow only after Rust returns. The low-level raw callback fixture still converts exceptions into fault codes. Device scheduler re-entrancy state is reset by RAII even on exceptions. Tests cover typed non-std exceptions during scheduled MMIO reads and writes and verify no subsequent instruction or device operation occurs. This prepares Test 56 integration; arbitrary guest callback re-entry during a native block remains unsupported.

## Prototype 41: full existing device-runtime build, headless only

Adds a separate experimental `ray2dream-cranelift-boot` target compiling the existing Test 56 boot/device code with the statically linked Rust backend and verified original CHD reader, with no generated game C++ or precompiled game code. The legacy translation table is not required for the initial entry. It uses bounded native dispatch slices and resumes nonlocal returns; unexpected legacy guest-call/resume paths reject interpreter fallback. CI compiles this target and checks `--help` and invalid-disc rejection only. Renderer, audio output, persistent savestates and binary distribution remain disabled in this target, and no real game is executed by CI. The old boot path remains the default without the new compile definition. Main remains unchanged.

## Prototype 42: direct-mapped RAM execution aliases

The dispatcher now normalizes supported 0x0C/0x8C/0xAC main-RAM addresses only when selecting or discovering a compiled block. Architectural PC, PR and PC-relative semantics are not rewritten; the same native code is reusable across aliases. The six BIOS HLE points are likewise recognized through these aliases. Synthetic tests compare all nine caller/callee alias pairs with the interpreter and reject a P4 address. This is not a general MMU/TLB implementation or a claim that arbitrary mirrored RAM ranges are executable.

## Prototype 43: optional Vulkan/SDL3 frontend and isolated experimental storage

`-DRAY2DREAM_CRANELIFT_RENDERER=ON` enables the existing renderer and SDL3 audio on the static boot target; configuration fails explicitly if either frontend target is missing. This is a build option, not yet a tested graphical executable. Default CI remains headless. The native-only help now advertises supported diagnostic flags, and incompatible interpreter/replay/save-state requests are rejected before creating files. The experimental launcher uses a distinct default VMU filename, controller bindings and log, so it does not overwrite Test 56 defaults. Explicit `--vmu` remains available; save-state buttons display a disabled message. No production changes without the experimental compile definition.

## Prototype 44: content-addressed in-process code reuse

Identical SH-4 instruction sequences now share a compiled mapping across independent guest addresses and RAM plans. Keys are complete instruction-word vectors, not hashes; PC-relative behavior still uses the live guest PC. Weak references do not retain expired executable mappings, and the weak-key table is bounded. The dispatcher also compares live RAM signatures without allocating a temporary vector per block. Tests verify different PC-relative loads from identical code, independent invalidation and reclamation. `BlockPlan::compilations()` retains its historical prepared-entry count; `Api::pool_compilations()` and `pool_hits()` track actual pooled generation and reuse. No on-disk executable cache is loaded.

## Prototype 45: graphics frontend build and software Vulkan CI

Extends the existing report-only experiment workflow to compile the Vulkan/SDL3 frontend after the headless tests, on Linux and MSVC Windows. SDL3 is built statically from upstream release 3.4.18 pinned to commit 829a65d769d935c4852f8159e964312c0957260a. Linux uses system Vulkan headers/loader, glslc and Mesa lavapipe for the existing synthetic pixel-sort probe; Windows uses MSVC Vulkan import libraries from vcpkg and MSYS2 glslc strictly as a build tool, not as the C++ runtime. CI checks the graphical executable help; Linux also checks dynamic library dependencies and renders synthetic geometry. No physical GPU or real game is tested and no graphical executable or dependency archive is uploaded. All downloads occur on build runners, not on the eventual user's machine.

## Prototype 46: bounded on-demand native block discovery

The verified CHD boot paths now register validated main and relocation RAM ranges but compile only at actually reached PCs. A small Rust prefix classifier stops at a control transfer, unsupported instruction, 64-word limit or bus operation; a branch and its delay slot are indivisible. This avoids eagerly traversing speculative paths and rebuilding the complete static graph at each indirect target. Known delay-slot entries are rejected. Static discovery remains available for read-only inspection and the differential tests. A synthetic self-modifying-next-instruction program checks that the store boundary prevents stale decoded instructions, and compares final CPU state with the interpreter. This is native execution with lazy compilation, not a finished persistent AOT cache: fresh processes still compile reached blocks. The new bridge ABI is 7. Real-game behavior and timings are unvalidated.

## Prototype 47: bounded rebuilding of changed lazy blocks

Lazy dispatch now distinguishes a pre-execution RAM signature mismatch from a fault after execution. It can discard and recompile a stale entry under the existing discovery budget; it never retries a partially executed block. Delay-slot ownership is tracked per compiled entry, including overlapping prefixes; a changed owner is invalidated before a previously known slot is accepted. Static plans retain their explicit Changed stop. The fixture checks the zero-budget stop, subsequent rebuild, unchanged delay-slot rejection, and execution of a former slot after the branch has been replaced. This covers simple guest overlays, not arbitrary asynchronous self-modifying code or MMU remapping.

## Prototype 48: full launcher execution of a built-in hardware fixture

Adds an exact-argument `--self-test-runtime` mode to the experimental executable. Its fixed six-word independently authored program reads the PowerVR ID register via the real Test 56 device mapping and returns through the initial guest PR. The test checks the result, PC, zero bus faults and zero interpreter activity. It uses no external disc or arbitrary replacement image, writes no game data, and runs headlessly with audio playback disabled. CI runs it in both headless and graphical builds. Unlike the earlier library fixtures, this exercises the actual complete launcher/runtime assembly. It does not validate any original game execution or physical GPU.

## Prototype 49: authenticated native-cache envelope (test only)

Replaces the test's caller-supplied SHA-256 digest with HMAC-SHA256 using a fresh OS-random 256-bit key sent to the test child through stdin, not a command-line argument or a sidecar file. The authenticated identity includes the Rust generator source, manifest, resolved Cargo.lock, compiler identity, target, flags and current Cranelift ISA configuration. The child authenticates before structural decoding or RW-to-RX mapping. Six negative cases cover changed bytes, wrong key, foreign identity, truncation, appended bytes and a malformed but correctly authenticated payload. The existing fresh-process differential test still verifies zero compiler invocations on reload. This is NOT a production trust boundary against a caller who controls the process/key; the launcher never loads this cache. A durable per-user secret storage design, atomic persistent updates, bounded real-game cache integration and licensing review remain prerequisites. No original data or compiled game code is distributed.

## Prototype 50: release-preparation license evidence

The existing report artifact now contains the actual available Cargo package license/notice texts with hashes, the resolved dependency tree, SDL3's pinned release license and available vcpkg Vulkan notices. Incomplete collections are explicitly marked for review. Reports are retained even when a later compilation step fails. This is evidence collection, not a legal certification; it does not yet include complete corresponding source archives, embedded notices or proof of the exact linked objects. The previous Linux dependency report confirms that Rust and SDL3 do not require separate shared libraries; Vulkan and standard host libraries remain dynamic. The experiment continues to publish reports only.

## Prototype 51: actionable full-runtime diagnostics

The existing report/log now includes native prepared-entry and unique-generation counts, shared-code hits, completed-slice counters, context-switch counts, last synchronized PC/PR and interpreter activity. Counters are captured before native plan destruction even when an exception or typed device stop unwinds the stack. Partial counts are explicitly identified (nested handlers or interrupted/nonlocal slices are not represented as a complete instruction total). This is intended to make the first original-CHD run diagnosable without distributing the original game data. The synthetic runtime CI also checks the report counters. Persistent native cache remains disabled in the launcher.

## Prototype 52: incremental authenticated session-cache fixture

Adds an internal, bounded native cache session using the same generator as the live bridge. It supports exact instruction-key hits, misses compiled through the normal generator, incremental additions and same-directory atomic file replacement. A verified scope identifier is part of the authenticated identity. The synthetic self-test uses a fresh ephemeral key and a private temporary directory, reopens the archive twice, verifies emitted code and execution, and rejects foreign scopes, keys and modified bytes. No launcher API loads persistent executable files yet. A durable trusted per-user key provider, explicit cache-writer coordination and integration with verified disc metadata remain open. No user-supplied cache paths or keys are accepted by the launcher.

## Prototype 53: reproducible Rust dependency baseline

Commits the exact Cargo.lock from successful workflow 48 (79 resolved packages; SHA-256 `2b29d86e26bea84384dc8bd20193a2707db9003f8ff84c91dcb3fded32ec9991`) and pins the tested Rust 1.100.1 toolchain in experimental CI. Cargo build, rustc, metadata and tree use `--locked`. The lock is also included in the existing compiler/cache identity. A changed dependency set now requires an explicit lock update instead of silently resolving new transitive versions. This improves reproducibility but does not guarantee byte-identical Windows or Linux builds: system libraries, C++ tools and runner images still vary.

## Prototype 54: native guest writes to real PowerVR TA FIFO

Adds an exact-argument built-in synthetic `--self-test-ta` fixture. It writes one 32-byte packet through the actual device mapping and must stop on the existing first-TA callback during the final store, before the next guest instruction. The launcher checks PC, unchanged sentinel register, zero memory faults and zero legacy interpreter activity; the native diagnostic marks interrupted-slice counters incomplete. CI runs it alongside the PVR ID fixture on both platforms. This validates the launcher-to-device stop path, not game rendering or actual game data. No external fixture or original game bytes are accepted by this test.

## Prototype 55: interactive lifetime and explicit diagnostic budgets

The graphical native session no longer has the unconditional 256-slice cutoff. Headless runs default to 256 slices, optionally overridden by `--native-slices N` (1..1,000,000), and report exit code 3 when this diagnostic limit is reached instead of masquerading as a successful game return. The existing frame/guest-time stops still apply. The actual failure reason and hexadecimal PC are retained in the report. The standalone boot probe also enforces native-only execution. A fixed synthetic self-loop checks two complete 4096-block slices, one code generation and no legacy interpreter activity; CI rejects an invalid slice limit. Interactive play with an original CHD has not yet been validated.

## Prototype 56: upstream notice provenance

Adds unmodified upstream release notices for four packages without root license files in the Cargo archive, and checks their exact source revision against Cargo VCS metadata before attaching them to reports. A revision mismatch remains explicitly unresolved. r-efi's AUTHORS declaration still needs the applicable full license text and the final linked dependency review. No combined binary is released.

## Prototype 57: target-aware licensing inventory

CI now emits a machine-readable Cargo host dependency list and separately identifies missing notices in the host normal/build closure and packages resolved only for other targets. The prior Linux Cargo tree contained the three Wasmtime-related packages but not r-efi. The host list is not proof of object-file linkage and includes build-time packages. r-efi's upstream AUTHORS file includes the MIT grant and copyright notices; this corrects the preliminary Prototype 56 wording. The project still needs a corresponding-source distribution plan and final review of native dependencies before a combined binary is released.

## Prototype 58: isolated first-disc diagnostic

Adds `--diagnose-boot` for a verified original CHD: headless, audio playback off, deterministic RTC by default, bounded slices, first-TA stop, and a distinct default `Ray2DreamCraneliftBoot.log`. It attaches a freshly formatted volatile VMU whose writes succeed in RAM but never adopt a file path. Existing VMU/controller preferences are not loaded or written by this mode; explicit incompatible VMU/bindings arguments are rejected. The synthetic TA fixture checks real Maple write/readback and verifies that the card has no persistent backing file. The ordinary graphical launcher retains its prior storage behavior. Example after building the diagnostic executable locally: `ray2dream-cranelift-boot --disc ORIGINAL.chd --diagnose-boot --native-slices 256 --report boot.log`. A first-TA stop is a boot milestone, not proof of correct rendered frames. No executable archive is published by this experiment.

## Prototype 59: documented binary/source release gate and first-disc protocol

Adds [RELEASE-CHECKLIST.md](RELEASE-CHECKLIST.md) with the actual requirements for reproducing the candidate build and preserving corresponding sources and upstream notices. It documents the first original-CHD diagnostic, which does not require the persistent native cache. The existing CI remains report-only; no combined binary or source bundle is published automatically. This checklist is not a license certification.

## Prototype 60: Linux first-disc diagnostic package

After successful headless tests, Linux CI stages the exact tested headless executable, original and dependency notices, the Git tree at the workflow SHA, locked vendored Cargo registry sources, build instructions and SHA-256 checksums. The source snapshot must resolve offline and the packaged executable must pass its three fixed runtime fixtures before upload. The package excludes the graphical frontend, external game data and user files. One short-lived Linux candidate artifact is uploaded only after the entire Linux job succeeds. Windows and graphical builds remain report-only. This is a limited experimental diagnostic, not a finished graphical release or an assurance of legal compliance.

## Prototype 61: Windows x64 diagnostic package

Extends the validated headless packaging path to the MSVC Windows executable. The import table is checked for unexpected SDL3, Vulkan, bridge and CHD DLL dependencies; the source snapshot and packaged synthetic tests remain mandatory. One Windows artifact is staged before the graphical build and published only after the Windows job succeeds. The test machine needs no developer tools; the standard Visual C++ x64 runtime may still be required. No original game data is packaged.

## Prototype 62: first original-disc IRQ discovery budget

The USA original-disc diagnostic reached 17 video frames and its first IRQ, with no legacy interpreter activity or unmapped accesses. It stopped with `DiscoveryLimit` (6) at PC 0x8c0e39b2. The IRQ callback previously allowed only 16 discoveries and 128 executed blocks for the entire exception. It now permits 4096 discoveries and 65536 blocks per frame while retaining a finite safety limit and no interpreter fallback. Failure diagnostics name the stop and report actual budget usage and hexadecimal PC. An independently authored 160-store synthetic IRQ crosses both old limits and checks the RTE, single interrupt acknowledgement, memory results and normal return. Real-disc retest remains required.
