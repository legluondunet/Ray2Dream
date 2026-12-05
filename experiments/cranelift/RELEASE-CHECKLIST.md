# Experimental Cranelift binary — distribution checklist

Status: report-only CI; this document is a technical preparation checklist, not a legal certification.

## Candidate build and its source

- Use the exact tested Git commit, not the current branch tip after later changes.
- Retain the root GPLv2 license, upstream source headers and notices, and the full source of all modified runtime and Rust code, including CMake, Cargo.lock, build.rs, shader source and the actual workflow.
- Preserve the exact pinned SDL3 source revision (currently 829a65d769d935c4852f8159e964312c0957260a), including its upstream license and any statically linked optional components.
- Preserve the locked Cargo registry sources and original package notices. Cargo metadata alone is not source. A Cargo vendor snapshot is useful for offline rebuilding but may contain upstream prebuilt import libraries, and is not by itself a complete corresponding-source assessment.
- Record the actual target, tools, compiler versions, dependency resolutions, linkage and SHA-256 of the release binary. Distinguish runtime dependencies, system libraries and build tools; confirm applicable source obligations for each.
- Offer equivalent access to the complete corresponding source for the distributed binary from the same download location, subject to GPLv2 section 3 and applicable upstream terms. Review the complete license texts, not just SPDX metadata.
- Never package original CHD, original game files, generated game code, RAM/VRAM captures, personal saves or local compiler-cache contents.

## Dependency evidence

- The Rust inventory collects the available upstream license/notice texts and exact source revisions. Prototype 57 also distinguishes the target host dependency closure from other resolved targets.
- Cranelift/Wasmtime's Apache-2.0 WITH LLVM-exception contains a specific GPLv2 combination clause with conditions; retain it unchanged and review its applicability to the actual linked program.
- r-efi's upstream AUTHORS includes the MIT alternative and copyright notices. It is not expected to be linked on the supported desktop targets; verify the host inventory.
- SDL3 is statically linked. Vulkan loader/system graphics and standard OS libraries remain dynamic. Confirm what will be supplied by the operating system and what would actually be shipped.
- The initial native/NOTICE.md inventory predates this experimental combination. Do not treat it as a complete release notice for the combined binary.
- No combined binary release is approved by merely passing this checklist's automated evidence collection.

## First real-game diagnostic (when an authorized build is available)

1. Verify the original CHD using `--check-disc --disc "Rayman 2.chd"`.
2. Run `--diagnose-boot --disc "Rayman 2.chd" --native-slices 256 --report boot.log`.
3. Return only the log and exit code. The original remains local; never upload the CHD, memory dumps or saves for this test.
4. A first-TA stop indicates progress to graphics submission, not a rendered or playable game. Exit code 3 denotes the diagnostic budget; 1 denotes runtime failure; 2 denotes setup failure.
5. Increase the bounded budget only if the log shows progress rather than a reproducible fault. Keep experimental VMU and controller files separate from the established Test 56 build.

Native persistent code cache remains disabled in the launcher pending a trusted per-user key provider and integration. The first boot diagnostic does not depend on that cache.

Prototype 60 implements the limited headless Linux source-and-binary package. The corresponding source is packaged together with the diagnostic; the SDL3/Vulkan graphical build is deliberately excluded. Review the produced archive and actual link evidence before wider distribution.
