# Change files on a USB drive: details

The overview is in [usb-file-changes.md](usb-file-changes.md).

## In the window

1. Click **Explore**, then **Files**. Open a USB drive or a memory card in **Or the drive**, or open a plain disk image file. Select the partition in the **Partition** row if the drive has more than one.
2. Go to the folder to change.
3. Click **Change**. The menu has:
   - **Add files...**: select one or more files in the file dialog.
   - **Add a folder...**: select a folder in the folder dialog.
   - **New folder...**: type the name.
   - **Rename...**: select one file or folder first, then type the new name.
   - **Delete**: select files and folders first. Dub asks first.
4. If the NTFS volume is not clean, Dub asks **Check the drive with chkdsk?**. Click **Check with chkdsk**: Dub closes the drive, runs `chkdsk VOLUME /f /x` (the disk check of Windows), then does the change again. If chkdsk cannot repair the volume (for example, without administrator rights), Dub shows the text of chkdsk.
5. The bar and the Jobs rail show the progress of a copy. **Cancel** stops it: the file that Dub was writing is not added, and the files before it stay. Dub then opens the volume again in the same folder, and the notice gives the result and the free space.

The button is not available for a file system that Dub cannot change (for example ISO 9660, UDF, HFS or an archive), for a file that is inside another image, for a container that is not plain sectors (for example E01, VHD or a compressed image), and while the table shows the result of **Find deleted files**.

Windows needs administrator rights to write to a USB drive. Linux needs the `disk` group or root.

## On the command line

```
deckcast-dub-cli volume add TARGET SOURCE... [--to FOLDER] [--replace] [--partition N]
deckcast-dub-cli volume mkdir TARGET PATH... [--partition N]
deckcast-dub-cli volume rename TARGET PATH NAME [--partition N]
deckcast-dub-cli volume delete TARGET PATH... [--partition N] [--yes]
```

TARGET is a USB drive, a memory card or a disk image file.

| Option | Use |
| --- | --- |
| `--to FOLDER` | The folder of the volume for `add` (default: `/`) |
| `--replace` | Replace files with the same name. Without it, a file with the same name stops the copy |
| `--partition N` | Use partition N. Without it, Dub uses the first partition with a file system that it reads |
| `--yes` | Do not ask before a delete |
| `--chkdsk` | When Windows did not close the NTFS volume cleanly, run `chkdsk VOLUME /f /x` on it first (Windows only, as an administrator). Without it, the program stops and names this option |

The program prints what it changed and the free space of the volume.

```
deckcast-dub-cli volume add /dev/sdb Album song.flac --to /Music
deckcast-dub-cli volume rename stick.img /readme.txt "Read me.txt"
deckcast-dub-cli volume delete stick.img /Old --yes
```

## What Dub writes

| File system | Changes |
| --- | --- |
| FAT12, FAT16, FAT32 | Long names (VFAT) with a short 8.3 name, each FAT copy and the free count of FSInfo. A full folder gets one more cluster. The root folder of FAT12 and FAT16 has a fixed size. |
| exFAT | The entry sets with their checksums and name hashes, the allocation bitmap and the FAT. A file gets one contiguous run when there is one. The "volume dirty" flag is set during the change. |
| NTFS | The file records in the MFT, the folder indexes, `$Bitmap` and `$MFTMirr`. Small files stay in their MFT record. Dub does not make compressed, encrypted or sparse files. Dub clears `$LogFile` before the first change, as ntfsresize does. |

Each change writes the data first, then the allocation, then the entries. If the drive is removed during a change, the volume stays readable; at worst some space is lost until a disk check. The details of each file system are in DeckCast core: `external/core/docs/modules/fs-volume-writer.md`.

## Tests

`dc_fs_tests` (core) adds, replaces, renames and deletes files on FAT32, exFAT and NTFS images, and checks them with the readers. Manual checks with `fsck.vfat`, `fsck.exfat`, `ntfsfix`, `ntfsls` and `ntfscat` found no errors. The Windows CI job runs `chkdsk` on an NTFS image that the writer changed. `dub_engine_tests` (`volume_change_test.cpp`) copies files and a folder tree into a partition of an MBR disk, makes a folder, renames, deletes, refuses a second copy without `--replace`, and stops on a cancel. The window test changes the files of an emulated USB drive.
