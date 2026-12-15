# MP3 discs for players

An MP3 disc is a data CD or DVD with MP3 files. CD players, car stereos, DVD players and portable players play it. Dub makes these discs with the **MP3 disc** preset on **Create › Data disc**, or with `build --preset mp3` on the command line.

## Is there a standard?

No. No standard tells how a player reads an MP3 disc. The rules below are the common practice of player makers. They come from these standards and limits:

- **ECMA-119 (ISO 9660)** gives the file system. Players read it, and many read only it. Level 1 gives names of 8 characters, a dot and 3 characters ("8.3"). ECMA-119 permits at most 8 folder levels, and the root folder is level 1.
- **Joliet** (a Microsoft extension of ISO 9660) gives long Unicode names of up to 64 characters. Most players that show file names read Joliet. Players that do not read Joliet use the ISO 9660 names.
- **ISO/IEC 11172-3 and 13818-3 (MPEG audio)** give the MP3 format. Older players play constant bit rate (CBR) files best.
- **ID3v1 and ID3v2** give the tags: the title, the artist and the album. They are part of each file, not of the disc.
- **The Orange Book** gives the CD-R sessions. Many players read only the first session, so a disc for players must have one closed session.

## What the preset does

| Setting | Value | Why |
| --- | --- | --- |
| File systems | ISO 9660 level 1 and Joliet, without UDF | Each player reads ISO 9660. Joliet gives the long names. Old players do not read UDF |
| Sessions | One session, and the disc is closed | Many players read only the first session. The **Add session...** button is off |
| Write | Track at once with one Mode 1 data track on a CD | Mode 1 is the data mode of CD-ROM. Some players do not read Mode 2 (CD-ROM XA) discs |
| File names | A play number in front of each name, such as `01 - Song.mp3` | Players play the files of a folder in name order. The numbers keep the order, also in the 8.3 names (`01___SON.MP3`) |
| Tags | The file data is copied byte for byte | The ID3 tags of each file stay the same |
| Boot images | None | A boot image is not necessary on an audio disc |

### Play numbers

- The files of each folder get numbers in natural name order: `Track 2` comes before `Track 10`.
- When you add more than one item, the files in the root folder keep the order of the list.
- The number has 2 digits, or 3 digits for a folder with more than 99 files.
- A file whose name starts with its number already (`03 Song.mp3` or `03-Song.mp3` as the third file) keeps its name.
- Folder names do not change. Players play the folders in name order.

## Warnings

The preset checks the disc. A warning does not stop the build. The window shows the warnings above the list, and the command-line program writes them after the image path.

| Warning | Limit | Effect on a player |
| --- | --- | --- |
| Folders deeper than 8 levels | 8 levels, the root folder is level 1 | The player does not show the deeper folders |
| Too many folders | More than 99: some players. More than 255: most players | The player does not read all folders |
| Too many files | More than 255: some players. More than 999: most players | The player does not read all files |
| Too many files in one folder | More than 255 | The player reads only the first 255 files of the folder |
| VBR files | Each MP3 file with a variable bit rate | The player shows the wrong time, or cannot seek in the file |
| `.mp3` files that are not MP3 | Each file | The player skips the file |

Dub finds a VBR file from the first 64 KiB of audio after the ID3v2 tag. A `Xing` or `VBRI` tag in the first frame gives VBR. An `Info` tag gives CBR. Without a tag, Dub compares the bit rates of the frames. To remove a VBR warning, convert the file to MP3 with a set bit rate, which gives CBR. For example, use `deckcast-dub-cli convert-audio FILE --format mp3 --bitrate 192`.

## Limits of the check

- The limits are common values. A player can have lower or higher limits. Read the manual of the player.
- The check counts all files, also files that are not audio, such as cover images.
- The check does not read the ID3 tag version. Some old players show only ID3v1 or ID3v2.3 tags.
