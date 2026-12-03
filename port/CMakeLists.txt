# psp2i — Phantasy Star Portable 2 Infinity (NPJH50332), recompiled with psprecomp.
#
# Builds the psprecomp runtime from the toolkit source next to this directory,
# the generated C in gen/, and the host in host/. Regenerate gen/ with:
#
#   psprecomp/build/tools/allegrexrecomp/Release/allegrexrecomp.exe emit EBOOT.BIN port/gen recomp \
#       --hooks port/hooks.txt --fixes port/fixes.txt --switches port/switches.txt
#
# Configure and build (MSVC):
#   cmake -S port -B port/build -G "Visual Studio 17 2022" -A x64
#   cmake --build port/build --config Release

cmake_minimum_required(VERSION 3.16)
project(psp2i C CXX)                        # CXX: host/web_overlay.cpp (webview)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(PSPRECOMP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../psprecomp CACHE PATH "psprecomp toolkit source")
add_subdirectory(${PSPRECOMP_DIR} psprecomp EXCLUDE_FROM_ALL)

option(PSP2I_TRACE "Build the generated code with function-entry tracing" OFF)
# Community build: no command line, data found from the exe's folder, a start-up
# check of everything needed (host/prod.c); the exe and its DLLs are copied to
# <project>/prod. Build it in its own tree: cmake -S port -B port/build-prod -DPSP2I_PROD=ON
option(PSP2I_PROD "Community build: no arguments, checks for its data, copies to ../prod" OFF)

add_executable(psp2i
    host/main.c
    host/oracle.c
    host/d3d11.c
    host/present.c
    host/gl_load.c
    host/gl_ge.c
    host/gl_wgl.c
    host/input_sdl.c
    host/audio_sdl.c
    host/atrac_at3.c
    host/h264_openh264.c
    host/duck_win.c
    host/framerate.c
    host/menu.c
    host/camera.c
    host/gamelog.c
    host/logfile.c
    host/modelx.c
    host/glbread.c
    host/functrace.c
    host/lifetime.c
    host/rateaudit.c
    host/prod.c
    host/font_win.c
    host/web_overlay.cpp
    host/adhoc_link.c
    host/join_prompt.c
    host/choice_prompt.c
    host/plugins.c
    ${PSPRECOMP_DIR}/tools/allegrexrecomp/decode.c
    gen/recomp_funcs.c
    gen/recomp_imports.c
)
target_include_directories(psp2i PRIVATE gen ${PSPRECOMP_DIR}/tools/allegrexrecomp)
target_link_libraries(psp2i PRIVATE psprecomp)

# Plugins (host/plugins.c, interface host/psp2i_plugin.h): the game functions a
# plugin may hook are the hook points in hooks.txt, listed for it here.
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/hooks.txt PSP2I_HOOK_LINES REGEX "^0x[0-9A-Fa-f]+")
set(PSP2I_HOOK_INC "")
foreach(l ${PSP2I_HOOK_LINES})
    string(REGEX MATCH "^0x[0-9A-Fa-f]+" a "${l}")
    string(APPEND PSP2I_HOOK_INC "    ${a}u,
")
endforeach()
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/plugin_hooks.inc.new "${PSP2I_HOOK_INC}")
configure_file(${CMAKE_CURRENT_BINARY_DIR}/plugin_hooks.inc.new ${CMAKE_CURRENT_BINARY_DIR}/plugin_hooks.inc COPYONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/hooks.txt)
target_include_directories(psp2i PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
if(CMAKE_DL_LIBS)
    target_link_libraries(psp2i PRIVATE ${CMAKE_DL_LIBS})
endif()
# WebAssembly plugins (.wasm, one file for every platform): WAMR's interpreter
# (third_party/wamr) and host/plugins_wasm.c, in their own directory (cmake/wamr).
option(PSP2I_WASM_PLUGINS "Run WebAssembly (.wasm) plugins (WAMR, third_party/wamr)" ON)
if(PSP2I_WASM_PLUGINS)
    add_subdirectory(cmake/wamr)
    target_link_libraries(psp2i PRIVATE psp2i_wasm)
    target_compile_definitions(psp2i PRIVATE PSP2I_WASM_PLUGINS)
endif()

# Plugins kept next to this file (plugins/, not part of the published source):
# built when the folder is there.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/plugins/example/example_plugin.c)
    # An example plugin: built, not copied next to the game.
    add_library(psp2i_example_plugin SHARED plugins/example/example_plugin.c)
    target_include_directories(psp2i_example_plugin PRIVATE host)
    set_target_properties(psp2i_example_plugin PROPERTIES PREFIX "" OUTPUT_NAME example_plugin)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/plugins/item_trading/item_trading.c)
    # Item trading: in plugins/ next to the game.
    add_library(psp2i_item_trading SHARED plugins/item_trading/item_trading.c)
    target_include_directories(psp2i_item_trading PRIVATE host)
    set_target_properties(psp2i_item_trading PROPERTIES PREFIX "" OUTPUT_NAME item_trading)
    add_dependencies(psp2i psp2i_item_trading)
    add_custom_command(TARGET psp2i POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:psp2i>/plugins
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:psp2i_item_trading> $<TARGET_FILE_DIR:psp2i>/plugins)
endif()

if(MSVC)
    # The generated translation unit is ~200 MB of C. /bigobj for its section
    # count; /O1 keeps the optimiser's time and memory bounded on it.
    target_compile_options(psp2i PRIVATE /bigobj /W1)
    set_source_files_properties(gen/recomp_funcs.c PROPERTIES COMPILE_OPTIONS "/O1;/Gy")
    target_link_options(psp2i PRIVATE /STACK:16777216)
    target_link_libraries(psp2i PRIVATE user32 gdi32 dbghelp winmm d3d11 d3dcompiler dxguid secur32 crypt32 ws2_32 winhttp bcrypt ole32)
    # Symbols for the crash report (and a debugger). /Zi does not change the
    # generated machine code.
    target_compile_options(psp2i PRIVATE /Zi)
    target_compile_options(psprecomp PRIVATE /Zi)
    target_link_options(psp2i PRIVATE /DEBUG /OPT:REF /OPT:ICF)
endif()

# Controllers and sound: SDL3.dll is loaded at run time (host/input_sdl.c), so it
# is not a link dependency; any SDL 3.x works. cmake/FetchSDL3.cmake fetches the
# newest official release at configure time (or uses PSP2I_SDL3_DLL).
# ATRAC music: psp2i_atrac.dll (FFmpeg's LGPL decoder, its own DLL), built with the game
# from its own repository (psp2i_atrac, next to port/; LGPL-2.1+) and loaded at run
# time by host/atrac_at3.c. Without that repository the music is silent.
set(PSP2I_ATRAC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../psp2i_atrac" CACHE PATH "The psp2i_atrac repository (ATRAC decoder DLL)")
if(EXISTS "${PSP2I_ATRAC_DIR}/CMakeLists.txt")
    add_subdirectory("${PSP2I_ATRAC_DIR}" "${CMAKE_BINARY_DIR}/psp2i_atrac")
else()
    message(WARNING "ATRAC: no psp2i_atrac repository at ${PSP2I_ATRAC_DIR}; ATRAC music will be silent")
endif()
if(TARGET psp2i_atrac)
    add_dependencies(psp2i psp2i_atrac psp2i_atrac_source)   # the DLL and its source zip (licenses/)
endif()

# "Open website": the page over the game window through webview (WebView2 on
# Windows); fetched at configure time, see cmake/FetchWebView.cmake.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/FetchWebView.cmake)
psp2i_fetch_webview(PSP2I_WEBVIEW_INC)
set_source_files_properties(host/web_overlay.cpp PROPERTIES COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:MSVC>:/std:c++17>")
if(PSP2I_WEBVIEW_INC)
    target_include_directories(psp2i PRIVATE ${PSP2I_WEBVIEW_INC})
    target_compile_definitions(psp2i PRIVATE PSP2I_WEBVIEW)
    if(WIN32)
        target_link_libraries(psp2i PRIVATE advapi32 ole32 shell32 shlwapi user32 version)
    endif()
    # Their licences (MIT; Microsoft's BSD-style one for WebView2.h), next to the game.
    add_custom_command(TARGET psp2i POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:psp2i>/licenses
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_BINARY_DIR}/_deps/webview/LICENSE $<TARGET_FILE_DIR:psp2i>/licenses/webview-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_BINARY_DIR}/_deps/webview/WebView2-LICENSE.txt $<TARGET_FILE_DIR:psp2i>/licenses/WebView2-LICENSE.txt)
elseif(WIN32)
    target_link_libraries(psp2i PRIVATE shell32)
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/FetchSDL3.cmake)
psp2i_fetch_sdl3(PSP2I_SDL3_PATH)
if(PSP2I_SDL3_PATH)
    add_custom_command(TARGET psp2i POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PSP2I_SDL3_PATH} $<TARGET_FILE_DIR:psp2i>)
endif()

# Licences shipped next to the exe (licenses/): this project's own (MIT,
# ../LICENSE), psprecomp, which psp2i.exe contains (MIT; its THIRD_PARTY.md
# carries the uOFW and pspsdk notices), WAMR (with .wasm plugins), and
# SDL3 (zlib). psprecomp's files change in the tree, so they are copied on
# every build (not only when psp2i.exe relinks), also into prod/ for the
# community build.
if(CMAKE_CONFIGURATION_TYPES)                    # psp2i.exe's folder (not $<TARGET_FILE_DIR:psp2i>: that would depend on psp2i)
    set(PSP2I_LICENSE_DIRS ${CMAKE_BINARY_DIR}/$<CONFIG>/licenses)
else()
    set(PSP2I_LICENSE_DIRS ${CMAKE_BINARY_DIR}/licenses)
endif()
if(PSP2I_PROD)
    list(APPEND PSP2I_LICENSE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/../prod/licenses)
endif()
set(PSP2I_LICENSE_CMDS)
foreach(d ${PSP2I_LICENSE_DIRS})
    list(APPEND PSP2I_LICENSE_CMDS
        COMMAND ${CMAKE_COMMAND} -E make_directory ${d}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE ${d}/PSP2I_Recomp-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PSPRECOMP_DIR}/LICENSE ${d}/psprecomp-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PSPRECOMP_DIR}/THIRD_PARTY.md ${d}/psprecomp-THIRD_PARTY.md)
    if(PSP2I_WASM_PLUGINS)                    # WAMR, compiled in (Apache-2.0 WITH LLVM-exception; WASI layer BSD-2-Clause)
        list(APPEND PSP2I_LICENSE_CMDS
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/third_party/wamr/LICENSE ${d}/WAMR-LICENSE.txt
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/third_party/wamr/core/iwasm/libraries/libc-wasi/sandboxed-system-primitives/src/LICENSE ${d}/WAMR-WASI-LICENSE.txt)
    endif()
endforeach()
add_custom_target(psp2i_licenses ${PSP2I_LICENSE_CMDS} VERBATIM)
add_dependencies(psp2i psp2i_licenses)
file(GLOB_RECURSE PSP2I_SDL3_LICENSE "${CMAKE_BINARY_DIR}/_deps/sdl3/LICENSE.txt")
if(PSP2I_SDL3_PATH AND PSP2I_SDL3_LICENSE)
    list(GET PSP2I_SDL3_LICENSE 0 PSP2I_SDL3_LICENSE)
    add_custom_command(TARGET psp2i POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PSP2I_SDL3_LICENSE} $<TARGET_FILE_DIR:psp2i>/licenses/SDL3-LICENSE.txt)
elseif(PSP2I_SDL3_PATH)
    message(WARNING "SDL3: no LICENSE.txt found next to the fetched SDL3; licenses/ will lack it")
endif()

# Movies (sceMpeg): H.264 through Cisco's OpenH264 DLL, which the game downloads
# from Cisco on first start (host/h264_openh264.c; see cmake/FetchOpenH264.cmake
# for why it is not shipped). The build needs only the decoder's headers and
# bzip2's decompressor, fetched at configure time.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/FetchOpenH264.cmake)
psp2i_fetch_openh264(PSP2I_H264_INC PSP2I_BZ2_DIR)
if(WIN32 AND PSP2I_H264_INC AND PSP2I_BZ2_DIR)
    add_library(psp2i_bz2 STATIC
        ${PSP2I_BZ2_DIR}/blocksort.c ${PSP2I_BZ2_DIR}/huffman.c ${PSP2I_BZ2_DIR}/crctable.c
        ${PSP2I_BZ2_DIR}/randtable.c ${PSP2I_BZ2_DIR}/compress.c ${PSP2I_BZ2_DIR}/decompress.c
        ${PSP2I_BZ2_DIR}/bzlib.c)
    target_include_directories(psp2i_bz2 PUBLIC ${PSP2I_BZ2_DIR})
    target_compile_definitions(psp2i_bz2 PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_include_directories(psp2i PRIVATE ${PSP2I_H264_INC})
    target_compile_definitions(psp2i PRIVATE PSP2I_OPENH264)
    target_link_libraries(psp2i PRIVATE psp2i_bz2)
    file(WRITE ${CMAKE_BINARY_DIR}/_deps/openh264/OpenH264-NOTICE.txt
"OpenH264 Video Codec provided by Cisco Systems, Inc.

Movies are decoded by Cisco's prebuilt OpenH264 ${PSP2I_OPENH264_VERSION} DLL. It is not
included: on first start the game downloads it from ciscobinary.openh264.org,
checks its SHA-256 and keeps it next to the exe. Set openh264=off in
psp2i_display.ini to stop the download (movies then play black, with sound);
delete the DLL to remove it. Cisco's binary licence:
https://www.openh264.org/BINARY_LICENSE.txt

OpenH264-LICENSE.txt: the licence of the OpenH264 headers used to build the game.
bzip2-LICENSE.txt: bzip2 1.0.8, compiled in to decompress Cisco's download.
")
    add_custom_command(TARGET psp2i POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:psp2i>/licenses
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_BINARY_DIR}/_deps/openh264/OpenH264-NOTICE.txt $<TARGET_FILE_DIR:psp2i>/licenses/OpenH264-NOTICE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_BINARY_DIR}/_deps/openh264/LICENSE $<TARGET_FILE_DIR:psp2i>/licenses/OpenH264-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PSP2I_BZ2_DIR}/LICENSE $<TARGET_FILE_DIR:psp2i>/licenses/bzip2-LICENSE.txt)
endif()

# Unit tests for the settings menu, the FPS counter and run-time frame-rate
# switching (no game data needed): ctest -C Release, or run test_menu.
enable_testing()
add_executable(test_menu tests/test_menu.c host/menu.c host/framerate.c host/camera.c)
target_include_directories(test_menu PRIVATE host)
target_link_libraries(test_menu PRIVATE psprecomp)
add_test(NAME test_menu COMMAND test_menu)

if(PSP2I_TRACE)
    target_compile_definitions(psp2i PRIVATE PSPRECOMP_TRACE)
endif()

# A window-only program in every build: no console window unless started with
# --console (main.c opens one then), so the game's window is the program's
# first (taskbar, Alt+Tab); stderr goes to logs/console_log.txt regardless.
# main() stays the entry point.
if(MSVC)
    target_link_options(psp2i PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
endif()

if(PSP2I_PROD)
    target_compile_definitions(psp2i PRIVATE PSP2I_PROD)
    # The exe's icon: <project>/asset/icon.ico, through a generated resource script.
    set(PSP2I_ICON ${CMAKE_CURRENT_SOURCE_DIR}/../asset/icon.ico CACHE FILEPATH "Icon for the community build")
    if(WIN32 AND EXISTS ${PSP2I_ICON})
        file(TO_CMAKE_PATH ${PSP2I_ICON} PSP2I_ICON_PATH)
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/psp2i_icon.rc "1 ICON \"${PSP2I_ICON_PATH}\"
")
        target_sources(psp2i PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/psp2i_icon.rc)
    endif()
    set(PSP2I_PROD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../prod CACHE PATH "Where the community build is copied")
    add_custom_command(TARGET psp2i POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory ${PSP2I_PROD_DIR}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:psp2i> ${PSP2I_PROD_DIR}
        COMMENT "Copying the community build to ${PSP2I_PROD_DIR}")
    if(PSP2I_SDL3_PATH)
        add_custom_command(TARGET psp2i POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PSP2I_SDL3_PATH} ${PSP2I_PROD_DIR})
    endif()
    if(TARGET psp2i_item_trading)                       # shipped plugins
        add_custom_command(TARGET psp2i POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory ${PSP2I_PROD_DIR}/plugins
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:psp2i_item_trading> ${PSP2I_PROD_DIR}/plugins)
    endif()
    if(TARGET psp2i_atrac)                              # ATRAC music: the LGPL decoder DLL and its licence files
        add_custom_command(TARGET psp2i POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:psp2i_atrac> ${PSP2I_PROD_DIR}
            COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_FILE_DIR:psp2i_atrac>/licenses ${PSP2I_PROD_DIR}/licenses)
    endif()
    add_custom_command(TARGET psp2i POST_BUILD             # the OpenH264 notice and licences (see above)
        COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_FILE_DIR:psp2i>/licenses ${PSP2I_PROD_DIR}/licenses)
endif()

# mpeg_probe: play one .pmf through the runtime's sceMpeg with the host codecs,
# without the game (pictures, audio frames, the end; saves some pictures).
if(TARGET psp2i_bz2 AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/mpeg_probe.c)
    add_executable(mpeg_probe tools/mpeg_probe.c host/h264_openh264.c host/atrac_at3.c)   # SHA-1: psprecomp_crypto
    target_include_directories(mpeg_probe PRIVATE host ${PSP2I_H264_INC} ${PSPRECOMP_DIR}/tools/allegrexrecomp)
    target_compile_definitions(mpeg_probe PRIVATE PSP2I_OPENH264)
    target_link_libraries(mpeg_probe PRIVATE psprecomp psp2i_bz2 winhttp bcrypt)
endif()

# atrac_probe: stream one ATRAC3plus track out of a file through the runtime's
# sceAtrac with the host decoder, as a game does (local tool, like mpeg_probe).
if(WIN32 AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/atrac_probe.c)
    add_executable(atrac_probe tools/atrac_probe.c host/atrac_at3.c)
    target_include_directories(atrac_probe PRIVATE host ${PSPRECOMP_DIR}/tools/allegrexrecomp)
    target_link_libraries(atrac_probe PRIVATE psprecomp)
endif()

# save_check: test a save made on a PSP / Vita against the save cipher (local tool).
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/save_check.c)
    add_executable(save_check tools/save_check.c)
    target_link_libraries(save_check PRIVATE psprecomp)
endif()

# iso_check: compare a disc image served by the runtime with the extracted files (local tool).
if(WIN32 AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/iso_check.c)
    add_executable(iso_check tools/iso_check.c)
    target_include_directories(iso_check PRIVATE ${PSPRECOMP_DIR}/tools/allegrexrecomp)
    target_link_libraries(iso_check PRIVATE psprecomp)
endif()
