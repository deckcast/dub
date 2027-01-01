# The window program

`deckcast-dub` is the window program of Dub. It uses the `dc_ui` toolkit and the rip engine.

![The start page](images/start-page-light.png)

## Layout

On Windows, Dub asks for administrator rights with the UAC prompt when it starts, because USB drives, memory cards, partitions and forensic mode need them. Click **Yes**. If you click **No**, Dub starts without them and shows a notice. To stop the question, clear **Tools › Ask for administrator rights at start**. `--no-elevate` starts Dub without the question one time.

The window has these parts. See the interface plan in [roadmap.md](roadmap.md#interface-plan).

| Part | Contents |
| --- | --- |
| Menu bar | **File** (New, Open, Open folder, Save, Save as, Import CUE sheet, Settings, Quit; New, Open, Save, Save as and Import CUE sheet work on the CD project of Create › Audio CD), **View** (the start page, the tabs, and **Theme**: Same as the system, Dark, Light, and Swap dark and light), **Convert** (Disc image, Audio files, Floppy or disk image, Pictures and Video files), **Tools** (Checksums..., File manager menus..., Database..., Forensic mode and, on Windows, Ask for administrator rights at start) and **Help** (About DeckCast Dub). Ctrl+N, Ctrl+O, Ctrl+Shift+O, Ctrl+S, Ctrl+Shift+S, Ctrl+Shift+D (swap dark and light) and Ctrl+Q are the default hot keys. You can change the hot keys in the settings window. The menu items without a function at this time are disabled |
| Header | **Start** (the start page), the tabs **Create**, **Copy**, **Burn**, **Explore** and **Convert**, **Forensic mode** (only while it is on; click it to turn it off) and **Database...** |
| Sub-tabs | The pages of the tab, grouped by media: Floppy, CD, DVD and Any, with a line between the groups. The row shows while the pointer is over the tabs or the sub-tabs, or while the keyboard focus is in them, and hides 0.4 s after the pointer leaves. Screenshots keep the row on the screen. Create: Audio CD, DVD-Video menus, DVD programming, SACD master, DVD-Audio, Data disc, Photo CD, Floppy, Image file, Folder. Copy: CD or DVD, SACD image, Photo CD, Floppy. Burn: Disc or floppy, USB drive. Explore: Files, Sessions, Lost files, Checksums, Forensic image, Partitions. Convert: Disc image, Audio files, Floppy or disk image, Pictures, Video files |
| Devices | The drives. Click a drive to show its page |
| Jobs | The job that runs, with its progress |

Dub starts in the dark or light mode of the system, and changes when the system changes. To always use one mode, select **View › Theme › Dark** or **Light**.

The start page shows the five tasks. To start Dub on the last page that you used, clear **Show this page when Dub starts**.

At this time, **Copy › CD or DVD** rips an audio CD, **Copy › SACD image** copies the tracks of an SACD image, **Copy › Photo CD** copies the pictures of a Photo CD image, **Copy › LaserDisc or tape** decodes the raw captures of LaserDiscs and VHS tapes, and shows and exports decoded captures, **Create › Photo CD** makes a new Photo CD image from pictures, **Create › Data disc** builds a data image from files and folders, **Burn › Disc or floppy** writes an audio CD from a CUE sheet, **Explore › Checksums** writes and checks checksum files, **Explore › Forensic image** writes and verifies E01, Ex01 and L01 images, **Explore › Partitions** reports, changes and formats the partitions of a drive or a disk image, **Convert › Disc image** converts a disc image to another container, and **Convert › Audio files** converts audio files to another format. The other pages tell what they will do and the milestone of the roadmap that adds them.

![Copy › CD or DVD during a rip of the demo disc](images/main-window-light.png)

## Rip a CD

1. Click **Copy**, then **CD or DVD**.
1. When the window opens, choose a database in the dialog **Connect to a database?**, or click **No database** to work with the files only. **Database...** shows the dialog again. See [library.md](library.md#connect-to-a-database).
2. Put an audio CD in the drive. The program reads the disc when it starts. Click **Read disc** after you change the disc.
3. The fields and the track table show the CD-TEXT of the disc. A disc with no CD-TEXT shows empty titles.
4. To get the album data online, click **Look up online**. The program finds the releases of the disc at MusicBrainz from its TOC. When MusicBrainz has one release, the fields get its data at once. When it has more than one release, the list **Choose the release** shows the front cover, the artist, the title, the date, the country, the label, the catalogue number, the barcode and the media of each release. Click **Use** next to the correct release.
5. To find a release that the TOC does not find, click **Search...**. Type the artist, the album title, the barcode or the catalogue number, and click **Search**. Then click **Use** next to the release in the list. The program gets the tracks of the release and uses the medium that fits the disc.
6. Click **Use CD-TEXT** to show the CD-TEXT of the disc again.
7. Change the album artist, the album title, the year and the genre if necessary. Select a track in the table to change its title, its artist and its songwriter. The fields and the table are the data that the rip writes: the tags, the CUE sheet, the CD-TEXT file of an image and the library.
8. Select the format, the gap mode and the output folder. Type the folder, or click **Browse...** to choose it in the folder dialog. When a database is connected, keep **Add to library** on to add the files to its library. See [library.md](library.md).
9. Select the options of the rip. See the table below.
10. Click **Start ripping**. The Status column shows the progress of each track as a bar and a percentage. **Cancel** stops the rip.

| Option | Function |
| --- | --- |
| **Test and copy** | Reads each track two times and compares the CRCs. The rip takes twice as long. The Status column shows "Testing" during the first read, then "test OK" or "Test differs". The default is off |
| **Repair with CTDB** | Repairs the files with the data of the CUETools database when the rip has errors that it can repair. The result notice gives the number of repaired sectors. The default is on |
| **Send to CTDB** | Sends each good rip to the CUETools database. It sends the checksums, the repair data, the drive name, the catalogue number, the artist and the title. It sends no audio and no personal data. The result notice gives the answer. The default is off |
| **Decode HDCD** | See below |
| **Read offset** | The read offset correction of the drive in samples. Dub fills it from the AccurateRip drive offset list when it reads a disc, until you type an offset |
| **Find offset...** | Finds the read offset with the disc in the drive and the drive offset list. The dialog shows the result, and a button such as **Use +6** puts the offset in the field. Do this with two or more discs that AccurateRip has |

See [discs.md](discs.md) for CTDB and read offsets.

The status bar shows the kind of the disc: Audio CD, CD+G, CD+EG, CD+MIDI (or graphics and MIDI), CD-i, Enhanced CD, Mixed-mode CD, Data CD, or the media of a DVD or a BD. For a CD+G or CD+EG disc, the rip also writes a `.cdg` file next to each audio file. For a CD+MIDI disc, it writes a `.mid` file next to each audio file with MIDI data. Turn on **Disc image** to rip a disc image of all sessions in place of track files (Read mode). The list next to the box selects the container: BIN/CUE (with SUB and CDT files), CloneCD, Alcohol 120%, Nero, ISO, Toast, CDR or DMG. A container other than BIN/CUE is converted from a rip in a temporary folder. A log file next to the image names the unreadable and suspicious sectors. **Measure angles (DPM)** times reads of the disc after the rip to find the angle of each sector, for the disc surface of the sector map (see [sector-maps.md](sector-maps.md#measured-angles-dpm)). For a CD-i disc or a disc with no audio, **Disc image** is always on, and the button is **Rip disc image**. A DVD or a BD shows its media (for example DVD-ROM) in the status bar and always goes to an ISO file: Dub reads each 2048-byte sector with READ (10), reads a failed block again one sector at a time with software retries, and writes a log next to the ISO file with the sectors that it could not read. These sectors are zeros in the file. See [discs.md](discs.md).

The rip finds HDCD in each track. The Status column then adds "HDCD", and the log names the tracks. The files keep the audio of the disc. Turn on **Decode HDCD** to also write a decoded 24-bit file of each HDCD track in the folder `HDCD 24-bit`. See [engine.md](engine.md#hdcd). Track 6 of the demo disc has HDCD.

## Copy an SACD image

![Copy › SACD image with a test image](images/sacd-page-light.png)

1. Click **Copy**, then **SACD image**.
2. Type the path of the image file (`.iso`) and click **Read image**, or click **Browse...** to choose it. The page shows the album, the areas and the tracks of the image. The image must not be encrypted.
3. If the image has a stereo area and a multi-channel area, select the area in the list.
4. Select the format: **DSF**, **DSDIFF** or **FLAC**. For FLAC, select 88.2 kHz or 176.4 kHz. For a DST area, DSDIFF keeps the DST frames as they are, and DSF and FLAC decode them.
5. Select the output folder. Turn on **Replace files** to write over files that exist.
6. Click **Copy tracks**. The Status column shows the progress of each track. **Cancel** stops the copy.

When the image does not have all frames of a track, Dub writes DSD silence in their place, and the Status column gives the number of missing frames. See [discs.md](discs.md#sacd-images).

## Copy a Photo CD

![Copy › Photo CD with the clean-room test disc](images/photo-cd-page-light.png)

1. Click **Copy**, then **Photo CD**.
2. Type the path of the disc image (`.cue`, `.bin` or `.iso`) and click **Read image**, or click **Browse...** to choose it. The page shows the pictures, their largest size, their rotation and their scan date. Click a picture to see its thumbnail.
3. Select **PNG** or **TIFF**, the size, and **Kodak colours** or **sRGB**. Turn off **Turn upright** to keep the stored orientation. A picture that does not have the size gives its largest size.
4. Select the output folder. Turn on **Replace files** to write over files that exist.
5. Click **Copy pictures**. The Status column shows the size of each file. **Cancel** stops the copy before the next picture.

See [discs.md](discs.md#photo-cd).

## Copy a LaserDisc or tape

![Copy › LaserDisc or tape with a test picture](images/capture-page-light.png)

The page opens decoded captures and the raw captures of LaserDiscs, VHS tapes and S-VHS tapes. See [captures.md](captures.md).

1. Click **Copy**, then **LaserDisc or tape**.
2. Type the path of the capture (`.tbc`, `.cvbs`, `.ldf` or `.lds`) and click **Open**, or click **Browse...** to choose it. The page shows the facts of the capture and its first frame.
3. To look at other frames, move the slider or click the arrows. For a LaserDisc, you can also select a chapter. The text below the picture gives the picture number or the time on the disc.
4. Select what to export: the video, this frame, a sound, or the digital track of a LaserDisc. For a part of the capture, type the first and the last frame.
5. Select the output folder. Turn on **Replace files** to write over files that exist.
6. Click **Export**. **Cancel** stops the export and removes its files.

For a raw capture, the page shows the medium, the system, the length and the digital track of a disc, and the button is **Decode**:

![A raw LaserDisc capture on the page](images/capture-page-raw-light.png)

1. For a part of the capture, type the seconds of the start and the end.
2. Select the output folder.
3. Click **Decode**. Then the page opens the result, and you can look at the frames and export them.

## Make a Photo CD

![Create › Photo CD with five pictures](images/photo-cd-make-page-light.png)

1. Click **Create**, then **Photo CD**.
2. Click **Add pictures...** or **Add folder...**. Dub takes JPEG, PNG, BMP, GIF and TGA files, and Image Pacs (`.pcd`). The pictures of a folder come in the order of their names. The table shows the size of each picture. Click a picture to see it. **Remove** and **Clear** change the list.
3. Select the largest size on the disc (Base, 4Base or 16Base) and **Kodak colours** or **sRGB**. Select the CD-i slideshow: **CD-i: 8 s each** (the default), another time, **CD-i: click to go on**, or **No CD-i viewer**. See [photo-cd-viewer.md](photo-cd-viewer.md).
4. Type the BIN file of the disc image, or click **Browse...**. Dub also writes a CUE sheet with the same name. Turn on **Replace files** to write over files that exist.
5. Click **Make Photo CD**. **Cancel** stops the make.

Burn the BIN and CUE files as a CD-ROM XA disc with a burning program. See [discs.md](discs.md#new-photo-cds).

## Build a data disc

1. Click **Create**, then **Data disc**.
2. Click **Add files...** or **Add folder...**. The table shows each file and folder, with the number of files in a folder and the size. **Remove** and **Clear** change the list. One folder alone gives its contents to the disc, and its name becomes the label. With more items, each one goes into the root folder of the disc.
3. Select the disc in the space list: CD-R 74, 80, 90 or 99 min, DVD-RAM, DVD-5, DVD+R, DVD-R, DVD-9, DVD-R DL, DVD+R DL, BD-R, BD-R DL, BD-R XL TL or BD-R XL QL. The bar and the text next to it show the exact size of the image and the free space on that disc. A warning tells when the files do not fit.
4. Type the volume label, or leave the field empty for the automatic label. Select the file systems (the default is ISO 9660 + UDF) and the UDF revision.
   - Click **Volume header...** to change the other fields of the header: the system, the volume set, the publisher, the data preparer, the application, the copyright, abstract and bibliographic files, and the dates (created, modified, expires, effective) as `YYYY-MM-DD HH:MM:SS`. An empty field keeps the default.
   - Turn on **MP3 disc** to make a disc for CD players and car stereos. The file systems become ISO 9660 + Joliet, each file name gets a play number (`01 - `), and **Boot...** and **Add session...** are off. A warning above the list tells about folders deeper than 8 levels, too many folders or files, and VBR files. **Build and burn** turns off **Leave the disc open**. See [mp3-discs.md](mp3-discs.md).
   - Click **Boot...** to make a bootable disc: the BIOS image with its emulation and the boot information table, the UEFI image, and the hybrid partition table for USB drives with its BIOS code. The space includes the boot images.
5. Type the image file, or a folder for a file with the name of the label. Click **Browse...** to select it. Turn on **Replace the image file** to write over a file that exists.
6. Click **Build image**. Or click **Build and burn**: Dub builds the image, then opens it on **Burn › Disc or floppy**. **Cancel** stops the build and removes the image file.
7. To add the files to a disc that you left open (**Leave the disc open**), click **Add session...**. **Burn › Disc or floppy** opens with the new session. Put the disc in the drive and click **Burn**. Dub reads the last session of the disc, builds a new volume with the new files and the files of the earlier sessions, and writes it after the last session. A new file with the same path replaces the old one. The new session has ISO 9660 (and Joliet when the list has it), without UDF.

The command-line program has the same options. See [cli.md](cli.md#data-images).

## Create from a folder

1. Click **Create**, then **Folder**.
2. Click **Browse...** and select a folder, or type it and click **Examine**. Dub examines the folder and the folders below it. The line below the header gives the kind, the files and the size. The table gives the facts: the CUE sheets, the check of each IFO file of a `VIDEO_TS` folder, the notes, and the file systems of the image.
3. Click a task. Dub shows only the tasks that agree with the folder:

| The folder has | Kind | Tasks |
| --- | --- | --- |
| `VIDEO_TS` with IFO and VOB files | DVD-Video | **Burn as it is** (only when the IFO tables and the VOB files agree), **Make an image**, **Open as a data disc** |
| `AUDIO_TS` with AOB files | DVD-Audio | **Burn as it is**, **Make an image**, **Open as a data disc** |
| `BDMV` and `CERTIFICATE` | Blu-ray | **Burn as it is**, **Make an image**, **Open as a data disc** |
| A CUE sheet with its BIN or audio files | CD image | **Open the CUE sheet**, **Open as a data disc** |
| Audio files only | Audio | **Open as a data disc**, **Make an image**. To master an audio CD, add the files on **Create › Audio CD** |
| Video files | Video | **Open as a data disc**, **Make an image**, **Write to a USB drive**. The DVD-Video project comes in milestone 7 |
| Other files | Data | **Open as a data disc**, **Burn as it is**, **Make an image**, **Write to a USB drive** |

Covers, playlists, logs and checksum files do not change the kind of an audio folder or a CD image. When you select a `VIDEO_TS`, `AUDIO_TS` or `BDMV` folder itself, Dub uses the folder above it.

The tasks open **Create › Data disc** with the folder and the file systems of its kind: UDF 1.02 with ISO 9660 for DVD-Video and DVD-Audio (as players need), UDF 2.50 alone for Blu-ray, and ISO 9660, Joliet and UDF for the other kinds. **Make an image** then builds the image. **Burn as it is** selects the smallest disc that the image fits on, builds the image and opens it on **Burn › Disc or floppy**. **Write to a USB drive** builds the image and opens it on **Burn › USB drive**. **Open the CUE sheet** opens the first CUE sheet on **Burn › Disc or floppy**. See [cli.md](cli.md#examine-a-folder).

## Master an audio CD

![Create › Audio CD with a CUE sheet of three tracks](images/audio-cd-page-light.png)

**Create › Audio CD** masters an audio CD on a disc timeline. Dub decodes each file to 44.1 kHz stereo in memory, on a worker thread.

1. Click **Add audio files...**. Each file goes to the end of the disc with a track marker. The title and the performer come from the tags. Or click **Import CUE...** to replace the timeline with a CUE sheet. **File › New** (Ctrl+N), **File › Open...** (Ctrl+O), **File › Save** (Ctrl+S) and **File › Save as...** (Ctrl+Shift+S) start, open and save a Dub CD project (`.dubcd`). These commands show this page first.
2. Edit the timeline:
   - Click an event to select it. Drag it to move it, also to the other layer. Drag an edge to trim it. Where two events on different layers overlap, Dub makes a crossfade.
   - Drag a track marker (the numbered flag) or an index marker (the triangle). The grey area before a track marker is its pause.
   - Click the ruler or an empty area to set the cursor. **Split** (S), **Track marker** (T) and **Index marker** (I) use the cursor. **Delete** removes the selection.
   - **Snap** snaps to the edges of events, the markers and the cursor. **Ripple** moves the events after an event that you move, trim at the end or delete.
   - Ctrl and the wheel zoom. The wheel scrolls. **Fit** shows the whole disc.
3. Set the gain, the mute and the fades (linear, fast, slow, smooth or sharp) of the selected event, then click **Apply**. Add effects to the event: **EQ (3 bands)** (low shelf at 200 Hz, peak at 1 kHz, high shelf at 5 kHz) or an effect of the DJ effects (filter, echo, reverb, flanger, phaser, gate or bitcrusher).
4. Click a row of the track list, or a track marker, then set the title, the performer, the ISRC, the pause and the flags of the track, and click **Apply**. Set the album title, the performer, the UPC/EAN, CD-Text and the disc length (74 or 80 minutes) in the disc row.
5. Click **Play** (Space) to listen from the cursor. Drag **Shuttle** to play from 2× backward to 2× forward. A double click on the shuttle gives 1×.
6. Click **Check clips** to find runs of full-scale samples. Red lines on the timeline show them.
7. Click **Export DDP...** for a DDP 2.00 fileset with the PQ sheet, **Export WAV + CUE...**, or **Burn...**. **Burn...** writes WAV and CUE to `Audio CD` in the output folder and opens **Burn › Disc or floppy** with the CUE sheet. An export stops when the clip check finds a clip.

Each edit is a named step: the **Undo** and **Redo** buttons show the names (Ctrl+Z, Ctrl+Y). The time format list sets the format of the ruler, the track list and the fields: CD time (mm:ss:ff), SMPTE (24, 25, 29.97 non-drop and drop-frame, 30), samples, seconds or hh:mm:ss.mmm. The status line gives **Project Time Remaining** on the disc. See [engine.md](engine.md) for the project file and [cli.md](cli.md#cd-projects) for the `cd-project` command.

## Write an audio CD

![Burn › Disc or floppy with a CUE sheet of two tracks](images/burn-page-light.png)

1. Click **Burn**, then **Disc or floppy**.
2. Click **Open CUE sheet...**. The sheet can have WAV, FLAC or BIN files. Dub decodes each file one time to find its length and errors. Then the table shows the tracks: the title, the performer, the length, the pregap, the ISRC and the flags. The summary line gives the album, the length of the disc and the catalogue number. The notes below the table tell what Dub changes in the sheet, for example another file extension.
3. Select the drive, the write speed and the number of copies. Turn on **Test write** to simulate the write: the disc stays blank. **CD-TEXT** writes the text of the sheet. **Verify** reads each disc again after its write and compares it with the sheet. Type the write offset of the drive in samples, if you know it.
4. Click **Check disc** to see the disc in the drive: blank, appendable or closed, CD-R or CD-RW, and the free space. Dub checks the disc again after each write. To erase a CD-RW, click **Erase disc...**, then **Erase quickly** (the table of contents, about a minute) or **Erase all of the disc** (as long as a write). Click **Drive tools...** to see the drive (the media that it reads and writes, its features and its DVD region), lock the tray, close a track, the session or the disc, set the read speed or the DVD region, format a BD-RE, or see a sector as hexadecimal bytes. Select the tool, type the value when the tool needs one, and click **Run**. Dub asks before **Close the disc** and the formats. To change the DVD region, type the region again: the drive allows only a few changes.
For a data image (`.iso` or `.udf`) on a DVD-R DL or DVD+R DL, select **Layer break: half** to put half of the data on each layer. **Layer break: drive** keeps the value of the drive, which usually fills layer 0 first.

5. Click **Write disc**. For more than one copy, Dub opens the tray after each disc. Put in a blank disc and click **Write next copy**. **Cancel** stops the copies.

**Cancel** during a write gives a CD-R that you cannot use. See [cli.md](cli.md#audio-cds-from-a-cue-sheet) for the sheets that Dub writes.

**When done** tells what Dub does after the last disc of a job: nothing, open the tray (**eject**), or close Dub. **Log...** shows the log of the jobs of the page: the sheets, each write, the notices, the disc states and the verify results. **Copy** puts the log on the clipboard.

A disc image (`.ccd`, `.mds`, `.nrg`, `.cdi`, `.dmg`, `.toast`, `.cdr`, or a CUE sheet with data tracks) also opens with **Open CUE sheet or image...**. The table shows each track: its mode and session, the length, the pregap, the ISRC and the flags. The summary line gives the container, the sessions, the tracks and the length. Dub writes it to a CD-R or CD-RW with all its sessions. **Leave the disc open** keeps the last session open. **Verify** compares the data tracks. See [cli.md](cli.md#disc-images-to-a-cd).

**Verify disc** compares the disc in the drive with the open sheet. Dub uses the read offset of the **Copy › CD or DVD** page. The notice tells the result, and the log below the tracks gives the shift, the MD5 of the image and of the disc, and the sectors that are not the same. See [cli.md](cli.md#verify-a-disc).

## Write an image to a USB drive

1. Click **Burn**, then **USB drive**. The table shows the USB drives and memory cards: the device, the model, the bus, the size and the mounted volumes. The drive of the system is never in the table. Click **Refresh** after you connect a drive.
2. Click **Browse...** and select the image file (`.iso`, `.img` or another raw image, or a virtual disk: `.vhd`, `.vhdx`, `.vmdk`, `.vdi` or `.qcow2`). Dub writes the sectors of a virtual disk. The line next to the mode list gives the facts of the image: the volume, the files, the partition table, the UEFI boot file and the BIOS boot file. Dub selects the mode that fits the image:
   - **As it is** writes the image from the first sector. Use it for a hybrid ISO (most Linux ISOs) and for a drive image.
   - **Bootable copy for UEFI (FAT32)** makes a FAT32 partition and copies the files of the ISO to it. Dub reads the files from UDF when the ISO has UDF (as a Windows ISO does), else from ISO 9660. A computer with UEFI starts the drive. FAT32 cannot keep a file of 4 GiB or more. When the ISO has one, Dub tells you. For `sources/install.wim` of a Windows ISO, Dub splits it into parts (`install.swm`, `install2.swm`, ...) on the FAT32 partition, and Windows Setup reads the parts. For other files, Dub makes two partitions: a FAT32 boot partition with the files that boot, and an NTFS partition with all the files. When the ISO has `bootmgr` (a Windows ISO), the drive also starts a computer with BIOS (legacy boot). The facts line then shows **BIOS boot file bootmgr**.
3. Select the drives to write. Ctrl+click (Command+click on macOS) selects more than one drive.
4. Turn off **Verify each drive after the write** only if you do not need the check. With it, Dub reads each drive again and compares it with the image.
5. Click **Write**. Dub shows each drive and its volumes and asks you again, because the write removes all data on the drives. Click **Write to the drive**.

In the mode **As it is**, Dub writes the image from the first sector to all selected drives at the same time. In the UEFI mode, Dub makes each drive in turn and reads each file back. The **Status** column shows the result of each drive, and the notice gives the size and the MD5 of the image. **Cancel** gives a drive that you cannot use until you write it again. See [cli.md](cli.md#usb-drives).

### Read a drive to an image

1. Click **Burn**, then **USB drive**, and select one drive in the table.
2. Click **Read to image...** and type the name of the image file. The extension gives the format: `.img` (the sectors as they are), `.vhd` (a dynamic VHD), `.vhdx`, `.vmdk`, `.vdi` or `.qcow2`. A virtual disk keeps only the parts of the drive that are not zeros.
3. With **Verify each drive after the write** on, Dub opens the new image again and compares its MD5 with the MD5 of the drive. The notice gives the size and the MD5.

To restore the image, select it with **Browse...** and write it to a drive as in the steps above.

## Copy an audio CD

1. Click **Copy a disc** at the top of **Burn › Disc or floppy**. Or click **Copy to a disc...** on **Copy › CD or DVD**: this opens the page with the drive of the rip.
2. Select the drive that reads the original in **Read from**, and the folder of the image. The folder must have space for the whole disc (up to 800 MB). Turn on **Keep the image** to keep `copy.bin` and `copy.cue` after the copies.
3. Select the drive that writes, the speed, the copies, **CD-TEXT** and **Verify**, as for a CUE sheet.
4. Click **Write disc**. Dub reads the original securely to the image, with the read offset of **Copy › CD or DVD**. The table then shows the tracks of the original. With one drive, Dub opens the tray: put in a blank disc and click **Write next copy**. With two drives, the first copy starts at once.

Dub writes each copy from the image, never from encoded files. See [cli.md](cli.md#copy-an-audio-cd).

## Convert a disc image

![Convert › Disc image with a mixed-mode CUE sheet](images/convert-image-page-light.png)

1. Click **Convert**, then **Disc image**. The **Convert** menu opens the same page.
2. Type the image file, or click **Browse...**. Then click **Read image**. The page shows the container, the sessions, the tracks and the length, and a table with the session, the type, the start, the length, the pregap and the ISRC of each track. An encrypted DMG shows a **Password** row. Type the password, then click **Unlock**. A wrong password gives a warning, and the row stays.
3. Select the output container in **Output**: BIN/CUE, CloneCD, Alcohol 120%, Nero, DiscJuggler (CDI), IsoBuster (IBP and IBQ), ISO, Toast, CDR, or DMG with zlib, raw, bzip2, LZFSE or LZMA chunks. A DMG compression whose library is not in the build gives an error. The text below the row tells what the output does not keep, for example the sub-channel or the tracks after the first data track. An image without a data track cannot go to ISO, Toast, CDR or DMG. For a DMG output, a password in **Encrypt** encrypts the image with AES-256. Leave it empty for no encryption. A build without AES disables the field.
4. Select the checksum files in the three **Checksum files** rows: CRC-16, CRC-32 (an SFV file), CRC-32C, CRC-64, Adler-32, XXH3-64, XXH3-128, MD5, ED2K, SHA-1, SHA-224, SHA-256, SHA-384, SHA-512, SHA-512/256, SHA3-256, SHA3-512, BLAKE2s, BLAKE2b and BLAKE3. Each one is a file next to the output with a line for each output file. See [cli.md](cli.md#convert-a-disc-image) for the names and the layouts.
5. To check the dump, type DAT files or folders of Redump, TOSEC or No-Intro in **DAT files** (separated by `;`), or click **Add DAT...**. Then click **Check tracks**. The table shows the CRC-32 and the SHA-1 of each track, and the file of the DAT that the track matches. The notice tells **Verified good dump**, **Partial match** or **Not in the DAT files**. Without DAT files, **Check tracks** gives the checksums only. See [cli.md](cli.md#check-a-disc-image) for the rules.
6. To see the sectors of the image, click **Sector map...**. Dub reads all the sectors and shows them on a picture of the disc, from the center to the edge, or in a grid. **Color by** shows the state of the sectors (audio, data, pregap, empty and bad sectors), the tracks, or the files. See [sector-maps.md](sector-maps.md).
7. The output file is next to the input, with the extension of the container. Type another file, or click **Browse...**. Turn on **Replace files** to write over files that exist.
8. Click **Convert**. The bar and the Jobs rail show the progress. **Cancel** stops the conversion, the check or the sector map.

The conversion does not change the input files. The command-line program does the same with `convert`. See [cli.md](cli.md#convert-a-disc-image).

## Convert audio files

![Convert › Audio files with three files](images/convert-audio-page-light.png)

1. Click **Convert**, then **Audio files**.
2. Click **Add files...** and select the files. A folder adds its audio files, also the files of its subfolders. **Clear list** removes all files.
3. Select the format: FLAC, Apple Lossless (ALAC), WAV, AIFF, MP3, AAC, Opus, Ogg Vorbis, DSF or DSDIFF. The list shows only the formats that this build writes.
4. For PCM, select the rate. For FLAC, ALAC, WAV and AIFF, select the bits and the dither. Only WAV takes 32-bit float. For DSF and DSDIFF, select the DSD rate.
5. Type the output folder, or click **Browse...**. With no folder, each output file goes next to its input. Keep **Keep tags** on to copy the tags and the pictures. Turn on **Replace files** to write over files that exist.
6. Click **Convert**. The Status column shows the result of each file. A file that fails does not stop the other files. **Cancel** stops the conversion.

The conversion does not change the input files. The command-line program does the same with `convert-audio`. See [cli.md](cli.md#convert-audio-files).

## Explore the files of a disc image, an archive or a disc

![Explore › Files with a Rock Ridge backup disc](images/explore-files-page-light.png)

1. Click **Explore**, then **Files**.
2. Type the image file, or click **Browse...**. Then click **Open**. The page reads each container that **Convert › Disc image** reads. It opens the last session that has a data track, and reads UDF, ISO 9660 with Rock Ridge, ISO 9660 with Joliet, or HFS and HFS+ (a Mac disc or disk without ISO 9660). The line below the field shows the container, the session, the file system and the label. An encrypted DMG shows a **Password** row. Type the password, then click **Unlock**.
   The page also opens archives: ZIP, 7z, RAR, TAR (also in gzip, bzip2, xz or zstd), CAB, LHA and LZH, XAR, CPIO, AR, RPM, one compressed file (gzip, bzip2, xz, lzma, zstd and others), Windows Installer packages (`.msi`, `.msm`, `.msp`) and other compound files, SquashFS images (`.squashfs`, `.sqfs`, `.sfs`, `.snap`), Compiled HTML Help files (`.chm`), ARJ archives (`.arj`, also self-extracting ARJ programs), and the formats of older Macintosh software: StuffIt (`.sit`, `.sea`, also in `.sit.bin` and `.sit.hqx`), MacBinary, BinHex (`.hqx`), AppleSingle and AppleDouble. StuffIt methods 5 and 8 and encrypted StuffIt files show in the list, but they cannot be extracted. The line below the field shows the format and the name of the archive. An archive with encrypted files shows the files and a **Password** row. Type the password, then click **Unlock** to extract the encrypted files. A Macintosh file with a resource fork shows a second, hidden file `._name`. It holds the resource fork and the Finder type and creator in the AppleDouble format, as macOS writes on drives without forks.
   A disc with more than one file system shows a **File system** row. The list has ISO 9660, Rock Ridge, each Joliet descriptor, ISO 9660:1999, UDF, and HFS or HFS+, also when they point to the same sectors. Select one to show its files. For ISO 9660 and Joliet, the list names the sector of the volume descriptor.
   A hard disk image (for example an E01, Ex01, VHD or VMDK of a disk) shows a **Partition** row with the partitions of its MBR, GPT or Apple partition map. The page opens the first partition with FAT12, FAT16, FAT32, NTFS, exFAT, HFS or HFS+. Select another partition in the list to open it. The list names the file system of each partition. A partition with APFS, or with a damaged file system, shows "Dub cannot read it". A disk with one FAT, NTFS or exFAT volume and no partition table (for example a floppy disk or the image of a USB drive) opens without the row.
3. Double-click a folder to open it. **Up** shows the folder above. Double-click an archive or a disc image in the list to open it in the page. **Back** closes it and shows the folder that holds it again. The line below the field names the file that holds it. The table shows the name, the size, the date and the type of each entry. A Rock Ridge symbolic link shows its target.
   To read a disc, select the drive in **Or the drive**, then click **Open drive**. The line below the field shows "Disc" in the place of the container. **Refresh** lists the drives again.

   The list also has the USB drives and memory cards, after the CD, DVD and BD drives. Dub reads a USB drive and does not unmount it. The line below the field shows "USB drive" in the place of the container. The **Partition** row selects another partition of the drive. Windows needs administrator rights for the read; Linux needs the `disk` group or root.
4. Type the destination folder in **Extract to**, or click **Browse...**. The page suggests a folder next to the image, with the name of the image (and the number of the partition, for a partition of a hard disk, or the name and the number of the file system that you selected). For a disc, the page suggests a folder with the label of the disc in the output folder of the settings.
5. Click **Extract all** for all files, or select rows and click **Extract selected**. With no selected row, **Extract selected** writes the folder on the screen. The bar and the Jobs rail show the progress. **Cancel** stops the extract.
6. To look at a file before you extract it, select it and click **Preview**. The pane on the right plays an audio file (WAV, AIFF, FLAC, MP3, Ogg, M4A and the other formats that FFmpeg reads) with **Play** and **Stop**, shows a JPEG or PNG picture, shows the start of a text file, lists the presets of a MIDI SysEx file of E-mu presets (for example the .EMU files of the Proteus preset libraries), lists the voices of a Yamaha voice bank (DX7 and the 4-operator synthesizers) and the messages of a Roland, Korg or other SysEx file (with the patch, performance or program name of Roland and Korg dumps that hold one, and each program of a bank dump of a Korg TRITON, KARMA, Trinity, MS2000, microKORG or Z1), lists the samples of a MIDI Sample Dump Standard file and plays its first sample with **Play**, lists the presets and samples of an E-mu E4 bank (.E4B) and plays its first sample with **Play**, lists the presets and samples of an E-mu Emulator X bank (.exb; its samples are files in the SamplePool folder), plays the sample of an Emulator X sample file (.ebl), or shows the first 4 KB of another file as bytes. **Close** hides the pane. The preview works for the files of a folder and for recovered files.
7. To get the samples of an E-mu bank or sample file as WAV files, preview the file and click **Save samples as WAV**. Dub writes one WAV file for each sample, with its loop, into a folder with the name of the file in the destination folder. For an Emulator X bank, Dub also copies the sample files of the SamplePool folder next to the bank. The notice tells you which sample files are missing. This button is not available for recovered files.
8. To save a list of the files, click **Save list...** and type a file name that ends in `.txt` (text), `.htm` or `.html` (HTML), or `.xml` (XML). Another extension gets `.txt`. The list holds all files and folders below the folder on the screen, with their sizes and dates.
9. To find deleted files, click **Find deleted files**. To also search the free space for files by their headers (lost files), select **Also search free space** first. The table then shows:
   - The deleted files and folders of a FAT, exFAT or NTFS volume.
   - The files of an earlier session of a disc that a later session deleted or replaced. "Session 1, deleted later" is a file that the last session does not show.
   - The lost files, named with their byte offset, for example `lost_00400000.png`.

   The type column gives the confidence. High means that the data is at the place that the record gives. Medium and low mean that the data can be from another file. "(name guessed)" means that "_" stands for a letter that the volume did not keep. Select rows and click **Extract selected**, or click **Extract all**. Deleted files go into the folder `Deleted files`, lost files into `Lost files`, and the files of session N into `Session N`. A name that exists gets " (2)". **Show folders** shows the folders of the image again.

10. To erase files so that no tool can recover them, click **Secure erase**. It writes over the selected files and folders, the selected deleted files or all free space of a FAT, exFAT or NTFS volume of a USB drive, a memory card or a plain disk image file. Dub asks first. See [secure-file-erase.md](secure-file-erase.md).
11. To add, rename or delete files on a FAT, exFAT or NTFS volume of a USB drive, a memory card or a plain disk image file, click **Change**. Dub asks before a delete. See [usb-file-changes.md](usb-file-changes.md).

Only **Change** and **Secure erase** change the drive or the image. The other commands of the page do not change it, also when it searches for deleted files. A symbolic link becomes a small text file that holds its target. When a file cannot be read, the notice names it, and the other files are written. The command-line program does the same with `files` and `extract`. See [cli.md](cli.md#files-of-a-disc-image).

## Checksums

![Explore › Checksums after a check that found a changed file](images/checksum-page-light.png)

1. Click **Explore**, then **Checksums**, or click **Tools › Checksums...**.
2. Click **Add files...** or **Add folder...**. A folder adds all its files, also the files of its subfolders. **Clear list** removes all items.
3. To write checksum files, select the kinds in **Checksum files**. Type a path in the field to change the place and the name of the checksum files. With an empty field, the place is the same as for the `checksum` command. See [cli.md](cli.md#checksum-files).
4. Click **Write checksum files**. The Digest column shows the first selected kind.

When you add only checksum files, the page checks them. The table shows each line of the checksum files. Click **Check files**. The Status column shows OK, FAILED, MISSING or UNREADABLE for each file. **Cancel** stops the job.

## Make or change a floppy image

1. Click **Create**, then **Floppy**.
2. To make a new image, select the format and type a label, then click **New**. To change an image file, click **Open...** and select an IMA, IMG, VFD, FLP, DSK, ST, MSA, IMZ, SCP, D88 or FDI file, or a track file of a KryoFlux dump (`trackCC.H.raw`).
3. The table shows a folder of the image. Double-click a folder to open it. **Up** shows the folder above. The line above the table gives the format, FAT12 or FAT16, the free space, the label and the file.
4. **Inject files...** and **Inject folder...** copy files and folders of the computer into the shown folder. **Extract...** copies the selected files and folders into a folder of the computer. **Delete** deletes the selected files, and folders with their contents.
5. Type a name in **Name**, then click **Rename** (the selected file or folder), **New folder** or **Set label**.
6. **Load boot sector...** puts the boot code of a 512-byte file in the boot sector and keeps the BIOS parameter block. **Save boot sector...** writes the boot sector to a file.
7. **Sector map...** shows the sectors of the image. For a flux image (SCP or KryoFlux) or a disk that **Read disk** read with a Greaseweazle, the map shows the two sides of the disk with the read quality of each sector, and the flux of the selected track. For all images, the **Disk use** map shows the boot sector, the FAT, the folders, the files and the free space. See [sector-maps.md](sector-maps.md).
8. Click **Save** to write the changes to the file, or **Save as...** to write another file. The extension `.imz` writes an IMZ file (a ZIP file with one image), `.msa` writes an Atari ST MSA file, `.scp` writes an SCP flux image, and `.d88` or `.fdi` writes a PC-98 image. A name of the form `trackCC.H.raw` (for example `track00.0.raw`) writes a KryoFlux dump: one file for each track side, in the folder of the name. The other extensions write the sectors.
9. To use a floppy drive on a Greaseweazle USB adapter, select the adapter in the **Floppy drive** row (**Refresh** lists the adapters again). **Read disk** reads the disk in drive A into a new image; Dub finds the format from the boot sector, tries bad tracks again, and gives the bad sectors in the notice. Then save the image. **Write to disk** writes the open image to the disk in drive A and reads each track back to verify it. **Cancel** stops the job after the current track. The list also has the floppy drives of the system that have a disk (a USB floppy drive or a built-in drive): Dub reads and writes them one track at a time and names each bad sector. With **Stop on disk reading error**, the job stops at the first sector that stays bad.
10. To read many disks, one after the other, use the **Batch read** row. Type the names of the image files, or click **Choose...**: `#` is the number of the disk (`disk###.img` gives `disk001.img`), and `{label}` is the label of the disk. Type the number of the first disk in **First** and the number of disks in **Disks** (0 reads disks until you click **Cancel**). Click **Start batch**. For each disk, the notice asks for it: put the disk in the drive, then click **Next disk**. The line after the buttons gives the result of the last disk. When a disk cannot be read or saved, Dub asks for the same disk again. **Cancel** stops the batch. At the end, the notice gives the number of saved disks and the disks with bad sectors.
11. To make a disk image of another computer, use the **Other computer** row. Select the computer (Commodore Amiga, Acorn (ADFS), Commodore 64 (1541), Apple II or CP/M), or the sampler (Akai S series, Ensoniq EPS and ASR, or Fairlight CMI), and the format, and type the disk name. Click **Add files...** or **Add folder...** to choose what goes on the disk (**Clear** empties the list). Click **Make image...** and select the file. The tooltip of the disk name gives the rules of the names and the file types of the computer. On a computer without folders (C64 and CP/M), a chosen folder gives its files, and a folder in it is an error. For a sampler, add audio files, E-mu banks, folders or the disk images of other samplers: Dub converts all their sounds and puts them on one disk. The notice tells you when a sound was cut. See [Sampler disks](cli.md#sampler-disks) for the formats and the limits.

The command-line program does the same with `floppy` (see [cli.md](cli.md#floppy-images)).

## Make DVD-Video menus

1. Click **Create**, then **DVD-Video menus**. A new project has a main menu with the title of the default theme. **New** starts a new project. **Open...** opens a `.dubdvd` file. **Save** and **Save as...** write it. **Open VIDEO_TS...** opens an existing disc folder as a new project: choose the `VIDEO_TS` folder (or the folder that holds it), then the new project file. Dub copies the video next to the project file, with a progress bar and **Cancel**, then opens the project. The notice names the first command that it could not keep (for example a register command), and how many more.
2. **Add video...** adds a title for each video file, and **Add slideshow...** adds one title from the pictures (5 s for each picture). Each title gets a button on the main menu. When a page has 8 buttons, Dub adds a page with **Previous** and **Next** buttons.
3. Select a title in the list. Type a time in the field (for example `1:30`) and click **Add chapter**. **Scene menu** makes a menu with a button for each chapter (6 on each page) and a **Scenes** button on the main menu. **Delete part** deletes the selected menu, title or playlist, and the links to it. The main menu stays.
4. Select a menu in the list to show its first page on the canvas. **Previous page** and **Next page** show the other pages, and **Add page** adds a page. The blue dashed box is the title safe area and the orange dashed box is the action safe area.
5. Click an item on the canvas to select it. Drag it to move it, and drag the square handle at its corner to change its size. The arrow keys move it by one pixel (ten with Shift), and Delete deletes it. **Add text** and **Add button** add an item. Type the text or the label in the field, and select the link of a button in the list next to it.
6. The menu row sets the shown menu. **Background...** chooses a picture or a video. A video loops under the page on the disc, on the canvas and in the preview. The canvas shows the first frame until Dub has read the video (at most 60 s, at 12 frames a second). **Music...** chooses the music, which plays once from the start of the menu. **No background** and **No music** remove them. Type a time in **Length** (for example `0:30`), or leave it empty for the longer of the video and the music (10 s for a menu with only moving buttons). A picture or a button whose picture is a video moves too. A scene button plays its chapter. The canvas shows the pictures of the project.
7. The line under the canvas gives the problems of the rules check: too many buttons, text outside the safe area, chapters less than 1 s apart, and links that go nowhere.
8. Click **Preview** to try the disc as a DVD player does. The arrow keys move the highlight, Enter presses the button (the highlight shows the activated colours for 0.25 s), and Esc is the menu key. The mouse selects and presses buttons too. A title shows its name and its time. **Stop preview** goes back to the editor.
9. Click **Encode...** and select a folder. Dub writes an MPEG-2 file for each title (`TITLE_01.mpg` and on), with the video rate that puts all titles on the disc. The bar shows the progress and **Cancel** stops the encode. The edit controls and **Preview** are off while the encode runs.
10. Click **Make VIDEO_TS...** and select a folder. Dub draws each menu page as the canvas shows it (the background, the pictures, the text and the labels), encodes the titles and the menus, and writes the `VIDEO_TS` and `AUDIO_TS` folders. A DVD player or a player program such as VLC plays the folder. The bar shows the stage (titles, menus, `VIDEO_TS`) and **Cancel** stops it.
11. Click **Make disc image...** and type the name of the `.iso` file. Dub uses the last `VIDEO_TS` folder that it made, or asks for the folder that holds `VIDEO_TS`. The image is an ISO 9660 and UDF bridge with the files in DVD order. A DVD-9 image gets its layer break at the start of a video unit of a title. The notice gives the size and the layer break. **Cancel** stops it.
12. Open the image on **Burn › Disc or floppy** to burn it. Select **Half** in **Layer break** for a DVD-9: Dub then uses the layer break of the DVD-Video.

### Program the DVD

1. Click **Create**, then **DVD programming**. The page shows the scripts of the project that is open on **DVD-Video menus**.
2. Click **Add script**. Type a name in the field next to the script list. **Delete script** deletes the shown script and the links to it.
3. **Blocks** shows each command as a sentence. **Add set** and **Add jump** add a command after the selected command. **Delete**, **Up** and **Down** change the list. Select a command to change it in the row under the buttons: the register, the operation and the value of a set (a number, `r1` or `s8`), or the condition and the link of a jump.
4. **Text** shows the same commands as text (see [cli.md](cli.md#dvd-video-projects)). Each change that is valid goes into the project. A line that is not valid shows its error under the text, and the project does not change.
5. On **DVD-Video menus**, select **Script: NAME** in the link list of a button, or select a script in **Start script** to run it before each page of the shown menu. **Preview** runs the scripts.

The command-line program does the same with `dvd` (see [cli.md](cli.md#dvd-video-projects)).

## Make a Video CD

![Create › Video CD with two titles](images/video-cd-page-light.png)

1. Click **Create**, then **Video CD**. **Open...** opens a `.dubvcd` file, or a `.dubdvd` file as a Video CD.
2. Select **Video CD** or **Super Video CD**, and **NTSC** or **PAL**. A Super Video CD has a better picture, but it holds less video and fewer players read it. **Video kbit/s** sets its video rate. The rate of a Video CD is always 1150.
3. Add videos, slideshows, chapters and scene menus, and change the menu pages, as for a DVD (see [Make DVD-Video menus](#make-dvd-video-menus)). A Video CD has no start scripts.
4. Type an **Album ID** if the disc is part of an album (A to Z, 0 to 9 and `_`). **CD-i player** puts the [CD-i player](vcd-cdi-player.md) on a Video CD. **Files...** selects a folder whose files go on the disc for computers, and **No files** removes it.
5. Click **Preview** to try the disc as a Video CD player does. The menus show the number of each button. Type a number, or click a button. Right is Next, Left is Previous, Esc is Return, Enter is Default, and End goes to the end of the title. When a number can have a second digit, Dub waits 2 s for it.
6. Click **Make disc image...** and type the name of the `.bin` file. Dub draws the menus with their numbers, encodes the titles and the menus, and writes the BIN file and its CUE sheet. It does not encode an MPEG file that already agrees with the disc format. **Cancel** stops it.
7. Click **Burn...** to open the CUE sheet on **Burn › Disc or floppy**. If the project has no image, or if you changed it, Dub makes the image first.

The command-line program does the same with `vcd` (see [cli.md](cli.md#video-cd-projects)).

## Master an SACD album

1. Click **Create**, then **SACD master**. The page starts with a new project: one hybrid disc with a stereo area.
2. Click **Add files...** and select DSF, DSDIFF or PCM files (WAV, FLAC, AIFF and the other files that Dub plays). Each file becomes a clip and a track at the end of the shown area. Dub changes PCM to DSD64 when it makes the master.
3. Type the album title, the album artist and the disc image name (A to Z, 0 to 9 and `_`).
4. Select **Stereo** or **Multi-channel** to show an area. The list next to it removes the multi-channel area or sets it to 5 channels or to 6 channels (with LFE).
5. Select a track. Type its title, performer and ISRC in the row under the tracks. Type the gain of its clip in dB (-60 to 20) and the fades as `MMM:SS:FF` (75 frames each second). A clip with no gain and no fades keeps its DSD bits. **Up**, **Down** and **Remove** change the list.
6. Click **Check**. The list under the tracks shows the errors and the warnings of the rules check.
7. Click **Make master...** and type the name of the `.dff` file. Dub checks the disc, then writes the DSDIFF Edited Master of the shown area, with a marker at each track and index. The bar shows the progress, and **Cancel** stops the job.
8. Click **Make SACD image...** and type the name of the `.iso` file. Dub checks the disc, then writes the SACD disc image of all areas, with no encryption. The multi-channel area is coded with DST. The notice shows the size and the DST frames.
9. Click **Make CD layer...** and select a folder. Dub writes the CD layer of the stereo area: a 16-bit WAV file for each track, `album.cue`, and a DDP fileset in the `DDP` folder. Each track must have at least 4 s. Dub does not replace files that exist.
10. Click **Make audio DVD...** and type the name of the `.iso` file. Dub writes a DSF file for each track of each area into a folder with the name of the image, next to it, then builds the DVD image of that folder. The notice tells if the image needs a dual-layer DVD.
11. **Save** and **Open...** keep the project in a `.dubsacd` file.

The command-line program does the same with `dsd` (see [cli.md](cli.md#sacd-projects)).

## Make a DVD-Audio disc

1. Click **Create**, then **DVD-Audio**. The page starts with one empty group.
2. Click **Add audio files...** and select the files of the first group (FLAC, WAV, AIFF and the other files that Dub plays). The first file sets the format of the group: its sample rate (or 48 kHz or 44.1 kHz when DVD-Audio does not have it), 24 bits, and mono, stereo or the surround layout of its speakers (for example 5.1).
3. Change the rate, the bits, the speakers (mono, stereo, 5.1 and the other channel layouts) or the format of channel group 2 (the same, 16 bits, half rate, or both) in the lists under the tracks. **Make DVD-Audio** stays off for a format above 9.6 Mbit/s. The **Order** list selects the order of the surround samples: the order of dvda-author (default) or channel groups. Select a track to show the format of its group.
4. Click **New group** to start the next group, then add its files. A disc has 1 to 9 groups and at most 99 tracks. The tracks of a group play without gaps.
5. Type the folder for `AUDIO_TS`, and the name of the disc image. Clear **Disc image** for the folder alone.
6. Click **Make DVD-Audio**. Dub counts the samples of each file, writes `AUDIO_TS` (and an empty `VIDEO_TS`), then builds the image. The bar shows each step. Burn the image, not the folder: `AUDIO_PP.IFO` holds the sectors of the image.

The disc has LPCM audio only. The order of the surround samples is not checked on a player yet. There is no menu, no still pictures, no text and no MLP. The command-line program does the same with `dvda` (see [cli.md](cli.md#dvd-audio)).

## Forensic image

1. Click **Explore**, then **Forensic image**.
2. Type the source, or click **Browse...** for a disc image or a file, or **Folder...** for a folder. A disc image gives an E01 or Ex01 image of its first data track. A folder or a file gives an L01 image. A folder selects **L01**; a disc image selects **E01** when **L01** was selected.
3. Select the format (**E01**, **Ex01** or **L01**) and the compression (**Fast**, **Best** or **None**).
4. Type the case facts: **Case number**, **Evidence**, **Examiner**, **Description** and **Notes**. The image keeps them. The acquisition date is the time now.
5. The image file is next to the source, with the name of the source and the extension of the format. Type another file, or click **Browse...**. A large image gets more segment files (.E02, .E03 and on).
6. Click **Make image**. The bar and the Jobs rail show the progress. **Cancel** stops the job. The table shows the segment files, the size of the media data, and the MD5 and SHA-1 digests that the image keeps.
7. To check an image, type it in **Verify**, or click **Browse...**. After **Make image**, the field has the new image. Click **Verify image**. The page reads each chunk and compares the MD5 and SHA-1 digests with the stored digests. For an L01 or Lx01 image, it also compares each file with its stored MD5 digest. The table shows the case facts, the chunks, the digests, and the files that do not agree. The notice tells **Verified**, **Not verified** or **No stored digest**.

The page does not change the source. The command-line program does the same with `forensic` and `forensic-verify` (see `deckcast-dub-cli help`).

## Partitions

**Explore › Partitions** is a partition editor in the style of GNU GParted for a USB drive, a memory card or a disk image file. It shows a disk map and the partition list, reads and writes all the table types of GNU Parted, creates, deletes, moves and resizes partitions (and grows or shrinks their FAT, exFAT, NTFS, ext, HFS+ and swap file systems, and grows XFS), formats them as FAT32, exFAT or NTFS, and gives the forensic report. The changes wait in a queue until Apply, which asks first. See [partitions-details.md](partitions-details.md#in-the-window).

## File manager menus

Click **Tools › Forensic mode** to stop all writes to drives and to stop the system from mounting the drives that you connect. See [forensic-mode.md](forensic-mode.md).

To open Dub projects and disc images with a double click or with **Open with**, select **File › Settings...** and the page **File types**. See [file-types.md](file-types.md).

Click **Tools › File manager menus...** to add the items **Checksums** and **Convert** to the right-click menu of your file manager. Click **Add menus**. Click **Remove menus** to remove them. The items are for your user only. See [file-manager.md](file-manager.md).

## About

Click **Help › About DeckCast Dub** to show the About box. The About box shows the version, the source code URL, the full licence text and the third-party components with their versions, licences and notices. **Copy all notices** puts all the texts on the clipboard. See `external/core/docs/about.md`.

## Status of a track

| Status | Meaning |
| --- | --- |
| Accurate (AR N, CTDB M) | The checksums match. N and M are the numbers of other rips with the same checksum in AccurateRip and in CTDB. Only the databases that have the disc are shown |
| Not accurate (...) | A database has the disc, but no rip in it has this checksum ("no"). The rip can have errors, or the disc is a different pressing |
| Secure | Each sector gave the same data in two or more reads. The disc is not in AccurateRip or CTDB |
| N suspicious | N sectors did not give the same data twice. Read the log |
| ..., HDCD | The track has HDCD codes. The file keeps the audio of the disc |
| ..., HDCD decode failed | The decoded 24-bit file of an HDCD track failed. Read the log |

## Settings

Click **File › Settings...** to open the settings window. On the page **Appearance**, select the mode, the accent color and the size of the text and the controls. On the page **Hot keys**, click a hot key and press the new key. Backspace removes the hot key. Each page of Dub has a command in the list, so you can give it a hot key. The program keeps these choices in `frame.json`, in the same folder as `settings.json`.

You can also change the colors with a theme file. Read "Custom theme colors" in the [dc_ui documentation](https://github.com/deckcast/core/blob/main/docs/modules/ui.md) of core.

The program keeps the output folder, the format, the gap mode, the read offset, **Disc image** and its container, **Decode HDCD**, **Test and copy**, **Repair with CTDB**, **Send to CTDB**, **Add to library**, the SACD format, area and FLAC rate, the Photo CD format, size, colours and **Turn upright**, the size and the colours of a new Photo CD, the write speed, the write offset and **CD-TEXT** of a burn, the output, the checksum files and the DAT files of Convert › Disc image, the format, rate, bits, dither, DSD rate, tags and folder of Convert › Audio files, **Show this page when Dub starts** and the last page in `settings.json`:

| System | Folder |
| --- | --- |
| Windows | `%APPDATA%\DeckCast Dub` |
| macOS | `~/Library/Application Support/DeckCast Dub` |
| Linux | `$XDG_CONFIG_HOME/deckcast-dub` (usually `~/.config/deckcast-dub`) |

## Options

| Option | Effect |
| --- | --- |
| `--demo` | Uses a demo disc in place of the CD drives, and a library in memory for **Shared DeckCast library**. You can try the program without a drive, and your library does not change |
| `--start-page` | With `--screenshot`: draws the start page in place of the rip |
| `--sacd-image FILE` | Opens an SACD image on **Copy › SACD image**. With `--screenshot`: draws that page in place of the rip |
| `--capture FILE` | Opens a capture on **Copy › LaserDisc or tape**. With `--screenshot`: draws that page in place of the rip |
| `--photo-cd-image FILE` | Opens a Photo CD image on **Copy › Photo CD**. With `--screenshot`: draws that page in place of the rip |
| `--photo-cd-pictures DIR` | Adds the pictures of a folder on **Create › Photo CD**. With `--screenshot`: draws that page in place of the rip |
| `--cd-project FILE` | Opens a CD project (`.dubcd`), imports a CUE sheet, or adds an audio file on **Create › Audio CD**. With `--screenshot`: draws that page in place of the rip |
| `--dvd-project FILE` | Opens a DVD project (`.dubdvd`) on **Create › DVD-Video menus**. With `--screenshot`: draws that page in place of the rip |
| `--dvd-preview` | With `--dvd-project`: starts the preview |
| `--vcd-project FILE` | Opens a Video CD project (`.dubvcd`) on **Create › Video CD**. With `--screenshot`: draws that page in place of the rip |
| `--vcd-preview` | With `--vcd-project`: starts the preview |
| `--burn-cue FILE` | Opens a CUE sheet on **Burn › Disc or floppy**. With `--screenshot`: draws that page in place of the rip |
| `--convert-audio PATH` | Adds an audio file, or the audio files of a folder, on **Convert › Audio files**. With `--screenshot`: draws that page in place of the rip |
| `--explore-image FILE` | Opens a disc image on **Explore › Files**. With `--screenshot`: draws that page in place of the rip |
| `--convert-image FILE` | Opens a disc image on **Convert › Disc image**. With `--screenshot`: draws that page in place of the rip |
| `--checksums PATH...` | Adds all the arguments after it on **Explore › Checksums**. When all are checksum files, the page checks them at once. With `--screenshot`: draws that page after the job, in place of the rip |
| `--convert PATH...` | Opens one disc image on **Convert › Disc image**, or adds audio files and folders on **Convert › Audio files**: all the arguments after it |
| `--gather ID PATH...` | The same as `--checksums` (ID `checksums`) or `--convert` (ID `convert`), for Windows Explorer. See [file-manager.md](file-manager.md#windows-explorer) |
| `--database-dialog` | With `--screenshot`: draws the database dialog in place of the rip |
| `--dark`, `--light` | Uses the dark or the light mode, and not the saved choice |
| `--licenses` | Writes the licences and the notices of the third-party components, and stops |
| `--screenshot FILE` | Draws the window with the demo disc during a rip into a PNG file, and stops. It needs no window system |
| `--version` | Writes the version, the source code URL, the licence and the third-party components, and stops |

## Code

| File | Contents |
| --- | --- |
| `app/main.cpp` | The program class, on `dc::app::Application`: the options, the items of the file managers, the administrator rights and the screenshot mode |
| `app/shell.cpp` | The frame, on `dc::app::MainWindow`: the commands, the menu bar, the tabs, the sub-tabs, the rail, the start page and the pages that are not ready |
| `app/main_window.cpp` | The rip widgets on Copy › CD or DVD, the states (no disc, reading, ready, ripping) and the worker thread. It derives from the frame |
| `app/cd_audio_page.cpp` | The page Create › Audio CD: the project, the edit rows, the transport (an audio output with the timeline player) and the worker thread for decode, clip check and export |
| `app/dvd_page.cpp` | The pages Create › DVD-Video menus and Create › DVD programming: the project file, the part list, the page and item rows, the start script, the script list, the rules check, the preview and the encode |
| `app/dvd_script_editor.cpp` | The script editor: the command blocks with their fields, and the text view |
| `app/dvd_menu_view.cpp` | The menu canvas: the frame, the safe areas, the items and their drags, and the preview of a `dvd::Player` |
| `app/cd_timeline_view.cpp` | The disc timeline widget: the ruler, the markers, the two layers, and the drags that move, trim and mark |
| `app/convert_audio_page.cpp` | The page Convert › Audio files: the file list and the conversion on its own worker thread |
| `app/convert_image_page.cpp` | The page Convert › Disc image: the read of the image and the conversion on its own worker thread |
| `app/explore_files_page.cpp` | The page Explore › Files: the open of the image and the extract on its own worker thread, and the folder list on the UI thread |
| `app/dvd_audio_page.cpp` | The page Create › DVD-Audio: the groups and tracks, the format of each group, and the make of the `AUDIO_TS` folder and the disc image on its own worker thread |
| `app/sacd_master_page.cpp` | The page Create › SACD master: the SACD album project, the track editor, the rules check, and the probe and the outputs (the master, the SACD disc image, the CD layer and the audio DVD) on its own worker thread |
| `app/sacd_page.cpp` | The page Copy › SACD image: the read of the image and the copy on its own worker thread |
| `app/capture_page.cpp` | The page Copy › LaserDisc or tape: the open, the decode of the frames and the exports on its own worker thread. While a frame decodes, the page keeps only the last frame that the user asked for |
| `app/photo_cd_page.cpp` | The page Copy › Photo CD: the read of the image with the thumbnails, and the copy on its own worker thread |
| `app/photo_cd_make_page.cpp` | The page Create › Photo CD: the list of pictures with the previews, and the make on its own worker thread |
| `app/burn_page.cpp` | The page Burn › Disc or floppy: the check of a CUE sheet, a data image (`.iso`, `.udf`) or a disc image with sessions, the track table, and each copy on its own worker thread |
| `app/disc_source.cpp` | The drives of the system (with MusicBrainz and AccurateRip) and the demo disc. The demo drive reads the audio of a burn and writes nothing. Its disc is a blank CD-RW that a write closes and an erasure makes blank again |
| `app/app_settings.cpp` | The settings file |

The disc read and the rip run on a worker thread. The worker sends its results to the UI thread with `App::post`. The test `app/tests/main_window_test.cpp` reads and rips the demo disc through the window. The test `app/tests/sacd_page_test.cpp` reads and copies test SACD images through the SACD page. The test `app/tests/sacd_master_page_test.cpp` adds WAV files on the page Create › SACD master, edits the tracks, saves and opens the project, and writes a DSDIFF master, an SACD disc image, the CD layer and the audio DVD. The test `app/tests/dvd_audio_page_test.cpp` makes a DVD-Audio disc of two groups through the page Create › DVD-Audio, with a format change and a disc image, and checks a second make, Clear and a file that does not decode. The test `app/tests/photo_cd_page_test.cpp` reads and copies the clean-room Photo CD disc of core through the Photo CD page. The test `app/tests/photo_cd_make_page_test.cpp` makes a Photo CD from a folder of pictures through the page Create › Photo CD, and reads it back. The test `app/tests/burn_page_test.cpp` opens a CUE sheet on the page Burn › Disc or floppy and writes two copies to the demo drive, with the wait for the second disc. It also checks the disc state of the demo CD-RW before and after a write, and erases it. It runs the drive tools on the demo writer (the drive facts, the tray lock, a sector of a written image, the close of the disc, a region change and a refused BD-RE format). It writes a data image with verify and an open disc, then with **Layer break: half** (the demo disc is then a DVD+R DL), and refuses an image that is not a whole number of 2048-byte sectors. It opens a two-session CUE sheet with data tracks as a disc image, checks the track table, writes it with verify, and refuses a file that is not an image.
