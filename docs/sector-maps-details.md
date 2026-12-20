# Sector maps: details

## Flux images

DeckCast core decodes each track of the flux image one time for the image and the map (`deckcast::fs::FluxMap`, see `docs/modules/fs.md` of core).

- Rotation: the time between two index pulses. The rpm on the map comes from this time.
- Angle of a sector: the bit cell of the ID sync mark, modulo the bit cells of one rotation, divided by the bit cells of one rotation.
- A sector is good when one revolution gives a good ID and a good data CRC. The map gives the number of reads and of good reads of each sector.
- An ID with a bad CRC joins the nearest sector when it is in half a sector pitch. If not, it is a sector without a number.
- A missing sector gets the angle of the nearest placed sector, plus or minus the sector pitch.
- Histogram: 128 bins of 0.1 µs. The view uses a square-root scale, so that small peaks are visible.

Amiga MFM tracks use the same rules, with the Amiga sector header.

A Greaseweazle read (`read_floppy()` of core) makes the same map from the flux of the last try of each track side. A sector that an earlier try read well is good.

## Disc images

Dub reads the image in blocks of 64 sectors on a worker thread. For each raw sector:

1. No sync pattern (`00 FF×10 00`) in a data track: unreadable.
2. Mode byte 1: EDC over bytes 0 to 2063, at byte 2064.
3. Mode byte 2: the form bit (0x20) of the sub-header gives Form 1 (EDC over bytes 16 to 2071, at byte 2072) or Form 2 (EDC over bytes 16 to 2347, at byte 2348; 0 is no EDC).
4. User data with zeros only: empty.

Sectors in an audio track are audio. The sectors before the start of a track are pregap. The EDC uses a slicing-by-8 CRC table. A cell takes the worst class of its sectors in this order: errors, lost, data, empty.

### Disc surface

- The data area of a 120 mm disc goes from a radius of 25 mm to 58 mm. The view keeps these parts of the radius of the disc.
- The disc turns at a constant linear speed, so each sector takes the same area. The sector at a part f of the disc goes at the radius sqrt(r0² + f × (r1² − r0²)), where r0 and r1 are the inner and the outer radius.
- The view draws rings of 4 pixels. A cell of the outer ring is about 2 degrees.
- The capacity of the disc is the smallest standard disc that holds the image: CD 74, 80 or 99 minutes, DVD with one or two layers, BD with one, two or three layers. An image with an audio track or raw sectors is a CD.

### File layer

1. Each data sector starts as "not in a file". Audio, pregap and gap sectors keep their class.
2. For the first data track of each session, Dub opens UDF when the track starts at sector 0 and has UDF, else ISO 9660 at the start of the session (Joliet and Rock Ridge names when they are there).
3. The extents of the root folder, of each folder and of each file get their class. The extents give absolute sector numbers, so the volume reads through `DiscUserSource`, where block N is sector N.
4. The first 16 sectors of the session are the system area. The sectors from there to the first extent that are not in a file are the volume records (volume descriptors, path tables, UDF descriptors).
5. Dub keeps at most 500 000 extents for the names under the pointer.

## Benchmarks

| Benchmark | Library | What it measures |
| --- | --- | --- |
| `BM_FluxSideMap` | core `dc_fs` | Map of one decoded flux track side |
| `BM_CdEdc` | core `dc_fs` | EDC of raw CD sectors |
| `BM_ClassifyRawSectors` | Dub engine | Classification of raw sectors, with and without the EDC check |
| `BM_LinearMapCells` | Dub engine | Cells of a full DVD map for one view width |
| `BM_MapFileAt` | Dub engine | The file of each cell of a DVD map with 20 000 files |
