WAMR (WebAssembly Micro Runtime) in the PSP2i port
==================================================

What: runs WebAssembly (.wasm) plugins -- one plugin file for every platform.
Used by host/plugins_wasm.c, built by cmake/wamr/CMakeLists.txt as an
interpreter only (no AOT, no JIT), with WASI (files, clocks, random).

Source:  https://github.com/wasm-micro-runtime/wasm-micro-runtime
         (formerly github.com/bytecodealliance/wasm-micro-runtime)
Version: tag WAMR-2.4.6, commit 0fa421193212b3fb45c7f59ec53662cc2851fcc7
         (2026-11-17), downloaded 2026-12-03.

Files changed for PSP2i (Apache 2.0 section 4(b)); every other file is
unmodified:
  - core/shared/platform/windows/win_file.c: file type falls back to
    FileBasicInfo where FileAttributeTagInfo is not supported (exFAT);
    get_handle_filepath returns a DOS path with a drive letter (VOLUME_NAME_DOS,
    \\?\ prefix removed) so preopened folders work on any drive.
  - core/iwasm/common/wasm_runtime_common.c: the "error while pre-opening
    mapped directory" message names the mapped directory list.
  - core/iwasm/interpreter/wasm_interp_fast.c: the switch-based dispatch
    (compilers without computed goto, such as MSVC) also checks the
    instruction limit.

A subset of the release (only what the interpreter build needs): LICENSE, ATTRIBUTIONS.md, README.md, build-scripts/,
core/config.h, core/version.h, core/version.h.in,
core/iwasm/{common,include,interpreter}/, core/iwasm/libraries/libc-wasi/,
core/iwasm/aot/*.h and core/iwasm/compilation/*.h (headers the common code
includes; nothing of them is compiled), core/shared/{mem-alloc,utils}/,
core/shared/platform/{common,include,windows,linux,darwin,android}/.

Licences (and what every package with psp2i.exe must carry):
  - WAMR: Apache License 2.0 WITH LLVM-exception (LICENSE). Shipped as
    licenses/WAMR-LICENSE.txt.
  - Its WASI layer, core/iwasm/libraries/libc-wasi/sandboxed-system-primitives:
    src/ BSD-2-Clause (Nuxi, src/LICENSE; binary copies must reproduce the
    notice) -- shipped as licenses/WAMR-WASI-LICENSE.txt; include/ CC0 1.0.
  - core/iwasm/include/wasm_c_api.h (compiled in through common/wasm_c_api.c)
    follows the WebAssembly C API project (github.com/WebAssembly/wasm-c-api),
    Apache License 2.0 with no NOTICE; its licence text is the same Apache 2.0
    text as in WAMR-LICENSE.txt.
  - core/shared/platform/common/math/math.c is FreeBSD's libm
    (BSD-2-Clause-FreeBSD, notice in the file). It is compiled only for
    platforms without a C maths library -- not for Windows, Linux, macOS or
    Android -- so no binary of the game contains it.
  - No NOTICE file in this release. ATTRIBUTIONS.md lists the other projects
    WAMR reused; of them only the WASI layer above is compiled into the game
    (the rest belongs to parts not built here: AOT, JIT, uvwasi, samples).
