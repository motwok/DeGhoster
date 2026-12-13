# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# DEGHOSTER_VERSION: set by the build server (the next release, X.Y.Z); otherwise
# git describe (e.g. 0.4.0-3-gabc1234 for the third commit after v0.4.0);
# otherwise 0.0.0-dev.
if(NOT DEGHOSTER_VERSION)
  find_package(Git QUIET)
  if(GIT_FOUND)
    execute_process(
      COMMAND "${GIT_EXECUTABLE}" describe --tags --match "v[0-9]*" --always
      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
      OUTPUT_VARIABLE _dg_describe
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET
      RESULT_VARIABLE _dg_describe_result)
    # Without any release tag --always gives the bare commit id: no version then.
    if(_dg_describe_result EQUAL 0 AND _dg_describe MATCHES "^v[0-9]+\\.[0-9]+\\.[0-9]+")
      string(REGEX REPLACE "^v" "" DEGHOSTER_VERSION "${_dg_describe}")
    endif()
  endif()
endif()
if(NOT DEGHOSTER_VERSION)
  set(DEGHOSTER_VERSION "0.0.0-dev")
endif()
if(NOT DEGHOSTER_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)")
  message(FATAL_ERROR "DEGHOSTER_VERSION '${DEGHOSTER_VERSION}' does not start with X.Y.Z")
endif()
set(DGV_MAJOR ${CMAKE_MATCH_1})
set(DGV_MINOR ${CMAKE_MATCH_2})
set(DGV_PATCH ${CMAKE_MATCH_3})
set(DGV_MMP "${DGV_MAJOR}.${DGV_MINOR}.${DGV_PATCH}")
message(STATUS "DeGhoster version: ${DEGHOSTER_VERSION}")

# The version header of every binary's VERSIONINFO resource (src/version.rc).
# Generated into the build tree; deghoster_target_settings() puts the folder on the include path.
set(DEGHOSTER_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
configure_file("${CMAKE_SOURCE_DIR}/cmake/Version.h.in" "${DEGHOSTER_GENERATED_DIR}/Version.h" @ONLY)
