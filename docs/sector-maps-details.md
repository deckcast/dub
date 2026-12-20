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

## Disc images

Dub reads the image in blocks of 64 sectors on a worker thread. For each raw sector:

1. No sync pattern (`00 FF×10 00`) in a data track: unreadable.
2. Mode byte 1: EDC over bytes 0 to 2063, at byte 2064.
3. Mode byte 2: the form bit (0x20) of the sub-header gives Form 1 (EDC over bytes 16 to 2071, at byte 2072) or Form 2 (EDC over bytes 16 to 2347, at byte 2348; 0 is no EDC).
4. User data with zeros only: empty.

Sectors in an audio track are audio. The sectors before the start of a track are pregap. The EDC uses a slicing-by-8 CRC table. A cell takes the worst class of its sectors in this order: errors, lost, data, empty.

## Benchmarks

| Benchmark | Library | What it measures |
| --- | --- | --- |
| `BM_FluxSideMap` | core `dc_fs` | Map of one decoded flux track side |
| `BM_CdEdc` | core `dc_fs` | EDC of raw CD sectors |
| `BM_ClassifyRawSectors` | Dub engine | Classification of raw sectors, with and without the EDC check |
| `BM_LinearMapCells` | Dub engine | Cells of a full DVD map for one view width |
