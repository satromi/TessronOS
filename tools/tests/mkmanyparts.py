#!/usr/bin/env python3
"""Make the USB disk of many partitions that ディスク操作's 接続 is tried
with (tools/tests/ui_disk_many.steps, docs/design 8.12).

  mkmanyparts.py OUTDIR

  volm.img  48MB  GPT of 73 partitions: 72 FAT12 ones of 512KB, then a
                  TSFS "VOLM" of 8MB as the seventy-third. 接続 offers a row
                  for every one; the TSFS one is the row chosen at first,
                  after the seventy-two (more than the 64 rows the program
                  held before).

Built on the GPT of tools/tests/mkvoldisk.py.
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from mkvoldisk import gpt_disk, MB             # noqa: E402

NFAT = 72


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    gpt_disk(os.path.join(out, "volm.img"), 48,
             [("fat12", MB // 2, "M%d" % i) for i in range(NFAT)] + [("tsfs", 8 * MB, "VOLM")])
    print("%s: volm.img" % out)


if __name__ == "__main__":
    main()
