# SPDX-License-Identifier: GPL-3.0-or-later
# deckcast-dub: the window program.

add_library(dub_app STATIC app_settings.cpp page.cpp burn_page.cpp capture_page.cpp cd_audio_page.cpp cd_timeline_view.cpp checksum_page.cpp convert_audio_page.cpp convert_image_page.cpp data_disc_page.cpp dvd_audio_page.cpp dvd_menu_view.cpp dvd_page.cpp dvd_script_editor.cpp dvd_video_frames.cpp menu_preview.cpp vcd_page.cpp video_project_page.cpp explore_files_page.cpp disc_source.cpp floppy_page.cpp forensic_page.cpp partition_map_view.cpp sector_map_dialog.cpp sector_map_view.cpp partition_page.cpp folder_page.cpp main_window.cpp photo_cd_make_page.cpp photo_cd_page.cpp sacd_master_page.cpp sacd_page.cpp shell.cpp usb_page.cpp)
target_include_directories(dub_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(dub_app PUBLIC deckcast::dub_engine deckcast::dub_catalog deckcast::dub_render deckcast::app deckcast::ui deckcast::net deckcast::audio)
dc_set_warnings(dub_app)

add_executable(deckcast-dub WIN32 main.cpp)
target_link_libraries(deckcast-dub PRIVATE dub_app)
dc_set_warnings(deckcast-dub)
if(MSVC)
  # The WIN32 program starts at main(), as on the other systems.
  target_link_options(deckcast-dub PRIVATE /ENTRY:mainCRTStartup)
endif()

if(DUB_BUILD_TESTS)
  add_executable(dub_app_tests tests/burn_page_test.cpp tests/capture_page_test.cpp tests/cd_audio_page_test.cpp tests/checksum_page_test.cpp tests/convert_audio_page_test.cpp tests/convert_image_page_test.cpp tests/data_disc_page_test.cpp tests/dvd_audio_page_test.cpp tests/dvd_page_test.cpp tests/dvd_script_editor_test.cpp tests/explore_files_page_test.cpp tests/file_types_test.cpp tests/floppy_page_test.cpp tests/folder_page_test.cpp tests/forensic_page_test.cpp tests/partition_page_test.cpp tests/main_window_test.cpp tests/photo_cd_make_page_test.cpp tests/photo_cd_page_test.cpp tests/sacd_master_page_test.cpp tests/sacd_page_test.cpp tests/sector_map_view_test.cpp tests/shell_test.cpp tests/usb_page_test.cpp tests/vcd_page_test.cpp)
  target_link_libraries(dub_app_tests PRIVATE dub_app dub_test_support GTest::gtest_main)
  dc_set_warnings(dub_app_tests)
  # The Photo CD page test reads the clean-room Photo CD vectors of core.
  target_compile_definitions(dub_app_tests PRIVATE DUB_PCD_VECTORS="${PROJECT_SOURCE_DIR}/external/core/libs/fs/tests/photo_cd")
  target_link_libraries(dub_app_tests PRIVATE deckcast::zlib)
  # The floppy page test drives the emulated Greaseweazle board of core.
  target_include_directories(dub_app_tests PRIVATE "${PROJECT_SOURCE_DIR}/external/core/libs/fs/tests")
  gtest_discover_tests(dub_app_tests PROPERTIES LABELS unit)
endif()
