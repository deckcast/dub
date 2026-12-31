# Architecture

Dub is a C++20 program on DeckCast core. Core is in the `external/core` submodule, and the build adds it with `add_subdirectory`.

## Parts

| Part | Folder | Contents |
| --- | --- | --- |
| Rip engine | `libs/engine` | The target `dub_engine`, namespace `dc::dub`. The disc facts, the album data, the gap modes, the rip, the output files and the encode jobs. It has no UI. See [engine.md](engine.md) |
| Rip catalog | `libs/catalog` | The target `dub_catalog`. Adds the ripped files to the shared library and records each rip. See [library.md](library.md) |
| Menu drawing | `libs/render` | The target `dub_render` (built with the window only, because it uses `dc_ui`). `paint_dvd_page` draws a menu page of a DVD or a Video CD for the menu editor and for the disc, and `SurfacePagePainter` draws the page pictures of the disc into a `dc_ui` software surface. See [window.md](window.md#make-dvd-video-menus) |
| Command-line program | `cli` | `deckcast-dub-cli`: rips from the command line. See [cli.md](cli.md) |
| Window program | `app` | `deckcast-dub`: the main window, with `dc_ui`. See [window.md](window.md) |

The window program and the command-line program use the same engine. Thus the tests of the engine test the rip of both programs.

## Core libraries that Dub uses

| Library | Use |
| --- | --- |
| `dc_cd` | Drives, TOC, CD-TEXT, disc IDs, secure rip, AccurateRip checksums, rip log, gap scan, disc writing |
| `dc_analog` | LaserDisc and tape captures: the file sets, the colour, the digital track and the exports |
| `dc_net` | MusicBrainz, the Cover Art Archive and the AccurateRip database files |
| `dc_media` | The encode queue (FLAC and other formats) |
| `dc_tags` | The tags of the encoded files |
| `dc_db` | The shared database, its profile, the schema of the Dub tables and the change log |
| `dc_library` | The music library tracks of the ripped files |
| `dc_formats` | WAV files and CUE sheets |
| `dc_app` | The frame parts that all DeckCast programs share: the page class, the notices and the Jobs panel |
| `dc_ui` | The windows and the widgets |
| `dc_base` | `Result`, settings, paths, logs and the thread pool |

Dub sets `DC_LIBRARIES` to the core libraries above. Thus the build does not need the third-party libraries of the other core libraries.

## Shared classes

Use these classes. Do not copy their code into a new page or reader.

| Class | Folder | Use |
| --- | --- | --- |
| `dc::app::Application` | core, `deckcast/app/application.hpp` | The base class of the program. It reads the common options, keeps the look, opens the window and runs the event loop |
| `Shell` | `app/shell.hpp` | The frame of the window, on `dc::app::MainWindow`. Each menu item, hot key and page is a command with a fixed id, such as `file.open` or `page.copy-disc`. `MainWindow` derives from it |
| `PageBase` | `app/page.hpp` | The base class of each page of the window. It adds the shell to `dc::app::Page` |
| `dc::app::Page` | core, `deckcast/app/page.hpp` | The base class of a page in all DeckCast programs. It keeps the root, the post function and the notices. It gives `add_notices`, `show_notice`, `notice_text`, `job_progress`, `clear_job` and `relayout`. Override `notice_shown` to act on each notice (the Burn page adds the notice to its log) |
| `dc::app::JobPanel` | core, `deckcast/app/page.hpp` | The Jobs panel of the rail. The shell gives each job to it with `show_job` |
| `dc::BackgroundWorker` | core, `deckcast/base/background_worker.hpp` | A mixin that gives a page one worker thread and the flag `cancel_`. It gives `run_worker`, `wait_for_worker` and `stop_worker`. Call `stop_worker()` first in the destructor of the page, because the job can use the members of the page |
| `fs::Volume` | core, `deckcast/fs/volume.hpp` | The base class of all file system readers of core. `ImageBrowser` keeps one `std::unique_ptr<fs::Volume>`. An archive is an `ArchiveVolume` in `browse_volumes.cpp` of `dc_fs_jobs` |

## Rules

The rules of core apply. See `external/core/docs/architecture.md` and `external/core/docs/contributing.md`. In short:

1. Each function has a `///` summary above it. CI checks this.
2. Functions return `dc::Result<T>` for failures that can occur in normal use.
3. The engine does not use `dc_ui`.
4. Drive access and the rip run on a worker thread, never on the UI thread.
5. Clean-room rule: the `deckcast/dub-re-*` repositories describe what the program must do (see [roadmap.md](roadmap.md)). Do not copy code from them or from other rippers, burners or image tools.
