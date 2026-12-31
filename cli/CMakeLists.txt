# SPDX-License-Identifier: GPL-3.0-or-later
# deckcast-dub-cli: the command-line program. It needs no window system.

add_library(dub_cli_options STATIC options.cpp capture_command.cpp dsd_command.cpp dvda_command.cpp vcd_command.cpp
            video_project_edit.cpp)
target_include_directories(dub_cli_options PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(dub_cli_options PUBLIC deckcast::dub_engine deckcast::dub_catalog)
dc_set_warnings(dub_cli_options)

add_executable(deckcast-dub-cli main.cpp)
target_link_libraries(deckcast-dub-cli PRIVATE dub_cli_options deckcast::net)
dc_set_warnings(deckcast-dub-cli)

if(DUB_BUILD_TESTS)
  add_executable(dub_cli_tests tests/options_test.cpp tests/capture_command_test.cpp tests/dsd_command_test.cpp tests/dvda_command_test.cpp
                 tests/vcd_command_test.cpp)
  target_link_libraries(dub_cli_tests PRIVATE dub_cli_options dub_test_support GTest::gtest_main)
  dc_set_warnings(dub_cli_tests)
  gtest_discover_tests(dub_cli_tests PROPERTIES LABELS unit)
endif()
