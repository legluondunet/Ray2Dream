# Preliminary Cranelift dependency licensing inventory

Source: prototype 24 Linux `cargo-metadata.json`, Actions run 47481794498, artifact 15916756820 (2026-12-05). This metadata resolves 76 packages including the project, build dependencies and packages for other targets. It is not a list of exactly the code linked in a release binary.

- The project and Dream-Recomp are intended to remain GPL-2.0-only.
- 15 Cranelift/Wasmtime-related packages declare `Apache-2.0 WITH LLVM-exception`. The LLVM exception expressly addresses combining or linking compiled software with GPLv2, but the actual exception text and notices must be retained and reviewed.
- Other metadata declarations offer MIT, BSD-2-Clause or LLVM-exception alternatives in most cases. `unicode-ident` declares `(MIT OR Apache-2.0) AND Unicode-3.0`, so the Unicode license also requires review. `r-efi` offers MIT as an alternative to Apache-2.0 or LGPL-2.1-or-later.
- No package in this particular metadata snapshot has a missing declared license. This is not a legal conclusion, and versions may vary without a committed lockfile.

Reference: https://llvm.org/docs/DeveloperPolicy.html and https://spdx.org/licenses/LLVM-exception.html.

Before public distribution: pin and review the exact Cargo.lock, distinguish normal/build/proc-macro/platform dependencies, retain copyright/license and notice files for actually bundled code and applicable build dependencies, review GPLv2 combination terms and source distribution obligations, and inspect system/runtime library dependencies. Do not redistribute original Dreamcast game assets, BOOT.BIN or generated game translations. The CI static-link fixture uses only synthetic guest instructions. No combined binary is uploaded by this workflow.
