# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# Ghost-window simulator for the integration tests (built for both bitnesses:
# GhostSim64.exe in the x64 configure, GhostSim32.exe in the x86 configure).
# Console subsystem so the harness can also read the HWND from stdout.
add_executable(GhostSim GhostSim.cpp)

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(_bits 64)
else()
  set(_bits 32)
endif()
set_target_properties(GhostSim PROPERTIES OUTPUT_NAME "GhostSim${_bits}")

deghoster_target_settings(GhostSim)
target_link_libraries(GhostSim PRIVATE user32 dwmapi)
