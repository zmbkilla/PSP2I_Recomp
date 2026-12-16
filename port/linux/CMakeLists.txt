cmake_minimum_required(VERSION 3.22)
project(psp2i_linux C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(PORT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(PSPRECOMP_DIR ${PORT}/../psprecomp)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
find_package(Threads REQUIRED)
if(SDL_DIR)
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    add_subdirectory(${SDL_DIR} SDL EXCLUDE_FROM_ALL)
else()
    find_package(SDL3 CONFIG REQUIRED)
endif()
add_subdirectory(${PSPRECOMP_DIR} psprecomp EXCLUDE_FROM_ALL)
add_subdirectory(${PORT}/../psp2i_atrac atrac_dll)

if(NOT EXISTS ${PORT}/gen/recomp_funcs.c)
    message(FATAL_ERROR "Generate port/gen from EBOOT.BIN with allegrexrecomp first")
endif()
set(SPLIT_DIR ${CMAKE_BINARY_DIR}/gen_split)
execute_process(COMMAND ${Python3_EXECUTABLE} ${PORT}/android/split_gen.py
    ${PORT}/gen/recomp_funcs.c ${SPLIT_DIR} 24 RESULT_VARIABLE split_rc)
if(NOT split_rc EQUAL 0)
    message(FATAL_ERROR "Could not split generated game code")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PORT}/gen/recomp_funcs.c)
file(GLOB GEN_PARTS ${SPLIT_DIR}/recomp_part_*.c)
set_source_files_properties(${GEN_PARTS} PROPERTIES COMPILE_OPTIONS "-O1;-g0")

add_executable(psp2i
    ${PORT}/host/sdl_main.c
    ${PORT}/host/gl_ge.c
    ${PORT}/host/gl_load.c
    ${PORT}/host/atrac_at3.c
    ${PORT}/host/camera.c
    ${PORT}/host/framerate.c
    ${PORT}/host/menu.c
    ${GEN_PARTS}
    ${PORT}/gen/recomp_imports.c)
target_include_directories(psp2i PRIVATE ${PORT}/host ${PORT}/gen ${SPLIT_DIR})
target_link_libraries(psp2i PRIVATE psprecomp SDL3::SDL3 Threads::Threads m ${CMAKE_DL_LIBS})
set_target_properties(psp2i PROPERTIES BUILD_RPATH "\$ORIGIN" INSTALL_RPATH "\$ORIGIN")
if(SDL_DIR)
    add_custom_command(TARGET psp2i POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_SONAME_FILE:SDL3-shared> $<TARGET_FILE_DIR:psp2i>
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:psp2i>/licenses
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SDL_DIR}/LICENSE.txt $<TARGET_FILE_DIR:psp2i>/licenses/SDL3-LICENSE.txt)
endif()
if(TARGET psp2i_atrac)
    add_dependencies(psp2i psp2i_atrac)
    if(TARGET psp2i_atrac_source)
        add_dependencies(psp2i psp2i_atrac_source)
    endif()
    add_custom_command(TARGET psp2i POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:psp2i_atrac> $<TARGET_FILE_DIR:psp2i>
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:psp2i>/licenses
        COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_FILE_DIR:psp2i_atrac>/licenses $<TARGET_FILE_DIR:psp2i>/licenses)
endif()

option(PSP2I_LIBAV "Decode movie video with the system's FFmpeg libraries when found" ON)
if(PSP2I_LIBAV)
    find_package(PkgConfig)
    if(PkgConfig_FOUND)
        pkg_check_modules(LIBAV IMPORTED_TARGET libavcodec libavutil libswscale)
    endif()
    if(LIBAV_FOUND)
        add_library(psp2i_video STATIC ${PORT}/host/h264_libav.c)
        target_include_directories(psp2i_video PRIVATE ${PSPRECOMP_DIR}/include PUBLIC ${PORT}/host)
        target_link_libraries(psp2i_video PUBLIC PkgConfig::LIBAV)
        target_compile_definitions(psp2i PRIVATE PSP2I_LIBAV)
        target_link_libraries(psp2i PRIVATE psp2i_video)
        message(STATUS "PSP2i: movie video through the system's FFmpeg")
    else()
        message(STATUS "PSP2i: no FFmpeg development files; movies play their sound over a black picture")
    endif()
endif()
