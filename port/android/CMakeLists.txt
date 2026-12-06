
cmake_minimum_required(VERSION 3.22)
project(psp2i_android C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(PORT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(PSPRECOMP_DIR ${PORT}/../psprecomp)
if(NOT SDL_DIR OR NOT EXISTS ${SDL_DIR}/CMakeLists.txt)
    message(FATAL_ERROR "SDL_DIR must point at SDL3's source (app/build.gradle fetches it)")
endif()

add_subdirectory(${SDL_DIR} SDL EXCLUDE_FROM_ALL)
add_subdirectory(${PSPRECOMP_DIR} psprecomp EXCLUDE_FROM_ALL)
add_subdirectory(${PORT}/../psp2i_atrac atrac_dll)

if(EXISTS ${PORT}/gen/recomp_funcs.c)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(SPLIT_DIR ${CMAKE_BINARY_DIR}/gen_split)
    execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/split_gen.py
                            ${PORT}/gen/recomp_funcs.c ${SPLIT_DIR} 24
                    RESULT_VARIABLE split_rc)
    if(NOT split_rc EQUAL 0)
        message(FATAL_ERROR "split_gen.py could not split port/gen/recomp_funcs.c")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PORT}/gen/recomp_funcs.c)
    file(GLOB GEN_PARTS ${SPLIT_DIR}/recomp_part_*.c)
    set(GAME_SOURCES ${GEN_PARTS} ${PORT}/gen/recomp_imports.c)
    set_source_files_properties(${GEN_PARTS} PROPERTIES COMPILE_OPTIONS "-O2;-g0")
    set(HAVE_GAME_CODE ON)
    message(STATUS "PSP2i: building with the game code in port/gen")
else()
    set(GAME_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/gen_stub.c)
    set(HAVE_GAME_CODE OFF)
    message(STATUS "PSP2i: no port/gen; the app will build but cannot start the game")
endif()

add_library(main SHARED
    ${PORT}/host/sdl_main.c
    ${PORT}/host/gl_ge.c
    ${PORT}/host/gl_load.c
    ${PORT}/host/atrac_at3.c
    ${PORT}/host/camera.c
    ${PORT}/host/framerate.c
    ${PORT}/host/menu.c
    ${PORT}/host/h264_mediacodec.c
    ${GAME_SOURCES})
target_include_directories(main PRIVATE ${PORT}/host ${PORT}/gen ${CMAKE_BINARY_DIR}/gen_split)
target_compile_definitions(main PRIVATE PSP2I_GLES)
if(NOT HAVE_GAME_CODE)
    target_compile_definitions(main PRIVATE PSP2I_NO_GAME_CODE)
endif()
target_link_libraries(main PRIVATE psprecomp SDL3::SDL3 android log m dl mediandk)
