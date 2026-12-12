# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# Native x64/x86 hook DLL for DeGhoster.
# exports.def gives the entry points plain, undecorated names on BOTH bitnesses
# (x86 __stdcall would otherwise export _DgInstallHook@8 and break GetProcAddress).
add_library(DeGhoster.Hook SHARED Hook.cpp Hook.h res_version.rc exports.def)

# DLL name depends on bitness: DeGhoster.Hook64.dll or DeGhoster.Hook32.dll (without the "lib" prefix).
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(_bits 64)
else()
  set(_bits 32)
endif()
set_target_properties(DeGhoster.Hook PROPERTIES OUTPUT_NAME "DeGhoster.Hook${_bits}" PREFIX "")

deghoster_target_settings(DeGhoster.Hook)
target_link_libraries(DeGhoster.Hook PRIVATE user32 dwmapi)
