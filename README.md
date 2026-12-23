# DeckCast Dub

DeckCast Dub is the disc program of the DeckCast suite. It will rip, burn, image and master floppies, CDs and DVDs. Before, its name was DeckCast Ripper.

At this time, Dub is a secure audio CD ripper. It reads each sector until the reads agree, corrects the read offset of the drive, and checks the result against AccurateRip and the CUETools database (CTDB). It writes tagged FLAC files with the cover art, a CUE sheet and a rip log, and can add the tracks to the shared DeckCast library. It keeps the graphics of CD+G and CD+EG karaoke discs as `.cdg` files and the MIDI data of CD+MIDI discs as `.mid` files, copies the pictures of Photo CD images to PNG or TIFF files, makes new Photo CD images from pictures, makes Video CDs and Super Video CDs with menus, and rips CD-i and data discs as disc images (BIN, CUE and SUB). The database is optional: without one, Dub works with the files only. It runs on Windows, Linux and macOS, and it uses the shared DeckCast core libraries and the `dc_ui` toolkit.

Dub is free software under the [GNU GPL, version 3 or later](LICENSE).

![The main window](docs/images/main-window-light.png)

To try the newest build, download a [nightly build](https://github.com/deckcast/dub/releases/tag/nightly). Nightly builds are for tests only. See [docs/nightly.md](docs/nightly.md).

For the details, read [docs/](docs/README.md). For the plan of burning, imaging and mastering, read [docs/roadmap.md](docs/roadmap.md).
