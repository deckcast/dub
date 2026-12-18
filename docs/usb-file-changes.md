# Change files on a USB drive

Dub adds, renames and deletes files and folders on a FAT12, FAT16, FAT32, exFAT or NTFS volume of a USB drive, a memory card or a plain disk image file (`.img`, `.dd`). The window does this on **Explore › Files** with **Change**. The command-line program does it with `volume`. The details are in [usb-file-changes-details.md](usb-file-changes-details.md).

* **Add files** and **Add a folder** copy files and folders of the computer into the folder on the screen. A folder comes with all of its files and folders. The dates come with the files.
* **New folder** makes a folder in the folder on the screen.
* **Rename** gives a new name to the selected file or folder.
* **Delete** removes the selected files and folders, with all files in the folders. The data stays in the free space: use **Secure erase** (see [secure-file-erase.md](secure-file-erase.md)) to write over it.

**NTFS.** Dub changes only a clean NTFS volume. Windows leaves a volume "not clean" after a removal without **Safely remove**, and when **Fast startup** is on. On Windows, Dub then offers **Check with chkdsk**: chkdsk repairs the volume, and Dub does the change again. On the command line, add `--chkdsk`. chkdsk needs administrator rights. On Linux and macOS, connect the drive to a Windows computer and remove it safely.

Both the window and the command line use `dc::dub::apply_volume_change` (`deckcast/dub/volume_change.hpp`). The file systems change in DeckCast core: see `fs::open_volume_writer` in `external/core/libs/fs/include/deckcast/fs/volume_writer.hpp`.
