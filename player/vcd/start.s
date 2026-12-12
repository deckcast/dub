| SPDX-License-Identifier: GPL-3.0-or-later
| start.s: the entry point, the line-A handler and the bus error probe of the CD-i VCD player.
| The system call gate and the 32-bit arithmetic are in ../common/os9gate.s.
|
| The DMA unit of the 68070 operates only in supervisor mode. The CD-i has no MMU, so the
| player puts its handler at the line-A vector ($28). The instruction word $A000 then runs
| super_call(d0, a0) in supervisor mode. The handler and bus_probe are adapted from
| lib/kit/linea.S of libcdi in cdi-sdk (clang-retro, commit 3998f26), for GCC and for a player
| without writable static data: the handler finds the player state in a0, not in a global.
| Those parts are Copyright (c) 2026 the CD-i toolkit's authors and clang-retro contributors,
| under the MIT license in player/vcd/LICENSE.libcdi.
        .text
        .globl  start
        .globl  linea_handler
        .globl  linea_call
        .globl  bus_probe
        .globl  swap_linea

| Entry point. The module header points here. Runs the player and exits with its status.
start:  jsr     player_main(%pc)
        move.l  %d0,%d1
        trap    #0
        .word   0x06                    | F$Exit

| The line-A handler. The registers d0-d7/a0-a6 go on the stack (60 bytes). Then the
| stack has the SR at 60 and the PC at 62 (the address of the $A000 word).
| Calls super_call(saved d0, saved a0) and puts the result into the saved d0.
linea_handler:
        movem.l %d0-%d7/%a0-%a6,-(%sp)
        move.l  32(%sp),-(%sp)          | a0: the player state
        move.l  4(%sp),-(%sp)           | d0: the function number
        jsr     super_call(%pc)
        addq.l  #8,%sp
        move.l  %d0,(%sp)               | the result goes into the saved d0
        movem.l (%sp)+,%d0-%d7/%a0-%a6
        addq.l  #2,2(%sp)               | continue after the $A000 word
        rte

| u32 linea_call(u32 function, void* state): runs super_call in supervisor mode.
linea_call:
        move.l  4(%sp),%d0
        move.l  8(%sp),%a0
        .word   0xA000
        rts

| u16 bus_probe(volatile u16* address): supervisor mode only. Reads the word at the address
| with the bus error vector ($08) pointing here for the time of the read. Gives 1 when the
| read is good and 0 after a bus error. The frame of the bus error is dropped.
bus_probe:
        move.l  4(%sp),%a0
        move.l  0x8,%d1                 | the old bus error vector
        lea     9f(%pc),%a1
        move.l  %a1,0x8
        move.l  %sp,%a1
        move.w  (%a0),%d0
        nop
        moveq   #1,%d0
1:      move.l  %d1,0x8
        rts
9:      move.l  %a1,%sp
        moveq   #0,%d0
        bra.s   1b

| u32 swap_linea(u32 handler): puts a handler at the line-A vector ($28) and gives the old one.
swap_linea:
        move.l  0x28,%d0
        move.l  4(%sp),0x28
        rts
