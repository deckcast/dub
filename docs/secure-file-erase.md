# Secure file erase

Dub writes over files so that no recovery tool can find them again. It works on a FAT12, FAT16, FAT32, exFAT or NTFS volume of a USB drive, a memory card or a plain disk image file (`.img`, `.dd`, `.iso`). The window does this on **Explore › Files** with **Secure erase**. The command-line program does it with `wipe`. The details are in [secure-file-erase-details.md](secure-file-erase-details.md).

* **Files and folders.** Dub writes over the data of the selected files and of all files in the selected folders, also the slack at the end of the last cluster. Then it removes their entries.
* **Deleted files.** After **Find deleted files**, Dub writes over the data of the selected deleted files that is still in free space. It does not touch clusters that other files use now.
* **Free space.** Dub writes over all clusters that no file uses.
* **Modes.** Zeros with a check, random bytes, or three passes (random, random, zeros) with a check.
* **Names.** On FAT and exFAT, the names go too. On NTFS, Dub writes over the data, but the entries stay in the master file table (MFT). A small NTFS file keeps its data in its MFT entry, so Dub cannot write over it. Dub names these files in the result.

Dub asks before it writes. The erase cannot be undone.

**Flash memory.** A USB drive, a memory card or an SSD can keep old copies of sectors in places that no write reaches. For data that must not be found again, use **Explore › Partitions** to erase the whole drive, destroy the drive, or use encryption from the start.

Both the window and the command line use `dc::dub::write_erase_plan` (`deckcast/dub/file_erase.hpp`) and the plans of `ImageBrowser` (`deckcast/fs_jobs/image_browse.hpp` in core). The file systems make the plans in DeckCast core: see `fs::Volume::erase_plan` in `external/core/libs/fs/include/deckcast/fs/volume.hpp`.
