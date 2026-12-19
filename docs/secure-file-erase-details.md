# Secure file erase: details

The overview is in [secure-file-erase.md](secure-file-erase.md).

## In the window

1. Click **Explore**, then **Files**. Open a USB drive or a memory card in **Or the drive**, or open a plain disk image file. Select the partition in the **Partition** row if the drive has more than one.
2. Select the files and folders to erase. To erase deleted files, click **Find deleted files** first, then select the deleted files.
3. Click **Secure erase**. The menu has two submenus:
   - **Selected files and folders** (or **Selected deleted files** when the table shows deleted files).
   - **All free space**.
4. Select the mode in the submenu. Dub shows what it will erase and asks. Click **Erase**.
5. The bar and the Jobs rail show the progress. **Cancel** stops the erase. Dub then opens the volume again in the same folder, and the notice gives the result and each item that it did not erase.

The button is not available for a file system that Dub cannot erase (for example ISO 9660, UDF, HFS or an archive), for a file that is inside another image, and for a container that is not plain sectors (for example E01, VHD or a compressed image).

Windows needs administrator rights to write to a USB drive. Linux needs the `disk` group or root.

## On the command line

```
deckcast-dub-cli wipe TARGET PATH... [--mode MODE] [--partition N] [--yes]
deckcast-dub-cli wipe TARGET --deleted [--mode MODE] [--partition N] [--yes]
deckcast-dub-cli wipe TARGET --free-space [--mode MODE] [--partition N] [--yes]
```

TARGET is a USB drive, a memory card or a disk image file. Give one of PATH, `--deleted` or `--free-space`.

| Option | Use |
| --- | --- |
| `PATH...` | The files and folders to erase, for example `/secret.bin /Private`. A folder is erased with all its files and folders |
| `--deleted` | Write over the data of all deleted files that is still in free space |
| `--free-space` | Write over all clusters that no file uses |
| `--mode MODE` | `zeros` (the default; zeros, then a check), `random` (random bytes) or `3pass` (random, random, zeros, then a check) |
| `--partition N` | Use partition N. Without it, Dub uses the first partition with a file system that it reads |
| `--yes` | Do not ask before the write |

The program prints the number of files and folders, the bytes that it wrote over, and the items that it did not erase.

```
deckcast-dub-cli wipe stick.img /secret.bin /Private --mode 3pass --yes
deckcast-dub-cli wipe /dev/sdb --free-space --partition 1
```

## What Dub writes

Dub makes one plan for all the items. The plan has the byte ranges of the data and the small changes to the file system. The writer first writes over the data ranges with the mode, then writes the changes, then flushes the drive. Each change reads its sector, changes the bytes and writes the sector back.

| File system | Data | Entries |
| --- | --- | --- |
| FAT12, FAT16, FAT32 | All clusters of each file, also the slack after the end of the file | Each directory entry and long-name entry becomes `E5` followed by zeros, so the name goes too. The clusters become free in each copy of the FAT. The free count of the FSInfo sector becomes "not known" (`FFFFFFFF`), so that the system counts again |
| exFAT | All clusters of each file | Each entry of the entry set loses its "in use" bit and all other bytes become zeros. The clusters become free in the allocation bitmap and in the FAT |
| NTFS | The non-sparse data runs of each file | The entries stay in the MFT. A file with its data in its MFT entry (a resident file; this is a small file, of at most some hundred bytes) is not erased, and Dub names it |

A deleted file can share clusters with a file that exists now. Dub writes only the parts of a deleted file that are in free space. Free space comes from the FAT, the exFAT bitmap or the NTFS `$Bitmap`.

## Tests

`dc_fs_tests` (core) makes FAT32, exFAT (with and without a bitmap) and NTFS volumes, makes a plan, applies it, then reads the volume again. The erased data and names are gone, the other files read the same and on FAT32 the free space grows by the erased clusters. A manual check with `fsck.vfat` and `fsck.exfat` found no errors. `dub_engine_tests` (`file_erase_test.cpp`) erases files of a partition of an MBR disk, deleted files and free space, and checks each sector. The window tests erase a file of an emulated USB drive and the free space of a disk image.

## Benchmarks

`dc_fs_bench` measures `BM_FatErasePlan` (the plan of a folder with many files). `dub_engine_bench` measures `BM_WriteErasePlanFragmented` (a plan of many small ranges and changes). The writer groups the changes by sector, so it reads and writes each sector one time.
