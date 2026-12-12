| SPDX-License-Identifier: GPL-3.0-or-later
| start.s: the entry point of the CD-i Photo CD viewer. The system call gate and the 32-bit
| arithmetic are in ../common/os9gate.s, which the build links directly after this file.
        .text
        .globl  start

| Entry point. The module header points here. Runs the viewer and exits with its status.
start:  jsr     viewer_main(%pc)
        move.l  %d0,%d1
        trap    #0
        .word   0x06                    | F$Exit
