# Partitions

Dub reads, changes and formats the partitions of a USB drive, a memory card or a disk image file (raw sectors). The window does this on **Explore › Partitions**. The command-line program does it with `partition`. Both use `dc::dub::PartitionEditor` (`deckcast/dub/partition_tools.hpp`). The work itself is in DeckCast core: `analyze_partitions()`, `PartitionLayout` and `format_partition()`. See `external/core/docs/modules/fs-partitions.md`.

The drive of the system is never in the list of drives. Dub cannot change it.

## The report

The report reads the drive only. The volumes of the drive stay mounted. The report gives:

* The MBR in sector 0: the disk signature, the boot code (with its SHA-256), and each entry with its type, its status and its CHS check.
* The extended boot records of an MBR, in the order of the chain.
* The primary and the backup GPT headers: the disk GUID, the CRC-32 values (stored and computed), the entry array and the usable sectors.
* Each partition with its type, its place, its size and its file system (FAT12, FAT16, FAT32, exFAT, NTFS, ext2/3/4, HFS+, APFS, BitLocker and more), with the label and the serial number when the boot sector has them. The label of an exFAT volume is in its root folder, so the report does not show it.
* The map of the disk: the tables, the partitions and the unallocated space.
* The volumes in the unallocated space. The usual scan reads each 1 MiB boundary, each multiple of 63 sectors in the first 64 MiB of a range, and the start of each range. A deep scan reads each sector of the unallocated space.
* The findings, the most serious first: problems (damage, such as a bad CRC-32 or two partitions that overlap), warnings (signs of a change, such as a volume in the free space) and information (such as a partition that is not aligned to 1 MiB).

The report is available as text and as JSON.

## Changes to the table

A change of the table does not move data. When you remove a partition, its data stays on the drive until something writes over it. When you make a partition smaller, the file system in it does not change: make the file system smaller first.

* **New table** makes an empty GPT or MBR table.
* **Add** adds a partition of a kind (`partition kinds` lists them) and a size. A new partition starts at the first free 1 MiB boundary. With no size, it uses the rest of the free range, to its last whole MiB.
* **Resize** sets the size of a partition. Its first sector does not move. In the window, an empty size grows the partition to the next partition or to the end of the drive.
* **Delete** removes a partition from the table.

An MBR keeps the boot code that sector 0 had. A new GPT gets a protective MBR, the primary header and array, and the backup array and header at the end of the drive.

## Format

Format writes a new, empty file system on one partition: FAT32, exFAT or NTFS, with a label. It writes only the structures of the file system. Then it sets the type of the partition in the table (the MBR type byte and the GPT type GUID) to agree with the file system.

## In the window

1. Click **Explore**, then **Partitions**.
2. Select a drive in the list. Or select **Image file**, then type the path of a disk image or click **Browse...**. **Refresh** lists the drives again.
3. Click **Read partitions**. Select **Deep scan of the free space** first to read each sector of the free space. The bar and the Jobs rail show the progress. **Cancel** stops the scan; the report then has the facts that the scan found before.
4. The upper table shows the partitions and the free space. The lower table shows the findings. The line next to the buttons gives the scheme, the size, the number of partitions and the volumes found in the free space.
5. **Export text...** and **Export JSON...** save the report.
6. To change the table, use **New table**, **Add**, **Resize** and **Delete**. The changes wait in the page. **Undo changes** puts the table of the drive back. Click **Write table...**. The page shows the new table and asks before it writes.
7. To format, select a partition, select the file system, type the label, and click **Format...**. The page asks before it formats. Write the changes to the table first.

After a write or a format, the page reads the drive again and shows its new state. On Linux and macOS, a write needs write access to the device (for example the `disk` group). On Windows, run Dub as an administrator. Dub unmounts the volumes of the drive before a write.

## On the command line

```
deckcast-dub-cli partition ACTION TARGET [ARG...] [OPTIONS]
```

TARGET is a disk image file, or a drive from `deckcast-dub-cli usb` (for example `/dev/sdb`, `\\.\PhysicalDrive2` or `disk4`).

| Action | Effect |
| --- | --- |
| `kinds` | Lists the kinds of partition, with their MBR type and GPT type. It takes no TARGET |
| `report` | Writes the report. `--json` writes JSON. `--deep` reads each sector of the free space |
| `show` | Writes the table: each partition and each free range |
| `new gpt` or `new mbr` | Writes a new, empty table. `--create SIZE` first makes TARGET as a new image file of SIZE (with `--overwrite` to replace a file) |
| `add KIND [SIZE]` | Adds a partition. With no SIZE, the partition uses the rest of the free range. `--logical` adds a logical partition of an MBR |
| `delete N` | Removes partition N from the table |
| `resize N SIZE` | Sets the size of partition N. Its first sector does not move |
| `format N fat32`, `exfat` or `ntfs` | Writes a new file system on partition N. `--label TEXT` sets the label |

SIZE is a number with a unit: `s` (sectors), `K`, `M`, `G` or `T` (units of 1024 bytes; `KiB`, `MiB`, `GiB` and `TiB` are the same), or `B` (bytes). A number with no unit is MiB.

Each change shows the new table and asks you to type `yes`. `--yes` does not ask. The exit status is 1 for an error, and 2 for a conflict.

For example, a GPT image with an EFI system partition and an exFAT partition:

```
deckcast-dub-cli partition new disk.img gpt --create 64M
deckcast-dub-cli partition add disk.img efi 16M --yes
deckcast-dub-cli partition add disk.img fat32 --yes
deckcast-dub-cli partition format disk.img 2 exfat --label STICK --yes
deckcast-dub-cli partition report disk.img
```
