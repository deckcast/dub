# Sector maps

A sector map shows the sectors of a floppy image, a flux image or a disc image as a picture. Use it to find bad sectors and to see where the data is.

![Sector map of a damaged SCP flux image](images/sector-map-flux-light.png)

## Open a sector map

| Image | Page | Maps |
| --- | --- | --- |
| Floppy image (IMA, IMG, MSA, D88 and the other sector images) | **Create** › **Floppy**, then **Sector map...** | **Disk use** |
| Flux image (SCP, KryoFlux) | **Create** › **Floppy**, then **Sector map...** | **Read quality** and **Disk use** |
| CD, DVD or BD image (CUE, ISO, CCD, MDS, NRG, CDI, DMG and the other containers) | **Convert** › **Disc image**, then **Sector map...** | One grid of the full disc |

When the window has more than one map, select the map in the list at the top. Move the pointer on the map, or use the arrow keys, to see the facts of a track or a group of sectors below the map. **Home** and **End** go to the first and the last item.

## Read quality of a flux image

The window shows the two sides of the disk as rings. Cylinder 0 is the outer ring. Each sector is at the angle where its ID is on the track, from the index hole at the top, clockwise. An empty ring is a track without sectors (not formatted).

| Color | Meaning |
| --- | --- |
| Green | Good: the ID and the data CRC are correct |
| Red | Bad data CRC: the ID is correct, the data CRC is not correct in all revolutions |
| Orange | Bad ID CRC: Dub found an ID mark with a bad CRC |
| Pink | Missing: the track has no ID for this sector number. Dub shows the sector at its estimated angle |

Errors are on top of the good sectors and are wider, so you can see them on a full disk. Below the map, the histogram shows the time between the flux changes of the selected track. A good MFM track has three sharp peaks, at 2, 3 and 4 bit cells (dashed lines). Wide or shifted peaks show a weak or a damaged disk, or a drive with a speed error.

## Disk use of a floppy image

The map shows each sector of a FAT12 or FAT16 image in a grid, in the sequence of the logical sector numbers: the boot sector, the FAT, the root folder, the folders, the files, the free space, and lost clusters (in use in the FAT, but no file uses them).

## Disc image

![Sector map of a mixed-mode disc image](images/sector-map-disc-light.png)

The grid has a cell for each group of sectors. A large image has more sectors in each cell. Move the pointer on a cell to see its first and last sector (LBA) and the track. Each cell has the color of its worst sector. Marks between the cells show the starts of the tracks. The types are audio, Mode 1 data, Mode 2 Form 1 and Form 2 data, pregap, empty (all zeros), unreadable (no sync pattern) and EDC error. Dub checks the EDC only when the image has raw 2352-byte sectors. A DVD or BD image (ISO) has 2048-byte sectors without EDC, so the map shows data and empty sectors only. **Cancel** stops the scan.

For the rules that Dub uses, see [sector-maps-details.md](sector-maps-details.md).
