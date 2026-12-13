/* SPDX-License-Identifier: GPL-3.0-or-later */
/* player.c: the Dub CD-i Video CD player.
 *
 * Dub puts this program in the CDI folder of each new Video CD, with the play index
 * CDI/VCDPLAY.DAT. The index tells the program which MPEG files to play, from which sector,
 * on which channels, and how the play lists and selection lists of the disc are linked
 * (playback control). The program plays the MPEG sectors with the Digital Video Cartridge
 * and shows a small on-screen text in plane A. The formats are in docs/vcd-cdi-player.md.
 *
 * The MPEG part (mpeg_reset, pack_stream, send_pack and feed) sends each sector to the
 * decoders of the cartridge by DMA. It is adapted from lib/kit/super.c of libcdi in cdi-sdk
 * (clang-retro, commit 3998f26), for a program without writable static data. Those parts are
 * Copyright (c) 2026 the CD-i toolkit's authors and clang-retro contributors, under the MIT
 * license in player/vcd/LICENSE.libcdi.
 *
 * Rules for this file: no writable global or static data (the code is a read-only OS-9
 * module), no C library, and only the short type names from os9.h.
 */
#include "../common/os9.h"
#include "font5x7.h"

/* The display. */
#define WIDTH 384
#define FULL_LINES 280
#define NTSC_LINES 240
#define MAP_BYTES ((u32)WIDTH * FULL_LINES)
#define FCT_LEN 16
#define NONE 0xFFFF

/* The colours of plane A (CLUT7). Colour 0 is the colour key: the MPEG picture shows. */
#define C_KEY 0
#define C_BOX 1
#define C_TEXT 2
#define C_MARK 3

/* The on-screen text: one line near the bottom of the picture. */
#define OSD_X 24
#define OSD_W (WIDTH - 2 * OSD_X)
#define OSD_H 14
#define OSD_MS 3000
#define TEXT_LEN 40

/* The index file. */
#define INDEX_MAX 32768
#define HEADER_BYTES 16
#define ITEM_BYTES 40
#define LIST_BYTES 24
#define LIST_PLAY 1
#define LIST_SELECT 2
#define LIST_END 3
#define ITEM_STILL 1

/* Real-time play. PCB and PCL layouts are in docs/vcd-cdi-player.md. */
#define PCL_BYTES 28
#define PCL_CTRL 0
#define PCL_NXT 6
#define PCL_BUF 10
#define PCL_BUFSZ 14
#define PCL_CNT 24
#define SECTOR_BUF 2336
#define PACK_BYTES 2324
#define RING_VIDEO 0
#define RING_AUDIO 1
#define RING_DATA 2
#define RINGS 3
#define CELLS_VIDEO 32
#define CELLS_AUDIO 16
#define CELLS_DATA 16
#define CELLS_ALL (CELLS_VIDEO + CELLS_AUDIO + CELLS_DATA)

/* The Digital Video Cartridge: video decoder, audio decoder and DMA channel 1 of the 68070. */
#define REG8(a) (*(volatile u8*)(a))
#define REG16(a) (*(volatile u16*)(a))
#define REG32(a) (*(volatile u32*)(a))
#define FMV_STS 0xE0405EUL
#define FMV_IER 0xE04060UL
#define FMV_SCRPOS 0xE04074UL
#define FMV_DECWIN 0xE04078UL
#define FMV_DECOFF 0xE0407CUL
#define FMV_PICS 0xE040A4UL
#define FMV_SYSCMD 0xE040C0UL
#define FMV_VIDCMD 0xE040C2UL
#define FMV_STRM 0xE040C4UL
#define FMA_CMD 0xE03000UL
#define FMA_STRM 0xE03008UL
#define FMA_IER 0xE0301CUL
#define DMA1_CSR 0x80004040UL
#define DMA1_DCR 0x80004044UL
#define DMA1_OCR 0x80004045UL
#define DMA1_SCR 0x80004046UL
#define DMA1_CCR 0x80004047UL
#define DMA1_MTC 0x8000404AUL
#define DMA1_MAC 0x8000404CUL
#define START_PICTURES 5

/* The functions of super_call. */
#define SUPER_FEED 0
#define SUPER_RESET 1
#define SUPER_PROBE 2
#define SUPER_STOP 3

/* The pointer. */
#define PT_Pos 3
#define PTR_CX 360
#define PTR_CY 240
#define STEP 24
#define STEP_GAP_MS 300

/* Keys, from the controller. */
#define K_NONE 0
#define K_NEXT 1
#define K_PREV 2
#define K_RETURN 3
#define K_DEFAULT 4
#define K_SELECT 5
#define K_STOP 6

/* What a play gives back. */
#define R_END 0
#define R_KEY 1
#define R_FAIL 2

/* Exit status. */
#define X_OK 0
#define X_NOVID 0x101
#define X_NOINDEX 0x103
#define X_BADINDEX 0x104
#define X_NODISPLAY 0x105
#define X_NOMEMORY 0x109
#define X_NOCART 0x10A
#define X_NOPLAY 0x10B

/* One ring of play control list cells and their sector buffers. */
typedef struct Ring {
    u8* cells;
    u8* bufs;
    u16 count;
    u16 next;
} Ring;

/* All the state of the player. It lives in memory from F$SRqMem. */
typedef struct Player {
    /* Devices and display. */
    u16 vid;
    u16 ptr;
    u16 lines;
    u16 top;
    u16 fct_a;
    u16 fct_b;
    u16 lct_a;
    u16 lct_b;
    u8* map;
    /* The index. */
    u8* index;
    u16 items;
    u16 lists;
    u16 first_list;
    u16 refs;
    u16 standard;
    const u8* item_base;
    const u8* list_base;
    const u8* ref_base;
    /* The stream. */
    u16 path;
    u16 feeding;
    u16 playing;
    u16 cartridge;
    u32 decwin;
    u32 scrpos;
    u32 fed;
    u32 fed_video;
    u8 vstream; /* the video stream that the decoder takes (0xE0 to 0xEF) */
    u32 waits;
    u32 old_linea;
    u32 started_ms;
    u32 first_ms;
    u32 last_fed;
    u32 last_fed_ms;
    u32 length_ms;
    u16 still;
    Ring ring[RINGS];
    u8 pcb[32];
    u32 cil[RINGS][32];
    /* Input. */
    u16 buttons;
    s16 acc_x;
    s16 acc_y;
    u32 step_ms;
    /* The on-screen text. */
    u32 osd_ms;
    u16 osd_on;
    u16 track;
    char name[32];
    char text[TEXT_LEN];
    u32 fct[FCT_LEN];
    u32 lct[FULL_LINES * 2 * 2];
} Player;

/* From start.s. */
u32 linea_call(u32 function, void* state);
u16 bus_probe(volatile u16* address);
void linea_handler(void);
u32 swap_linea(u32 handler);
u32 super_call(u32 function, Player* p);

/// Sets n bytes at p to v. The compiler can call this for structure copies.
void* memset(void* p, int v, unsigned long n) {
    u8* b = (u8*)p;
    while (n--) *b++ = (u8)v;
    return p;
}

/// Copies n bytes from s to d. The compiler can call this for structure copies.
void* memcpy(void* d, const void* s, unsigned long n) {
    u8* o = (u8*)d;
    const u8* i = (const u8*)s;
    while (n--) *o++ = *i++;
    return d;
}

/// Reads a big-endian 16-bit number.
static u16 be16(const u8* p) {
    return (u16)((p[0] << 8) | p[1]);
}

/// Reads a big-endian 32-bit number.
static u32 be32(const u8* p) {
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

/// Writes a 32-bit number in the byte order of the CPU (big-endian).
static void put32(u8* p, u32 v) {
    *(u32*)p = v;
}

/// Writes a 16-bit number in the byte order of the CPU (big-endian).
static void put16(u8* p, u16 v) {
    *(u16*)p = v;
}

/// Clears a register set.
static void clear(Regs* r) {
    memset(r, 0, sizeof(*r));
}

/// Does one I$SetStt call on a path. Gives the error code, or 0.
static u16 setstt(u16 path, u16 code, u16 fn, u32 d3, u32 d4, u32 d5, u32 d6, Regs* r) {
    clear(r);
    r->d[0] = path;
    r->d[1] = code;
    r->d[2] = fn;
    r->d[3] = d3;
    r->d[4] = d4;
    r->d[5] = d5;
    r->d[6] = d6;
    return os9(I_SetStt, r);
}

/// Opens a path. Gives the path number, or NONE.
static u16 open_path(const char* name, u16 mode) {
    Regs r;
    clear(&r);
    r.d[0] = mode;
    r.a[0] = (u32)name;
    if (os9(I_Open, &r) != 0) return NONE;
    return (u16)r.d[0];
}

/// Closes a path.
static void close_path(u16 path) {
    Regs r;
    clear(&r);
    r.d[0] = path;
    os9(I_Close, &r);
}

/// Reads bytes from a path. Gives the number of bytes read, or 0 after an error.
static u32 read_path(u16 path, void* buffer, u32 bytes) {
    Regs r;
    clear(&r);
    r.d[0] = path;
    r.d[1] = bytes;
    r.a[0] = (u32)buffer;
    if (os9(I_Read, &r) != 0) return 0;
    return r.d[1];
}

/// Sets the position of a path in bytes. Gives the error code, or 0.
static u16 seek_path(u16 path, u32 position) {
    Regs r;
    clear(&r);
    r.d[0] = path;
    r.d[1] = position;
    return os9(I_Seek, &r);
}

/// Gives the size of a file in bytes, or 0 when the system does not tell it.
static u32 file_size(u16 path) {
    Regs r;
    clear(&r);
    r.d[0] = path;
    r.d[1] = SS_Size;
    if (os9(I_GetStt, &r) != 0) return 0;
    return r.d[2];
}

/// Gets memory from the system and clears it. Gives 0 when there is not enough memory.
static void* get_memory(u32 bytes) {
    Regs r;
    clear(&r);
    r.d[0] = bytes;
    if (os9(F_SRqMem, &r) != 0) return NULL;
    memset((void*)r.a[2], 0, bytes);
    return (void*)r.a[2];
}

/// Sleeps for a number of clock ticks.
static void sleep_ticks(u32 ticks) {
    Regs r;
    clear(&r);
    r.d[0] = ticks;
    os9(F_Sleep, &r);
}

/// Gives the time of day in milliseconds. Uses F$Time with ticks (format 3).
static u32 now_ms(void) {
    Regs r;
    u32 rate;
    u32 tick;
    clear(&r);
    r.d[0] = 3;
    if (os9(F_Time, &r) != 0) return 0;
    rate = r.d[2] >> 16;
    tick = r.d[2] & 0xFFFF;
    if (rate == 0) rate = 100;
    return r.d[0] * 1000 + tick * 1000 / rate;
}

/// Gives the time from start to now, in milliseconds. Handles midnight.
static u32 elapsed_ms(u32 start) {
    u32 now = now_ms();
    if (now < start) now += 24UL * 3600UL * 1000UL;
    return now - start;
}

/// Copies a string into the name buffer after a prefix. Gives the length.
static u16 make_name(Player* p, const char* prefix, const char* file, u16 file_max) {
    u16 n = 0;
    u16 i = 0;
    while (prefix[n] && n < sizeof(p->name) - 3) {
        p->name[n] = prefix[n];
        ++n;
    }
    while (i < file_max && file[i] && n < sizeof(p->name) - 3) p->name[n++] = file[i++];
    p->name[n] = 0;
    return n;
}

/// Opens a file on the disc. Tries the name without and then with the ISO 9660 version ";1".
/// Gives the path number, or NONE.
static u16 open_disc_file(Player* p, const char* prefix, const char* file, u16 file_max) {
    u16 n = make_name(p, prefix, file, file_max);
    u16 path = open_path(p->name, 1);
    if (path != NONE) return path;
    p->name[n] = ';';
    p->name[n + 1] = '1';
    p->name[n + 2] = 0;
    return open_path(p->name, 1);
}

/* ---- The cartridge (supervisor mode) ---- */

/// Resets the two decoders and sets the window of the video decoder.
static void mpeg_reset(Player* p) {
    REG16(FMV_SYSCMD) = 0x2000;
    REG16(FMV_SYSCMD) = 0x0100;
    REG16(FMV_SYSCMD) = 0x1000;
    REG16(FMV_IER) = 0;
    REG16(FMA_CMD) = 0x0001;
    REG16(FMA_STRM) = 0;
    REG16(FMA_IER) = 0;
    REG32(FMV_DECOFF) = 0;
    REG32(FMV_DECWIN) = p->decwin;
    REG32(FMV_SCRPOS) = p->scrpos;
    REG16(FMV_VIDCMD) = 0x0008;
    REG16(FMV_STRM) = 0;
    p->vstream = 0xE0;
    p->playing = 0;
}

/// Gives the stream identifier of an MPEG pack: the one after the pack header, or after the
/// system header when there is one. Gives 0 when the sector is not an MPEG pack.
static u8 pack_stream(const u8* pack) {
    u16 skip;
    if (pack[0] != 0 || pack[1] != 0 || pack[2] != 1 || pack[3] != 0xBA) return 0;
    if (pack[15] != 0xBB) return pack[15];
    skip = (u16)(18 + ((pack[16] << 8) | pack[17]));
    if (skip + 4 > PACK_BYTES) return 0;
    return pack[skip + 3];
}

/// Sends one pack to the cartridge by DMA: an audio packet to the audio decoder, all else to
/// the video decoder (which reads the system layer).
static void send_pack(Player* p, const u8* pack, u8 id) {
    u32 t = 200000;
    REG8(DMA1_CSR) = 0xFF;
    REG32(DMA1_MAC) = (u32)pack;
    REG16(DMA1_MTC) = PACK_BYTES / 2;
    REG8(DMA1_SCR) = 0x04;
    REG8(DMA1_OCR) = 0x12;
    REG8(DMA1_DCR) = 0x30;
    REG8(DMA1_CCR) = 0x80;
    if ((id & 0xE0) == 0xC0) {
        REG16(FMA_CMD) = 0x8000;
    } else {
        if ((id & 0xF0) == 0xE0 && id != p->vstream) {
            /* A still is on stream 1 or 2: the decoder takes only the stream it is set to. */
            p->vstream = id;
            REG16(FMV_STRM) = id & 0x0F;
        }
        REG16(FMV_SYSCMD) = 0x8000;
        ++p->fed_video;
    }
    while (!(REG8(DMA1_CSR) & 0x80) && --t) {
    }
    if (!t) ++p->waits;
    ++p->fed;
}

/// Clears the bytes of a pack after the bytes that the drive wrote. The drive gives 2304
/// bytes of an audio sector (as for ADPCM). The last 20 bytes of an MPEG audio pack on a
/// Video CD are zero, so the pack stays correct.
static void clear_tail(u8* pack, u32 count) {
    while (count < PACK_BYTES) pack[count++] = 0;
}

/// Gives the next filled cell of a ring, or NULL.
static u8* filled_cell(Ring* g) {
    u8* c;
    if (g->count == 0) return NULL;
    c = g->cells + (u32)g->next * PCL_BYTES;
    return (c[PCL_CTRL] & 1) ? c : NULL;
}

/// Gives a cell back to the driver and moves to the next one.
static void release_cell(Ring* g, u8* c) {
    put32(c + PCL_CNT, 0);
    c[PCL_CTRL] = 0;
    g->next = (u16)((g->next + 1) % g->count);
}

/// Gives the sectors in the rings to the cartridge while the video decoder can take them.
/// Takes the rings in turn, so that audio and video stay together. Sectors that are not MPEG
/// packs (empty sectors) are dropped. Starts the picture when the decoder has enough
/// pictures, or, for a still, when the play has ended.
static void feed(Player* p) {
    u16 left = CELLS_ALL;
    u16 r = 0;
    u16 idle = 0;
    u8* c;
    const u8* pack;
    u8 id;
    if (!p->feeding) return;
    while (left > 0 && idle < RINGS) {
        Ring* g = &p->ring[r];
        r = (u16)((r + 1) % RINGS);
        c = filled_cell(g);
        if (!c) {
            ++idle;
            continue;
        }
        if (!(REG16(FMV_STS) & 0x2000)) break; /* the decoder is full */
        idle = 0;
        --left;
        pack = (const u8*)be32(c + PCL_BUF);
        clear_tail((u8*)pack, be32(c + PCL_CNT));
        id = pack_stream(pack);
        if (id) send_pack(p, pack, id);
        release_cell(g, c);
    }
    if (!p->playing && (REG16(FMV_PICS) >= START_PICTURES || (p->still == 2 && REG16(FMV_PICS) >= 1))) {
        REG16(FMV_SYSCMD) = 0x0008;
        REG16(FMV_VIDCMD) = 0x0420;
        p->playing = 1;
    }
}

/// Runs one function in supervisor mode (from the line-A handler in start.s).
u32 super_call(u32 function, Player* p) {
    switch (function) {
    case SUPER_FEED:
        feed(p);
        return 0;
    case SUPER_RESET:
        mpeg_reset(p);
        return 0;
    case SUPER_PROBE:
        return bus_probe((volatile u16*)FMV_STS);
    case SUPER_STOP:
        REG16(FMA_CMD) = 0x0001;
        return 0;
    }
    return 0;
}

/// Puts the line-A handler at its vector and keeps the old one.
static void install_handler(Player* p) {
    p->old_linea = swap_linea((u32)linea_handler);
}

/// Puts the old line-A vector back.
static void remove_handler(Player* p) {
    if (p->old_linea) swap_linea(p->old_linea);
}

/* ---- Real-time play ---- */

/// Makes the three rings of PCL cells (video, audio and data sectors) in one memory block.
static bool make_rings(Player* p) {
    static const u16 counts[RINGS] = {CELLS_VIDEO, CELLS_AUDIO, CELLS_DATA};
    u8* cells = (u8*)get_memory((u32)CELLS_ALL * PCL_BYTES + (u32)CELLS_ALL * SECTOR_BUF + 16);
    u8* bufs;
    u16 i;
    if (!cells) return false;
    bufs = (u8*)(((u32)cells + (u32)CELLS_ALL * PCL_BYTES + 15) & ~15UL);
    for (i = 0; i < RINGS; ++i) {
        p->ring[i].cells = cells;
        p->ring[i].bufs = bufs;
        p->ring[i].count = counts[i];
        cells += (u32)counts[i] * PCL_BYTES;
        bufs += (u32)counts[i] * SECTOR_BUF;
    }
    return true;
}

/// Empties a ring and links its cells in a circle.
static void reset_ring(Ring* g) {
    u16 i;
    for (i = 0; i < g->count; ++i) {
        u8* c = g->cells + (u32)i * PCL_BYTES;
        memset(c, 0, PCL_BYTES);
        put32(c + PCL_NXT, (u32)(g->cells + (u32)((i + 1) % g->count) * PCL_BYTES));
        put32(c + PCL_BUF, (u32)(g->bufs + (u32)i * SECTOR_BUF));
        put32(c + PCL_BUFSZ, 1);
    }
    g->next = 0;
}

/// Gives a pointer to item number n of the index.
static const u8* item_at(Player* p, u16 n) {
    return p->item_base + (u32)n * ITEM_BYTES;
}

/// Gives a pointer to list number n of the index.
static const u8* list_at(Player* p, u16 n) {
    return p->list_base + (u32)n * LIST_BYTES;
}

/// Gives reference number n of the index.
static u16 ref_at(Player* p, u16 n) {
    return be16(p->ref_base + 2 * (u32)n);
}

/// Stops the stream that plays. The last picture stays until the next reset.
static void stop_stream(Player* p) {
    Regs r;
    if (p->path == NONE) return;
    p->feeding = 0;
    setstt(p->path, SS_Abort, 0, 0, 0, 0, 0, &r);
    close_path(p->path);
    p->path = NONE;
    linea_call(SUPER_STOP, p);
}

/// Starts to play item n: opens its file, goes to its first sector and starts SS_Play with
/// the channels of the item. Gives false when the file does not open or the play is refused.
static bool start_stream(Player* p, u16 n) {
    const u8* it = item_at(p, n);
    u32 first = be32(it + 24);
    u32 sectors = be32(it + 28);
    u8 video = it[32];
    u8 audio = it[33];
    u32 mask;
    u32 size;
    u16 i;
    Regs r;
    stop_stream(p);
    p->path = open_disc_file(p, "/cd/", (const char*)it, 24);
    if (p->path == NONE) return false;
    if (sectors == 0) {
        size = file_size(p->path) / 2048;
        sectors = size > first ? size - first : 0;
    }
    p->length_ms = sectors * 1000 / 75;
    p->still = it[34] == ITEM_STILL ? 1 : 0;
    for (i = 0; i < RINGS; ++i) reset_ring(&p->ring[i]);
    memset(p->cil, 0, sizeof(p->cil));
    mask = 0;
    if (video < 32) {
        mask |= 1UL << video;
        p->cil[RING_VIDEO][video] = (u32)p->ring[RING_VIDEO].cells;
        p->cil[RING_DATA][video] = (u32)p->ring[RING_DATA].cells;
    }
    if (audio < 32) {
        mask |= 1UL << audio;
        p->cil[RING_AUDIO][audio] = (u32)p->ring[RING_AUDIO].cells;
        if (audio != video) p->cil[RING_DATA][audio] = (u32)p->ring[RING_DATA].cells;
    }
    memset(p->pcb, 0, sizeof(p->pcb));
    put32(p->pcb + 4, 0x7FFFFFFFUL);                /* PCB_Rec: all records */
    put32(p->pcb + 8, mask);                        /* PCB_Chan */
    put16(p->pcb + 12, 0);                          /* PCB_AChan: no ADPCM */
    put32(p->pcb + 14, (u32)p->cil[RING_VIDEO]);    /* PCB_Video */
    put32(p->pcb + 18, (u32)p->cil[RING_AUDIO]);    /* PCB_Audio */
    put32(p->pcb + 22, (u32)p->cil[RING_DATA]);     /* PCB_Data */
    linea_call(SUPER_RESET, p);
    p->fed = 0;
    p->fed_video = 0;
    p->last_fed = 0;
    p->first_ms = 0;
    p->feeding = 1;
    /* SS_Play: d0 = path, d1 = SS_Play, a0 = the PCB. */
    clear(&r);
    r.d[0] = p->path;
    r.d[1] = SS_Play;
    r.a[0] = (u32)p->pcb;
    if (seek_path(p->path, first * 2048) != 0 || os9(I_SetStt, &r) != 0) {
        stop_stream(p);
        return false;
    }
    p->started_ms = now_ms();
    p->last_fed_ms = p->started_ms;
    return true;
}

/// Gives true when the item that plays has ended: the time of its sectors has passed since
/// the first sector came, or no sector came for a second after some came, or nothing came
/// for 5 seconds.
static bool stream_ended(Player* p) {
    u32 now = now_ms();
    if (p->path == NONE) return true;
    if (p->fed != p->last_fed) {
        if (p->last_fed == 0) p->first_ms = now;
        p->last_fed = p->fed;
        p->last_fed_ms = now;
    }
    if (p->last_fed == 0) return elapsed_ms(p->started_ms) > 5000;
    if (elapsed_ms(p->last_fed_ms) > 1000) return true;
    return elapsed_ms(p->first_ms) >= p->length_ms;
}

/* ---- The display and the on-screen text ---- */

/// Writes the first n instructions of p->fct to an FCT, fills the rest with no operation, and
/// links the FCT to line 0 of an LCT.
static void write_fct(Player* p, u16 fct, u16 lct, u16 n) {
    Regs r;
    u16 i;
    for (i = n; i < FCT_LEN; ++i) p->fct[i] = 0x10000000UL; /* no operation */
    clear(&r);
    r.d[0] = p->vid;
    r.d[1] = SS_DC;
    r.d[2] = DC_WrFCT;
    r.d[3] = fct;
    r.d[4] = 0;
    r.d[5] = FCT_LEN;
    r.a[0] = (u32)p->fct;
    os9(I_SetStt, &r);
    setstt(p->vid, SS_DC, DC_FLnk, fct, lct, 0, 0, &r);
}

/// Makes the drawmap and the display tables for a number of display lines. Gives 0, or an
/// error code.
static u16 make_display(Player* p, u16 lines) {
    Regs r;
    u32 size = ((u32)768 << 16) | ((u32)lines * 2);
    p->lines = lines;
    p->top = (u16)((FULL_LINES - lines) / 2);
    if (setstt(p->vid, SS_DM, DM_Creat, 0, 8, size, MAP_BYTES, &r) != 0) return 5;
    p->map = (u8*)be32((const u8*)r.a[0] + 4);
    if (setstt(p->vid, SS_DC, DC_CrFCT, 0, FCT_LEN, 0, 0, &r)) return 6;
    p->fct_a = (u16)r.d[0];
    if (setstt(p->vid, SS_DC, DC_CrFCT, 1, FCT_LEN, 0, 0, &r)) return 6;
    p->fct_b = (u16)r.d[0];
    if (setstt(p->vid, SS_DC, DC_CrLCT, 0, (u32)lines * 2, 0, 0, &r)) return 7;
    p->lct_a = (u16)r.d[0];
    if (setstt(p->vid, SS_DC, DC_CrLCT, 1, (u32)lines * 2, 0, 0, &r)) return 7;
    p->lct_b = (u16)r.d[0];
    return 0;
}

/// Makes plane A a transparent CLUT7 plane over the MPEG picture, with 4 colours for the
/// on-screen text, and shows it. Gives 0, or an exit status.
static u32 setup_display(Player* p) {
    Regs r;
    u16 e;
    u16 line;
    u16 n = 0;
    e = make_display(p, FULL_LINES);
    if (e != 0) e = make_display(p, NTSC_LINES);
    if (e != 0) return 0x100 + e;
    memset(p->map, C_KEY, MAP_BYTES);
    /* FCT A: external video (the MPEG picture) as backdrop and CLUT7 in plane A, display
     * parameters, plane order, plane A transparent on the colour key, the key, full weight,
     * then the colours of bank 0. */
    p->fct[n++] = 0xC0040001UL;
    p->fct[n++] = 0x78000400UL;
    p->fct[n++] = 0xC2000001UL;
    p->fct[n++] = 0xC1000001UL;
    p->fct[n++] = 0xC4FC00FCUL;
    p->fct[n++] = 0xDB00003FUL;
    p->fct[n++] = 0xC3000000UL;
    p->fct[n++] = 0x80000000UL | ((u32)C_KEY << 24) | 0xFC00FCUL;
    p->fct[n++] = 0x80000000UL | ((u32)C_BOX << 24) | 0x101830UL;
    p->fct[n++] = 0x80000000UL | ((u32)C_TEXT << 24) | 0xF0F0F0UL;
    p->fct[n++] = 0x80000000UL | ((u32)C_MARK << 24) | 0xF8D040UL;
    write_fct(p, p->fct_a, p->lct_a, n);
    n = 0;
    p->fct[n++] = 0x78000400UL;
    p->fct[n++] = 0xDC000000UL;
    write_fct(p, p->fct_b, p->lct_b, n);
    setstt(p->vid, SS_DC, DC_WrLI, p->lct_b, 0, 0, 0x40000000UL | (u32)p->map, &r);
    /* LCT A: each display line points at its line of the map (two UCM rows a line). */
    for (line = 0; line < p->lines; ++line) {
        u32* row = p->lct + 4 * (u32)line;
        row[0] = 0x40000000UL | (u32)(p->map + (u32)line * WIDTH);
        row[1] = 0x10000000UL;
        row[2] = row[0];
        row[3] = row[1];
    }
    clear(&r);
    r.d[0] = p->vid;
    r.d[1] = SS_DC;
    r.d[2] = DC_WrLCT;
    r.d[3] = p->lct_a;
    r.d[4] = 0;
    r.d[5] = 0;
    r.d[6] = (u32)p->lines * 2;
    r.d[7] = 2;
    r.a[0] = (u32)p->lct;
    if (os9(I_SetStt, &r) != 0) return X_NODISPLAY;
    setstt(p->vid, SS_DC, DC_Exec, p->fct_a, p->fct_b, 0, 0, &r);
    return 0;
}

/// Fills a box of the map with a colour.
static void fill_box(Player* p, u16 x, u16 y, u16 w, u16 h, u8 colour) {
    u16 i;
    u16 j;
    for (j = 0; j < h; ++j) {
        u8* row = p->map + (u32)(y + j) * WIDTH + x;
        for (i = 0; i < w; ++i) row[i] = colour;
    }
}

/// Draws text with the 5 x 7 font at a scale of 1 (6 x 8 pixels a character).
static void draw_text(Player* p, u16 x, u16 y, const char* text, u8 colour) {
    u16 row;
    u16 col;
    while (*text && x + 6 <= WIDTH) {
        u8 ch = (u8)*text++;
        const u8* glyph = font5x7[(ch >= 32 && ch < 128 ? ch : '?') - 32];
        for (row = 0; row < 7; ++row) {
            u8* out = p->map + (u32)(y + row) * WIDTH + x;
            for (col = 0; col < 5; ++col)
                if (glyph[row] & (0x10 >> col)) out[col] = colour;
        }
        x = (u16)(x + 6);
    }
}

/// Gives the line of the map where the on-screen text goes: near the bottom of the part that
/// shows.
static u16 osd_y(Player* p) {
    return (u16)(p->lines - OSD_H - 16);
}

/// Shows a text in a box near the bottom of the screen, with an optional marked part, for
/// OSD_MS milliseconds (or until the next text when hold is true).
static void show_text(Player* p, const char* text, bool hold) {
    u16 y = osd_y(p);
    u16 n = 0;
    u16 x;
    while (text[n]) ++n;
    fill_box(p, OSD_X, y, OSD_W, OSD_H, C_KEY);
    x = (u16)((WIDTH - n * 6) / 2);
    fill_box(p, (u16)(x - 6), y, (u16)(n * 6 + 12), OSD_H, C_BOX);
    draw_text(p, x, (u16)(y + 4), text, C_TEXT);
    p->osd_on = 1;
    p->osd_ms = hold ? 0 : now_ms();
}

/// Removes the on-screen text when its time has passed.
static void update_text(Player* p) {
    if (p->osd_on && p->osd_ms != 0 && elapsed_ms(p->osd_ms) >= OSD_MS) {
        fill_box(p, OSD_X, osd_y(p), OSD_W, OSD_H, C_KEY);
        p->osd_on = 0;
    }
}

/// Writes a number in decimal with at least two digits. Gives the next free position.
static u16 put_number(char* out, u16 at, u16 number) {
    char digits[6];
    u16 n = 0;
    do {
        digits[n++] = (char)('0' + number % 10);
        number = (u16)(number / 10);
    } while (number && n < 5);
    if (n < 2) digits[n++] = '0';
    while (n) out[at++] = digits[--n];
    return at;
}

/// Copies a string into the text buffer at a position. Gives the next free position.
static u16 put_string(char* out, u16 at, const char* s) {
    while (*s && at < TEXT_LEN - 8) out[at++] = *s++;
    return at;
}

/* ---- Input ---- */

/// Puts the pointer back in the middle of the screen.
static void centre_pointer(Player* p) {
    Regs r;
    if (p->ptr != NONE) setstt(p->ptr, SS_PT, PT_Pos, ((u32)PTR_CX << 16) | PTR_CY, 0, 0, 0, &r);
}

/// Reads the controller and gives one key, or K_NONE. A push of the thumbpad gives one step
/// (next, previous, return or default) for each STEP units of movement, at most one step in
/// STEP_GAP_MS. Button 1 is select, button 2 is return, and the two buttons together stop.
static u16 read_key(Player* p) {
    Regs r;
    u16 now;
    u16 down;
    s16 dx;
    s16 dy;
    if (p->ptr == NONE) return K_NONE;
    clear(&r);
    r.d[0] = p->ptr;
    r.d[1] = SS_PT;
    r.d[2] = PT_Coord;
    if (os9(I_GetStt, &r) != 0) return K_NONE;
    now = (u16)(r.d[0] & 3);
    down = (u16)(now & ~p->buttons);
    p->buttons = now;
    dx = (s16)((s16)(r.d[1] >> 16) - PTR_CX);
    dy = (s16)((s16)(r.d[1] & 0xFFFF) - PTR_CY);
    if (dx != 0 || dy != 0) {
        centre_pointer(p);
        if (p->step_ms == 0 || elapsed_ms(p->step_ms) >= STEP_GAP_MS) {
            p->acc_x = (s16)(p->acc_x + dx);
            p->acc_y = (s16)(p->acc_y + dy);
        }
    }
    if (now == 3 && down) return K_STOP;
    if (down & 1) return K_SELECT;
    if (down & 2) return K_RETURN;
    if (p->acc_x >= STEP || p->acc_x <= -STEP || p->acc_y >= STEP || p->acc_y <= -STEP) {
        s16 ax = p->acc_x < 0 ? (s16)-p->acc_x : p->acc_x;
        s16 ay = p->acc_y < 0 ? (s16)-p->acc_y : p->acc_y;
        u16 key;
        if (ax >= ay)
            key = p->acc_x > 0 ? K_NEXT : K_PREV;
        else
            key = p->acc_y < 0 ? K_RETURN : K_DEFAULT;
        p->acc_x = 0;
        p->acc_y = 0;
        p->step_ms = now_ms();
        return key;
    }
    return K_NONE;
}

/// Does one step of the main loop: feeds the cartridge, updates the text, sleeps one tick and
/// reads a key.
static u16 tick(Player* p) {
    if (p->feeding) linea_call(SUPER_FEED, p);
    update_text(p);
    sleep_ticks(1);
    if (p->feeding) linea_call(SUPER_FEED, p);
    return read_key(p);
}

/* ---- Play items and lists ---- */

/// Shows the track number of an item when it has one.
static void show_track(Player* p, u16 n) {
    u16 track = be16(item_at(p, n) + 36);
    u16 at;
    if (track == 0 || track == p->track) return;
    p->track = track;
    at = put_string(p->text, 0, "Track ");
    at = put_number(p->text, at, track);
    p->text[at] = 0;
    show_text(p, p->text, false);
}

/// Plays item n until it ends or a key in the keys mask (1 << key) comes. Gives R_END,
/// R_KEY (the key in *key) or R_FAIL.
static u16 play_item(Player* p, u16 n, u16 keys, u16* key) {
    u16 k;
    if (n >= p->items || !start_stream(p, n)) return R_FAIL;
    show_track(p, n);
    for (;;) {
        k = tick(p);
        if (k != K_NONE && (keys & (1U << k))) {
            *key = k;
            stop_stream(p);
            return R_KEY;
        }
        if (stream_ended(p)) {
            if (p->still) {
                /* A still: tell the decoder to show the picture it has. */
                p->still = 2;
                linea_call(SUPER_FEED, p);
            }
            p->feeding = 0;
            stop_stream(p);
            return R_END;
        }
    }
}

/// Waits for a number of seconds (NONE: no limit) or for a key in the keys mask. Gives the
/// key, or K_NONE at the end of the time.
static u16 wait_key(Player* p, u16 seconds, u16 keys) {
    u32 start = now_ms();
    u16 k;
    for (;;) {
        k = tick(p);
        if (k != K_NONE && (keys & (1U << k))) return k;
        if (seconds != NONE && elapsed_ms(start) >= (u32)seconds * 1000) return K_NONE;
    }
}

/// Gives the bit mask of the keys that a list links to another list, plus stop.
static u16 list_keys(const u8* l) {
    u16 keys = 1U << K_STOP;
    if (be16(l + 2) != NONE) keys |= 1U << K_PREV;
    if (be16(l + 4) != NONE) keys |= 1U << K_NEXT;
    if (be16(l + 6) != NONE) keys |= 1U << K_RETURN;
    if (be16(l + 8) != NONE) keys |= 1U << K_DEFAULT;
    return keys;
}

/// Gives the list that a key goes to from a list, or NONE.
static u16 list_for_key(const u8* l, u16 key) {
    switch (key) {
    case K_PREV:
        return be16(l + 2);
    case K_NEXT:
        return be16(l + 4);
    case K_RETURN:
        return be16(l + 6);
    case K_DEFAULT:
        return be16(l + 8);
    }
    return NONE;
}

/// Runs a play list. Gives the next list, or NONE to stop.
static u16 run_play_list(Player* p, const u8* l) {
    u16 count = l[1];
    u16 first = be16(l + 18);
    u16 keys = list_keys(l);
    u16 key = K_NONE;
    u16 i;
    for (i = 0; i < count; ++i) {
        u16 res = play_item(p, ref_at(p, (u16)(first + i)), keys, &key);
        if (res == R_KEY) return key == K_STOP ? NONE : list_for_key(l, key);
    }
    key = wait_key(p, be16(l + 12), keys);
    if (key == K_STOP) return NONE;
    if (key != K_NONE) return list_for_key(l, key);
    return be16(l + 4);
}

/// Shows the number that is marked on a selection list.
static void show_choice(Player* p, u16 number, u16 low, u16 high) {
    u16 at = put_string(p->text, 0, "< ");
    at = put_number(p->text, at, number);
    at = put_string(p->text, at, " >  ");
    at = put_number(p->text, at, low);
    p->text[at++] = '-';
    at = put_number(p->text, at, high);
    p->text[at] = 0;
    show_text(p, p->text, true);
}

/// Runs a selection list: plays its background item, then lets the user choose a number
/// with the thumbpad and button 1. Gives the next list, or NONE to stop.
static u16 run_selection(Player* p, const u8* l) {
    u16 count = l[1];
    u16 base = be16(l + 14);
    u16 first = be16(l + 18);
    u16 background = be16(l + 16);
    u16 timeout = be16(l + 10);
    u16 seconds = be16(l + 12);
    u16 keys = (u16)(list_keys(l) | (1U << K_SELECT) | (1U << K_NEXT) | (1U << K_PREV));
    u16 choice = 0;
    u16 key = K_NONE;
    u32 start;
    if (background != NONE && play_item(p, background, keys & ~((1U << K_NEXT) | (1U << K_PREV)), &key) == R_KEY) {
        if (key == K_STOP) return NONE;
        if (key != K_SELECT) return list_for_key(l, key);
    }
    if (count == 0) return timeout != NONE ? timeout : be16(l + 4);
    show_choice(p, (u16)(base + choice), base, (u16)(base + count - 1));
    start = now_ms();
    for (;;) {
        key = tick(p);
        if (key == K_SELECT) break;
        if (key == K_NEXT || key == K_PREV) {
            if (key == K_NEXT)
                choice = (u16)((choice + 1) % count);
            else
                choice = (u16)((choice + count - 1) % count);
            show_choice(p, (u16)(base + choice), base, (u16)(base + count - 1));
            start = now_ms();
        } else if (key == K_STOP) {
            return NONE;
        } else if (key != K_NONE && (keys & (1U << key))) {
            return list_for_key(l, key);
        }
        if (seconds != NONE && elapsed_ms(start) >= (u32)seconds * 1000) {
            p->osd_ms = now_ms();
            return timeout != NONE ? timeout : be16(l + 8);
        }
    }
    p->osd_ms = now_ms();
    return ref_at(p, (u16)(first + choice));
}

/// Plays the disc with playback control, from the first list. Gives the exit status.
static u32 run_lists(Player* p) {
    u16 list = p->first_list;
    while (list != NONE && list < p->lists) {
        const u8* l = list_at(p, list);
        if (l[0] == LIST_PLAY)
            list = run_play_list(p, l);
        else if (l[0] == LIST_SELECT)
            list = run_selection(p, l);
        else
            break; /* an end list */
    }
    return X_OK;
}

/// Plays the motion items one after the other, without playback control. Next and previous
/// go to the next and the previous item. Gives the exit status.
static u32 run_tracks(Player* p) {
    u16 keys = (1U << K_NEXT) | (1U << K_PREV) | (1U << K_STOP);
    u16 n = 0;
    u16 key;
    u16 fails = 0;
    while (n < p->items) {
        if (item_at(p, n)[34] == ITEM_STILL) {
            ++n;
            continue;
        }
        switch (play_item(p, n, keys, &key)) {
        case R_FAIL:
            if (++fails >= p->items) return X_NOPLAY;
            ++n;
            break;
        case R_KEY:
            fails = 0;
            if (key == K_STOP) return X_OK;
            if (key == K_PREV) {
                while (n > 0) {
                    --n;
                    if (item_at(p, n)[34] != ITEM_STILL) break;
                }
            } else {
                ++n;
            }
            break;
        default:
            fails = 0;
            ++n;
            break;
        }
    }
    return X_OK;
}

/* ---- Start ---- */

/// Reads and checks the index. Gives 0, or an exit status.
static u32 read_index(Player* p) {
    u16 path = open_disc_file(p, "/cd/CDI/", "VCDPLAY.DAT", 16);
    u32 n;
    u32 need;
    u16 i;
    if (path == NONE) return X_NOINDEX;
    p->index = (u8*)get_memory(INDEX_MAX);
    if (!p->index) return X_NOMEMORY;
    n = read_path(path, p->index, INDEX_MAX);
    close_path(path);
    if (n < HEADER_BYTES || be32(p->index) != 0x44435643UL || be16(p->index + 4) != 1) return X_BADINDEX; /* "DCVC" */
    p->items = be16(p->index + 6);
    p->lists = be16(p->index + 8);
    p->first_list = be16(p->index + 10);
    p->refs = be16(p->index + 12);
    p->standard = be16(p->index + 14);
    need = HEADER_BYTES + (u32)p->items * ITEM_BYTES + (u32)p->lists * LIST_BYTES + (u32)p->refs * 2;
    if (p->items == 0 || need > n) return X_BADINDEX;
    p->item_base = p->index + HEADER_BYTES;
    p->list_base = p->item_base + (u32)p->items * ITEM_BYTES;
    p->ref_base = p->list_base + (u32)p->lists * LIST_BYTES;
    for (i = 0; i < p->lists; ++i) {
        const u8* l = list_at(p, i);
        if ((u32)be16(l + 18) + l[1] > p->refs) return X_BADINDEX;
    }
    return 0;
}

/// Sets the decoder window and the picture position from the video standard of the disc:
/// 352 x 240 (NTSC) or 352 x 288 (PAL), in the middle of the screen.
static void set_window(Player* p) {
    u16 h = p->standard == 1 ? 288 : 240;
    u16 y = h < p->lines ? (u16)((p->lines - h) / 2) : 0;
    p->decwin = ((u32)h << 16) | 352;
    p->scrpos = ((u32)y << 16) | 16;
}

/// Runs the player. Gives the exit status for F$Exit.
u32 player_main(void) {
    Player* p = (Player*)get_memory(sizeof(Player));
    u32 e;
    if (!p) return 0xCF;
    p->path = NONE;
    p->track = 0;
    p->vid = open_path("/vid", 3);
    if (p->vid == NONE) return X_NOVID;
    p->ptr = open_path("/ptr", 3);
    centre_pointer(p);
    e = read_index(p);
    if (e != 0) return e;
    e = setup_display(p);
    if (e != 0) return e;
    if (!make_rings(p)) return X_NOMEMORY;
    set_window(p);
    install_handler(p);
    p->cartridge = (u16)linea_call(SUPER_PROBE, p);
    if (!p->cartridge) {
        show_text(p, "Insert the Digital Video cartridge", true);
        wait_key(p, 5, 0xFFFF);
        remove_handler(p);
        return X_NOCART;
    }
    e = p->first_list == NONE ? run_tracks(p) : run_lists(p);
    stop_stream(p);
    linea_call(SUPER_RESET, p);
    remove_handler(p);
    return e;
}
