# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# The tests, run with ctest from the x64 debug build (after the x86 one: the
# integration tests drive both bitnesses). Label "interactive": they need a
# visible mouse cursor and real clicks, which the build server does not have.
add_subdirectory(unit)

add_test(NAME unit COMMAND "${DEGHOSTER_OUTPUT_DIR}/UnitTests.exe")
set(_dotnet_test dotnet test "${CMAKE_SOURCE_DIR}/tests/integration/DeGhoster.Tests.csproj" -c Release --nologo
    --disable-build-servers)
add_test(NAME integration COMMAND ${_dotnet_test} --filter "Category!=InteractiveInput")
add_test(NAME interactive COMMAND ${_dotnet_test} --filter "Category=InteractiveInput")
set_tests_properties(interactive PROPERTIES LABELS interactive)
# One at a time: they all drive the same desktop and registry.
set_tests_properties(unit integration interactive PROPERTIES RUN_SERIAL ON)
set_tests_properties(unit PROPERTIES TIMEOUT 900)
set_tests_properties(integration interactive PROPERTIES TIMEOUT 3600)
