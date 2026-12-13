/* SPDX-License-Identifier: GPL-3.0-or-later */
/* viewer.c: the Dub CD-i Photo CD viewer.
 *
 * Dub puts this program on each new Photo CD, with the pictures again as DYUV files in the CDI
 * folder. The viewer reads /cd/CDI/PICTURES.DAT, then shows the pictures one by one in plane A.
 * A click on the left third of the screen shows the previous picture. A click on the other part
 * shows the next picture. When the index gives a hold time, the next picture comes after that
 * time. The formats are in docs/photo-cd-viewer.md.
 *
 * Rules for this file: no writable global or static data (the code is a read-only OS-9
 * module), no C library, and only the short type names from os9.h.
 */
#include "../common/os9.h"

#define WIDTH 384
#define FULL_LINES 280
#define NTSC_LINES 240
#define PIXEL_BYTES ((u32)WIDTH * FULL_LINES)
#define START_BYTES (3 * FULL_LINES)
#define MAP_BYTES PIXEL_BYTES
#define FCT_LEN 16
#define NONE 0xFFFF
#define FADE_MS 300

/* All the state of the viewer. It lives in memory from F$SRqMem. */
typedef struct Viewer {
    u16 vid;
    u16 ptr;
    u16 lines;
    u16 top;
    u16 fct_a;
    u16 fct_b;
    u16 lct_a;
    u16 lct_b;
    u8* map[2];
    u16 front;
    u16 icf;
    u16 count;
    u16 hold;
    bool shown;
    u8 index[16];
    u8 starts[START_BYTES];
    char name[32];
    u32 fct[FCT_LEN];
    u32 lct[FULL_LINES * 2 * 2];
} Viewer;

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

/// Opens a file in the CDI folder of the disc. Tries the name without and then with the ISO
/// 9660 version ";1". Gives the path number, or NONE.
static u16 open_cdi_file(Viewer* v, const char* file) {
    const char* dir = "/cd/CDI/";
    u16 n = 0;
    u16 path;
    while (dir[n]) {
        v->name[n] = dir[n];
        ++n;
    }
    while (*file && n < sizeof(v->name) - 3) v->name[n++] = *file++;
    v->name[n] = 0;
    path = open_path(v->name, 1);
    if (path != NONE) return path;
    v->name[n] = ';';
    v->name[n + 1] = '1';
    v->name[n + 2] = 0;
    return open_path(v->name, 1);
}

/// Writes the first n instructions of v->fct to an FCT, fills the rest with no operation, and
/// links the FCT to line 0 of an LCT.
static void write_fct(Viewer* v, u16 fct, u16 lct, u16 n) {
    Regs r;
    u16 i;
    for (i = n; i < FCT_LEN; ++i) v->fct[i] = 0x10000000UL; /* no operation */
    clear(&r);
    r.d[0] = v->vid;
    r.d[1] = SS_DC;
    r.d[2] = DC_WrFCT;
    r.d[3] = fct;
    r.d[4] = 0;
    r.d[5] = FCT_LEN;
    r.a[0] = (u32)v->fct;
    os9(I_SetStt, &r);
    setstt(v->vid, SS_DC, DC_FLnk, fct, lct, 0, 0, &r);
}

/// Writes one instruction into an FCT at an index.
static void write_fct_word(Viewer* v, u16 fct, u16 index, u32 instruction) {
    Regs r;
    v->fct[0] = instruction;
    clear(&r);
    r.d[0] = v->vid;
    r.d[1] = SS_DC;
    r.d[2] = DC_WrFCT;
    r.d[3] = fct;
    r.d[4] = index;
    r.d[5] = 1;
    r.a[0] = (u32)v->fct;
    os9(I_SetStt, &r);
}

/// Changes the image contribution factor of plane A (0 black, 63 full).
static void set_icf(Viewer* v, u16 icf) {
    v->icf = icf;
    write_fct_word(v, v->fct_a, 4, 0xDB000000UL | icf); /* the fifth instruction of FCT A */
}

/// Fades plane A from one factor to another in FADE_MS milliseconds.
static void fade(Viewer* v, u16 from, u16 to) {
    u32 start = now_ms();
    u32 t;
    for (;;) {
        t = elapsed_ms(start);
        if (t >= FADE_MS) break;
        if (to > from)
            set_icf(v, (u16)(from + (u32)(to - from) * t / FADE_MS));
        else
            set_icf(v, (u16)(from - (u32)(from - to) * t / FADE_MS));
        sleep_ticks(1);
    }
    set_icf(v, to);
}

/// Writes columns 0 and 1 of all display lines of LCT A: the line start pointers into a map and
/// the DYUV start values. On a 240-line display, the lines start at picture line v->top.
/// Gives false when the call fails.
static bool write_picture_lct(Viewer* v, const u8* map) {
    Regs r;
    u16 line;
    const u8* yuv;
    /* The buffer has one row for each line in UCM coordinates (two for each display line). */
    for (line = 0; line < v->lines; ++line) {
        u32* row = v->lct + 4 * (u32)line;
        yuv = v->starts + 3 * (u32)(line + v->top);
        row[0] = 0x40000000UL | (u32)(map + (u32)(line + v->top) * WIDTH);
        row[1] = 0xCA000000UL | ((u32)yuv[0] << 16) | ((u32)yuv[1] << 8) | yuv[2];
        row[2] = row[0];
        row[3] = row[1];
    }
    clear(&r);
    r.d[0] = v->vid;
    r.d[1] = SS_DC;
    r.d[2] = DC_WrLCT;
    r.d[3] = v->lct_a;
    r.d[4] = 0;
    r.d[5] = 0;
    r.d[6] = (u32)v->lines * 2;
    r.d[7] = 2;
    r.a[0] = (u32)v->lct;
    return os9(I_SetStt, &r) == 0;
}

/// Reads picture number index (from 0) into the back map and its start values into v->starts.
/// Gives false when the file is missing or short.
static bool load_picture(Viewer* v, u16 index) {
    char file[10];
    u16 number = (u16)(index + 1);
    u16 path;
    bool ok;
    file[0] = 'P';
    file[1] = (char)('0' + number / 1000 % 10);
    file[2] = (char)('0' + number / 100 % 10);
    file[3] = (char)('0' + number / 10 % 10);
    file[4] = (char)('0' + number % 10);
    file[5] = '.';
    file[6] = 'D';
    file[7] = 'Y';
    file[8] = 'V';
    file[9] = 0;
    path = open_cdi_file(v, file);
    if (path == NONE) return false;
    ok = read_path(path, v->map[v->front ^ 1], PIXEL_BYTES) == PIXEL_BYTES &&
         read_path(path, v->starts, START_BYTES) == START_BYTES;
    close_path(path);
    return ok;
}

/// Shows the picture in the back map: a fade to black, the new line table, and a fade in.
static void show_back(Viewer* v) {
    Regs r;
    if (v->shown) fade(v, v->icf, 0);
    write_picture_lct(v, v->map[v->front ^ 1]);
    v->front ^= 1;
    if (!v->shown) {
        setstt(v->vid, SS_DC, DC_Exec, v->fct_a, v->fct_b, 0, 0, &r);
        v->shown = true;
    }
    fade(v, 0, 63);
}

/// Reads the pointer. Gives true when button 1 went down since the last call, with the
/// horizontal position in picture pixels.
static bool pointer_click(Viewer* v, u16* down, s16* x) {
    Regs r;
    u16 now;
    bool click;
    if (v->ptr == NONE) return false;
    clear(&r);
    r.d[0] = v->ptr;
    r.d[1] = SS_PT;
    r.d[2] = PT_Coord;
    if (os9(I_GetStt, &r) != 0) return false;
    now = (u16)(r.d[0] & 1);
    click = now && !*down;
    *down = now;
    *x = (s16)((s16)(r.d[1] >> 16) / 2);
    return click;
}

/// Waits on one picture until a click or the end of the hold time. Gives +1 for the next
/// picture or -1 for the previous one.
static s16 wait_step(Viewer* v) {
    u32 start = now_ms();
    u16 down = 1;
    s16 x;
    for (;;) {
        if (pointer_click(v, &down, &x)) return x < WIDTH / 3 ? -1 : 1;
        if (v->hold != 0 && elapsed_ms(start) >= (u32)v->hold * 1000) return 1;
        sleep_ticks(2);
    }
}

/// Makes the drawmaps and the display tables for a number of display lines. Gives 0, or an
/// error code.
static u16 make_display(Viewer* v, u16 lines) {
    Regs r;
    u16 i;
    u32 size = ((u32)768 << 16) | ((u32)lines * 2);
    v->lines = lines;
    v->top = (u16)((FULL_LINES - lines) / 2);
    for (i = 0; i < 2; ++i) {
        if (setstt(v->vid, SS_DM, DM_Creat, 0, 8, size, MAP_BYTES, &r) != 0) return 5;
        v->map[i] = (u8*)be32((const u8*)r.a[0] + 4);
    }
    if (setstt(v->vid, SS_DC, DC_CrFCT, 0, FCT_LEN, 0, 0, &r)) return 6;
    v->fct_a = (u16)r.d[0];
    if (setstt(v->vid, SS_DC, DC_CrFCT, 1, FCT_LEN, 0, 0, &r)) return 6;
    v->fct_b = (u16)r.d[0];
    if (setstt(v->vid, SS_DC, DC_CrLCT, 0, (u32)lines * 2, 0, 0, &r)) return 7;
    v->lct_a = (u16)r.d[0];
    if (setstt(v->vid, SS_DC, DC_CrLCT, 1, (u32)lines * 2, 0, 0, &r)) return 7;
    v->lct_b = (u16)r.d[0];
    return 0;
}

/// Opens the devices, reads the index, and makes the display programs. Gives 0, or an error
/// code.
static u16 setup(Viewer* v) {
    Regs r;
    u16 e;
    u16 path;
    u16 n;
    v->vid = open_path("/vid", 3);
    if (v->vid == NONE) return 1;
    v->ptr = open_path("/ptr", 3);

    path = open_cdi_file(v, "PICTURES.DAT");
    if (path == NONE) return 3;
    n = (u16)read_path(path, v->index, sizeof(v->index));
    close_path(path);
    if (n < 16 || be32(v->index) != 0x44435056UL || be16(v->index + 4) != 1) return 4; /* "DCPV" */
    v->count = be16(v->index + 6);
    v->hold = be16(v->index + 8);
    if (v->count == 0) return 4;

    /* A 625-line player shows 280 lines. When the system refuses them, use 240 lines. */
    e = make_display(v, FULL_LINES);
    if (e != 0) e = make_display(v, NTSC_LINES);
    if (e != 0) return e;

    /* FCT A: DYUV in plane A, plane B off, display parameters, plane order, transparency
     * (plane A opaque, plane B transparent), ICF (black at the start) and a black backdrop. */
    n = 0;
    v->fct[n++] = 0xC0001005UL;
    v->fct[n++] = 0x78000400UL;
    v->fct[n++] = 0xC2000001UL;
    v->fct[n++] = 0xC1800008UL;
    v->fct[n++] = 0xDB000000UL;
    v->fct[n++] = 0xD8000000UL;
    write_fct(v, v->fct_a, v->lct_a, n);
    /* FCT B: display parameters and ICF 0. The plane is off; its line 0 points at map 0. */
    n = 0;
    v->fct[n++] = 0x78000400UL;
    v->fct[n++] = 0xDC000000UL;
    write_fct(v, v->fct_b, v->lct_b, n);
    setstt(v->vid, SS_DC, DC_WrLI, v->lct_b, 0, 0, 0x40000000UL | (u32)v->map[0], &r);
    v->icf = 0;
    return 0;
}

/// Runs the viewer. Gives the exit status for F$Exit.
u32 viewer_main(void) {
    Viewer* v = (Viewer*)get_memory(sizeof(Viewer));
    u16 e;
    u16 index = 0;
    u16 misses = 0;
    s16 step = 1;
    if (!v) return 0xCF;
    e = setup(v);
    if (e != 0) return 0x100 + e;
    for (;;) {
        if (load_picture(v, index)) {
            misses = 0;
            show_back(v);
            step = wait_step(v);
        } else if (++misses >= v->count) {
            return 0x108; /* no picture can be read */
        }
        if (step < 0)
            index = index == 0 ? (u16)(v->count - 1) : (u16)(index - 1);
        else
            index = (u16)(index + 1) % v->count;
    }
}
