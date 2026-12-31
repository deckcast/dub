# Game console discs: details

The overview is in [Game console discs](game-discs.md). The readers are in core: see `external/core/docs/modules/fs.md` for the formats and `external/core/docs/modules/cd.md` for the drives.

## Images

| Extension | Contents |
| --- | --- |
| `.iso`, `.cue`, `.ccd`, `.mds`, `.nrg`, `.cdi`, `.gdi`, `.cso`, `.zso` | The CD, DVD and UMD images that Dub also uses for other discs |
| `.gcm` | A GameCube disc |
| `.gcz`, `.wbfs`, `.ciso`, `.wia`, `.rvz` | A compressed GameCube or Wii disc |
| `.wud`, `.wux` | A Wii U disc. WUX is compressed |
| `.chd` | A compressed CD, GD-ROM or DVD of MAME |

`fs::identify_console_disc()` finds the console from the header of the disc. **Explore › Files** and the `files` command show the console, the title, the product number and the region.

## Keys

A key file has the 16 bytes of one key. It can also be a text file with one key of 32 hexadecimal digits on each line, with an optional name before it (`name = key`).

| Disc | Keys |
| --- | --- |
| Wii | The common key. The disc holds the key of the title, which the common key opens |
| Wii U | The common key and the key of the disc |
| PlayStation 3 | The data key of the disc |

- Dub has no keys in its source code, and it does not look for them.
- The page **Explore › Files** keeps the keys in memory until it closes. Dub does not write them to the settings, the logs or the image.
- Without a key, a disc opens and shows only its parts that are not encrypted.
- `convert` and `check-image` do not decrypt a disc.

## Discs in a drive

`open_data_disc()` selects the reader for a DVD, a BD or a game disc. The **Copy** page, the `read` command and **Explore › Files** use the same reader.

| Disc | Method |
| --- | --- |
| Xbox, Xbox 360 | The Kreon firmware has a command that shows the whole disc. The protected sectors come as zeros. The log gives their number |
| GameCube, Wii | The drive cannot decode the disc. Dub reads the raw sectors from the cache of the drive, and examines the checksum of each sector |

Dub sends these commands only to the drives in the table of the overview. It locks a Kreon drive again after the read.

## What was tested

The images were made by generators in core. `wit`, `xdvdfs` and `chdman` checked the GameCube, Wii, Xbox and CHD images. No independent program checked the 3DO, RVZ, WUX, Wii U and PlayStation 3 images. The drive tests use emulated drives.
