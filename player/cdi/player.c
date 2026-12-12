/* SPDX-License-Identifier: GPL-3.0-or-later */
/* player.c: the Dub CD-i player program.
 *
 * The player reads /cd/CDI/scenes.tbl, then plays one real-time record for each scene. The
 * record puts the picture into plane A, the overlay into plane B and the audio into the audio
 * processor. The pointer selects hotspots. The formats are in docs/cdi.md.
 *
 * Rules for this file: no writable global or static data (the code is a read-only OS-9
 * module), no C library, and only the short type names from os9.h.
 */
#include "os9.h"

#define SECTOR 2324
#define MAP_SECTORS 64
#define MAP_BYTES (MAP_SECTORS * SECTOR)
#define TABLE_BYTES 16384
#define FCT_LEN 144
#define NONE 0xFFFF

/* Video coding bytes in the record header. */
#define CODING_CLUT7 1
#define CODING_RL7 4
#define CODING_DYUV 5

/* Transitions in the scene table. */
#define T_CUT 0
#define T_WIPE_UP 4
#define T_WIPE_DOWN 5

/* End and hotspot actions in the scene table. */
#define A_NONE 0
#define A_GO_TO 1
#define A_QUIT 4

/* Play control block (Green Book VII.2.2.3.2). */
typedef struct Pcb {
    u16 stat;
    u16 sig;
    u32 rec;
    u32 chan;
    u16 achan;
    u32 video;
    u32 audio;
    u32 data;
} Pcb;

/* Play control list. */
typedef struct Pcl {
    u8 ctrl;
    u8 reserved1;
    u8 smode;
    u8 type;
    u16 sig;
    u32 next;
    u32 buf;
    u32 size;
    u32 err;
    u16 reserved2;
    u32 count;
} Pcl;

/* All the state of the player. It lives in memory from F$SRqMem. */
typedef struct Player {
    u16 vid;
    u16 ptr;
    u16 rec;
    u16 lines;
    u16 fct_a;
    u16 fct_b;
    u16 lct_a;
    u16 lct_b;
    u8* map_a[2];
    u8* map_b;
    u16 front;
    u16 icf;
    u8* table;
    u16 scene_count;
    u16 first;
    bool shown;
    u8 old_coding;
    u8 header[SECTOR] __attribute__((aligned(4)));
    Pcb pcb;
    Pcl pcl_pic;
    Pcl pcl_ovl;
    Pcl pcl_hdr;
    u32 cil_video[32];
    u32 cil_data[32];
    u32 fct[FCT_LEN];
    u32 lct[560 * 2];
    u32 ms_rate;
} Player;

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

/// Gets memory from the system. Gives 0 when there is not enough memory.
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
static u32 now_ms(Player* p) {
    Regs r;
    u32 rate;
    u32 tick;
    clear(&r);
    r.d[0] = 3;
    if (os9(F_Time, &r) != 0) return 0;
    rate = r.d[2] >> 16;
    tick = r.d[2] & 0xFFFF;
    if (rate == 0) rate = 100;
    p->ms_rate = rate;
    return r.d[0] * 1000 + tick * 1000 / rate;
}

/// Gives the time from start to now, in milliseconds. Handles midnight.
static u32 elapsed_ms(Player* p, u32 start) {
    u32 now = now_ms(p);
    if (now < start) now += 24UL * 3600UL * 1000UL;
    return now - start;
}

/// Gives the scene record at the given index in the scene table, or NULL.
static u8* scene_at(Player* p, u16 index) {
    u8* s = p->table + 16;
    u16 i;
    for (i = 0; i < p->scene_count; ++i) {
        if (i == index) return s;
        s += 32 + 12 * be16(s + 16);
    }
    return NULL;
}

/// Writes the first n instructions of p->fct to an FCT, then links it to line 0 of an LCT.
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

/// Writes one LCT instruction at a picture line and a column.
static void write_lct(Player* p, u16 lct, u16 line, u16 column, u32 instruction) {
    Regs r;
    setstt(p->vid, SS_DC, DC_WrLI, lct, (u32)line * 2, column, instruction, &r);
}

/// Points one display line of plane A at a picture line of a map. Column 0 holds the line
/// start pointer and column 1 the DYUV start value.
static void show_line(Player* p, u16 line, const u8* map, const u8* yuv) {
    write_lct(p, p->lct_a, line, 0, 0x40000000UL | (u32)(map + (u32)line * 384));
    if (yuv)
        write_lct(p, p->lct_a, line, 1,
                  0xCA000000UL | ((u32)yuv[0] << 16) | ((u32)yuv[1] << 8) | yuv[2]);
    else
        write_lct(p, p->lct_a, line, 1, 0x10000000UL);
}

/// Writes columns 0 and 1 of all picture lines of LCT A in one DC_WrLCT call: the line start
/// pointers and the DYUV start values (or no operation). Gives false when the call fails.
static bool write_picture_lct(Player* p, const u8* map, const u8* yuv, u16 height) {
    Regs r;
    u16 line;
    /* The buffer has one row for each line in UCM coordinates (two for each display line). */
    for (line = 0; line < height; ++line, yuv = yuv ? yuv + 3 : NULL) {
        u32* row = p->lct + 4 * (u32)line;
        row[0] = 0x40000000UL | (u32)(map + (u32)line * 384);
        row[1] = yuv ? 0xCA000000UL | ((u32)yuv[0] << 16) | ((u32)yuv[1] << 8) | yuv[2] : 0x10000000UL;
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
    r.d[6] = (u32)height * 2;
    r.d[7] = 2;
    r.a[0] = (u32)p->lct;
    return os9(I_SetStt, &r) == 0;
}

/// Writes one instruction into an FCT at an index.
static void write_fct_word(Player* p, u16 fct, u16 index, u32 instruction) {
    Regs r;
    p->fct[0] = instruction;
    clear(&r);
    r.d[0] = p->vid;
    r.d[1] = SS_DC;
    r.d[2] = DC_WrFCT;
    r.d[3] = fct;
    r.d[4] = index;
    r.d[5] = 1;
    r.a[0] = (u32)p->fct;
    os9(I_SetStt, &r);
}

/// Changes the image contribution factor of both planes (0 black, 63 full).
static void set_icf(Player* p, u16 icf) {
    p->icf = icf;
    write_fct_word(p, p->fct_a, 4, 0xDB000000UL | icf); /* the fifth instruction of FCT A */
    write_fct_word(p, p->fct_b, 2, 0xDC000000UL | icf); /* the third instruction of FCT B */
}

/// Fades both planes from one factor to another over a time in milliseconds.
static void fade(Player* p, u16 from, u16 to, u32 ms) {
    u32 start = now_ms(p);
    u32 t;
    if (ms == 0) {
        set_icf(p, to);
        return;
    }
    for (;;) {
        t = elapsed_ms(p, start);
        if (t >= ms) break;
        if (to > from)
            set_icf(p, (u16)(from + (u32)(to - from) * t / ms));
        else
            set_icf(p, (u16)(from - (u32)(from - to) * t / ms));
        sleep_ticks(1);
    }
    set_icf(p, to);
}

/// Stops the play of the current record and closes its path.
static void stop_record(Player* p) {
    Regs r;
    if (p->rec == NONE) return;
    clear(&r);
    r.d[0] = p->rec;
    r.d[1] = SS_Abort;
    os9(I_SetStt, &r);
    close_path(p->rec);
    p->rec = NONE;
}

/// Starts the play of a scene record. The picture goes into the back map of plane A, the
/// overlay into plane B, the header into p->header, and audio channel 0 to the audio
/// processor. Gives false when the record does not open.
static bool start_record(Player* p, const u8* scene) {
    char name[24];
    Regs r;
    u16 i;
    const char* dir = "/cd/CDI/";
    for (i = 0; dir[i]; ++i) name[i] = dir[i];
    memcpy(name + i, scene + 20, 12);
    name[i + 12] = 0;
    stop_record(p);
    p->rec = open_path(name, 1);
    if (p->rec == NONE) return false;
    memset(&p->pcb, 0, sizeof(p->pcb));
    memset(&p->pcl_pic, 0, sizeof(Pcl));
    memset(&p->pcl_ovl, 0, sizeof(Pcl));
    memset(&p->pcl_hdr, 0, sizeof(Pcl));
    memset(p->cil_video, 0, sizeof(p->cil_video));
    memset(p->cil_data, 0, sizeof(p->cil_data));
    /* Only the first data sector (the header, channel 0) is kept. When its one-sector buffer
     * is full, the system puts PCL_Nxt (0) into the CIL entry, and later data is discarded. */
    p->cil_data[0] = (u32)&p->pcl_hdr;
    p->pcl_hdr.buf = (u32)p->header;
    p->pcl_hdr.size = 1;
    p->pcl_pic.buf = (u32)p->map_a[p->front ^ 1];
    p->pcl_pic.size = MAP_SECTORS;
    p->pcl_ovl.buf = (u32)p->map_b;
    p->pcl_ovl.size = MAP_SECTORS;
    p->cil_video[0] = (u32)&p->pcl_pic;
    p->cil_video[1] = (u32)&p->pcl_ovl;
    p->pcb.rec = 1;
    p->pcb.chan = 3;
    p->pcb.achan = scene[5] != 0xFF ? 1 : 0;
    p->pcb.video = (u32)p->cil_video;
    p->pcb.data = (u32)p->cil_data;
    clear(&r);
    r.d[0] = p->rec;
    r.d[1] = SS_Play;
    r.a[0] = (u32)&p->pcb;
    if (os9(I_SetStt, &r) != 0) {
        close_path(p->rec);
        p->rec = NONE;
        return false;
    }
    return true;
}

/// Tells if the play of the current record has finished.
static bool play_done(Player* p) {
    return p->rec == NONE || (p->pcb.stat & 0x8100) != 0;
}

/// Waits until the picture and the overlay of the current record are in memory.
static void wait_picture(Player* p) {
    u32 pic;
    u32 ovl;
    for (;;) {
        if (play_done(p)) return;
        if (p->pcl_hdr.ctrl & 1) {
            pic = be32(p->header + 12);
            ovl = be32(p->header + 16);
            /* PCL_BufSz counts sectors: with the exact size the system marks the buffer full. */
            p->pcl_pic.size = (pic + SECTOR - 1) / SECTOR;
            p->pcl_ovl.size = (ovl + SECTOR - 1) / SECTOR;
            if (((p->pcl_pic.ctrl & 1) || p->pcl_pic.count >= pic) &&
                (ovl == 0 || (p->pcl_ovl.ctrl & 1) || p->pcl_ovl.count >= ovl))
                return;
        }
        sleep_ticks(1);
    }
}

/// Puts 64 CLUT colours (3 bytes each, R G B) into the FCT buffer from index n. Gives the new n.
static u16 put_colours(Player* p, u16 n, u16 bank, const u8* rgb) {
    u16 i;
    p->fct[n++] = 0xC3000000UL | bank;
    for (i = 0; i < 64; ++i, rgb += 3)
        p->fct[n++] = ((u32)(0x80 + i) << 24) | ((u32)rgb[0] << 16) | ((u32)rgb[1] << 8) | rgb[2];
    return n;
}

/// Makes the display programs for the record in p->header and shows the picture with the
/// transition of the scene.
static void show_picture(Player* p, const u8* scene) {
    const u8* h = p->header;
    u8 coding = h[6];
    bool overlay = h[7] != 0xFF;
    u16 height = be16(h + 10);
    const u8* side = h + 20;
    const u8* ovl_side;
    u8* map;
    u8 transition = scene[4];
    u32 length = be16(scene + 6);
    u16 cm0 = 5;
    u16 rms = 0;
    u16 n;
    u16 line;
    u32 start;
    u32 t;
    u16 done;
    bool wipe;

    if (height > p->lines) height = p->lines;
    if (coding == CODING_CLUT7) cm0 = 3;
    if (coding == CODING_RL7) {
        cm0 = 3;
        rms = 2;
    }
    ovl_side = side + (coding == CODING_DYUV ? 3 * (u32)height : 384);
    map = p->map_a[p->front ^ 1];
    wipe = p->shown && (transition == T_WIPE_UP || transition == T_WIPE_DOWN) &&
           coding == CODING_DYUV && p->old_coding == CODING_DYUV;

    /* A transition other than a cut or a wipe fades to black first. */
    if (p->shown && transition != T_CUT && !wipe) fade(p, p->icf, 0, length / 2);
    /* A cut to another coding blanks the screen while the tables change, because a line that
     * still points at the old picture would be decoded with the new coding. */
    if (p->shown && transition == T_CUT && coding != p->old_coding) set_icf(p, 0);

    /* FCT A: coding, display parameters, plane order, transparency, backdrop, ICF, CLUT. */
    n = 0;
    p->fct[n++] = 0xC0000000UL | (1UL << 12) | ((overlay ? 3UL : 0UL) << 8) | (1UL << 4) | cm0;
    p->fct[n++] = 0x78000400UL | rms;
    p->fct[n++] = 0xC2000001UL; /* B in front of A */
    /* During a wipe plane B stays hidden, so that the overlay comes with the end of the wipe. */
    p->fct[n++] = 0xC1800008UL | (overlay && !wipe ? 0x100UL : 0UL);
    p->fct[n++] = 0xDB000000UL | p->icf;
    p->fct[n++] = 0xD8000000UL; /* black backdrop */
    if (coding != CODING_DYUV) {
        n = put_colours(p, n, 0, side);
        n = put_colours(p, n, 1, side + 192);
    }
    write_fct(p, p->fct_a, p->lct_a, n);

    /* FCT B: display parameters, colour key, ICF, CLUT banks 2 and 3. */
    n = 0;
    p->fct[n++] = 0x78000400UL | (h[7] == CODING_RL7 ? 2UL : 0UL);
    p->fct[n++] = 0xC6000000UL |
                  (overlay ? ((u32)ovl_side[0] << 16) | ((u32)ovl_side[1] << 8) | ovl_side[2] : 0);
    p->fct[n++] = 0xDC000000UL | p->icf;
    p->fct[n++] = 0xC9000000UL; /* mask colour: compare all bits */
    if (overlay) {
        n = put_colours(p, n, 2, ovl_side);
        n = put_colours(p, n, 3, ovl_side + 192);
    }
    write_fct(p, p->fct_b, p->lct_b, n);
    write_lct(p, p->lct_b, 0, 0, 0x40000000UL | (u32)p->map_b);

    /* LCT A: the line pointers and the DYUV start values. */
    if (wipe) {
        start = now_ms(p);
        done = 0;
        while (done < height) {
            t = elapsed_ms(p, start);
            line = length ? (u16)((u32)height * t / length) : height;
            if (line > height) line = height;
            while (done < line) {
                u16 l = transition == T_WIPE_DOWN ? done : (u16)(height - 1 - done);
                show_line(p, l, map, side + 3 * (u32)l);
                ++done;
            }
            sleep_ticks(1);
        }
        if (overlay) write_fct_word(p, p->fct_a, 3, 0xC1800108UL);
    } else if (coding == CODING_RL7) {
        /* Run-length lines have no fixed size: one pointer for the first line only. */
        show_line(p, 0, map, NULL);
        for (line = 1; line < p->lines; ++line) write_lct(p, p->lct_a, line, 0, 0x10000000UL);
    } else if (!write_picture_lct(p, map, coding == CODING_DYUV ? side : NULL, height)) {
        for (line = 0; line < height; ++line)
            show_line(p, line, map, coding == CODING_DYUV ? side + 3 * (u32)line : NULL);
    }
    p->old_coding = coding;
    p->front ^= 1;

    if (!p->shown) {
        Regs r;
        setstt(p->vid, SS_DC, DC_Exec, p->fct_a, p->fct_b, 0, 0, &r);
        p->shown = true;
    }
    if (transition != T_CUT && !wipe)
        fade(p, 0, 63, length / 2);
    else
        set_icf(p, 63);
}

/// Reads the pointer. Gives true when button 1 went down since the last call, with the
/// position in picture pixels.
static bool pointer_click(Player* p, u16* down, s16* x, s16* y) {
    Regs r;
    u16 now;
    bool click;
    if (p->ptr == NONE) return false;
    clear(&r);
    r.d[0] = p->ptr;
    r.d[1] = SS_PT;
    r.d[2] = PT_Coord;
    if (os9(I_GetStt, &r) != 0) return false;
    now = (u16)(r.d[0] & 1);
    click = now && !*down;
    *down = now;
    *x = (s16)(r.d[1] >> 16) / 2;
    *y = (s16)(r.d[1] & 0xFFFF) / 2;
    return click;
}

/// Gives the action of the top hotspot at a point, or A_NONE. The last hotspot is on top.
static u8 hit_hotspot(const u8* scene, s16 x, s16 y, u16* target) {
    u16 count = be16(scene + 16);
    const u8* hs;
    s16 left;
    s16 top;
    while (count--) {
        hs = scene + 32 + 12 * (u32)count;
        left = (s16)be16(hs);
        top = (s16)be16(hs + 2);
        if (x >= left && y >= top && x < left + (s16)be16(hs + 4) && y < top + (s16)be16(hs + 6) &&
            hs[8] != A_NONE) {
            *target = be16(hs + 10);
            return hs[8];
        }
    }
    return A_NONE;
}

/// Plays one scene until its end action or a hotspot. Gives the next scene index, or NONE to quit.
static u16 play_scene(Player* p, u16 index) {
    u8* scene = scene_at(p, index);
    u32 hold;
    u32 start;
    u16 down = 1;
    u16 target = NONE;
    u8 action;
    s16 x;
    s16 y;
    if (!scene) return NONE;
    if (!start_record(p, scene)) return NONE;
    wait_picture(p);
    show_picture(p, scene);
    hold = be32(scene + 8);
    start = now_ms(p);
    for (;;) {
        if (pointer_click(p, &down, &x, &y)) {
            action = hit_hotspot(scene, x, y, &target);
            if (action == A_GO_TO) return target;
            if (action == A_QUIT) return NONE;
        }
        if ((hold != 0 && elapsed_ms(p, start) >= hold) ||
            (hold == 0 && scene[5] != 0xFF && play_done(p))) {
            if (scene[12] == A_GO_TO) return be16(scene + 14);
            if (scene[12] == A_QUIT) return NONE;
            hold = 0xFFFFFFFFUL; /* no end action: stay on the scene */
        }
        sleep_ticks(1);
    }
}

/// Opens the devices, makes the drawmaps and display tables, and reads the scene table.
/// Gives 0, or an error code.
static u16 setup(Player* p) {
    Regs r;
    u16 e;
    u16 i;
    u16 table_path;
    u32 size;
    p->rec = NONE;
    p->vid = open_path("/vid", 3);
    if (p->vid == NONE) return 1;
    p->ptr = open_path("/ptr", 3);

    p->table = (u8*)get_memory(TABLE_BYTES);
    if (!p->table) return 2;
    table_path = open_path("/cd/CDI/scenes.tbl", 1);
    if (table_path == NONE) return 3;
    clear(&r);
    r.d[0] = table_path;
    r.d[1] = TABLE_BYTES;
    r.a[0] = (u32)p->table;
    e = os9(I_Read, &r);
    close_path(table_path);
    if (e != 0 || r.d[1] < 16 || be32(p->table) != 0x4443504CUL) return 4; /* "DCPL" */
    p->scene_count = be16(p->table + 6);
    p->first = be16(p->table + 8);
    p->lines = p->table[10] ? 240 : 280;

    size = ((u32)768 << 16) | ((u32)p->lines * 2);
    for (i = 0; i < 3; ++i) {
        e = setstt(p->vid, SS_DM, DM_Creat, i < 2 ? 0 : 1, i < 2 ? 8 : 4, size, MAP_BYTES, &r);
        if (e != 0) return 5;
        if (i < 2)
            p->map_a[i] = (u8*)be32((const u8*)r.a[0] + 4);
        else
            p->map_b = (u8*)be32((const u8*)r.a[0] + 4);
    }
    if (setstt(p->vid, SS_DC, DC_CrFCT, 0, FCT_LEN, 0, 0, &r)) return 6;
    p->fct_a = (u16)r.d[0];
    if (setstt(p->vid, SS_DC, DC_CrFCT, 1, FCT_LEN, 0, 0, &r)) return 6;
    p->fct_b = (u16)r.d[0];
    if (setstt(p->vid, SS_DC, DC_CrLCT, 0, (u32)p->lines * 2, 0, 0, &r)) return 7;
    p->lct_a = (u16)r.d[0];
    if (setstt(p->vid, SS_DC, DC_CrLCT, 1, (u32)p->lines * 2, 0, 0, &r)) return 7;
    p->lct_b = (u16)r.d[0];
    setstt(p->vid, SS_GC, GC_Show, 0, 0, 0, 0, &r);
    return 0;
}

/// Runs the player. Gives the exit status for F$Exit.
u32 player_main(void) {
    Player* p = (Player*)get_memory(sizeof(Player));
    u16 e;
    u16 scene;
    if (!p) return 0xCF;
    e = setup(p);
    if (e != 0) return 0x100 + e;
    scene = p->first;
    while (scene != NONE) scene = play_scene(p, scene);
    stop_record(p);
    return 0;
}
