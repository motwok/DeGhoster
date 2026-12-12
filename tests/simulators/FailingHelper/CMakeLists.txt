# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# A helper that always fails, for the integration tests (FailingHelper64.exe in
# the x64 configure, FailingHelper32.exe in the x86 one). Windows subsystem like
# the real helper, so it never flashes a console.
add_executable(FailingHelper WIN32 FailingHelper.cpp)

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(_bits 64)
else()
  set(_bits 32)
endif()
set_target_properties(FailingHelper PROPERTIES OUTPUT_NAME "FailingHelper${_bits}")

deghoster_target_settings(FailingHelper)
