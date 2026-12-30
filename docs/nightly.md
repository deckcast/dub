# Nightly releases

Each night, a GitHub workflow makes the packages of Dub from the newest tested commit of `main` and publishes them as the [`nightly` pre-release](https://github.com/deckcast/dub/releases/tag/nightly).

Nightly builds are for tests only. They can have bugs that damage data. Do not use them to burn discs that you need.

## Download

| Platform | File |
| --- | --- |
| Linux x64 (Ubuntu 24.04 or newer, X11 or Wayland) | [deckcast-dub-nightly-linux-x64.tar.gz](https://github.com/deckcast/dub/releases/download/nightly/deckcast-dub-nightly-linux-x64.tar.gz) |
| macOS on Apple silicon | [deckcast-dub-nightly-macos-arm64.zip](https://github.com/deckcast/dub/releases/download/nightly/deckcast-dub-nightly-macos-arm64.zip) |
| Windows x64 | [deckcast-dub-nightly-windows-x64.zip](https://github.com/deckcast/dub/releases/download/nightly/deckcast-dub-nightly-windows-x64.zip) |

The file names do not change, so these links always give the newest nightly build. `SHA256SUMS.txt` in the release has the SHA-256 checksum of each file.

Each archive has one folder. The folder contains:

- `bin/deckcast-dub` (`bin/deckcast-dub.exe` on Windows): the window program. On macOS the window program is `deckcast-dub.app`, an app bundle with the app icon.
- `bin/deckcast-dub-cli`: the command-line program.
- On Windows, the DLLs that the programs use, and the MSVC run-time DLLs.
- On Linux, `share/applications/deckcast-dub.desktop` and `share/icons/hicolor`: the menu entry and the app icon. `share/mime` has the file types. To add DeckCast Dub to the menu and to your files, use the page **File types** of the settings, or type `bin/deckcast-dub-cli file-types install`. See [file-types.md](file-types.md).
- `LICENSE` and `README.md`.

The programs are not signed. On macOS, run `xattr -dr com.apple.quarantine <folder>` on the unpacked folder before you open the programs. On Windows, SmartScreen can show a warning. Select **More info**, then **Run anyway**.

## Version

The version of a nightly build is the version of `CMakeLists.txt`, then `-nightly.` and the date (UTC). For example: `0.1.0-nightly.20261216`. The About box and `deckcast-dub-cli version` also show the git commit.

## How the workflow works

The workflow is `.github/workflows/nightly.yml`.

1. The nightly run of the CI workflow (`ci.yml`) builds and tests all the code of `main` on all the platforms.
2. When all the jobs of the CI run pass, its last job calls the nightly workflow for the same commit. If the `nightly` tag already points at that commit, the workflow stops: `main` did not change. If the release has an older macOS file, the workflow does not stop.
3. The workflow builds each platform with its `*-release` preset (Release, no tests and no benchmarks) and makes the archive with `cpack`.
4. The workflow unpacks each archive and runs `deckcast-dub-cli --version` to make sure that the program starts.
5. The workflow moves the `nightly` tag to the commit and replaces the files of the `nightly` pre-release.

To publish a nightly build immediately, start the **Nightly** workflow manually on `main` in the **Actions** tab. A manual run publishes the newest commit of `main`. It does not wait for the CI tests.

The workflow always builds the commit of its own event (`github.sha`). It never checks out a commit that another workflow gives it. Thus a run that saves caches for `main` builds only the code of `main`.

A pull request that changes the packaging (the nightly workflow, `CMakePresets.json` or `cmake/DubPackaging.cmake`) also builds the packages. It keeps them as workflow artifacts and does not publish them. An artifact is the same file as in the release, so you unpack it one time.

### When no macOS runner is free

GitHub cancels a macOS job that gets no runner. This does not stop the release. Linux and Windows get new files, and the release keeps its older macOS file. The release notes tell you when this occurs. The workflow `retry-lost-jobs.yml` runs the macOS jobs again, at most 4 times. If they still get no runner, the next nightly run tries again.

A job that ran and failed stops the release, on all the platforms.

### Run the failed jobs again

The page of a run shows only the artifacts of its newest attempt. If you run only the failed jobs again, the **Keep** jobs upload the packages of the earlier attempts again. Thus the page always shows the packages of all the platforms.

## Packages of a branch

To test a branch on a real drive before the merge, start the **Nightly** workflow manually on that branch. The run makes the packages and keeps them as workflow artifacts at the bottom of the page of the run. It publishes nothing and does not move the `nightly` tag: only `main` can publish.

## Make a package on your computer

The `*-release` presets and `cmake/DubPackaging.cmake` also make packages on your computer:

```
cmake --preset linux-release
cmake --build --preset linux-release
cpack --preset linux-release
```

Use `macos-release` on macOS. On Windows, use `windows-release` from an x64 developer prompt. To add a version label, give `-D DUB_VERSION_SUFFIX=-mylabel` to the first command.
