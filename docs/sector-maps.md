# Sector maps

A sector map shows the sectors of a floppy image, a flux image or a disc image as a picture. Use it to find bad sectors and to see where the data is.

![Sector map of a damaged SCP flux image](images/sector-map-flux-light.png)

## Open a sector map

| Image | Page | Maps |
| --- | --- | --- |
| Floppy image (IMA, IMG, MSA, D88 and the other sector images) | **Create** › **Floppy**, then **Sector map...** | **Disk use** |
| Flux image (SCP, KryoFlux), or a disk that **Read disk** read with a Greaseweazle | **Create** › **Floppy**, then **Sector map...** | **Read quality** and **Disk use** |
| CD, DVD or BD image (CUE, ISO, CCD, MDS, NRG, CDI, DMG and the other containers) | **Convert** › **Disc image**, then **Sector map...** | **Disc surface** and **Sector grid** |

When the window has more than one map, select the map in the list at the top. Move the pointer on the map, or use the arrow keys, to see the facts of a track or a group of sectors below the map. **Home** and **End** go to the first and the last item.

## Read quality of a flux image or a Greaseweazle read

The window shows the two sides of the disk as rings. Cylinder 0 is the outer ring. Each sector is at the angle where its ID is on the track, from the index hole at the top (the black mark), clockwise. An empty ring is a track without sectors (not formatted).

| Color | Meaning |
| --- | --- |
| Green | Good: the ID and the data CRC are correct |
| Red | Bad data CRC: the ID is correct, the data CRC is not correct in all revolutions |
| Orange | Bad ID CRC: Dub found an ID mark with a bad CRC |
| Pink | Missing: the track has no ID for this sector number. Dub shows the sector at its estimated angle |

Errors are on top of the good sectors and are wider, so you can see them on a full disk. Below the map, the histogram shows the time between the flux changes of the selected track. A good MFM track has three sharp peaks, at 2, 3 and 4 bit cells (dashed lines). Wide or shifted peaks show a weak or a damaged disk, or a drive with a speed error. For a Greaseweazle read, the map shows the last read of each track. A sector that an earlier try read well is green.

## Disk use of a floppy image

The map shows the sectors of a FAT12 or FAT16 image on the rings of the disk, in the sequence of the sector numbers: the boot sector, the FAT, the root folder, the folders, the files, the free space, and lost clusters (in use in the FAT, but no file uses them).

## Disc image

![Disc surface of a mixed-mode CD image with bad sectors](images/sector-map-disc-light.png)

**Disc surface** shows the disc to scale, as a drive reads it: the sectors go on the spiral track from the inner edge of the data area (25 mm on a CD, 24 mm on a DVD or BD) to the outer edge, clockwise from the top. Each sector takes the same area of the disc, so an outer ring holds more sectors than an inner ring. The part of the disc after the last sector stays empty. The line under the disc gives the smallest standard disc that holds the image (for example "CD, 80 min" or "DVD, single layer"), the part of it that the image uses, and the radius of the last sector.

The radius of each sector is near its real radius (a real disc can be some tenths of a millimetre different). Thus a ring scratch, a stain or a damaged edge shows at the same distance from the center as on the disc, and you can find it with a ruler. The angle is an estimate: an image does not keep the track pitch and the speed of the disc, and the start of the spiral has no fixed angle to the matrix code or other marks. Do not use the angle to find damage on the disc. The short gray mark at the top of the inner edge is turn 0 of the drawing, not a mark on the disc.

![Disc surface of a CD image with an arc scratch, a radial scratch and a stain](images/sector-map-damage-light.png)

### Measured angles (DPM)

A CD image can have measured angles: turn on **Measure angles (DPM)** next to **Disc image** on **Copy › CD or DVD**. After the rip, Dub sets the drive to a constant angular velocity and times reads of about 2000 sectors, two times each. This takes some minutes. An Alcohol 120% image keeps the angles in its MDS file. Another container gets a `.dpm` file next to it. Dub also reads the DPM data of an MDS file from Alcohol 120%, and a `.dpm` file next to any image.

An image with measured angles has an **Angle** list: **Measured (DPM)** (the default) or **Estimated**. With measured angles, damage across the tracks (for example a radial scratch) shows at its real angle relative to the other damage. The start of the measure (the gray mark at the top) is not a mark on the disc, so turn the disc in your hand until one scratch that you can see agrees with the drawing; the other damage is then at its place. The radius is the same in both cases.

![Disc surface with measured angles: the radial scratch is a straight line](images/sector-map-dpm-light.png)

The measure needs a drive that accepts a constant angular velocity and gives the time of each read with little delay. A drive on USB adds more noise than a drive on SATA. If the measure fails, the image is good, and the notice and the log tell why. DVD and BD reads do not measure angles at this time.

**Sector grid** shows the same sectors in rows.

Each cell holds a group of sectors and has the color of its worst sector. A large image has more sectors in each cell. Move the pointer on a cell to see its first and last sector (LBA) and its track. Black lines show the starts of the tracks (index 0 when the track has a pregap, else index 1). Shorter lines in the accent color show the other indexes: index 1 after a pregap, and index 2 and up. The text under the map gives the track and the index of the first sector of a cell. **Cancel** stops the scan.

Select the colors in **Color by**:

| Color by | What the colors show |
| --- | --- |
| **Sector state** | Audio, Mode 1 data, Mode 2 Form 1 and Form 2 data, pregap, empty (all zeros), unreadable (no sync pattern) and EDC error. Errors are wider. Dub checks the EDC only when the image has raw 2352-byte sectors. A DVD or BD image (ISO) has 2048-byte sectors without EDC, so the map shows data and empty sectors only. |
| **Tracks** | One color for each track. The legend names the tracks. |
| **Files** | The file system of the data tracks (ISO 9660, Joliet, Rock Ridge or UDF): the system area, the volume records, the folders, the files and the data sectors that no file holds. Two files side by side have two shades. The pointer gives the name of the file. Only an image with a file system that Dub reads has this item. |

![Files of a UDF image with DVD-Video files](images/sector-map-files-light.png)

![Tracks of a mixed-mode CD image](images/sector-map-tracks-light.png)

For the rules that Dub uses, see [sector-maps-details.md](sector-maps-details.md).
