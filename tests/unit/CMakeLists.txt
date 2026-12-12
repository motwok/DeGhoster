# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# Native unit tests (links the real host sources against a throwaway registry
# root). x64 only; not shipped.
set(_src "${CMAKE_SOURCE_DIR}/src/DeGhoster")
add_executable(UnitTests UnitTests.cpp
  ${_src}/Settings.cpp
  ${_src}/Theme.cpp
  ${_src}/ProcessUtil.cpp
  ${_src}/HookInjector.cpp
  ${_src}/CursorImage.cpp
  ${_src}/AutoZoom.cpp
  ${_src}/CursorOverlay.cpp
  ${_src}/GhostEngine.cpp
  ${_src}/Controls.cpp
  ${_src}/SettingsWindow.cpp
  ${_src}/InfoWindow.cpp
  ${_src}/HoverButton.cpp
  ${_src}/Gfx.cpp
  ${_src}/Loc.cpp
  ${_src}/PopupMenu.cpp
  ${_src}/Autostart.cpp
  ${_src}/Sys.cpp)
deghoster_target_settings(UnitTests)
target_include_directories(UnitTests PRIVATE
  "${_src}"
  "${CMAKE_SOURCE_DIR}/src/DeGhoster.Hook")   # Hook.h (DGH_CLOAK / DWMWA_CLOAK)
target_link_libraries(UnitTests PRIVATE user32 gdi32 dwmapi advapi32 comctl32 shell32 gdiplus
  magnification shcore uxtheme)
