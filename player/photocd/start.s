| SPDX-License-Identifier: GPL-3.0-or-later
| start.s: entry point, system call gate and 32-bit arithmetic helpers for the CD-i Photo CD viewer.
| The 68000 has no 32-bit multiply or divide, so the compiler calls the helpers below.
        .text
        .globl  start
        .globl  os9
        .globl  __mulsi3
        .globl  __udivsi3
        .globl  __umodsi3
        .globl  __divsi3
        .globl  __modsi3

| Entry point. The module header points here. Runs the viewer and exits with its status.
start:  jsr     viewer_main(%pc)
        move.l  %d0,%d1
        trap    #0
        .word   0x06                    | F$Exit

| u16 os9(u32 call, Regs* regs): does one system call.
| Builds "trap #0; dc.w call; rts" on the stack and calls it. The 68000 has no cache, so
| code on the stack is safe.
os9:    movem.l %d2-%d7/%a2-%a6,-(%sp)  | 44 bytes
        move.l  48(%sp),%d0             | call
        move.l  52(%sp),%a6             | regs
        move.w  #0x4E75,-(%sp)          | rts
        move.w  %d0,-(%sp)              | call number
        move.w  #0x4E40,-(%sp)          | trap #0
        move.l  %sp,%a5                 | jsr (%sp) is not used: some emulators push first
        movem.l (%a6),%d0-%d7/%a0-%a2
        jsr     (%a5)
        movem.l %d0-%d7/%a0-%a2,(%a6)   | movem does not change the flags
        bcs.s   1f
        moveq   #0,%d0
        bra.s   2f
1:      moveq   #0,%d0
        move.w  6(%a6),%d0              | low word of d1: error code
2:      addq.l  #6,%sp
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| u32 __mulsi3(u32 a, u32 b): low 32 bits of a * b.
__mulsi3:
        move.w  4(%sp),%d0              | a high
        mulu.w  10(%sp),%d0             | a high * b low
        move.w  8(%sp),%d1              | b high
        mulu.w  6(%sp),%d1              | b high * a low
        add.w   %d1,%d0
        swap    %d0
        clr.w   %d0
        move.w  6(%sp),%d1              | a low
        mulu.w  10(%sp),%d1             | a low * b low
        add.l   %d1,%d0
        rts

| u32 __udivsi3(u32 a, u32 b): a / b, by shift and subtract.
__udivsi3:
        move.l  %d2,-(%sp)
        move.l  8(%sp),%d0              | a
        move.l  12(%sp),%d1             | b
        bsr.s   udiv
        move.l  (%sp)+,%d2
        rts

| u32 __umodsi3(u32 a, u32 b): a % b.
__umodsi3:
        move.l  %d2,-(%sp)
        move.l  8(%sp),%d0
        move.l  12(%sp),%d1
        bsr.s   udiv
        move.l  %d2,%d0
        move.l  (%sp)+,%d2
        rts

| s32 __divsi3(s32 a, s32 b): a / b, rounded to zero.
__divsi3:
        movem.l %d2-%d3,-(%sp)
        move.l  12(%sp),%d0
        move.l  16(%sp),%d1
        moveq   #0,%d3
        tst.l   %d0
        bpl.s   1f
        neg.l   %d0
        not.b   %d3
1:      tst.l   %d1
        bpl.s   2f
        neg.l   %d1
        not.b   %d3
2:      bsr.s   udiv
        tst.b   %d3
        beq.s   3f
        neg.l   %d0
3:      movem.l (%sp)+,%d2-%d3
        rts

| s32 __modsi3(s32 a, s32 b): a % b, with the sign of a.
__modsi3:
        movem.l %d2-%d3,-(%sp)
        move.l  12(%sp),%d0
        move.l  16(%sp),%d1
        moveq   #0,%d3
        tst.l   %d0
        bpl.s   1f
        neg.l   %d0
        not.b   %d3
1:      tst.l   %d1
        bpl.s   2f
        neg.l   %d1
2:      bsr.s   udiv
        move.l  %d2,%d0
        tst.b   %d3
        beq.s   3f
        neg.l   %d0
3:      movem.l (%sp)+,%d2-%d3
        rts

| udiv: d0 / d1. Gives the quotient in d0 and the remainder in d2. Changes d1.
udiv:   movem.l %d3-%d4,-(%sp)
        moveq   #0,%d2                  | remainder
        moveq   #31,%d3
1:      add.l   %d0,%d0                 | shift the dividend left; the top bit goes to X
        addx.l  %d2,%d2
        cmp.l   %d1,%d2
        bcs.s   2f
        sub.l   %d1,%d2
        addq.l  #1,%d0
2:      dbra    %d3,1b
        movem.l (%sp)+,%d3-%d4
        rts
