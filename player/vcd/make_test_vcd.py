# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes a small test Video CD with the Dub CD-i player, for a test in MAME or on a player.

The disc is a CD-i Bridge volume in one Mode 2 track (MODE2/2352, a .bin and a .cue file):
- CDI/CDI_DCVC.APP (the player module) and CDI/VCDPLAY.DAT (the play index), Form 1;
- MPEGAV/AVSEQ01.DAT and MPEGAV/AVSEQ02.DAT: MPEG-1 tracks in Form 2 real-time sectors;
- SEGMENT/ITEM0001.DAT: an MPEG-1 still picture for the menu, in Form 2 sectors.

The application identifier of the volume is the path of the player. The MPEG files come from
FFmpeg (the vcd format: 2324-byte packs). Video packs go in sectors with submode
real-time|Form 2|video and coding $0F, audio packs with real-time|Form 2|audio and coding $7F,
and padding packs in empty sectors. This is only a test disc for the player, not a complete
Video CD (it has no VCD folder).

Usage: python3 -I make_test_vcd.py OUT_BASENAME --module FILE [--menu] [--app-id ID]
  --module  the player module, as dc::dub::vcd_player_module() gives it.
  --menu    adds a menu (a selection list with 2 choices) before the tracks.
Needs ffmpeg.
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile
import time

SECTOR = 2352
SYNC = b'\x00' + b'\xff' * 10 + b'\x00'
SM_EOR, SM_VIDEO, SM_AUDIO, SM_DATA, SM_FORM2, SM_RT, SM_EOF = 1, 2, 4, 8, 32, 64, 128
NONE = 0xFFFF


def edc_table():
    """Gives the table of the EDC (the CRC of CD-ROM sectors)."""
    out = []
    for i in range(256):
        e = i
        for _ in range(8):
            e = (e >> 1) ^ (0xD8018001 if e & 1 else 0)
        out.append(e)
    return out


EDC = edc_table()
GF_F = [0] * 256
GF_B = [0] * 256
for _i in range(256):
    _j = (_i << 1) ^ (0x11D if _i & 0x80 else 0)
    GF_F[_i] = _j & 0xFF
    GF_B[_i ^ (_j & 0xFF)] = _i


def edc(data):
    """Gives the EDC of data."""
    e = 0
    for b in data:
        e = EDC[(e ^ b) & 0xFF] ^ (e >> 8)
    return e


def ecc_part(src, major_count, minor_count, major_mult, minor_inc):
    """Gives the P or Q parity bytes of the bytes from offset 12 of a sector."""
    size = major_count * minor_count
    out = bytearray(major_count * 2)
    for major in range(major_count):
        index = (major >> 1) * major_mult + (major & 1)
        a = 0
        b = 0
        for _ in range(minor_count):
            t = src[index]
            index += minor_inc
            if index >= size:
                index -= size
            a ^= t
            b ^= t
            a = GF_F[a]
        a = GF_B[GF_F[a] ^ b]
        out[major] = a
        out[major + major_count] = a ^ b
    return out


def bcd(n):
    """Gives n in binary-coded decimal."""
    return ((n // 10) << 4) | (n % 10)


def sector(lba, data, submode, form2=False, file_no=0, channel=0, coding=0):
    """Gives a Mode 2 sector of 2352 bytes: sync, header, subheader, data, EDC and ECC."""
    s = bytearray(SECTOR)
    s[0:12] = SYNC
    a = lba + 150
    s[12:16] = bytes([bcd(a // 4500), bcd(a // 75 % 60), bcd(a % 75), 2])
    sub = bytes([file_no, channel, submode | (SM_FORM2 if form2 else 0), coding])
    s[16:20] = sub
    s[20:24] = sub
    if form2:
        s[24:24 + len(data)] = data
        s[2348:2352] = struct.pack('<I', edc(s[16:2348]))
    else:
        s[24:24 + len(data)] = data
        s[2072:2076] = struct.pack('<I', edc(s[16:2072]))
        saved = bytes(s[12:16])
        s[12:16] = bytes(4)
        s[0x81C:0x81C + 172] = ecc_part(s[12:12 + 2064], 86, 24, 2, 86)
        s[0x8C8:0x8C8 + 104] = ecc_part(s[12:12 + 2236], 52, 43, 86, 88)
        s[12:16] = saved
    return bytes(s)


def both16(v):
    """Gives v as 16 bits, little-endian then big-endian."""
    return struct.pack('<H', v) + struct.pack('>H', v)


def both32(v):
    """Gives v as 32 bits, little-endian then big-endian."""
    return struct.pack('<I', v) + struct.pack('>I', v)


def dir_record(name, extent, size, is_dir=False, form2=False):
    """Gives an ISO 9660 directory record with the CD-ROM XA attributes."""
    g = time.gmtime(0x6000_0000)
    rec = bytearray([0, 0]) + both32(extent) + both32(size)
    rec += bytes([g.tm_year - 1900, g.tm_mon, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec, 0])
    rec += bytes([2 if is_dir else 0, 0, 0]) + both16(1) + bytes([len(name)]) + name
    if len(rec) % 2:
        rec += b'\0'
    attr = 0x0555 | (0x8800 if is_dir else 0x1000 | 0x2000 if form2 else 0x0800)
    rec += struct.pack('>HHH', 0, 0, attr) + b'XA' + bytes([1 if form2 else 0]) + bytes(5)
    rec[0] = len(rec)
    return bytes(rec)


def pad(b, n):
    """Gives b filled with spaces to n bytes."""
    return b[:n] + b' ' * (n - len(b[:n]))


def mpeg_packs(args, seconds, still=False):
    """Encodes an FFmpeg test picture to a VCD MPEG-1 stream. Gives the 2324-byte packs."""
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, 'a.mpg')
        src = args
        cmd = ['ffmpeg', '-loglevel', 'error', '-y', *src, '-t', str(seconds)]
        if still:
            cmd += ['-target', 'pal-vcd', '-frames:v', '1', '-an', out]
        else:
            cmd += ['-target', 'pal-vcd', out]
        subprocess.run(cmd, check=True)
        data = open(out, 'rb').read()
    if still:
        # A VCD still is on video stream 1 (0xE1), not on stream 0.
        data = data.replace(b'\x00\x00\x01\xe0', b'\x00\x00\x01\xe1')
    return [data[i:i + 2324] for i in range(0, len(data) - 2323, 2324)]


def mpeg_sectors(packs, video_ch=1, audio_ch=1):
    """Gives (submode, channel, coding, data) for each pack of an MPEG file."""
    out = []
    for p in packs:
        sid = p[15]
        if sid == 0xBB:
            sid = p[18 + struct.unpack('>H', p[16:18])[0] + 3]
        if 0xE0 <= sid <= 0xEF:
            out.append((SM_RT | SM_VIDEO, video_ch, 0x0F, p))
        elif 0xC0 <= sid <= 0xDF:
            out.append((SM_RT | SM_AUDIO, audio_ch, 0x7F, p))
        else:
            out.append((SM_RT, 0, 0, bytes(2324)))
    sub, ch, coding, data = out[-1]
    out[-1] = (sub | SM_EOR | SM_EOF, ch, coding, data)
    return out


def index_file(items, lists, refs, first):
    """Gives VCDPLAY.DAT (see docs/vcd-cdi-player.md)."""
    out = b'DCVC' + struct.pack('>HHHHHH', 1, len(items), len(lists), first, len(refs), 1)
    for name, first_sector, sectors, video, audio, still, track in items:
        out += name.encode().ljust(24, b'\0')
        out += struct.pack('>IIBBBBHH', first_sector, sectors, video, audio, 1 if still else 0, 0, track, 0)
    for kind, count, prev, nxt, ret, default, timeout, wait, base, background, ref in lists:
        out += struct.pack('>BBHHHHHHHHHI', kind, count, prev, nxt, ret, default, timeout, wait, base,
                           background, ref, 0)
    return out + b''.join(struct.pack('>H', r) for r in refs)


def build(out_base, menu, app_id, module):
    """Writes the .bin and .cue files of the test disc."""
    track1 = mpeg_sectors(mpeg_packs(['-f', 'lavfi', '-i', 'testsrc=size=352x288:rate=25', '-f', 'lavfi',
                                      '-i', 'sine=frequency=440:sample_rate=44100'], 8))
    track2 = mpeg_sectors(mpeg_packs(['-f', 'lavfi', '-i', 'smptebars=size=352x288:rate=25', '-f', 'lavfi',
                                      '-i', 'sine=frequency=880:sample_rate=44100'], 8))
    still = mpeg_sectors(mpeg_packs(['-f', 'lavfi', '-i', 'testsrc2=size=352x288:rate=25'], 1, True),
                         video_ch=2)
    items = [('MPEGAV/AVSEQ01.DAT', 0, 0, 1, 1, False, 2),
             ('MPEGAV/AVSEQ02.DAT', 0, 0, 1, 1, False, 3),
             ('SEGMENT/ITEM0001.DAT', 0, 0, 2, 0xFF, True, 0)]
    if menu:
        lists = [(2, 2, NONE, NONE, NONE, NONE, NONE, NONE, 1, 2, 0),
                 (1, 1, NONE, 2, 0, NONE, NONE, 0, 0, NONE, 2),
                 (1, 1, 1, NONE, 0, NONE, NONE, 0, 0, NONE, 3)]
        refs = [1, 2, 0, 1]
        index = index_file(items, lists, refs, 0)
    else:
        index = index_file(items, [], [], NONE)

    # Layout: PVD 16, terminator 17, path tables 18-21, root 22, CDI 23, MPEGAV 24, SEGMENT 25.
    lba = 26
    files = {}
    for key, data, rt in (('CDI_DCVC.APP', module, None), ('VCDPLAY.DAT', index, None),
                          ('AVSEQ01.DAT', None, track1), ('AVSEQ02.DAT', None, track2),
                          ('ITEM0001.DAT', None, still)):
        n = len(rt) if rt else max(1, (len(data) + 2047) // 2048)
        files[key] = (lba, n, data, rt)
        lba += n
    volume = lba
    dirs = {'CDI': (23, ['CDI_DCVC.APP', 'VCDPLAY.DAT']),
            'MPEGAV': (24, ['AVSEQ01.DAT', 'AVSEQ02.DAT']),
            'SEGMENT': (25, ['ITEM0001.DAT'])}
    root = dir_record(b'\0', 22, 2048, True) + dir_record(b'\1', 22, 2048, True)
    for d in sorted(dirs):
        root += dir_record(d.encode(), dirs[d][0], 2048, True)
    sectors = {22: root}
    for d, (at, names) in dirs.items():
        rec = dir_record(b'\0', at, 2048, True) + dir_record(b'\1', 22, 2048, True)
        for n in sorted(names):
            f_lba, f_n, data, rt = files[n]
            size = f_n * 2048 if rt else len(data)
            rec += dir_record((n + ';1').encode(), f_lba, size, False, rt is not None)
        sectors[at] = rec
    # Path tables: the root (1), then the folders in name order, all with parent 1.
    pt_l = bytes([1, 0]) + struct.pack('<IH', 22, 1) + b'\0\0'
    pt_m = bytes([1, 0]) + struct.pack('>IH', 22, 1) + b'\0\0'
    for d in sorted(dirs):
        name = d.encode() + (b'\0' if len(d) % 2 else b'')
        pt_l += bytes([len(d), 0]) + struct.pack('<IH', dirs[d][0], 1) + name
        pt_m += bytes([len(d), 0]) + struct.pack('>IH', dirs[d][0], 1) + name
    stamp = b'2026121300000000\0'
    pvd = bytearray(2048)
    pvd[0:7] = b'\x01CD001\x01'
    pvd[8:40] = pad(b'CD-RTOS CD-BRIDGE', 32)
    pvd[40:72] = pad(b'DUB_TEST_VCD', 32)
    pvd[80:88] = both32(volume)
    pvd[120:124] = both16(1)
    pvd[124:128] = both16(1)
    pvd[128:132] = both16(2048)
    pvd[132:140] = both32(len(pt_l))
    pvd[140:144] = struct.pack('<I', 18)
    pvd[144:148] = struct.pack('<I', 19)
    pvd[148:152] = struct.pack('>I', 20)
    pvd[152:156] = struct.pack('>I', 21)
    pvd[156:190] = bytes([34]) + dir_record(b'\0', 22, 2048, True)[1:34]
    pvd[190:574] = b' ' * 384
    pvd[574:702] = pad(app_id.encode(), 128)
    pvd[702:813] = b' ' * 111
    pvd[813:830] = stamp
    pvd[830:847] = stamp
    pvd[847:881] = b'0' * 16 + b'\0' + b'0' * 16 + b'\0'
    pvd[881] = 1
    pvd[1024:1032] = b'CD-XA001'
    term = b'\xffCD001\x01'
    with open(out_base + '.bin', 'wb') as f:
        for n in range(16):
            f.write(sector(n, b'', 0, True))
        f.write(sector(16, pvd, SM_DATA | SM_EOR))
        f.write(sector(17, term, SM_DATA | SM_EOR | SM_EOF))
        for n, t in ((18, pt_l), (19, pt_l), (20, pt_m), (21, pt_m)):
            f.write(sector(n, t, SM_DATA | SM_EOR | SM_EOF))
        for n in range(22, 26):
            f.write(sector(n, sectors[n], SM_DATA | SM_EOR | SM_EOF))
        for key in ('CDI_DCVC.APP', 'VCDPLAY.DAT', 'AVSEQ01.DAT', 'AVSEQ02.DAT', 'ITEM0001.DAT'):
            f_lba, f_n, data, rt = files[key]
            for k in range(f_n):
                if rt:
                    sub, ch, coding, d = rt[k]
                    f.write(sector(f_lba + k, d, sub, True, 1, ch, coding))
                else:
                    last = SM_EOR | SM_EOF if k == f_n - 1 else 0
                    f.write(sector(f_lba + k, data[k * 2048:(k + 1) * 2048], SM_DATA | last))
        for n in range(volume, volume + 150):
            f.write(sector(n, b'', 0, True))
    with open(out_base + '.cue', 'w', newline='\r\n') as f:
        f.write(f'FILE "{os.path.basename(out_base)}.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n')
    print(f'{out_base}.bin: {volume + 150} sectors; tracks {files["AVSEQ01.DAT"][1]} and '
          f'{files["AVSEQ02.DAT"][1]} sectors; application identifier {app_id}')


def main():
    """Reads the options and writes the disc."""
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('out')
    ap.add_argument('--menu', action='store_true')
    ap.add_argument('--app-id', default='CDI/CDI_DCVC.APP')
    ap.add_argument('--module', required=True)
    a = ap.parse_args()
    module = open(a.module, 'rb').read()
    build(a.out, a.menu, a.app_id, module)


if __name__ == '__main__':
    sys.exit(main())
