cmake_minimum_required(VERSION 3.16)
project(BubRecomp VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(BB_TRACE_BLOCKS "Record the guest PC at every basic block (debugging)" OFF)
set(BB_DISC "" CACHE FILEPATH "Cue sheet of the game disc (used to generate code if needed)")

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
find_package(OpenGL REQUIRED)
find_package(Python3 COMPONENTS Interpreter REQUIRED)

# ---------------------------------------------------------------------------
# Generated code (translation of the original executables). It is produced
# from the user's disc by tools/prepare.py and never committed.
set(BB_GEN_DIR ${CMAKE_SOURCE_DIR}/generated)
if(NOT EXISTS ${BB_GEN_DIR}/modules.cmake)
  set(_prep_args)
  if(BB_DISC)
    list(APPEND _prep_args --disc ${BB_DISC})
  endif()
  message(STATUS "Generating recompiled code from the game disc (tools/prepare.py)")
  execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/prepare.py ${_prep_args}
                  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} RESULT_VARIABLE _prep_res)
  if(NOT _prep_res EQUAL 0)
    message(FATAL_ERROR "tools/prepare.py failed. Provide your disc image with -DBB_DISC=/path/to/game.cue "
                        "(see README.md).")
  endif()
endif()
include(${BB_GEN_DIR}/modules.cmake)

# ---------------------------------------------------------------------------
# Hardware + runtime library (independent of the game)
add_library(psxrt STATIC
  src/core/log.cpp
  src/psx/bus.cpp
  src/psx/cdrom.cpp
  src/psx/disc.cpp
  src/psx/dma.cpp
  src/psx/gpu.cpp
  src/psx/gpu_raster.cpp
  src/psx/gte.cpp
  src/psx/iso9660.cpp
  src/psx/machine.cpp
  src/psx/mdec.cpp
  src/psx/sio.cpp
  src/psx/spu.cpp
  src/psx/timers.cpp
  src/bios/hle_bios.cpp
  src/recomp/code_registry.cpp
)
target_include_directories(psxrt PUBLIC src)
target_compile_options(psxrt PRIVATE -Wall -Wextra -Wno-unused-parameter)
if(BB_TRACE_BLOCKS)
  target_compile_definitions(psxrt PUBLIC PSX_TRACE_BLOCKS)
endif()

# Generated game code: huge functions with many labels; optimise for speed
# but keep compile times reasonable.
add_library(bbgen STATIC ${BB_GENERATED_SOURCES})
target_include_directories(bbgen PRIVATE ${BB_GENERATED_INCLUDE_DIRS})
target_link_libraries(bbgen PUBLIC psxrt)
target_compile_options(bbgen PRIVATE -O2 -fno-strict-aliasing -w)

# ---------------------------------------------------------------------------
add_executable(bubblebobble
  src/main.cpp
  src/app/headless_host.cpp
  src/app/input_script.cpp
  src/platform/sdl_frontend.cpp
  src/platform/config.cpp
  src/platform/audio_out.cpp
  src/platform/video_gl.cpp
  src/platform/input.cpp
  src/platform/menu.cpp
  src/platform/font.cpp
)
target_include_directories(bubblebobble PRIVATE src)
target_link_libraries(bubblebobble PRIVATE bbgen psxrt PkgConfig::SDL2 OpenGL::GL pthread)
# The disc the code was generated from is the default disc of the binary.
set(BB_DEFAULT_DISC "")
if(EXISTS ${BB_GEN_DIR}/disc.txt)
  file(STRINGS ${BB_GEN_DIR}/disc.txt BB_DEFAULT_DISC LIMIT_COUNT 1)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${BB_GEN_DIR}/disc.txt)
endif()
target_compile_definitions(bubblebobble PRIVATE BB_DEFAULT_DISC="${BB_DEFAULT_DISC}")

# Local installation (the binary contains code translated from your disc:
# for personal use only, never redistribute it).
include(GNUInstallDirs)
install(TARGETS bubblebobble RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES packaging/bubblebobble-recomp.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES packaging/bubblebobble-recomp.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
target_compile_options(bubblebobble PRIVATE -Wall -Wextra -Wno-unused-parameter)

# ---------------------------------------------------------------------------
enable_testing()
add_executable(bb_tests tests/test_main.cpp tests/test_gte.cpp tests/test_cpu_ops.cpp tests/test_gpu.cpp)
target_include_directories(bb_tests PRIVATE src tests)
target_link_libraries(bb_tests PRIVATE psxrt)
add_test(NAME unit COMMAND bb_tests)
# Needs the disc: plays round 1 and checks that the music is playing.
add_test(NAME round1_music
         COMMAND bubblebobble --headless --frames 4700 --input ${CMAKE_SOURCE_DIR}/tests/input/round1_full.txt
                 --sync 00009010=00BC6147 --expect-audio-from 300 --out ${CMAKE_BINARY_DIR}/test_out
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME recompiler_timing COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_recompile_timing.py)
# Needs the disc recorded by tools/prepare.py: boots through the intro and the
# menu into Bubble Bobble.
add_test(NAME boot_to_bubble
         COMMAND bubblebobble --headless --frames 4000 --input ${CMAKE_SOURCE_DIR}/tests/input/boot_to_bubble.txt
                 --expect-program BUBBLE --out ${CMAKE_BINARY_DIR}/test_out
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
