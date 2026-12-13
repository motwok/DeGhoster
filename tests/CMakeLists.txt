# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# The tests. The simulators are built for both bitnesses; the tests themselves on x64,
# run with ctest after the x86 build of the same configuration (the integration tests
# drive both bitnesses).
#
#   unit         deghoster_unit_tests: the host's code in process (GoogleTest)
#   integration  deghoster_integration_tests: the real programs against the simulators
#   interactive  the integration tests of the suites "*Interactive": they need a visible
#                mouse cursor and real input, which the build server does not have
#                (label "interactive")

add_subdirectory(simulators/GhostSim)
add_subdirectory(simulators/CursorSim)
add_subdirectory(simulators/FailingHelper)

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
  return()
endif()

find_package(GTest CONFIG REQUIRED)

add_executable(deghoster_unit_tests
  unit/main.cpp
  unit/test_settings.cpp
  unit/test_autozoom.cpp
  unit/test_cursor_image.cpp
  unit/test_controls.cpp
  unit/test_windows.cpp
  unit/test_cursor_overlay.cpp
  unit/test_popup_menu.cpp
  unit/test_ghost_engine.cpp
  unit/test_theme.cpp
  unit/test_process_util.cpp
  unit/test_hook_injector.cpp
  unit/test_faults.cpp
  unit/test_autostart.cpp)
deghoster_target_settings(deghoster_unit_tests)
target_link_libraries(deghoster_unit_tests PRIVATE deghoster_ui GTest::gtest)

file(GLOB _integration_tests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/integration/test_*.cpp")
add_executable(deghoster_integration_tests integration/main.cpp ${_integration_tests})
deghoster_target_settings(deghoster_integration_tests)
file(TO_NATIVE_PATH "${DEGHOSTER_OUTPUT_DIR}" _bin)
string(REPLACE "\\" "\\\\" _bin "${_bin}")
target_compile_definitions(deghoster_integration_tests PRIVATE "DEGHOSTER_BIN_DIR=L\"${_bin}\"")
target_link_libraries(deghoster_integration_tests PRIVATE GTest::gtest user32 gdi32 dwmapi advapi32 ole32 shell32
  shcore)
add_dependencies(deghoster_integration_tests DeGhosterApp DeGhoster.Hook DeGhoster.Helper GhostSim CursorSim
  FailingHelper)

add_test(NAME unit COMMAND deghoster_unit_tests)
add_test(NAME integration COMMAND deghoster_integration_tests "--gtest_filter=-*Interactive.*")
add_test(NAME interactive COMMAND deghoster_integration_tests "--gtest_filter=*Interactive.*")
set_tests_properties(interactive PROPERTIES LABELS interactive)
# One at a time: they all drive the same desktop and registry.
set_tests_properties(unit integration interactive PROPERTIES RUN_SERIAL ON)
set_tests_properties(unit PROPERTIES TIMEOUT 900)
set_tests_properties(integration interactive PROPERTIES TIMEOUT 3600)
