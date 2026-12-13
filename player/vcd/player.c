/* SPDX-License-Identifier: GPL-3.0-or-later */
/* player.c: the Dub CD-i Video CD player.
 *
 * Dub puts this program in the CDI folder of each new Video CD, with the play index
 * CDI/VCDPLAY.DAT. The index tells the program which MPEG files to play, from which sector,
 * on which channels, and how the play lists and selection lists of the disc are linked
 * (playback control). The program plays the MPEG sectors with the Digital Video Cartridge
 * and shows a small on-screen text in plane A. The formats are in docs/vcd-cdi-player.md.
 *
 * The program is built with clang and cdi-sdk (clang-retro). libcdi of cdi-sdk does the
 * display, the controller and the MPEG streams.
 */
#include <cdi.h>
#include <stdbool.h>

/* The on-screen text: one line near the bottom of the picture. */
#define OSD_H 14
#define OSD_SECONDS 3
#define TEXT_LEN 40
#define NONE 0xFFFF

/* The colours of plane A. Colour 0 is transparent: the MPEG picture shows. */
#define C_BOX 1
#define C_TEXT 2

/* The index file. */
#define INDEX_PATH "/cd/CDI/VCDPLAY.DAT"
#define HEADER_BYTES 16
#define ITEM_BYTES 40
#define LIST_BYTES 24
#define LIST_PLAY 1
#define LIST_SELECT 2
#define ITEM_STILL 1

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
#define X_NOINDEX 0x103
#define X_BADINDEX 0x104
#define X_NODISPLAY 0x105
#define X_NOCART 0x10A
#define X_NOPLAY 0x10B

/* The state of the player. */
typedef struct Player {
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
    /* The on-screen text. */
    u32 osd_start;
    bool osd_on;
    bool osd_hold;
    u16 track;
    char text[TEXT_LEN];
} Player;

static Player player;

/// Reads a big-endian 16-bit number.
static u16 be16(const u8* p) {
    return (u16)((p[0] << 8) | p[1]);
}

/// Reads a big-endian 32-bit number.
static u32 be32(const u8* p) {
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

/// Gives the ticks since start. The clock of libcdi starts again at 0 every 4096 seconds.
static u32 elapsed(u32 start) {
    u32 now = cdi_ticks();
    return now >= start ? now - start : now + 4096 * cdi_tick_rate() - start;
}

/// Gives a pointer to item number n of the index.
static const u8* item_at(Player* p, u16 n) {
    return p->item_base + (u32)n * ITEM_BYTES;
}

/// Gives a pointer to list number n of the index.
static const u8* list_at(Player* p, u16 n) {
    return p->list_base + (u32)n * LIST_BYTES;
}

/// Gives the item number of reference n.
static u16 ref_at(Player* p, u16 n) {
    return be16(p->ref_base + 2 * (u32)n);
}

/* ---- The on-screen text ---- */

/// Shows a text in a box near the bottom of the screen for OSD_SECONDS seconds, or until the
/// next text when hold is true.
static void show_text(Player* p, const char* text, bool hold) {
    u16 n = 0;
    while (text[n] && n < TEXT_LEN - 1) {
        p->text[n] = text[n];
        ++n;
    }
    p->text[n] = 0;
    p->osd_on = true;
    p->osd_hold = hold;
    p->osd_start = cdi_ticks();
}

/// Draws the on-screen text into the back buffer, if it shows.
static void draw_text(Player* p) {
    int w;
    int x;
    int y = GFX_H - OSD_H - 16;
    if (!p->osd_on) return;
    if (!p->osd_hold && elapsed(p->osd_start) >= OSD_SECONDS * cdi_tick_rate()) {
        p->osd_on = false;
        return;
    }
    w = gfx_text_width(p->text, 1);
    x = (GFX_W - w) / 2;
    gfx_rect(x - 6, y, w + 12, OSD_H, C_BOX);
    gfx_text(x, y + 4, p->text, C_TEXT, 1);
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

/// Copies a string into a text buffer at a position. Gives the next free position.
static u16 put_string(char* out, u16 at, const char* s) {
    while (*s && at < TEXT_LEN - 8) out[at++] = *s++;
    return at;
}

/* ---- The main loop ---- */

/// Gives the key that the controller gave at the last read, or K_NONE. Right is next, left
/// is previous, up or button 2 is return, down is default, button 1 is select, and the two
/// buttons together stop.
static u16 read_key(void) {
    u16 down = pad_pressed();
    if (down & PAD_B12) return K_STOP;
    if (down & PAD_B1) return K_SELECT;
    if (down & (PAD_B2 | PAD_UP)) return K_RETURN;
    if (down & PAD_RIGHT) return K_NEXT;
    if (down & PAD_LEFT) return K_PREV;
    if (down & PAD_DOWN) return K_DEFAULT;
    return K_NONE;
}

/// Does one frame: reads the controller, draws the text, feeds the cartridge and shows the
/// frame. Gives the key, or K_NONE.
static u16 tick(Player* p) {
    pad_read();
    gfx_restore();
    draw_text(p);
    stream_feed();
    gfx_swap();
    return read_key();
}

/// Starts item n. Opens its file by name, or with ";1" after the name. Gives true when it
/// plays.
static bool start_item(Player* p, u16 n) {
    const u8* it = item_at(p, n);
    char name[32];
    u32 channels = 0;
    int flags = STREAM_MPEG;
    u16 at = put_string(name, 0, "/cd/");
    u16 i;
    for (i = 0; i < 24 && it[i]; ++i) name[at++] = (char)it[i];
    name[at] = 0;
    if (it[32] < 32) channels |= 1UL << it[32];
    if (it[33] < 32) channels |= 1UL << it[33];
    if (it[34] == ITEM_STILL) flags |= STREAM_STILL;
    if (stream_play_part(name, be32(it + 24), be32(it + 28), channels, flags) == 0) return true;
    name[at] = ';';
    name[at + 1] = '1';
    name[at + 2] = 0;
    return stream_play_part(name, be32(it + 24), be32(it + 28), channels, flags) == 0;
}

/// Shows the track number of an item when it changes.
static void show_track(Player* p, u16 n) {
    char text[TEXT_LEN];
    u16 track = be16(item_at(p, n) + 36);
    u16 at;
    if (track == 0 || track == p->track) return;
    p->track = track;
    at = put_string(text, 0, "Track ");
    at = put_number(text, at, track);
    text[at] = 0;
    show_text(p, text, false);
}

/// Plays item n until it ends or a key in the keys mask (1 << key) comes. Gives R_END,
/// R_KEY (the key in *key) or R_FAIL. A still picture stays on the screen after its end.
static u16 play_item(Player* p, u16 n, u16 keys, u16* key) {
    u16 k;
    if (n >= p->items || !start_item(p, n)) return R_FAIL;
    show_track(p, n);
    for (;;) {
        k = tick(p);
        if (k != K_NONE && (keys & (1U << k))) {
            *key = k;
            stream_stop();
            return R_KEY;
        }
        if (stream_ended()) {
            stream_stop();
            return R_END;
        }
    }
}

/// Waits for a number of seconds (NONE: no limit) or for a key in the keys mask. Gives the
/// key, or K_NONE at the end of the time.
static u16 wait_key(Player* p, u16 seconds, u16 keys) {
    u32 start = cdi_ticks();
    u16 k;
    for (;;) {
        k = tick(p);
        if (k != K_NONE && (keys & (1U << k))) return k;
        if (seconds != NONE && elapsed(start) >= (u32)seconds * cdi_tick_rate()) return K_NONE;
    }
}

/* ---- Playback control ---- */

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
    char text[TEXT_LEN];
    u16 at = put_string(text, 0, "< ");
    at = put_number(text, at, number);
    at = put_string(text, at, " >  ");
    at = put_number(text, at, low);
    text[at++] = '-';
    at = put_number(text, at, high);
    text[at] = 0;
    show_text(p, text, true);
}

/// Runs a selection list: shows its background item, then lets the user choose a number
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
    u16 next;
    u32 start;
    /* The background shows first (a still shows at its end). Only stop works meanwhile. */
    if (background != NONE && play_item(p, background, 1U << K_STOP, &key) == R_KEY) return NONE;
    if (count == 0) return timeout != NONE ? timeout : be16(l + 4);
    show_choice(p, (u16)(base + choice), base, (u16)(base + count - 1));
    start = cdi_ticks();
    for (;;) {
        key = tick(p);
        if (key == K_SELECT) {
            next = ref_at(p, (u16)(first + choice));
            break;
        }
        if (key == K_NEXT || key == K_PREV) {
            if (key == K_NEXT)
                choice = (u16)((choice + 1) % count);
            else
                choice = (u16)((choice + count - 1) % count);
            show_choice(p, (u16)(base + choice), base, (u16)(base + count - 1));
            start = cdi_ticks();
        } else if (key == K_STOP) {
            next = NONE;
            break;
        } else if (key != K_NONE && (keys & (1U << key))) {
            next = list_for_key(l, key);
            break;
        }
        if (seconds != NONE && elapsed(start) >= (u32)seconds * cdi_tick_rate()) {
            next = timeout != NONE ? timeout : be16(l + 8);
            break;
        }
    }
    p->osd_on = false;
    return next;
}

/// Plays the disc with playback control, from the first list. Gives the exit status.
static int run_lists(Player* p) {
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
static int run_tracks(Player* p) {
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
static int read_index(Player* p) {
    u32 n = 0;
    u32 need;
    u16 i;
    p->index = file_load(INDEX_PATH, &n);
    if (!p->index) p->index = file_load(INDEX_PATH ";1", &n);
    if (!p->index) return X_NOINDEX;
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

/// Sets the colours of the text and the window of the MPEG picture: 352 x 240 (NTSC) or
/// 352 x 288 (PAL), in the middle of the screen.
static void setup_display(Player* p) {
    static const u32 colours[2] = {0x101830, 0xF0F0F0};
    int h = p->standard == 1 ? 288 : 240;
    int y = h < GFX_H ? (GFX_H - h) / 2 : 0;
    gfx_palette(colours, C_BOX, 2);
    gfx_background(0, 0);
    gfx_clear_both(0);
    stream_window(16, y, 352, h);
}

/// Runs the player. Gives the exit status.
int main(void) {
    Player* p = &player;
    int e;
    if (gfx_init() != 0) return X_NODISPLAY;
    pad_init();
    e = read_index(p);
    if (e != 0) return e;
    setup_display(p);
    if (!cdi_has_mpeg()) {
        show_text(p, "Insert the Digital Video cartridge", true);
        wait_key(p, 5, 0xFFFF);
        return X_NOCART;
    }
    e = p->first_list == NONE ? run_tracks(p) : run_lists(p);
    stream_stop();
    return e;
}
