# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs the CD-i Photo CD viewer on an emulated 68000 with a small fake of the system calls.

This is not a CD-i emulator. The fake gives the viewer a clock, memory, files in /cd/CDI, a
pointer and a display that records the calls. The test checks the order of the pictures, the
line tables and the 240-line fallback. It needs the Unicorn engine (pip install unicorn). The
viewer code comes from libs/engine/src/photo_cd_viewer_code.inc.

The test does not prove that a real player shows the pictures. For that, use MAME with your own
player firmware (docs/photo-cd-viewer.md).
"""
import os
import re
import struct
import sys

from unicorn import Uc, UC_ARCH_M68K, UC_MODE_BIG_ENDIAN, UC_HOOK_INTR
from unicorn.m68k_const import UC_CPU_M68K_M68000, UC_M68K_REG_PC, UC_M68K_REG_SR
from unicorn.m68k_const import UC_M68K_REG_D0, UC_M68K_REG_A0

HERE = os.path.dirname(os.path.abspath(__file__))
INC = os.path.join(HERE, '..', '..', 'libs', 'engine', 'src', 'photo_cd_viewer_code.inc')
CODE_ADDR = 0x00100000
STACK_TOP = 0x000F0000
HEAP_ADDR = 0x00400000
MEM_SIZE = 0x01000000
E_PNNF = 0xD8          # path name not found
E_UNKSVC = 0xD0        # unknown service
WIDTH = 384
LINES = 280
PIXELS = WIDTH * LINES


def load_code():
    """Reads the bytes of the viewer from the include file."""
    text = open(INC).read()
    return bytes(int(h, 16) for h in re.findall(r'0x([0-9a-f]{2}),', text))


def picture(n):
    """Gives the bytes of test picture n: pixel bytes, then 3 start values for each line."""
    pixels = bytes([n]) * PIXELS
    starts = b''.join(bytes([n, line & 0xFF, 0x80]) for line in range(LINES))
    return pixels + starts


def index_file(count, hold):
    """Gives the bytes of PICTURES.DAT."""
    return b'DCPV' + struct.pack('>HHH', 1, count, hold) + bytes(6)


class Fake:
    """The emulated machine and the fake system calls."""

    def __init__(self, files, clicks=(), refuse_full=False, seconds=12.0):
        """Prepares the CPU, the memory and the scenario."""
        self.uc = Uc(UC_ARCH_M68K, UC_MODE_BIG_ENDIAN)
        self.uc.ctl_set_cpu_model(UC_CPU_M68K_M68000)
        self.uc.mem_map(0, MEM_SIZE)
        self.uc.mem_write(CODE_ADDR, load_code())
        self.uc.hook_add(UC_HOOK_INTR, self.on_trap)
        self.files = files
        self.clicks = list(clicks)
        self.refuse_full = refuse_full
        self.limit_ms = int(seconds * 1000)
        self.clock_ms = 0
        self.heap = HEAP_ADDR
        self.paths = {}
        self.next_path = 3
        self.opened = []
        self.maps = []
        self.lct = []
        self.first_pixels = []
        self.exec_calls = 0
        self.status = None

    def d(self, n, value=None):
        """Reads or writes data register n."""
        if value is None:
            return self.uc.reg_read(UC_M68K_REG_D0 + n)
        self.uc.reg_write(UC_M68K_REG_D0 + n, value & 0xFFFFFFFF)
        return None

    def a(self, n, value=None):
        """Reads or writes address register n."""
        if value is None:
            return self.uc.reg_read(UC_M68K_REG_A0 + n)
        self.uc.reg_write(UC_M68K_REG_A0 + n, value & 0xFFFFFFFF)
        return None

    def cstr(self, addr):
        """Reads a string that ends with a zero byte."""
        out = b''
        while True:
            b = bytes(self.uc.mem_read(addr, 1))
            if b == b'\0':
                return out.decode()
            out += b
            addr += 1

    def alloc(self, size):
        """Gives a new block of memory."""
        addr = self.heap
        self.heap += (size + 15) & ~15
        return addr

    def run(self):
        """Runs the viewer until F$Exit or the end of the scenario time."""
        self.uc.reg_write(UC_M68K_REG_SR, 0x2000)
        self.a(7, STACK_TOP)
        self.uc.emu_start(CODE_ADDR, 0xFFFFFFFF)
        return self.status

    def on_trap(self, uc, intno, _):
        """Does the system call of a trap #0 and sets the carry flag on error."""
        pc = uc.reg_read(UC_M68K_REG_PC)
        if intno != 32:
            raise RuntimeError(f'exception {intno} at +${pc - CODE_ADDR:X}')
        code = struct.unpack('>H', bytes(uc.mem_read(pc + 2, 2)))[0]
        uc.reg_write(UC_M68K_REG_PC, pc + 4)
        err = self.call(code)
        sr = uc.reg_read(UC_M68K_REG_SR)
        if err:
            self.d(1, err)
            uc.reg_write(UC_M68K_REG_SR, sr | 1)
        else:
            uc.reg_write(UC_M68K_REG_SR, sr & ~1)

    def call(self, code):
        """Does one system call. Gives 0 or an error code."""
        if code == 0x06:  # F$Exit
            self.status = self.d(1)
            self.uc.emu_stop()
            return 0
        if code == 0x28:  # F$SRqMem
            self.a(2, self.alloc(self.d(0)))
            return 0
        if code == 0x15:  # F$Time, format 3
            self.d(0, self.clock_ms // 1000)
            self.d(2, (100 << 16) | (self.clock_ms % 1000) // 10)
            return 0
        if code == 0x0A:  # F$Sleep
            self.clock_ms += 10 * max(1, self.d(0))
            if self.clock_ms >= self.limit_ms:
                self.uc.emu_stop()
            return 0
        if code == 0x84:  # I$Open
            name = self.cstr(self.a(0))
            self.opened.append(name)
            if name in ('/vid', '/ptr'):
                kind, data = name[1:], b''
            elif name in self.files:
                kind, data = 'file', self.files[name]
            else:
                return E_PNNF
            path = self.next_path
            self.next_path += 1
            self.paths[path] = [kind, data, 0]
            self.d(0, path)
            return 0
        if code == 0x89:  # I$Read
            p = self.paths[self.d(0) & 0xFFFF]
            data = p[1][p[2]:p[2] + self.d(1)]
            p[2] += len(data)
            self.uc.mem_write(self.a(0), data)
            self.d(1, len(data))
            return 0 if data else 0xD3
        if code == 0x8F:  # I$Close
            del self.paths[self.d(0) & 0xFFFF]
            return 0
        if code == 0x8D:  # I$GetStt
            return self.getstt()
        if code == 0x8E:  # I$SetStt
            return self.setstt()
        return E_UNKSVC

    def getstt(self):
        """Gives the pointer state from the click scenario."""
        if self.d(1) != 0x59:
            return E_UNKSVC
        down = 0
        x = 200
        for at, cx in self.clicks:
            if at <= self.clock_ms < at + 100:
                down, x = 1, cx
        self.d(0, 0x8000 | down)
        self.d(1, ((x * 2) << 16) | 280)
        return 0

    def setstt(self):
        """Does the display calls and records them."""
        group, fn = self.d(1), self.d(2)
        if group == 0x51 and fn == 0:  # DM_Creat
            lines = (self.d(5) & 0xFFFF) // 2
            if self.refuse_full and lines == 280:
                return 0xCF
            mem = self.alloc(self.d(6))
            desc = self.alloc(16)
            self.uc.mem_write(desc + 4, struct.pack('>I', mem))
            self.maps.append(mem)
            self.a(0, desc)
            return 0
        if group == 0x56:
            if fn in (0, 6):  # DC_CrFCT, DC_CrLCT
                self.d(0, 0x100 + fn * 16 + self.d(3))
            elif fn == 8:  # DC_WrLCT
                rows = self.d(6)
                cols = self.d(7)
                raw = bytes(self.uc.mem_read(self.a(0), rows * cols * 4))
                table = struct.unpack(f'>{rows * cols}I', raw)
                self.lct.append(table)
                self.first_pixels.append(bytes(self.uc.mem_read(table[0] & 0xFFFFFF, 4)))
            elif fn == 14:  # DC_Exec
                self.exec_calls += 1
            return 0
        return 0


def disc(count, hold, version=True):
    """Gives the files of a disc with count pictures."""
    suffix = ';1' if version else ''
    files = {'/cd/CDI/PICTURES.DAT' + suffix: index_file(count, hold)}
    for n in range(1, count + 1):
        files[f'/cd/CDI/P{n:04d}.DYV' + suffix] = picture(n)
    return files


def check(cond, what):
    """Stops the test with a message when a condition is false."""
    if not cond:
        sys.exit('FAIL: ' + what)
    print('ok:', what)


def main():
    """Runs the scenarios."""
    # Three pictures, 2 s each. The files have the version ";1".
    fake = Fake(disc(3, 2), seconds=8.5)
    fake.run()
    order = [int(n[9:13]) for n in fake.opened if n.startswith('/cd/CDI/P0') and n.endswith(';1')]
    check(order[:4] == [1, 2, 3, 1], f'the slideshow goes 1, 2, 3, 1 ({order})')
    check(fake.exec_calls == 1, 'DC_Exec once')
    rows = fake.lct[0]
    check(len(rows) == 280 * 2 * 2, 'the line table has 560 UCM rows of 2 columns')
    back = fake.maps[1]
    check(rows[0] == 0x40000000 | back, 'line 0 points at the back map')
    check(rows[4 * 100] == 0x40000000 | (back + 100 * WIDTH), 'line 100 points at its map line')
    check(rows[4 * 100 + 1] == 0xCA000000 | (1 << 16) | (100 << 8) | 0x80, 'line 100 has its start value')
    check(rows[4 * 100 + 2] == rows[4 * 100], 'the second UCM row repeats the line')
    check([p[0] for p in fake.first_pixels[:4]] == [1, 2, 3, 1], 'each line table shows the picture just read')

    # A click on the left third goes back; a click on the right goes on. No hold time.
    fake = Fake(disc(3, 0, version=False), clicks=[(1000, 50), (3000, 300), (5000, 300)], seconds=7)
    fake.run()
    order = [int(n[9:13]) for n in fake.opened if n.startswith('/cd/CDI/P0') and n.endswith('DYV')]
    check(order == [1, 3, 1, 2], f'clicks go 1, 3, 1, 2 ({order})')

    # A player that refuses 280 lines gets the middle 240 lines.
    fake = Fake(disc(1, 0), refuse_full=True, seconds=2)
    fake.run()
    rows = fake.lct[0]
    check(len(rows) == 240 * 2 * 2, 'the fallback line table has 480 UCM rows')
    check(rows[0] == 0x40000000 | (fake.maps[1] + 20 * WIDTH), 'line 0 shows picture line 20')
    check(rows[1] == 0xCA000000 | (1 << 16) | (20 << 8) | 0x80, 'line 0 has the start value of line 20')

    # Without the index, the viewer stops with status $103.
    fake = Fake({}, seconds=1)
    check(fake.run() == 0x103, 'no index gives exit status $103')

    # Without readable pictures, the viewer stops with status $108.
    fake = Fake({'/cd/CDI/PICTURES.DAT': index_file(2, 0)}, seconds=1)
    check(fake.run() == 0x108, 'no pictures give exit status $108')
    print('All checks passed.')


if __name__ == '__main__':
    main()
