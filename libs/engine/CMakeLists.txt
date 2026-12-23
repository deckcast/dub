# SPDX-License-Identifier: GPL-3.0-or-later
# dub_engine: the rip engine of Dub. It has no UI, so the window program and the
# command-line program use the same code.

dub_add_library(engine
  SOURCES
    src/accuraterip_db.cpp
    src/album.cpp
    src/cd_copy.cpp
    src/disc_verify.cpp
    src/dat_verify.cpp
    src/cd_master.cpp
    src/cd_project.cpp
    src/cover_art.cpp
    src/ctdb.cpp
    src/cue_burn.cpp
    src/data_build.cpp
    src/host_tree.cpp
    src/data_burn.cpp
    src/mp3_disc.cpp
    src/file_preview.cpp
    src/disc_surface.cpp
    src/disc_user_source.cpp
    src/image_browse.cpp
    src/image_formats.cpp
    src/image_burn.cpp
    src/data_session.cpp
    src/drive_tools.cpp
    src/folder_scan.cpp
    src/emu_samples.cpp
    src/sample_bank_volume.cpp
    src/file_list.cpp
    src/floppy_batch.cpp
    src/disk_maker.cpp
    src/dvd_audio.cpp
    src/dvd_author.cpp
    src/dvd_encode.cpp
    src/dvd_image.cpp
    src/dvd_import.cpp
    src/dvd_project.cpp
    src/floppy_drive.cpp
    src/floppy_image.cpp
    src/sector_map.cpp
    src/forensic_image.cpp
    src/drive_image.cpp
    src/usb_write.cpp
    src/partition_plan.cpp
    src/file_erase.cpp
    src/volume_change.cpp
    src/partition_tools.cpp
    src/cue_sheet.cpp
    src/demo_disc.cpp
    src/disc.cpp
    src/checksums.cpp
    src/checksum_files.cpp
    src/file_manager_menus.cpp
    src/disc_image.cpp
    src/disc_read.cpp
    src/drive_offset.cpp
    src/dsd_input.cpp
    src/dsd_project.cpp
    src/sacd_outputs.cpp
    src/gap_plan.cpp
    src/hdcd_scan.cpp
    src/audio_convert.cpp
    src/image_convert.cpp
    src/karaoke.cpp
    src/media_state.cpp
    src/photo_cd_cdi.cpp
    src/photo_cd_copy.cpp
    src/photo_cd_make.cpp
    src/raw_reader.cpp
    src/sacd_copy.cpp
    src/rip_session.cpp
    src/time_format.cpp
    src/user_dirs.cpp
    src/vcd_author.cpp
    src/vcd_cdi.cpp
    src/vcd_player.cpp
    src/vcd_project.cpp
    src/version.cpp
    src/wav_writer.cpp
  DEPS
    deckcast::base
    deckcast::cd
    deckcast::dsp
    deckcast::dvd
    deckcast::formats
    deckcast::fs
    deckcast::mastering
    deckcast::media
    deckcast::net
    deckcast::sacd
    deckcast::tags
    deckcast::vcd
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/album_test.cpp
    tests/audio_convert_test.cpp
    tests/checksums_test.cpp
    tests/checksum_files_test.cpp
    tests/file_manager_menus_test.cpp
    tests/dat_verify_test.cpp
    tests/image_convert_test.cpp
    tests/cd_copy_test.cpp
    tests/disc_verify_test.cpp
    tests/cd_master_test.cpp
    tests/cd_project_test.cpp
    tests/cover_art_test.cpp
    tests/ctdb_test.cpp
    tests/cue_burn_test.cpp
    tests/data_build_test.cpp
    tests/mp3_disc_test.cpp
    tests/data_burn_test.cpp
    tests/file_preview_test.cpp
    tests/image_browse_test.cpp
    tests/recover_browse_test.cpp
    tests/emu_samples_test.cpp
    tests/file_list_test.cpp
    tests/floppy_batch_test.cpp
    tests/disk_maker_test.cpp
    tests/dvd_author_test.cpp
    tests/dvd_encode_test.cpp
    tests/dvd_audio_test.cpp
    tests/dvd_image_test.cpp
    tests/dvd_import_test.cpp
    tests/dvd_project_test.cpp
    tests/dsd_project_test.cpp
    tests/sacd_outputs_test.cpp
    tests/floppy_drive_test.cpp
    tests/floppy_image_test.cpp
    tests/disc_surface_test.cpp
    tests/sector_map_test.cpp
    tests/forensic_image_test.cpp
    tests/image_formats_test.cpp
    tests/image_burn_test.cpp
    tests/data_session_test.cpp
    tests/drive_tools_test.cpp
    tests/folder_scan_test.cpp
    tests/drive_image_test.cpp
    tests/usb_write_test.cpp
    tests/partition_plan_test.cpp
    tests/file_erase_test.cpp
    tests/volume_change_test.cpp
    tests/partition_tools_test.cpp
    tests/cue_sheet_test.cpp
    tests/disc_test.cpp
    tests/disc_image_test.cpp
    tests/disc_read_test.cpp
    tests/drive_offset_test.cpp
    tests/dsd_input_test.cpp
    tests/gap_plan_test.cpp
    tests/hdcd_scan_test.cpp
    tests/karaoke_test.cpp
    tests/media_state_test.cpp
    tests/photo_cd_cdi_test.cpp
    tests/photo_cd_copy_test.cpp
    tests/photo_cd_make_test.cpp
    tests/rip_session_test.cpp
    tests/sacd_copy_test.cpp
    tests/time_format_test.cpp
    tests/user_dirs_test.cpp
    tests/vcd_author_test.cpp
    tests/vcd_cdi_test.cpp
    tests/vcd_player_test.cpp
    tests/vcd_project_test.cpp
    tests/wav_writer_test.cpp
  TEST_DEPS
    dub_test_support
  BENCHMARKS
    bench/engine_bench.cpp
  BENCH_DEPS
    dub_test_support)

target_compile_definitions(dub_engine PRIVATE DUB_VERSION="${DUB_VERSION_FULL}")

if(TARGET dub_engine_tests)
  # The DST frames of the core tests, for the decoded SACD copy.
  target_compile_definitions(dub_engine_tests PRIVATE DUB_DST_VECTORS="${PROJECT_SOURCE_DIR}/external/core/libs/dsp/tests/dst")
  # The exFAT test volume of the core tests (exfat_image.hpp), for the exFAT disk.
  target_include_directories(dub_engine_tests PRIVATE "${PROJECT_SOURCE_DIR}/external/core/libs/fs/tests")
  target_include_directories(dub_engine_tests PRIVATE "${PROJECT_SOURCE_DIR}/external/core/libs/formats/tests")
endif()

# PNG files of the Photo CD copy use zlib. The tests and benchmarks read the clean-room Photo CD
# vectors of core.
target_link_libraries(dub_engine PRIVATE deckcast::zlib)
# A new Photo CD reads its pictures with stb_image.
target_link_libraries(dub_engine PRIVATE deckcast::stb)
foreach(target dub_engine_tests dub_engine_bench)
  if(TARGET ${target})
    target_compile_definitions(${target} PRIVATE DUB_PCD_VECTORS="${PROJECT_SOURCE_DIR}/external/core/libs/fs/tests/photo_cd")
    target_link_libraries(${target} PRIVATE deckcast::zlib)
  endif()
endforeach()

# The CD-i VCD player module (player/vcd) is built with cdi-sdk (clang-retro). libcdi (MIT) and parts of
# the C library (picolibc) are linked into it.
if(COMMAND dc_about_add_component)
  dc_about_add_component(NAME libcdi VERSION 19a02fa LICENSE MIT HOMEPAGE https://github.com/clang-retro/cdi-sdk
                         LICENSE_FILE "${PROJECT_SOURCE_DIR}/player/vcd/LICENSE.libcdi")
  dc_about_add_component(NAME picolibc VERSION clang-retro LICENSE BSD-3-Clause
                         HOMEPAGE https://github.com/clang-retro/picolibc
                         LICENSE_FILE "${PROJECT_SOURCE_DIR}/player/vcd/LICENSE.picolibc")
endif()
