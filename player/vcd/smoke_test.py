# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs the CD-i VCD player on an emulated 68000 with a fake of the system calls and of the
Digital Video Cartridge.

This is not a CD-i emulator. The fake gives the player a clock, memory, files, a pointer, a
display that records the calls, real-time play (SS_Play) that fills the play control lists at
75 sectors a second, and the registers of the MPEG decoders and of DMA channel 1, which record
each pack that the player sends. The test checks the order of the packs, the decoders that get
them, the playback control and the exit status. It needs the Unicorn engine (pip install
unicorn). The player module comes from libs/engine/src/vcd_player_module.inc. The fake does
what F$Fork does for it (data area, initialized data and references, registers), as
cdi-sdk docs/modules.md tells. Each read of the field parity bit of the video chip
(libcdi gfx_swap) moves the clock 10 ms forward.

The test does not prove that a real player shows the video. For that, use MAME with your own
player firmware (docs/vcd-cdi-player.md).
"""
import os
import re
import struct
import sys

from unicorn import Uc, UcError, UC_ARCH_M68K, UC_MODE_BIG_ENDIAN, UC_HOOK_INTR
from unicorn import UC_HOOK_MEM_WRITE, UC_HOOK_MEM_READ, UC_HOOK_MEM_READ_UNMAPPED
from unicorn.m68k_const import UC_CPU_M68K_M68000, UC_M68K_REG_PC, UC_M68K_REG_SR
from unicorn.m68k_const import UC_M68K_REG_D0, UC_M68K_REG_A0

HERE = os.path.dirname(os.path.abspath(__file__))
INC = os.path.join(HERE, '..', '..', 'libs', 'engine', 'src', 'vcd_player_module.inc')
MODULE_ADDR = 0x00100000
DATA_ADDR = 0x00200000
HEAP_ADDR = 0x00300000
CSR1R = 0x004FFFF1     # video chip status: bit 5 is the field parity
MEM_SIZE = 0x00800000
CART = 0x00E03000
CART_SIZE = 0x2000
DMA = 0x80004000
E_PNNF = 0xD8          # path name not found
E_UNKSVC = 0xD0        # unknown service
E_EOF = 0xD3
NONE = 0xFFFF
SUB_VIDEO = 0x62       # real-time, Form 2, video
SUB_AUDIO = 0x64       # real-time, Form 2, audio
SUB_EMPTY = 0x60


def load_module():
    """Reads the bytes of the player module from the include file."""
    text = open(INC).read()
    return bytes(int(h, 16) for h in re.findall(r'0x([0-9a-f]{2}),', text))


def pack(kind, tag, n):
    """Gives a 2324-byte MPEG pack: the pack header, then a packet of a stream (0xE0 video or
    0xC0 audio). Bytes 20 to 23 carry the tag of the file and the sector number."""
    head = b'\x00\x00\x01\xBA' + bytes([0x21, 0, 1, 0, 1, 0x80, 0x1B, 0x83])
    stream = b'\x00\x00\x01' + bytes([kind]) + struct.pack('>H', 2324 - 18)
    body = b'\x0F\xFF' + struct.pack('>HH', tag, n)
    data = head + stream + body
    return data + bytes(2324 - len(data))


def mpeg_file(tag, sectors, video_ch=1, audio_ch=1, still=False):
    """Gives the sectors of a real-time MPEG file: (submode, channel, data). Every fourth sector
    is audio, every tenth is an empty sector, and the rest are video. A still file has video
    sectors only."""
    out = []
    for n in range(sectors):
        if not still and n % 10 == 9:
            out.append((SUB_EMPTY, 0, bytes(2324)))
        elif not still and n % 4 == 3:
            out.append((SUB_AUDIO, audio_ch, pack(0xC0, tag, n)))
        else:
            out.append((SUB_VIDEO, video_ch, pack(0xE0, tag, n)))
    return out


def item(name, first=0, sectors=0, video=1, audio=1, still=False, track=0):
    """Gives the 40 bytes of one item of the index."""
    raw = name.encode().ljust(24, b'\0')
    return raw + struct.pack('>IIBBBBHH', first, sectors, video, audio, 1 if still else 0, 0, track, 0)


def play_list(refs_at, count, prev=NONE, nxt=NONE, ret=NONE, wait=0):
    """Gives the 24 bytes of a play list."""
    return struct.pack('>BBHHHHHHHHHI', 1, count, prev, nxt, ret, NONE, NONE, wait, 0, NONE, refs_at, 0)


def selection_list(refs_at, count, base, background=NONE, prev=NONE, nxt=NONE, ret=NONE,
                   default=NONE, timeout=NONE, wait=NONE):
    """Gives the 24 bytes of a selection list."""
    return struct.pack('>BBHHHHHHHHHI', 2, count, prev, nxt, ret, default, timeout, wait, base,
                       background, refs_at, 0)


def end_list():
    """Gives the 24 bytes of an end list."""
    return struct.pack('>BBHHHHHHHHHI', 3, 0, NONE, NONE, NONE, NONE, NONE, 0, 0, NONE, 0, 0)


def index_file(items, lists=(), refs=(), first=NONE, standard=0):
    """Gives the bytes of VCDPLAY.DAT."""
    head = b'DCVC' + struct.pack('>HHHHHH', 1, len(items), len(lists), first, len(refs), standard)
    return head + b''.join(items) + b''.join(lists) + b''.join(struct.pack('>H', r) for r in refs)


class Fake:
    """The emulated machine and the fake system calls and cartridge."""

    def __init__(self, files, moves=(), cartridge=True, seconds=10.0):
        """Prepares the CPU, the memory and the scenario. files maps names to bytes (normal
        files) or lists of sectors (real-time files). moves is a list of (time in ms, dx, dy,
        buttons) for the pointer."""
        self.uc = Uc(UC_ARCH_M68K, UC_MODE_BIG_ENDIAN)
        self.uc.ctl_set_cpu_model(UC_CPU_M68K_M68000)
        self.uc.mem_map(0, MEM_SIZE)
        self.module = load_module()
        self.uc.mem_write(MODULE_ADDR, self.module)
        self.cartridge = cartridge
        if cartridge:
            self.uc.mem_map(CART, CART_SIZE)
        self.uc.mem_map(DMA, 0x1000)
        self.uc.hook_add(UC_HOOK_INTR, self.on_trap)
        self.uc.hook_add(UC_HOOK_MEM_WRITE, self.on_write, begin=CART, end=CART + CART_SIZE - 1)
        self.uc.hook_add(UC_HOOK_MEM_WRITE, self.on_write, begin=DMA, end=DMA + 0xFFF)
        self.uc.hook_add(UC_HOOK_MEM_READ_UNMAPPED, self.on_unmapped)
        self.uc.hook_add(UC_HOOK_MEM_READ, self.on_parity, begin=CSR1R, end=CSR1R)
        self.files = files
        self.moves = list(moves)
        self.limit_ms = int(seconds * 1000)
        self.clock_ms = 0
        self.heap = HEAP_ADDR
        self.paths = {}
        self.next_path = 3
        self.opened = []
        self.status = None
        self.ptr = [360, 240]
        self.buttons = 0
        self.play = None
        self.sector_debt = 0.0
        self.dma_addr = None
        self.video = []        # (tag, sector) of each pack sent to the video decoder
        self.audio = []        # (tag, sector) of each pack sent to the audio decoder
        self.starts = 0        # play commands
        self.resets = 0
        self.overruns = 0
        self.bus_error = False
        self.pictures = None   # (address, bytes) of the two pictures of plane A
        self.seeks = []
        if cartridge:
            self.w16(CART + 0x105E, 0x2000)  # FMV_STS bit 13: ready for a sector

    # ---- Registers and memory ----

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

    def r32(self, addr):
        """Reads a big-endian long."""
        return struct.unpack('>I', bytes(self.uc.mem_read(addr, 4)))[0]

    def w32(self, addr, v):
        """Writes a big-endian long."""
        self.uc.mem_write(addr, struct.pack('>I', v & 0xFFFFFFFF))

    def w16(self, addr, v):
        """Writes a big-endian word."""
        self.uc.mem_write(addr, struct.pack('>H', v & 0xFFFF))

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

    # ---- Running ----

    def fork(self):
        """Does what F$Fork does: the data area, the initialized data and references, and
        the registers. Gives the address of the entry point."""
        mod = self.module
        exec_off, _, mem, stack, idata, irefs = struct.unpack_from('>6I', mod, 0x30)
        off, count = struct.unpack_from('>II', mod, idata)
        self.uc.mem_write(DATA_ADDR + off, mod[idata + 8:idata + 8 + count])
        p = irefs
        for base in (MODULE_ADDR, DATA_ADDR):
            while struct.unpack_from('>I', mod, p)[0] != 0:
                high, n = struct.unpack_from('>HH', mod, p)
                p += 4
                for _ in range(n):
                    a = DATA_ADDR + (high << 16) + struct.unpack_from('>H', mod, p)[0]
                    p += 2
                    self.w32(a, self.r32(a) + base)
            p += 4
        top = DATA_ADDR + ((mem + stack + 256 + 15) & ~15)
        self.d(0, 2)
        self.d(3, 3)
        self.d(5, 0)
        self.d(6, top - DATA_ADDR)
        self.a(1, top)
        self.a(3, MODULE_ADDR)
        self.a(5, top)
        self.a(6, DATA_ADDR + 0x8000)
        self.a(7, top)
        return MODULE_ADDR + exec_off

    def run(self):
        """Runs the player until F$Exit or the end of the scenario time."""
        self.uc.reg_write(UC_M68K_REG_SR, 0x2000)
        pc = self.fork()
        while True:
            try:
                self.uc.emu_start(pc, 0xFFFFFFFF)
                return self.status
            except UcError:
                if not self.bus_error:
                    raise
            # A bus error: the 68000 pushes 14 bytes and goes to the vector at $08.
            self.bus_error = False
            sp = self.a(7) - 14
            self.a(7, sp)
            self.uc.mem_write(sp, bytes(14))
            pc = self.r32(0x8)

    def advance(self, ms):
        """Moves the clock forward: the disc delivers its sectors and the pointer moves."""
        self.clock_ms += ms
        self.deliver(0.075 * ms)
        self.move_pointer()
        if self.clock_ms >= self.limit_ms:
            self.uc.emu_stop()

    def on_parity(self, uc, access, address, size, value, _):
        """Gives the field parity of the video chip, from the clock (50 fields a second)."""
        self.advance(10)
        uc.mem_write(CSR1R, bytes([0x20 if (self.clock_ms // 20) & 1 else 0]))

    def on_unmapped(self, uc, access, address, size, value, _):
        """Turns a read of the missing cartridge into a bus error."""
        if CART <= address < CART + CART_SIZE and not self.cartridge:
            self.bus_error = True
        return False

    def on_trap(self, uc, intno, _):
        """Does the system call of a trap #0, the exception of a line-A instruction, or an RTE."""
        pc = uc.reg_read(UC_M68K_REG_PC)
        if intno == 10:  # line A: push PC and SR, supervisor mode, go to the vector at $28
            sr = uc.reg_read(UC_M68K_REG_SR)
            sp = self.a(7) - 6
            self.a(7, sp)
            self.w16(sp, sr)
            self.w32(sp + 2, pc)
            uc.reg_write(UC_M68K_REG_SR, sr | 0x2000)
            uc.reg_write(UC_M68K_REG_PC, self.r32(0x28))
            return
        if intno == 256:  # RTE: Unicorn leaves it to the hook. Pop SR and PC.
            sp = self.a(7)
            sr = struct.unpack('>H', bytes(uc.mem_read(sp, 2)))[0]
            self.a(7, sp + 6)
            uc.reg_write(UC_M68K_REG_SR, sr)
            uc.reg_write(UC_M68K_REG_PC, self.r32(sp + 2))
            return
        if intno != 32:
            raise RuntimeError(f'exception {intno} at +${pc - MODULE_ADDR:X}')
        code = struct.unpack('>H', bytes(uc.mem_read(pc + 2, 2)))[0]
        uc.reg_write(UC_M68K_REG_PC, pc + 4)
        err = self.call(code)
        sr = uc.reg_read(UC_M68K_REG_SR)
        if err:
            self.d(1, err)
            uc.reg_write(UC_M68K_REG_SR, sr | 1)
        else:
            uc.reg_write(UC_M68K_REG_SR, sr & ~1)

    # ---- The cartridge ----

    def on_write(self, uc, access, address, size, value, _):
        """Records the DMA transfers and the commands of the decoders."""
        if address == DMA + 0x4C and size == 4:
            self.dma_addr = value
        elif address == DMA + 0x47 and value & 0x80:
            uc.mem_write(DMA + 0x40, b'\x80')  # done at once
        elif address == DMA + 0x40:
            uc.mem_write(DMA + 0x40, b'\x00')
        elif address == CART + 0x10C0 and size == 2:
            if value == 0x8000:
                self.video.append(self.tag())
                self.w16(CART + 0x10A4, len(self.video) // 3)  # pictures decoded
            elif value == 0x0008:
                self.starts += 1
            elif value == 0x2000:
                self.resets += 1
                self.w16(CART + 0x10A4, 0)
        elif address == CART and size == 2 and value == 0x8000:
            self.audio.append(self.tag())

    def text_pixels(self):
        """Gives the number of pixels of the text colour (2) in the pictures of plane A."""
        return bytes(self.uc.mem_read(*self.pictures)).count(2)

    def tag(self):
        """Gives (tag, sector) of the pack at the DMA address."""
        data = bytes(self.uc.mem_read(self.dma_addr, 24))
        return struct.unpack('>HH', data[20:24])

    # ---- System calls ----

    def call(self, code):
        """Does one system call. Gives 0 or an error code."""
        if code == 0x06:  # F$Exit
            self.status = self.d(1)
            self.uc.emu_stop()
            return 0
        if code in (0x28, 0x5C):  # F$SRqMem, F$SRqCMem
            size = self.d(0)
            if size == 0xFFFFFFFF:
                size = 0x80000
            self.a(2, self.alloc(size))
            self.d(0, size)
            if code == 0x5C and size > 2 * 384 * 280:  # the pictures of libcdi
                self.pictures = (self.a(2) + 1280, 2 * 384 * 280)
            return 0
        if code == 0x29:  # F$SRtMem
            return 0
        if code == 0x15:  # F$Time, format 3: seconds of the day, then rate and tick
            self.d(0, self.clock_ms // 1000)
            self.d(1, 2460000)
            self.d(2, 0)
            self.d(3, (100 << 16) | (self.clock_ms % 1000) // 10)
            return 0
        if code == 0x0A:  # F$Sleep
            self.advance(10 * max(1, self.d(0)))
            return 0
        if code == 0x09:  # F$Icpt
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
            self.paths[path] = [kind, data, 0, name]
            self.d(0, path)
            return 0
        if code == 0x88:  # I$Seek
            p = self.paths[self.d(0) & 0xFFFF]
            p[2] = self.d(1)
            self.seeks.append((p[3], p[2]))
            return 0
        if code == 0x89:  # I$Read
            p = self.paths[self.d(0) & 0xFFFF]
            data = p[1][p[2]:p[2] + self.d(1)]
            p[2] += len(data)
            self.uc.mem_write(self.a(0), bytes(data))
            self.d(1, len(data))
            return 0 if data else E_EOF
        if code == 0x8F:  # I$Close
            path = self.d(0) & 0xFFFF
            if self.play and self.play['path'] == path:
                self.play = None
            del self.paths[path]
            return 0
        if code == 0x8D:  # I$GetStt
            return self.getstt()
        if code == 0x8E:  # I$SetStt
            return self.setstt()
        return E_UNKSVC

    def getstt(self):
        """Gives the size of a file or the pointer state."""
        path = self.d(0) & 0xFFFF
        if self.d(1) == 0x02:  # SS_Size
            data = self.paths[path][1]
            self.d(2, len(data) * 2048 if isinstance(data, list) else len(data))
            return 0
        if self.d(1) != 0x59:
            return E_UNKSVC
        self.d(0, 0x8000 | self.buttons)
        self.d(1, (self.ptr[0] << 16) | self.ptr[1])
        return 0

    def move_pointer(self):
        """Applies the pointer moves of the scenario that are due."""
        while self.moves and self.moves[0][0] <= self.clock_ms:
            _, dx, dy, buttons = self.moves.pop(0)
            self.ptr[0] += dx
            self.ptr[1] += dy
            self.buttons = buttons

    def setstt(self):
        """Does the display, pointer and play calls."""
        group, fn = self.d(1), self.d(2)
        path = self.d(0) & 0xFFFF
        if group == 0x59 and fn == 3:  # PT_Pos
            self.ptr = [self.d(3) >> 16, self.d(3) & 0xFFFF]
            return 0
        if group == 0x2D:  # SS_Play
            p = self.paths[path]
            pcb = self.a(0)
            self.play = {'path': path, 'pcb': pcb, 'sectors': p[1], 'pos': p[2] // 2048,
                         'mask': self.r32(pcb + 8),
                         'cil': [self.r32(pcb + 14), self.r32(pcb + 18), self.r32(pcb + 22)]}
            return 0
        if group == 0x31:  # SS_Abort
            self.play = None
            return 0
        return 0

    def deliver(self, count):
        """Puts the next sectors of the play into the PCL cells, as the CD drive does: video
        sectors in the video list, audio sectors in the audio list, others in the data list,
        each by the channel index list (CIL) entry of its channel."""
        if not self.play:
            return
        self.sector_debt += count
        while self.sector_debt >= 1 and self.play:
            self.sector_debt -= 1
            play = self.play
            if play['pos'] >= len(play['sectors']):
                return
            sub, ch, data = play['sectors'][play['pos']]
            play['pos'] += 1
            if not play['mask'] & (1 << ch):
                continue
            kind = 0 if sub & 0x02 else 1 if sub & 0x04 else 2
            cil = play['cil'][kind]
            if cil == 0:
                continue
            cell = self.r32(cil + 4 * ch)
            if cell == 0:
                continue
            ctrl = bytes(self.uc.mem_read(cell, 1))[0]
            if ctrl & 1:
                self.overruns += 1
                continue
            if kind == 1:  # CD-RTOS gives 2304 bytes of an audio sector (seen in MAME)
                data = data[:2304]
            self.uc.mem_write(self.r32(cell + 10), data)
            self.w32(cell + 24, len(data))
            self.uc.mem_write(cell, bytes([ctrl | 1]))
            self.w32(cil + 4 * ch, self.r32(cell + 6))


def check(cond, what):
    """Stops the test with a message when a condition is false."""
    if not cond:
        sys.exit('FAIL: ' + what)
    print('ok:', what)


def expected(sectors, first=0, count=None):
    """Gives the (video, audio) packs that a file should give, from a first sector."""
    end = len(sectors) if count is None else first + count
    video, audio = [], []
    for sub, _, data in sectors[first:end]:
        if sub == SUB_VIDEO:
            video.append(struct.unpack('>HH', data[20:24]))
        elif sub == SUB_AUDIO:
            audio.append(struct.unpack('>HH', data[20:24]))
    return video, audio


def tags(packs):
    """Gives the file tags of the packs, without repeats."""
    out = []
    for t, _ in packs:
        if not out or out[-1] != t:
            out.append(t)
    return out


def main():
    """Runs the scenarios."""
    seq1 = mpeg_file(1, 150)
    seq2 = mpeg_file(2, 120)
    files = {'/cd/MPEGAV/AVSEQ01.DAT;1': seq1, '/cd/MPEGAV/AVSEQ02.DAT;1': seq2}

    # Without playback control: the two tracks play in order, and the player stops.
    index = index_file([item('MPEGAV/AVSEQ01.DAT', track=2), item('MPEGAV/AVSEQ02.DAT', track=3)])
    fake = Fake(dict(files, **{'/cd/CDI/VCDPLAY.DAT': index}), seconds=12)
    status = fake.run()
    v1, a1 = expected(seq1)
    v2, a2 = expected(seq2)
    check(status == 0, f'two tracks play and the player stops with status 0 ({status})')
    check(fake.video == v1 + v2, 'all video packs go to the video decoder, in order')
    check(fake.audio == a1 + a2, 'all audio packs go to the audio decoder, in order')
    check(fake.overruns == 0, 'no sector is lost')
    check(fake.starts == 2, 'the picture starts once for each track')

    # Next on the thumbpad during track 1 goes to track 2.
    fake = Fake(dict(files, **{'/cd/CDI/VCDPLAY.DAT': index}), moves=[(800, 40, 0, 0)], seconds=12)
    status = fake.run()
    check(status == 0, 'next: the player stops with status 0')
    check(tags(fake.video) == [1, 2], 'next goes from track 1 to track 2')
    check(len([p for p in fake.video if p[0] == 1]) < len(v1) // 2, 'track 1 stops early')
    check([p for p in fake.video if p[0] == 2] == v2, 'track 2 plays from its start')

    # An entry: the item starts at sector 60 and plays 30 sectors.
    index = index_file([item('MPEGAV/AVSEQ01.DAT', first=60, sectors=30)])
    fake = Fake(dict(files, **{'/cd/CDI/VCDPLAY.DAT': index}), seconds=4)
    status = fake.run()
    ev, _ = expected(seq1, 60, 30)
    check(fake.seeks == [('/cd/MPEGAV/AVSEQ01.DAT;1', 60 * 2048)], 'the file is opened at sector 60')
    check(fake.video[:len(ev)] == ev and len(fake.video) <= len(ev) + 3,
          f'about 30 sectors play from sector 60 ({len(fake.video)} video packs)')

    # Playback control: a selection list with a still background and two choices. The user
    # moves right once (choice 2) and pushes button 1. Play list 2 plays track 2 and goes on
    # to the end list.
    still = mpeg_file(9, 12, video_ch=2, audio_ch=0xFF, still=True)
    pbc = dict(files, **{'/cd/SEGMENT/ITEM0001.DAT': still})
    items = [item('SEGMENT/ITEM0001.DAT', video=2, audio=0xFF, still=True),
             item('MPEGAV/AVSEQ01.DAT', track=2), item('MPEGAV/AVSEQ02.DAT', track=3)]
    lists = [selection_list(0, 2, 1, background=0),
             play_list(2, 1, ret=0, nxt=3),
             play_list(3, 1, ret=0, nxt=3),
             end_list()]
    refs = [1, 2, 1, 2]
    pbc['/cd/CDI/VCDPLAY.DAT'] = index_file(items, lists, refs, first=0, standard=1)
    fake = Fake(pbc, moves=[(1500, 30, 0, 0), (2000, 0, 0, 1), (2100, 0, 0, 0)], seconds=10)
    status = fake.run()
    check(status == 0, f'the end list stops the player with status 0 ({status})')
    check(tags(fake.video) == [9, 2], f'the still, then choice 2 plays track 2 ({tags(fake.video)})')
    check(fake.starts == 2, 'the still and the track each start a picture')

    # Return (button 2) from a play list goes back to the selection list. Then a timeout of
    # the selection list goes to list 3.
    lists = [selection_list(0, 2, 1, background=0, timeout=3, wait=2),
             play_list(2, 1, ret=0, nxt=3),
             play_list(3, 1, ret=0, nxt=3),
             end_list()]
    pbc['/cd/CDI/VCDPLAY.DAT'] = index_file(items, lists, refs, first=0)
    fake = Fake(pbc, moves=[(1700, 0, 0, 1), (1800, 0, 0, 0), (3000, 0, 0, 2), (3100, 0, 0, 0)], seconds=12)
    status = fake.run()
    check(status == 0, f'timeout: the player stops with status 0 ({status})')
    check(tags(fake.video) == [9, 1, 9], f'select 1, return to the menu, then the timeout ({tags(fake.video)})')

    # Without the cartridge, the player shows a text and stops with status $10A.
    index = index_file([item('MPEGAV/AVSEQ01.DAT')])
    fake = Fake(dict(files, **{'/cd/CDI/VCDPLAY.DAT': index}), cartridge=False, seconds=8)
    check(fake.run() == 0x10A, 'no cartridge gives exit status $10A')
    check(fake.text_pixels() > 100, 'the player shows a text about the cartridge')

    # Without the index, the player stops with status $103. A bad index gives $104.
    check(Fake({}, seconds=1).run() == 0x103, 'no index gives exit status $103')
    check(Fake({'/cd/CDI/VCDPLAY.DAT': b'DCVC' + bytes(12)}, seconds=1).run() == 0x104,
          'a bad index gives exit status $104')

    # A file that does not open gives $10B.
    index = index_file([item('MPEGAV/AVSEQ09.DAT')])
    check(Fake({'/cd/CDI/VCDPLAY.DAT': index}, seconds=2).run() == 0x10B, 'no playable file gives exit status $10B')
    print('All checks passed.')


if __name__ == '__main__':
    main()
