/* SPDX-License-Identifier: GPL-3.0-or-later */
/* os9.h: types, system call numbers and the system call gate of the Dub CD-i programs.
 *
 * The programs run on CD-RTOS (OS-9/68000). The numbers in this file come from two sources:
 * the public Green Book signatures, and calls that we observed in an emulator (see
 * docs/photo-cd-viewer.md). No Microware or Philips code is used.
 */
#ifndef DC_CDI_OS9_H
#define DC_CDI_OS9_H

typedef signed char s8;
typedef short s16;
typedef long s32;
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;
typedef int bool;
#define true 1
#define false 0
#define NULL ((void*)0)

/* Registers for one system call: d0-d7, a0-a2. The gate loads them before the call and
 * stores them after the call. */
typedef struct Regs {
    u32 d[8];
    u32 a[3];
} Regs;

/* System calls (TRAP #0 function word). */
enum {
    F_Exit = 0x06,
    F_Sleep = 0x0A,
    F_Time = 0x15,
    F_SRqMem = 0x28,
    I_Open = 0x84,
    I_Seek = 0x88,
    I_Read = 0x89,
    I_GetStt = 0x8D,
    I_SetStt = 0x8E,
    I_Close = 0x8F,
};

/* Status codes. */
enum {
    SS_Size = 0x02,
    SS_Play = 0x2D,
    SS_Abort = 0x31,
    SS_DM = 0x51,
    SS_GC = 0x52,
    SS_DC = 0x56,
    SS_PT = 0x59,
};

/* Function codes in the SS_DC group. */
enum {
    DC_CrFCT = 0,
    DC_WrFCT = 2,
    DC_CrLCT = 6,
    DC_WrLCT = 8,
    DC_WrLI = 10,
    DC_FLnk = 12,
    DC_Exec = 14,
};

/* Other function codes. */
enum {
    DM_Creat = 0,
    GC_Show = 1,
    PT_Coord = 0,
};

/// Does one system call with the given call number. Returns 0, or the error code when the
/// call sets the carry flag.
u16 os9(u32 call, Regs* regs);

#endif
