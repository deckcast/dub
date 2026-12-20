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

- The view draws the disc to scale: a radius of 60 mm, the center hole at 7.5 mm, and the data area from r0 to 58 mm. r0 is 25 mm on a CD and 24 mm on a DVD or BD.
- The disc turns at a constant linear speed, so each sector takes the same area a. The view sets a so that the last sector of a full disc of the capacity is at 58 mm: a = π × (58² − r0²) / capacity.
- Sector s from the start of the data area is at the radius r(s) = sqrt(r0² + s × a / π), and at the turn frac((r(s) − r0) / p), where p is the track pitch: 1.6 µm on a 74-minute CD, 1.5 µm on an 80-minute CD, 1.4 µm on a 99-minute CD, 0.74 µm on a DVD, 0.32 µm on a BD. On a CD, s = LBA + 150.
- The radius is near the real radius. The angle is an estimate: an error of 1 % in the pitch moves the outer sectors by hundreds of turns, and the image does not keep the real pitch. Also, the start of the spiral has no fixed angle to the matrix code.
- The view puts each sector into a polar grid of rings of 2 pixels and 360 angle cells (`raster_disc()`). Each grid cell has the color of its worst sector. The grid calculates the exact radius at the start of each run of 64 sectors and steps the ring and the angle in the run by the slope of the spiral. This removes most square roots; the error is less than a hundredth of an angle cell.
- The pointer finds the turn of the track nearest to the point (`DiscSpiral::block_at()`). Up and down go one grid ring out and in.

### Measured angles

- `LinearMap::set_dpm()` keeps the DPM data of the image (`fs::DiscImage::dpm()`). `disc_spiral(map, true)` gives a spiral that takes the turn of each sector from the DPM data (`formats::DpmData::turns()`), linear between two entries. The radius stays the radius of the model. A sector outside the DPM data gets the turn of the model.
- `DiscSpiral::block_at()` finds the sector of the model at the radius, then the sector near it whose measured turn is the turn of the point (`formats::DpmData::lba_at()`).
- `raster_disc()` stops each run of 64 sectors at the next DPM entry, so the angle in a run stays linear.
- The rip (`rip_image()` with `measure_dpm`) calls `RawSectorReader::set_dpm_speed(true)` (SET CD SPEED, 10x, CAV), measures with `ReaderDpmProbe` and `cd::measure_dpm()`, writes the DPM file, then sets the speed back. A failure or a cancel of the measure keeps the image and sets `dpm_problem`. `read_cd_image()` keeps the DPM data in an MDS file, or copies the DPM file next to another container. The method of the measure is in the core document `docs/modules/cd-dpm.md`.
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
| `BM_RasterDisc` | Dub engine | Polar grid of the disc surface of a full single-layer DVD |
| `BM_RasterDiscDpm` | Dub engine | Polar grid of a 74-minute CD with measured angles |
| `BM_DpmTurns` | core `dc_cd` | Measured angle of each sector of a 74-minute CD |
| `BM_LinearMapCells` | Dub engine | Cells of a full DVD map for one view width |
| `BM_MapFileAt` | Dub engine | The file of each cell of a DVD map with 20 000 files |
