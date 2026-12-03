# psp2i_wasm: WAMR (third_party/wamr, WebAssembly Micro Runtime 2.4.6,
# Apache-2.0 WITH LLVM-exception; its WASI layer BSD-2-Clause, Nuxi) built as an
# interpreter only, plus host/plugins_wasm.c, which runs .wasm plugins with it.
# A directory of its own: WAMR's build scripts set compile definitions and
# include folders for the whole directory, and plugins_wasm.c needs exactly
# those (it reads the interpreter's module instance).

set(WAMR_ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/wamr)
if(WIN32)
    set(WAMR_BUILD_PLATFORM "windows")
    enable_language(ASM_MASM)                 # invokeNative_em64.asm
elseif(ANDROID)
    set(WAMR_BUILD_PLATFORM "android")
elseif(APPLE)
    set(WAMR_BUILD_PLATFORM "darwin")
else()
    set(WAMR_BUILD_PLATFORM "linux")
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
    set(WAMR_BUILD_TARGET "AARCH64")
elseif(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(WAMR_BUILD_TARGET "X86_64")
else()
    set(WAMR_BUILD_TARGET "X86_32")
endif()

set(WAMR_BUILD_INTERP 1)
set(WAMR_BUILD_FAST_INTERP 1)
set(WAMR_BUILD_AOT 0)
set(WAMR_BUILD_JIT 0)
set(WAMR_BUILD_FAST_JIT 0)
set(WAMR_BUILD_LIBC_BUILTIN 0)
set(WAMR_BUILD_LIBC_WASI 1)                   # files (under /game and /ms), clocks, random
set(WAMR_BUILD_SIMD 0)
set(WAMR_BUILD_MULTI_MODULE 0)
set(WAMR_BUILD_LIB_PTHREAD 0)
set(WAMR_BUILD_LIB_WASI_THREADS 0)
set(WAMR_BUILD_THREAD_MGR 0)
set(WAMR_BUILD_SHARED_MEMORY 0)
set(WAMR_BUILD_MINI_LOADER 0)
set(WAMR_BUILD_DEBUG_INTERP 0)
set(WAMR_DISABLE_HW_BOUND_CHECK 1)            # no signal / exception handlers: the game has its own
set(WAMR_DISABLE_STACK_HW_BOUND_CHECK 1)

include(${WAMR_ROOT_DIR}/build-scripts/runtime_lib.cmake)

add_library(psp2i_wasm STATIC ${WAMR_RUNTIME_LIB_SOURCE} ${CMAKE_CURRENT_SOURCE_DIR}/../../host/plugins_wasm.c)
target_include_directories(psp2i_wasm PRIVATE ${PSPRECOMP_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/../../host)
if(MSVC)
    target_compile_options(psp2i_wasm PRIVATE $<$<COMPILE_LANGUAGE:C>:/experimental:c11atomics> $<$<COMPILE_LANGUAGE:C,CXX>:/W1>)
    set_property(TARGET psp2i_wasm PROPERTY C_STANDARD 11)
endif()
if(WIN32)
    target_link_libraries(psp2i_wasm PUBLIC ws2_32 ntdll)   # ntdll: the WASI clock's resolution
endif()
