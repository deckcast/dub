# Partitions

Dub reads, changes and formats the partitions of a USB drive, a memory card or a disk image file (raw sectors). The window does this on **Explore › Partitions**, a partition editor in the style of GNU GParted. The command-line program does it with `partition`. The details are in [partitions-details.md](partitions-details.md).

![Explore › Partitions with the demo USB stick and two pending operations](images/partitions-page-light.png)

* **Table types.** Dub reads and writes all the partition table types of GNU Parted: MBR, GPT, Apple partition map, BSD disk label, Sun disk label, SGI volume header, Amiga RDB, Atari AHDI and PC-98. It makes a new, empty table of each type.
* **Changes.** Create, delete, resize, move and copy a partition (a move or a copy takes its data along), and set its type, its name and its boot flag.
* **Grow and shrink.** A FAT, exFAT, NTFS, ext2, ext3, ext4, HFS+ or Linux swap file system grows or shrinks with its partition. An XFS file system grows. A shrink moves the data from the end first.
* **Erase.** A quick erase removes the signatures of a partition or of the whole drive. A secure erase writes over each sector: zeros with a check, random bytes, or three passes with a check.
* **Format.** Write a new FAT32, exFAT or NTFS file system on a partition.
* **Check and repair.** Check the file system of a partition, read-only: NTFS, FAT, exFAT, ext2, ext3, ext4, HFS and HFS+. Repair a FAT, exFAT, ext2, ext3, ext4, HFS+ or NTFS file system, as fsck and chkdsk do, after a warning that the repair may cause data loss.
* **Pending operations.** Each change waits in a queue and shows at once. Nothing is written before **Apply**, which asks first. **Undo** removes the last operation; **Clear** removes all.
* **Forensics.** The report gives the tables, their checksums, the file systems, the map of the disk, the volumes in the free space and the findings, as text or JSON.
* **MBR viewer.** Shows each field of sector 0, a dump, and the name of the boot code (Windows, MS-DOS, GRUB, Syslinux and others) from known checksums.

The drive of the system is never in the list of drives. Dub cannot change it.

Both the window and the command line use `dc::dub::PartitionEditor` (`deckcast/dub/partition_tools.hpp`) and `dc::dub::PartitionPlan` (`deckcast/dub/partition_plan.hpp`). The work on the tables is in DeckCast core: see `external/core/docs/modules/fs-partitions.md` and `external/core/docs/modules/fs-partition-labels.md`.
