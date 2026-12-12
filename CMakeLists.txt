# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)
project(DeGhoster LANGUAGES CXX)

option(DEGHOSTER_TESTS "Build the unit tests and the test simulators (x86 + x64)" ON)
option(DEGHOSTER_TEST_HOOKS "Test build: the test entry points of src/DeGhoster/Sys.h and the DEGHOSTER_* variables" OFF)
# Both bitnesses of one configuration put their programs here, flat: the tests and the
# packaging take them from there. The release presets use build/release, so a debug and
# a release build never mix.
set(DEGHOSTER_OUTPUT_DIR "${CMAKE_SOURCE_DIR}/build" CACHE PATH "Directory of the finished programs")

# Emit PDBs for every configuration: required by OpenCppCoverage and useful for
# crash diagnostics. Release stays optimized - /DEBUG only adds symbols, and
# /OPT:REF,/OPT:ICF undo the linker's default de-optimization under /DEBUG.
# PDBs are not shipped (the packages copy an explicit file list).
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "ProgramDatabase")
add_link_options($<$<CONFIG:Release>:/DEBUG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)

# Static CRT (/MT) for every binary: the hook DLL is loaded into FOREIGN
# processes, whose loader resolves MSVCP140/VCRUNTIME140 against the target's
# search path - not ours - so shipping the redist next to DeGhoster.exe cannot
# satisfy it. Static linking is the only app-local option, and it also frees
# Helper32 from needing the x86 redist installed. Safe here because no CRT
# state crosses a module boundary: host/hook talk via window messages, and
# host/helper via a command line plus a named event.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(cmake/Warnings.cmake)
# The version: DEGHOSTER_VERSION from the build server, else git describe.
include(cmake/Version.cmake)

# Hook DLL and injector helper: both bitnesses. The host never loads a hook DLL
# itself: every injection goes through a helper matching the target's bitness,
# so both DeGhoster.Helper32.exe and DeGhoster.Helper64.exe are needed (ADR-0005).
add_subdirectory(src/DeGhoster.Hook)
add_subdirectory(src/DeGhoster.Helper)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  # x64: the host plus the satellite MUI resource DLLs.
  add_subdirectory(src/DeGhoster)
  add_subdirectory(src/DeGhoster.Lang)
endif()

if(DEGHOSTER_TESTS AND NOT DEGHOSTER_TEST_HOOKS)
  message(FATAL_ERROR "DEGHOSTER_TESTS needs DEGHOSTER_TEST_HOOKS (use a debug preset)")
endif()
if(DEGHOSTER_TESTS)
  enable_testing()
  # The simulators in both bitnesses, so GhostSim64.exe and GhostSim32.exe end up in build/.
  add_subdirectory(tests/simulators/GhostSim)
  add_subdirectory(tests/simulators/CursorSim)
  add_subdirectory(tests/simulators/FailingHelper)
  if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    add_subdirectory(tests)
  endif()
endif()
