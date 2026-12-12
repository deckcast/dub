# Architecture

Dub is a C++20 program on DeckCast core. Core is in the `external/core` submodule, and the build adds it with `add_subdirectory`.

## Parts

| Part | Folder | Contents |
| --- | --- | --- |
| Rip engine | `libs/engine` | The target `dub_engine`, namespace `dc::dub`. The disc facts, the album data, the gap modes, the rip, the output files and the encode jobs. It has no UI. See [engine.md](engine.md) |
| Rip catalog | `libs/catalog` | The target `dub_catalog`. Adds the ripped files to the shared library and records each rip. See [library.md](library.md) |
| CD-i authoring | `libs/cdi` | The target `dub_cdi`, namespace `dc::dub`. The CD-i project model, its JSON file, and the compiler that writes a CD-i disc track. It uses `dc_fs` and `dc_formats` and has no UI. See [cdi.md](cdi.md) |
| Command-line program | `cli` | `deckcast-dub-cli`: rips from the command line. See [cli.md](cli.md) |
| Window program | `app` | `deckcast-dub`: the main window, with `dc_ui`. See [window.md](window.md) |

The window program and the command-line program use the same engine. Thus the tests of the engine test the rip of both programs.

## Core libraries that Dub uses

| Library | Use |
| --- | --- |
| `dc_cd` | Drives, TOC, CD-TEXT, disc IDs, secure rip, AccurateRip checksums, rip log, gap scan, disc writing |
| `dc_net` | MusicBrainz, the Cover Art Archive and the AccurateRip database files |
| `dc_media` | The encode queue (FLAC and other formats) |
| `dc_tags` | The tags of the encoded files |
| `dc_db` | The shared database, its profile, the schema of the Dub tables and the change log |
| `dc_library` | The music library tracks of the ripped files |
| `dc_formats` | WAV files and CUE sheets |
| `dc_ui` | The windows and the widgets |
| `dc_base` | `Result`, settings, paths, logs and the thread pool |

Dub sets `DC_LIBRARIES` to the core libraries above. Thus the build does not need the third-party libraries of the other core libraries.

## Rules

The rules of core apply. See `external/core/docs/architecture.md` and `external/core/docs/contributing.md`. In short:

1. Each function has a `///` summary above it. CI checks this.
2. Functions return `dc::Result<T>` for failures that can occur in normal use.
3. The engine does not use `dc_ui`.
4. Drive access and the rip run on a worker thread, never on the UI thread.
5. Clean-room rule: the `deckcast/dub-re-*` repositories describe what the program must do (see [roadmap.md](roadmap.md)). Do not copy code from them or from other rippers, burners or image tools.
