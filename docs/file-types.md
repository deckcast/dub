# File types

Dub can open its projects and disc images from your file manager.

| Files | Double click | **Open with** |
| --- | --- | --- |
| Dub projects: `.dubcd`, `.dubdvd`, `.dubvcd` and `.dubsacd` | Opens Dub | Yes |
| Disc images of CD programs, such as `.cue`, `.ccd`, `.mds`, `.nrg`, `.cdi`, `.gdi`, `.toast`, `.scram`, `.isz` and `.cso`; LaserDisc and tape captures (`.tbc`, `.cvbs` and `.cvbsy`); raw LaserDisc and tape captures (`.ldf` and `.lds`); floppy images, such as `.ima`, `.vfd`, `.imz` and `.d88`; forensic images (`.e01`, `.ex01`, `.l01` and `.lx01`) | Opens Dub when no other program has the type | Yes |
| Files that other programs also use: `.iso`, `.udf`, `.img`, `.bin`, `.raw`, `.cdr`, `.mdf`, `.scm`, `.dmg`, `.dsk`, `.st`, and the disks of virtual machines (`.vhd`, `.vhdx`, `.vmdk`, `.vdi`, `.qcow` and `.qcow2`) | Does not change | Yes |

Dub does not take a type from another program. To use Dub for `.iso` files, for example, select Dub as the default program in your system.

`.zip`, `.gz` and `.bz2` are not in the list, because most of these files are not disc images. Open them on the page **Explore › Files**.

## Connect the files

The files are for your user only. You do not need administrator rights.

- Windows and Linux: select **File › Settings...**, then the page **File types**. Turn on **Open these files with DeckCast Dub** and click **Save**. Or type `deckcast-dub-cli file-types install` in a terminal.
- macOS: open Dub one time. macOS reads the types from the app.

To disconnect the files on Windows and Linux, turn the box off, or type `deckcast-dub-cli file-types remove`. `deckcast-dub-cli file-types` shows all the types and tells if they are connected.

If you move Dub to another folder, connect the files again.

## What Dub does with a file

| File | Page |
| --- | --- |
| `.dubcd` | **Create › Audio CD** |
| `.dubdvd` | **Create › DVD-Video menus** |
| `.dubvcd` | **Create › Video CD** |
| `.dubsacd` | **Create › SACD master** |
| LaserDisc or tape capture, raw LaserDisc or tape capture | **Copy › LaserDisc or tape** |
| Floppy image | **Create › Floppy** |
| Other images | **Explore › Files** |

On Windows and Linux, each file opens in its own Dub window. On macOS, the file opens in the Dub window that runs. When that page has unsaved work, Dub asks before it opens the file.

On Linux, the types with no special MIME type (`.bin`, `.raw`, `.cdr`, `.mdf`, `.cif`, `.gi`, `.p01`, `.fcd`, `.gcd`, `.rmg`, `.scm`, `.dsk`, `.st`, `.scp` and `.fdi`) are not connected.

## Code

`app/file_types.json` is the only list. `dc_add_file_types` of core makes the registry data, the app bundle data and the Linux files from it. See [file-types.md](https://github.com/deckcast/core/blob/main/docs/file-types.md) of core. A test fails when a disc image format of `disc_image_extensions()` is not in the list.
