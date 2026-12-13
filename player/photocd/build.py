# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the CD-i Photo CD viewer and writes it as a C++ include file for dub_engine.

Needs the m68k-linux-gnu cross tools (GCC and binutils). Run it after a change to the files
in this folder or in player/common, then commit the new
libs/engine/src/photo_cd_viewer_code.inc. A normal Dub build does
not need the cross tools, because it uses the committed include file.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'common'))
import build68k  # noqa: E402

OUT = os.path.join(HERE, '..', '..', 'libs', 'engine', 'src', 'photo_cd_viewer_code.inc')


def main():
    """Compiles, links, checks and writes the include file."""
    build68k.build([os.path.join(HERE, 'start.s'),
                    os.path.join(build68k.COMMON, 'os9gate.s'),
                    os.path.join(HERE, 'viewer.c')], OUT, __file__)


if __name__ == '__main__':
    main()
