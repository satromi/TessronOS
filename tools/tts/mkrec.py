#!/usr/bin/env python3
#
# tools/tts/mkrec.py <dic> <voice> <out> — record 1 of 音声合成の辞書
# (design 6.5.9): the files of Open JTalk's dictionary, compressed, and
# the HTS voice, as one record that lib/libtts/tts.c reads
#
#   "TSTTS001", the number of files (u32), for each a name of 32 bytes,
#   offset and size (u64), compressed (u32) and size inflated (u32);
#   the files after. A compressed file is its size inflated (u64) and
#   then the zlib stream.
#
import struct
import sys
import zlib

dic, voice, out = sys.argv[1], sys.argv[2], sys.argv[3]
files = []
for name in ("sys.dic", "matrix.bin", "char.bin", "unk.dic"):
    raw = open(dic + "/" + name, "rb").read()
    files.append((name, struct.pack("<Q", len(raw)) + zlib.compress(raw, 9), 1, len(raw)))
raw = open(voice, "rb").read()
files.append(("voice.htsvoice", raw, 0, len(raw)))

off = 12 + 56 * len(files)
head = b"TSTTS001" + struct.pack("<I", len(files))
for name, blob, z, size in files:
    head += name.encode().ljust(32, b"\0") + struct.pack("<QQII", off, len(blob), z, size)
    off += len(blob)
with open(out + ".new", "wb") as f:
    f.write(head)
    for _, blob, _, _ in files:
        f.write(blob)
import os
os.replace(out + ".new", out)
