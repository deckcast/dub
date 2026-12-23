# SPDX-License-Identifier: GPL-3.0-or-later
# Finds the test and benchmark libraries of Dub. Core finds all other libraries.
# Core skips GoogleTest and Google Benchmark when its own tests are off, so Dub finds them here.
# With vcpkg they come from vcpkg.json. With DC_FETCH_DEPS=ON, FetchContent downloads them.
include(FetchContent)

# The engine reads and writes the Video CD projects with nlohmann_json. An installed package that core found is visible
# in the folder of core only, so this finds it again. A package that core downloaded is visible here already.
if(NOT TARGET nlohmann_json::nlohmann_json)
  find_package(nlohmann_json 3.11 CONFIG REQUIRED)
endif()

if(DUB_BUILD_TESTS AND NOT TARGET GTest::gtest_main)
  find_package(GTest 1.14 CONFIG QUIET)
  if(NOT GTest_FOUND)
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "GoogleTest not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_Declare(googletest
      URL https://github.com/google/googletest/releases/download/v1.15.2/googletest-1.15.2.tar.gz
      URL_HASH SHA256=7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926)
    FetchContent_MakeAvailable(googletest)
    if(NOT TARGET GTest::gtest_main)
      add_library(GTest::gtest_main ALIAS gtest_main)
    endif()
  endif()
endif()

if(DUB_BUILD_BENCHMARKS AND NOT TARGET benchmark::benchmark_main)
  find_package(benchmark 1.8 CONFIG QUIET)
  if(NOT benchmark_FOUND)
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "Google Benchmark not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_WERROR OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(benchmark
      GIT_REPOSITORY https://github.com/google/benchmark.git
      GIT_TAG 192ef10025eb2c4cdd392bc502f0c852196baa48 # v1.9.5
      GIT_SHALLOW FALSE)
    FetchContent_MakeAvailable(benchmark)
  endif()
endif()

# stb_image (public domain or MIT): the pictures of a new Photo CD (JPEG, PNG, BMP, GIF, TGA). Core
# finds it only for dc_ui, so a build without the window program finds it here. vcpkg installs it.
# Without vcpkg, FetchContent downloads the commit that core uses.
if(NOT TARGET deckcast::stb)
  find_path(DC_STB_INCLUDE_DIR stb_image.h)
  if(NOT DC_STB_INCLUDE_DIR)
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "stb not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    FetchContent_Declare(stb
      GIT_REPOSITORY https://github.com/nothings/stb.git
      GIT_TAG 6b5799bae8a1fe3792691ef4b72ae26434c3e799
      GIT_SHALLOW FALSE
      SOURCE_SUBDIR do-not-add-subdirectory)
    FetchContent_MakeAvailable(stb)
    set(DC_STB_INCLUDE_DIR "${stb_SOURCE_DIR}" CACHE PATH "The folder of stb_image.h" FORCE)
    # vcpkg packages are in the About box by themselves; a download is not.
    if(COMMAND dc_about_add_component)
      dc_about_add_component(NAME stb LICENSE "MIT OR Unlicense" HOMEPAGE https://github.com/nothings/stb
                             LICENSE_FILE "${stb_SOURCE_DIR}/LICENSE")
    endif()
  endif()
  add_library(dub_stb INTERFACE)
  add_library(deckcast::stb ALIAS dub_stb)
  target_include_directories(dub_stb SYSTEM INTERFACE "${DC_STB_INCLUDE_DIR}")
endif()
