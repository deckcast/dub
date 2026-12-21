# Building and testing

## Get the source

Dub uses DeckCast core as a git submodule in `external/core`. Clone with the submodules:

```
git clone --recursive https://github.com/deckcast/dub.git
```

If you cloned without `--recursive`, run `git submodule update --init --recursive`.

The submodule is pinned to one commit of core. To use a newer core, do these steps:

1. `git -C external/core fetch origin main`
2. `git -C external/core checkout <commit>`
3. Commit the change of `external/core`.

## Requirements

The requirements are the same as for core. See `external/core/docs/building.md`.

- CMake 3.25 or later
- A C++20 compiler: MSVC 2022, clang 16 or later, or GCC 12 or later
- Ninja
- vcpkg, with the environment variable `VCPKG_ROOT` set to its folder

## Build with vcpkg

Use the preset for your platform:

| Platform | Preset |
| --- | --- |
| Windows, 64-bit, MSVC | `windows-msvc` or `windows-msvc-ninja` |
| Windows, 32-bit, MSVC | `windows-msvc-x86` or `windows-msvc-x86-ninja` |
| Windows, 64-bit, clang-cl | `windows-clang` or `windows-clang-ninja` |
| Linux, GCC | `linux-gcc` |
| Linux, clang | `linux-clang` |
| macOS, Apple clang | `macos-clang` |
| Linux, GCC, Release, benchmarks only | `linux-bench` |

Do these steps:

1. Configure: `cmake --preset <preset>`
2. Build: `cmake --build --preset <preset>`
3. Test: `ctest --preset <preset>`

The `-ninja` presets on Windows can use ccache. Run them from a developer command prompt for the same architecture.

`vcpkg-configuration.json` adds the ports folder of core (`external/core/ports`) as an overlay, so that vcpkg builds the libraries that core keeps a copy of, for example PFFFT, the same way as core.

`vcpkg.json` has the same dependencies and the same `builtin-baseline` as the `vcpkg.json` of core. When you move the core pin to a core that changes its `vcpkg.json`, change the `vcpkg.json` of Dub in the same commit.

## Build without vcpkg

The `dev` preset downloads missing libraries with CMake `FetchContent`, as in core. FFmpeg and libcurl must be installed. On Debian and Ubuntu:

```
sudo apt-get install pkg-config libavcodec-dev libavformat-dev libswresample-dev libswscale-dev libavutil-dev \
  libcurl4-openssl-dev libx11-dev libxkbcommon-dev libgl-dev
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

## Programs

| Program | Contents |
| --- | --- |
| `app/deckcast-dub` | The window program. See [window.md](window.md) |
| `app/dub_app_tests` | The tests of the window program |
| `cli/deckcast-dub-cli` | The command-line program. See [cli.md](cli.md) |
| `cli/dub_cli_tests` | The tests of the command line |
| `libs/engine/dub_engine_tests` | The unit tests of the rip engine |
| `libs/engine/dub_engine_bench` | The benchmarks of the rip engine |

## Options

| Option | Default | Effect |
| --- | --- | --- |
| `DUB_BUILD_TESTS` | ON | Builds the test executables |
| `DUB_BUILD_BENCHMARKS` | OFF (the presets set ON) | Builds the Google Benchmark executables |
| `DUB_BUILD_APP` | ON | Builds the window program and `dc_ui` |
| `DUB_VERSION_SUFFIX` | empty | Text after the version, for example `-nightly.20261216` |

The options of core, for example `DC_FETCH_DEPS` and `DC_WARNINGS_AS_ERRORS`, also apply. The build does not build the tests, the benchmarks or the examples of core. The CI of core runs them.

## Benchmarks

Every part of Dub that does real-time or bulk-data work has Google Benchmark benchmarks, for example the rip, the checksums and the encode. New code on a hot path must come with a benchmark.

Run them with the `linux-bench` preset:

```
cmake --preset linux-bench
cmake --build --preset linux-bench
build/linux-bench/libs/engine/dub_engine_bench
```

## CI

CI builds and tests Dub on Windows (MSVC), Linux (GCC, clang and clang with AddressSanitizer) and macOS. The cache rules are the same as in core: the vcpkg tool, the vcpkg packages and downloads, ccache on all platforms (the Windows job uses a `-ninja` preset) and the `FetchContent` sources. A job saves the caches also when it fails or is cancelled. A new push to a pull request cancels the older run of that pull request.

The benchmark job runs the benchmarks of each pull request and compares them with the last run on `main`. A slowdown of more than 15% gives a warning in the job summary.

A change that touches only documentation (`docs/`, Markdown files and `LICENSE`) does not start CI.

The CI workflow calls the shared program CI of [deckcast/.github](https://github.com/deckcast/.github) and adds the check of the CD-i programs. The CI workflow and the nightly workflow prepare the build with the same shared action, `setup-build`. The nightly workflow publishes the packages of the last tested commit. See [nightly.md](nightly.md).
