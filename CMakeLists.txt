# SPDX-License-Identifier: GPL-3.0-or-later
# Top-level build file for DeckCast Dub, the disc program of the DeckCast suite: rip, burn, image and master.
cmake_minimum_required(VERSION 3.25)

project(deckcast-dub
  VERSION 0.1.0
  DESCRIPTION "DeckCast Dub: rip, burn, image and master floppies, CDs and DVDs"
  LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The shared presets of core set the defaults of these options (cmake/presets/app-presets.json).
include(external/core/cmake/AppOptions.cmake)
dc_app_option(DUB_BUILD_TESTS TESTS "Build the GoogleTest executables of Dub" ON)
dc_app_option(DUB_BUILD_BENCHMARKS BENCHMARKS "Build the Google Benchmark executables of Dub" OFF)
dc_app_option(DUB_BUILD_APP APP "Build the Dub window program" ON)
# Text that the build adds after the version, for example "-nightly.20261216". The nightly workflow sets it.
set(DUB_VERSION_SUFFIX "" CACHE STRING "Text added after the version of Dub, for example -nightly.20261216")
set(DUB_VERSION_FULL "${PROJECT_VERSION}${DUB_VERSION_SUFFIX}")

# Core is a git submodule. Its own tests, benchmarks and examples are not built here: core's CI
# runs them. Its options are set as normal variables, which its option() calls keep (CMP0077).
if(NOT EXISTS "${PROJECT_SOURCE_DIR}/external/core/CMakeLists.txt")
  message(FATAL_ERROR "external/core is empty. Run: git submodule update --init --recursive")
endif()
set(DC_BUILD_TESTS OFF)
set(DC_BUILD_BENCHMARKS OFF)
set(DC_BUILD_EXAMPLES OFF)
set(DC_BUILD_UI ${DUB_BUILD_APP})
# Only the core libraries that Dub uses. CMake adds the libraries that they need (dc_library adds
# dc_db and dc_tags). Thus Dub does not need the third-party libraries of the other core libraries.
set(DC_LIBRARIES "analog;cd;disc_jobs;dsp;dvd;fs;fs_jobs;mastering;media;net;library;sacd;vcd")
if(DUB_BUILD_APP)
  # dc_app has the frame parts that all DeckCast programs share. dc_audio plays the audio preview of Explore.
  list(APPEND DC_LIBRARIES app ui audio)
endif()
# The engine needs dc_media (FFmpeg) for the encode and dc_net (libcurl) for the online data.
set(DC_WITH_FFMPEG ON)
set(DC_WITH_NET ON)
add_subdirectory(external/core EXCLUDE_FROM_ALL)

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake" "${PROJECT_SOURCE_DIR}/external/core/cmake")
include(DubDependencies)
include(DubLibrary)

if(DUB_BUILD_TESTS)
  enable_testing()
  include(GoogleTest)
endif()

# The emulated disc of the core tests and the test folder of the engine tests: the tests and the
# benchmarks of the Dub libraries use them.
add_library(dub_test_support INTERFACE)
target_include_directories(dub_test_support INTERFACE
  "${PROJECT_SOURCE_DIR}/external/core/libs/analog/src"
  "${PROJECT_SOURCE_DIR}/external/core/libs/analog/tests"
  "${PROJECT_SOURCE_DIR}/external/core/libs/cd/tests"
  "${PROJECT_SOURCE_DIR}/external/core/libs/formats/tests"
  "${PROJECT_SOURCE_DIR}/external/core/libs/fs/tests"
  "${PROJECT_SOURCE_DIR}/libs/engine/tests")
# The generator of the LaserDisc captures includes a header of dc_db.
target_link_libraries(dub_test_support INTERFACE deckcast::db)

add_subdirectory(libs/engine)
add_subdirectory(libs/catalog)
if(DUB_BUILD_APP)
  add_subdirectory(libs/render)
endif()
add_subdirectory(cli)
if(DUB_BUILD_APP)
  add_subdirectory(app)
endif()

# The About data: the version, the repository, the licence text and the third-party components with their notices.
# See external/core/docs/about.md.
set(DUB_PROGRAMS deckcast-dub-cli)
if(DUB_BUILD_APP)
  list(APPEND DUB_PROGRAMS deckcast-dub)
endif()
foreach(_target IN LISTS DUB_PROGRAMS)
  dc_add_about(${_target}
    FUNCTION dc::dub::about_info
    PRODUCT "DeckCast Dub"
    VERSION ${DUB_VERSION_FULL}
    DESCRIPTION "Rip, burn, image and master floppies, CDs and DVDs"
    REPOSITORY https://github.com/deckcast/dub
    LICENSE GPL-3.0-or-later
    LICENSE_FILE ${PROJECT_SOURCE_DIR}/LICENSE)
endforeach()

# The app icon in the program files, the app bundle and the Linux menu. See external/core/docs/app-icons.md.
dc_add_app_icon(deckcast-dub-cli PRODUCT dub CONSOLE)
if(DUB_BUILD_APP)
  dc_add_app_icon(deckcast-dub
    PRODUCT dub
    VERSION ${PROJECT_VERSION}
    COMMENT "Rip, burn, image and master floppies, CDs and DVDs"
    CATEGORIES AudioVideo DiscBurning
    COMPONENT dub)
endif()

# The files that Dub opens from the file manager. See docs/file-types.md.
set(DUB_FILE_TYPES
  FILE ${PROJECT_SOURCE_DIR}/app/file_types.json
  FUNCTION dc::dub::file_types
  PRODUCT dub
  COMMENT "Rip, burn, image and master floppies, CDs and DVDs"
  CATEGORIES AudioVideo DiscBurning)
dc_add_file_types(deckcast-dub-cli ${DUB_FILE_TYPES} CONSOLE)
if(DUB_BUILD_APP)
  dc_add_file_types(deckcast-dub ${DUB_FILE_TYPES} COMPONENT dub)
  if(DUB_BUILD_TESTS)
    dc_add_file_types(dub_app_tests ${DUB_FILE_TYPES} CONSOLE)
  endif()
endif()

# The install rules and the archives of the programs. See cmake/DubPackaging.cmake.
include(DubPackaging)
