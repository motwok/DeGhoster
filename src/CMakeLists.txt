# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# The programs of DeGhoster.
#
#   hook/         DeGhoster.Hook64.dll / DeGhoster.Hook32.dll, injected into the target
#   apps/helper/  DeGhoster.Helper64.exe / DeGhoster.Helper32.exe, injects the hook (ADR-0011)
#   core/         detection, injection, settings and the cursor overlay (library deghoster_core)
#   ui/           the windows of the host (library deghoster_ui)
#   lang/         the string catalogs and the satellite MUI resources
#   apps/deghoster/  DeGhoster.exe, the host (x64)
#
# Hook and helper are built for both bitnesses; the host and its libraries only for x64.

add_subdirectory(hook)
add_subdirectory(apps/helper)

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
  return()
endif()

add_library(deghoster_core STATIC
  core/AutoZoom.cpp
  core/Autostart.cpp
  core/CursorImage.cpp
  core/CursorOverlay.cpp
  core/GhostEngine.cpp
  core/HookInjector.cpp
  core/Loc.cpp
  core/ProcessUtil.cpp
  core/Settings.cpp
  core/Sys.cpp)
deghoster_target_settings(deghoster_core)
target_include_directories(deghoster_core PUBLIC core hook)
target_link_libraries(deghoster_core PUBLIC user32 gdi32 dwmapi advapi32 shell32 magnification shcore wtsapi32)

add_library(deghoster_ui STATIC
  ui/Accessible.cpp
  ui/Controls.cpp
  ui/Gfx.cpp
  ui/HoverButton.cpp
  ui/InfoWindow.cpp
  ui/MainWindow.cpp
  ui/PopupMenu.cpp
  ui/SettingsWindow.cpp
  ui/Theme.cpp)
deghoster_target_settings(deghoster_ui)
target_include_directories(deghoster_ui PUBLIC ui lang)
target_link_libraries(deghoster_ui PUBLIC deghoster_core comctl32 uxtheme gdiplus)

add_subdirectory(lang)
add_subdirectory(apps/deghoster)
