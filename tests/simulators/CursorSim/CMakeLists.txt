# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# AnyDesk session simulator for the cursor overlay tests (built for both
# bitnesses, like the real 32-bit AnyDesk client: CursorSim64.exe in the x64
# configure, CursorSim32.exe in the x86 configure). Not shipped.
add_executable(CursorSim CursorSim.cpp)

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(_bits 64)
else()
  set(_bits 32)
endif()
set_target_properties(CursorSim PROPERTIES OUTPUT_NAME "CursorSim${_bits}")

deghoster_target_settings(CursorSim)
target_link_libraries(CursorSim PRIVATE user32 gdi32)
