# SPDX-License-Identifier: GPL-3.0-or-later
# deckcast-dub: the window program.

add_library(dub_app STATIC app_settings.cpp cdi_assets.cpp cdi_workspace.cpp disc_source.cpp main_window.cpp shell.cpp)
target_include_directories(dub_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(dub_app PUBLIC deckcast::dub_engine deckcast::dub_catalog deckcast::dub_cdi deckcast::ui deckcast::net)
dc_set_warnings(dub_app)

add_executable(deckcast-dub WIN32 main.cpp)
target_link_libraries(deckcast-dub PRIVATE dub_app)
dc_set_warnings(deckcast-dub)
if(MSVC)
  # The WIN32 program starts at main(), as on the other systems.
  target_link_options(deckcast-dub PRIVATE /ENTRY:mainCRTStartup)
endif()

if(DUB_BUILD_TESTS)
  add_executable(dub_app_tests tests/cdi_workspace_test.cpp tests/main_window_test.cpp tests/shell_test.cpp)
  target_link_libraries(dub_app_tests PRIVATE dub_app GTest::gtest_main)
  dc_set_warnings(dub_app_tests)
  gtest_discover_tests(dub_app_tests PROPERTIES LABELS unit)
endif()
