# The shared library

The database is optional. Without a database, Dub writes the files only and does not use `dc_db`.

When a database is connected, Dub adds the files after a rip to the music library of the shared DeckCast database, and records the rip. Floor, Air, Label and Vox use the same database, so they show the new tracks.

## What Dub writes

| Data | Where | Contents |
| --- | --- | --- |
| Tracks | The library tables of core (`dc_library`) | One track for each output file, with the tags of the file. A second rip of the same files reads the tags again and keeps the rating, the colour and the play statistics of each program |
| Rips | The table `dub_rip` | One row for each rip: the time, the MusicBrainz disc ID, the AccurateRip disc identity, the release, the album, the drive, the read offset, the gap mode, the CUE sheet, the log and the result |
| Rip tracks | The table `dub_rip_track` | One row for each track of a rip: the library track, the file, the copy CRC, the CRC of the test read (empty without test and copy), the file CRC, the AccurateRip checksums and confidence, the suspicious sectors, the extra reads, the peak, the encode error, the HDCD summary (empty when the track has no HDCD) and the decoded 24-bit file |
| Changes | The change log of core (`dc_change`) | A change for each library track and for each rip, with the origin `dub` |

All writes of one rip are in one transaction. Thus the other programs see the complete rip or nothing.

A track that has no file (for example after a failed encode) gets no library track and a note. The rip is still recorded.

The Dub tables are the schema module `dub` (version 3). Version 2 adds the columns `hdcd` and `hdcd_file` to `dub_rip_track`. A database of version 1 gets them when Dub opens it, and its rip tracks have no HDCD. Version 3 adds the column `test_crc`, which is empty for older rips. There is a schema for each back end of core: SQLite, MySQL and MariaDB, PostgreSQL, SQL Server and Firebird. The tests of Dub use SQLite. The rip tracks refer to the library tracks by ID, without a foreign key, because the library is a different schema module.

## Connect to a database

Dub does not connect to a database by itself. When the window opens, it shows the dialog **Connect to a database?**:

![The database dialog](images/database-dialog-light.png)

| Button | Effect |
| --- | --- |
| **Shared DeckCast library** | Connects to the shared database of the user (see the next section). The button is disabled when core finds no correct profile |
| **Choose database file...** | Opens the file dialog for a SQLite file (`*.sqlite`, `*.db`) that exists, and connects to it |
| **No database** | Closes the dialog. Dub works with the files only |
| **Disconnect** | Shown only when a database is connected. Closes the database |

The **Database...** button in the header shows the same dialog again, so you can change to a different database or disconnect. The button is disabled during a rip. A connect runs on its own thread. When it fails, a notice tells why, and the old database stays connected. The right side of the status bar shows `Database: <name>` or `No database`.

Label uses the same dialog, with the same texts.

## The shared database

The shared DeckCast library uses the profile that core finds. See `external/core/docs/modules/db.md`, section "Shared database". In short, the first of these that exists:

1. The connection string in the environment variable `DECKCAST_DATABASE`.
2. The profile file in the environment variable `DECKCAST_DATABASE_PROFILE`.
3. `database.json` in the settings folder of the user.
4. `database.json` in the settings folder for all users.
5. The SQLite file `deckcast.sqlite` in the data folder of the user.

## In the programs

| Program | Behaviour |
| --- | --- |
| Window | When a database is connected, the **Add to library** box in the rip row turns the step on or off (default on). Without a database, the box is disabled. The result notice tells how many tracks are new or updated. When you read a disc that was ripped before, a notice tells the date and the result of the last rip, and "HDCD" when a track of that rip has HDCD. In the `--demo` mode, **Shared DeckCast library** connects to a database in memory, so the demo does not change your library |
| Command line | No database by default. `--library` uses the shared DeckCast library, and `--database FILE` uses a SQLite file that exists. A failure of the step gives the exit status 2 |

## Code

| File | Contents |
| --- | --- |
| `libs/catalog/include/deckcast/dub/rip_catalog.hpp` | `RipCatalog`, `RipRecord`, `make_rip_record` and `catalog_schema` |
| `libs/catalog/src/rip_catalog.cpp` | The open, the add and the queries |
| `libs/catalog/src/catalog_schema.cpp` | The SQL of each back end |
| `libs/catalog/tests/rip_catalog_test.cpp` | Tests with a rip of an emulated disc into FLAC files |
| `libs/catalog/bench/catalog_bench.cpp` | Benchmarks of the add of a 20-track rip and of the look-up of the rips of a disc |
