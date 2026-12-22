# Partitions: details

This file gives the details of [partitions.md](partitions.md).

## The table types

| Type | Command-line name | Notes |
| --- | --- | --- |
| MBR | `mbr` (`msdos`, `dos`) | Four primary partitions, and logical partitions in an extended partition. Dub keeps the boot code that sector 0 had |
| GPT | `gpt` | A protective MBR, the primary header and array, and the backup array and header at the end of the drive |
| Apple partition map | `apple` (`mac`) | The map is partition 1. The other entries keep their fields |
| BSD disk label | `bsd` | 16 slots. Dub keeps the boot code |
| Sun disk label | `sun` | Partitions on whole cylinders. Slot 3 is the whole disk. Dub keeps the label text |
| SGI volume header | `sgi` (`dvh`) | The volume header (slot 9) and the volume (slot 11) are kept by the label. Dub keeps the boot file and the volume directory |
| Amiga RDB | `amiga` (`rdb`) | Partitions on whole cylinders, with DOS names. Dub keeps the file system and boot blocks |
| Atari AHDI | `atari` | Four primary partitions, with ICD and XGM partitions after them |
| PC-98 | `pc98` | Partitions on whole cylinders. Dub keeps the IPL |

The labels keep the fields that Dub does not change: Dub reads the first 256 KiB of the drive before each write. The table types with cylinders round the sizes up to whole cylinders.

## The report

The report reads the drive only. The volumes of the drive stay mounted. The report gives:

* The MBR in sector 0: the disk signature, the name of the boot code (see [The MBR viewer](#the-mbr-viewer)) with its SHA-256, and each entry with its type, its status and its CHS check.
* The extended boot records of an MBR, in the order of the chain.
* The primary and the backup GPT headers: the disk GUID, the CRC-32 values (stored and computed), the entry array and the usable sectors.
* The type of each other label and the result of its checksum.
* Each partition with its type, its place, its size and its file system (FAT12, FAT16, FAT32, exFAT, NTFS, ext2/3/4, HFS+, APFS, BitLocker and more), with the label and the serial number when the boot sector has them. The label of an exFAT volume is in its root folder, so the report does not show it.
* The map of the disk: the tables, the partitions and the unallocated space.
* The volumes in the unallocated space. The usual scan reads each 1 MiB boundary, each multiple of 63 sectors in the first 64 MiB of a range, and the start of each range. A deep scan reads each sector of the unallocated space.
* The findings, the most serious first: problems (damage, such as a bad CRC-32 or two partitions that overlap), warnings (signs of a change, such as a volume in the free space) and information (such as a partition that is not aligned to 1 MiB).

## The operations

| Operation | Effect |
| --- | --- |
| Create partition table | Replaces the table with an empty table of a type. The partitions of the old table can no longer be opened |
| New | Adds a partition of a kind (`partition kinds` lists them) and a size, in the selected free space. With no size, it uses the rest of the free space |
| Delete | Removes a partition from the table. Its data stays on the drive until something writes over it |
| Resize/Move | Sets the free space before the partition and its size. When the start moves, Apply copies the data to the new place. A FAT, exFAT, NTFS, ext2, ext3, ext4, HFS+ or Linux swap file system grows or shrinks with the partition, and an XFS file system grows. See [Grow and shrink](#grow-and-shrink) |
| Grow to the free space after it | Makes the partition and its file system as large as the free space after it allows |
| Shrink to the smallest size | Makes the partition and its file system as small as the used data allows |
| Copy, then Paste | Copy keeps the selected partition. Paste puts a new partition with the same type, name and data at the start of the selected free space. The copy is not smaller than the source |
| Erase | Quick: writes zeros over the first and the last MiB (the boot sectors and the signatures). Secure: writes over each sector with zeros (then reads them back to check), random bytes, or three passes (random, random, zeros, then a check) |
| Erase drive (Device menu) | Erases the whole drive with one of the same modes. The partition table goes too |
| Format to | Writes a new FAT32, exFAT or NTFS file system with a label, and sets the type of the partition to agree with it |
| Name partition | Sets the name (GPT, Apple, Amiga and the other labels with names) |
| Change type | Sets the type of the partition |
| Boot flag | Sets or clears the MBR active flag or the GPT legacy BIOS bootable attribute |
| Check file system | Reads the file system of the partition and shows the report of the consistency check of core (`check_volume()`): NTFS, FAT12, FAT16, FAT32, exFAT, ext2, ext3, ext4, HFS, HFS+ and HFSX. It writes nothing, also in forensic mode. It does not go to the queue |
| Repair file system | Repairs a FAT12, FAT16, FAT32, exFAT, ext2, ext3, ext4, HFS+, HFSX or NTFS file system, as fsck.fat, fsck.exfat, e2fsck, fsck_hfs and chkdsk do (`repair_volume()` of core). A dialog first tells that the repair may cause data loss: it can cut damaged files, delete entries that are not valid, move files that no folder names to lost+found (`found.000` on NTFS) and free lost clusters. It does not repair an ext or HFS+ volume with a journal to replay, or the NTFS volume of a hibernated Windows. After the repair, a dialog shows each change and the check after the repair. It does not go to the queue, and it is not available in forensic mode or while operations wait for Apply |

The changes of a repair are in the `fs-repair-*.md` files of `external/core/docs/modules`, one for each family of file systems.

After a move or a copy, Dub tells a FAT, NTFS or exFAT volume its new start (the hidden sectors, or the exFAT PartitionOffset with its checksum), so that it starts and mounts at the new place.

A secure erase of flash memory (USB drives, memory cards and SSDs) writes over each sector that the drive shows. The controller of the drive can keep old copies of sectors in places that no write reaches. For data that must not be found again, destroy the drive or use encryption from the start.

## The MBR viewer

The MBR viewer shows sector 0 of the drive. It reads the drive only.

* **Fields.** The boot signature (55h AAh), the disk signature, bytes 444 and 445 (5A5Ah marks a copy-protected disk), and all four entries, also the empty ones: the status (an asterisk marks the active entry), the type, both CHS addresses as cylinder/head/sector, the first LBA, the number of sectors, and if the CHS addresses agree with the LBA values.
* **Boot code.** The name of the boot code, from a table of known SHA-256 checksums: Windows 7, 8, 10 and 11, Vista, 2000 and XP, Windows 95, 98 and ME, MS-DOS, GRUB 2 (also the code of hybrid ISO images), Grub4DOS, Syslinux and ISOLINUX, ReactOS, KolibriOS, Rufus and DeckCast. "Exact" tells that all compared bytes agree. "The code agrees" tells that the messages after the Windows code are not English. Code that the table does not know gets a family from its messages (for example "GRUB (version not in the table)").
* **Checksums.** The SHA-256 and the SHA-1 of the 440 bytes of boot code, and the SHA-256 of the sector.
* **Text and dump.** The text in the boot code, with its offsets, and a hexadecimal dump of the 512 bytes.

The table and the rules of the comparison are in DeckCast core (`external/core/docs/modules/fs-mbr-view.md`).

## Grow and shrink

Dub grows and shrinks FAT12, FAT16, FAT32, exFAT, NTFS, ext2, ext3, ext4, HFS+ and HFSX file systems and Linux swap areas with their partitions, and grows XFS file systems, as GParted does with fatresize, ntfsresize, resize2fs and xfs_growfs. The work is in DeckCast core (`external/core/docs/modules/fs-resize.md`).

* **Grow.** Apply makes the partition larger, copies the data when the start moves, then makes the file system larger. When FAT needs a larger table for the new clusters, the data area moves.
* **Shrink.** Apply makes the file system smaller first: the data of the clusters after the new end moves to free clusters before it, and each reference changes. Then the partition becomes smaller.
* **Limits.** The Resize/Move dialog shows the used space and the smallest size. A FAT volume keeps its type: FAT32 has at least 65,525 clusters (about 33 MB with clusters of 512 bytes), FAT16 at most 65,524 and FAT12 at most 4,084. NTFS must be clean (no dirty flag) and have no bad clusters. exFAT must have one FAT. ext must be clean, with no orphan inodes and no bigalloc. HFS+ must be unmounted cleanly with an empty journal; the journal does not move. XFS must have a clean internal log, and its smallest size is its size now (XFS cannot shrink). Btrfs, APFS and encrypted volumes (LUKS, BitLocker) are not resized: the risk to the data is too high.
* **Other file systems.** Dub changes only the table. Shrink the file system first with the tools of its system, and grow it after.

The resize does not use a journal. If it stops (a power cut, a removed drive), the file system can be damaged. Make a copy of the data first. A cancel stops a shrink while the data is copied, and the file system stays valid.

Apply does the operations in their order: a move copies the data, a format writes the file system, and the table is written at the end. If an operation fails, Dub stops, does not write the table, and reads the drive again.

## In the window

1. Click **Explore**, then **Partitions**.
2. Select a drive in the list. Or select **Image file**, then type the path of a disk image or click **Browse...**. **Refresh** lists the drives again.
3. Click **Read**. Select **Deep scan** first to read each sector of the free space. The bar and the Jobs rail show the progress. **Cancel** stops the scan.
4. The disk map shows the partitions and the free space in proportion. The color tells the file system. A logical partition shows inside the band of its extended partition. Click a block, or a row of the list, to select it. Double-click it for **Information**. Right-click it for the **Partition** menu.
5. The **Device** menu reads the drive, makes a new partition table (**Create partition table**), erases the whole drive (**Erase drive**), shows the MBR viewer (**View MBR...**) and exports the report as text or JSON.
6. The **Partition** menu and the toolbar (**New**, **Delete**, **Resize/Move**, **Copy**, **Paste**, **Format as**, **Info**) add operations to **Pending operations**. The **Partition** menu also has **Grow to the free space after it** and **Shrink to the smallest size**. The findings of the report are next to it. **Check file system** and **Repair file system...** in the **Partition** menu run at once (see the table above).
7. **Undo** removes the last operation. **Clear** removes all of them. **Apply...** shows the operations and the new table, and asks before it does them.

After Apply, the page reads the drive again and shows its new state. On Linux and macOS, a write needs write access to the device (for example the `disk` group). On Windows, run Dub as an administrator. Dub unmounts the volumes of the drive before a write.

## On the command line

```
deckcast-dub-cli partition ACTION TARGET [ARG...] [OPTIONS]
```

TARGET is a disk image file, or a drive from `deckcast-dub-cli usb` (for example `/dev/sdb`, `\\.\PhysicalDrive2` or `disk4`).

| Action | Effect |
| --- | --- |
| `kinds` | Lists the kinds of partition, with their MBR type and GPT type. It takes no TARGET |
| `report` | Writes the report. `--json` writes JSON. `--deep` reads each sector of the free space |
| `mbr` | Writes the MBR viewer: the fields, the name of the boot code, the checksums, the text and the dump. `--json` writes JSON |
| `show` | Writes the table: each partition and each free range |
| `new TYPE` | Writes a new, empty table of a type from the table above. `--create SIZE` first makes TARGET as a new image file of SIZE (with `--overwrite` to replace a file) |
| `add KIND [SIZE]` | Adds a partition. With no SIZE, the partition uses the rest of the free range. `--logical` adds a logical partition of an MBR or an Atari table |
| `delete N` | Removes partition N from the table |
| `resize N SIZE` | Sets the size of partition N, and of its file system when Dub can resize it (see [Grow and shrink](#grow-and-shrink)). Its first sector does not move |
| `grow N [SIZE]` | Makes partition N and its file system larger. With no SIZE, it uses the free space after the partition |
| `shrink N [SIZE]` | Makes partition N and its file system smaller. With no SIZE, it uses the smallest size of the file system, rounded up to the alignment of the table |
| `move N FIRST` | Moves partition N to the first sector FIRST (a size from the start of the drive, for example `16M`), and copies its data |
| `copy N [FIRST]` | Adds a copy of partition N, with its data, at the first sector FIRST (with no FIRST, the first free range that holds it) |
| `erase N [MODE]` or `erase all [MODE]` | Erases partition N or the whole drive. MODE is `quick` (the default), `zeros`, `random` or `3pass` |
| `name N TEXT` | Sets the name of partition N |
| `boot N on` or `off` | Sets or clears the boot flag of partition N |
| `format N fat32`, `exfat` or `ntfs` | Writes a new file system on partition N. `--label TEXT` sets the label |
| `check N` | Checks the file system of partition N, read-only, and writes the report. `--json` writes JSON. The exit status is 4 when the file system has problems |
| `repair N` | Repairs the FAT, exFAT or ext file system of partition N. It shows the data-loss warning and asks you to type `yes` (`--yes` does not ask). `--json` writes JSON. The exit status is 4 when the file system still has problems |

SIZE is a number with a unit: `s` (sectors), `K`, `M`, `G` or `T` (units of 1024 bytes; `KiB`, `MiB`, `GiB` and `TiB` are the same), or `B` (bytes). A number with no unit is MiB.

Each change shows the new table and asks you to type `yes`. `--yes` does not ask. The exit status is 1 for an error, and 2 for a conflict.

For example, a GPT image with an EFI system partition and an exFAT partition, and an Amiga image:

```
deckcast-dub-cli partition new disk.img gpt --create 64M
deckcast-dub-cli partition add disk.img efi 16M --yes
deckcast-dub-cli partition add disk.img fat32 --yes
deckcast-dub-cli partition format disk.img 2 exfat --label STICK --yes
deckcast-dub-cli partition report disk.img
deckcast-dub-cli partition mbr disk.img
deckcast-dub-cli partition new amiga.img amiga --create 64M
deckcast-dub-cli partition add amiga.img linux 32M --yes
deckcast-dub-cli partition shrink disk.img 2 --yes
deckcast-dub-cli partition grow disk.img 2 --yes
deckcast-dub-cli partition check disk.img 2
deckcast-dub-cli partition repair disk.img 2
```

## Benchmarks

`dub_engine_bench` measures `BM_CopySectors64MiB` (the data copy of a move or a copy), `BM_EraseSectors64MiB/0` (zeros with the check; the check compares with `memcmp()`, 20 times faster than a byte loop), `BM_EraseSectors64MiB/1` (random bytes from xoshiro256**) and `BM_PartitionPlan32` (a queue of 65 operations and 32 undos). Undo keeps the preview from before each operation, so it does no work on the table.
