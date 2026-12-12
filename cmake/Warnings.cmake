# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# Compiler settings of every target, in one place: warnings as errors, UTF-8 sources,
# C++20, and the Windows headers' Unicode and lean variants. The test entry points
# (src/core/Sys.h and the DEGHOSTER_* environment variables) exist only in a
# build with DEGHOSTER_TEST_HOOKS, never in a release.
function(deghoster_target_settings target)
  target_compile_features(${target} PRIVATE cxx_std_20)
  target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus)
  target_compile_definitions(${target} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
  if(DEGHOSTER_TEST_HOOKS)
    target_compile_definitions(${target} PRIVATE DEGHOSTER_TEST_HOOKS=1)
  endif()
  # Every program lands flat in DEGHOSTER_OUTPUT_DIR (build/ for the debug presets).
  # Version.h (generated) and version.rc, the shared VERSIONINFO body.
  target_include_directories(${target} PRIVATE "${DEGHOSTER_GENERATED_DIR}" "${PROJECT_SOURCE_DIR}/src")
  set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DEGHOSTER_OUTPUT_DIR}")
endfunction()
