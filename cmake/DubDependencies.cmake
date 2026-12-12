# SPDX-License-Identifier: GPL-3.0-or-later
# Finds the test and benchmark libraries of Dub, and nlohmann_json for dub_cdi. Core finds all
# other libraries.
# Core skips GoogleTest and Google Benchmark when its own tests are off, so Dub finds them here.
# With vcpkg they come from vcpkg.json. With DC_FETCH_DEPS=ON, FetchContent downloads them.
include(FetchContent)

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

# dub_cdi reads and writes its project file with nlohmann_json. Core finds it in its own folder
# scope, so its imported target is not visible here. Find it again; with FetchContent the target
# is global and already exists.
if(NOT TARGET nlohmann_json::nlohmann_json)
  find_package(nlohmann_json 3.11 CONFIG QUIET)
  if(NOT nlohmann_json_FOUND)
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "nlohmann_json not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    FetchContent_Declare(nlohmann_json
      URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
      URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d)
    FetchContent_MakeAvailable(nlohmann_json)
  endif()
endif()
