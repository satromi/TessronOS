#!/usr/bin/env python3
"""Make the USB disk the test of ファイル変換's progress uses
(tools/tests/ui_xfc_progress.steps).

  mkbigvol.py OUTDIR

  bigv.img  160MB  no partition table: a FAT16 volume on the whole disk
            holding the files of tools/mkfat.py and LARGE.BIN, 60MB, long
            enough to be seen while it is copied, with room for it again
"""

import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from mkfat import SECTOR, dirent, fat_format, fat_layout    # noqa: E402

MB = 1024 * 1024
SPC, ROOT_ENTS, NFATS, RSVD = 8, 64, 2, 1


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    nsect = 160 * MB // SECTOR
    img = bytearray(nsect * SECTOR)
    fat_format(img, 0, nsect, 16, spc=SPC, root_ents=ROOT_ENTS, nfats=NFATS, rsvd=RSVD)
    fatsz, clusters, root_sects = fat_layout(nsect, 16, SPC, RSVD, NFATS, ROOT_ENTS)
    root = (RSVD + NFATS * fatsz) * SECTOR
    data = root + root_sects * SECTOR
    csize = SPC * SECTOR

    size = 60 * MB
    n = size // csize
    first = clusters + 2 - n                    # one run, at the end of the volume
    for f in range(NFATS):
        at = (RSVD + f * fatsz) * SECTOR
        for c in range(first, first + n):
            assert struct.unpack_from("<H", img, at + c * 2)[0] == 0
            struct.pack_into("<H", img, at + c * 2, c + 1 if c + 1 < first + n else 0xFFFF)
    block = bytes((i * 7 + (i >> 8)) & 0xFF for i in range(MB))
    for i in range(size // MB):
        off = data + (first - 2) * csize + i * MB
        img[off:off + MB] = block
        struct.pack_into("<I", img, off, i)
    for i in range(ROOT_ENTS):
        if img[root + i * 32] == 0:
            img[root + i * 32:root + i * 32 + 32] = dirent(b"LARGE   BIN", 0x20, first, size)
            break

    os.makedirs(sys.argv[1], exist_ok=True)
    with open(os.path.join(sys.argv[1], "bigv.img"), "wb") as f:
        f.write(img)


main()
