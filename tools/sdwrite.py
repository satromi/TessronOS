#!/usr/bin/env python3
#
# sdwrite.py -- a disk image written over the whole of a medium put in
# (make sd SD=/dev/<name>; docs/design/12-development.md 12.2.3)
#
# Copyright (C) 2026 satromi
# This software is distributed under the T-License 2.2.
#
# Usage: sdwrite.py [--yes] IMAGE DEVICE
#
# DEVICE is a block device: on TessronOS a USB disk or an SD card that can
# be taken out, opened through /dev by an administrator (/dev/uda, the
# kernel refuses the disks inside the machine and the one the system runs
# from, and one a volume of which is in use, design 7.2.7). The medium is
# shown first -- its name, its size, what is on it now -- and nothing is
# written until the person answers "yes" (--yes: without asking, for a
# script). The image is written from the first sector, the device's cache
# emptied (fsync), and as many bytes read back and compared by SHA-256.
#
# A device of which something is mounted (/proc/self/mounts) is refused
# here as well, so that a Linux machine's own disk is never written.
#

import hashlib
import os
import stat
import struct
import sys

PIECE = 4 * 1024 * 1024
BLKGETSIZE64 = 0x80081272


def size_text(n):
    for unit, k in (('GB', 1 << 30), ('MB', 1 << 20), ('KB', 1 << 10)):
        if n >= k:
            return '%.1f %s' % (n / k, unit)
    return '%d bytes' % n


def device_bytes(fd):
    import fcntl
    try:
        b = fcntl.ioctl(fd, BLKGETSIZE64, b'\0' * 8)
        return struct.unpack('<Q', b)[0]
    except OSError:
        return os.lseek(fd, 0, os.SEEK_END)


def fat_label(fd, lba):
    """The label of a FAT volume at sector lba, '' when none."""
    os.lseek(fd, lba * 512, os.SEEK_SET)
    bs = os.read(fd, 512)
    if len(bs) < 512 or bs[510:512] != b'\x55\xaa':
        return ''
    if bs[82:87] == b'FAT32':
        lab = bs[71:82]
    elif bs[54:57] == b'FAT':
        lab = bs[43:54]
    else:
        return ''
    lab = lab.decode('ascii', 'replace').strip()
    return '' if lab == 'NO NAME' else lab


def what_is_on(fd):
    """Lines saying the partitions on the medium now."""
    os.lseek(fd, 0, os.SEEK_SET)
    mbr = os.read(fd, 1024)
    if len(mbr) < 1024 or mbr[510:512] != b'\x55\xaa':
        return ['no partition table']
    out = []
    if mbr[512:520] == b'EFI PART':
        n, esz = struct.unpack_from('<II', mbr, 512 + 80)
        lba, = struct.unpack_from('<Q', mbr, 512 + 72)
        os.lseek(fd, lba * 512, os.SEEK_SET)
        ents = os.read(fd, min(n, 128) * esz)
        for i in range(len(ents) // esz):
            e = ents[i * esz:(i + 1) * esz]
            if e[:16] == b'\0' * 16:
                continue
            first, last = struct.unpack_from('<QQ', e, 32)
            name = e[56:128].decode('utf-16-le', 'replace').rstrip('\0')
            lab = fat_label(fd, first)
            out.append('partition %d: %s%s%s' % (i + 1, size_text((last - first + 1) * 512),
                                                 ' "%s"' % name if name else '', ' FAT "%s"' % lab if lab else ''))
        return out or ['GPT with no partition']
    for i in range(4):
        t = mbr[446 + i * 16 + 4]
        first, cnt = struct.unpack_from('<II', mbr, 446 + i * 16 + 8)
        if t == 0 or cnt == 0:
            continue
        lab = fat_label(fd, first)
        out.append('partition %d: %s type 0x%02x%s' % (i + 1, size_text(cnt * 512), t,
                                                     ' FAT "%s"' % lab if lab else ''))
    return out or ['MBR with no partition']


def mounted(dev):
    """Whether the device or one of its partitions is mounted here."""
    try:
        lines = open('/proc/self/mounts', encoding='utf-8', errors='replace').read().split('\n')
    except OSError:
        return False
    real = os.path.realpath(dev)
    for line in lines:
        src = line.split(' ', 1)[0]
        if src.startswith('/dev/') and os.path.realpath(src).startswith(real):
            return True
    return False


def main():
    args = sys.argv[1:]
    yes = '--yes' in args
    args = [a for a in args if a != '--yes']
    if len(args) != 2:
        sys.exit('usage: sdwrite.py [--yes] IMAGE DEVICE')
    img, dev = args
    try:
        st = os.stat(dev)
    except OSError as e:
        sys.exit('sdwrite: %s: %s' % (dev, e.strerror))
    if not stat.S_ISBLK(st.st_mode):
        sys.exit('sdwrite: %s is not a block device' % dev)
    if mounted(dev):
        sys.exit('sdwrite: %s is mounted: not written' % dev)
    total = os.path.getsize(img)
    try:
        fd = os.open(dev, os.O_RDONLY)
    except OSError as e:
        sys.exit('sdwrite: %s: %s (an administrator opens it; never the disks inside nor the system\'s)'
                 % (dev, e.strerror))
    nbytes = device_bytes(fd)
    print('sdwrite: %s, %s (%d bytes)' % (dev, size_text(nbytes), nbytes))
    for line in what_is_on(fd):
        print('sdwrite:   now ' + line)
    os.close(fd)
    if total > nbytes:
        sys.exit('sdwrite: the image (%s) is larger than the medium' % size_text(total))
    print('sdwrite: %s (%s) will be written over the whole of it' % (img, size_text(total)))
    if not yes:
        sys.stdout.write('sdwrite: type "yes" to write: ')
        sys.stdout.flush()
        if sys.stdin.readline().strip() != 'yes':
            sys.exit('sdwrite: not written')
    try:
        fd = os.open(dev, os.O_WRONLY)
    except OSError as e:
        sys.exit('sdwrite: %s: %s' % (dev, e.strerror))
    h = hashlib.sha256()
    done = 0
    with open(img, 'rb') as f:
        while True:
            b = f.read(PIECE)
            if not b:
                break
            h.update(b)
            if len(b) % 512:
                b += b'\0' * (512 - len(b) % 512)
            os.write(fd, b)
            done += len(b)
            sys.stdout.write('\rsdwrite: written %s' % size_text(min(done, total)))
            sys.stdout.flush()
    os.fsync(fd)
    os.close(fd)
    print('')
    fd = os.open(dev, os.O_RDONLY)
    r = hashlib.sha256()
    left = total
    while left > 0:
        b = os.read(fd, min(PIECE, left))
        if not b:
            break
        r.update(b)
        left -= len(b)
    os.close(fd)
    if r.digest() != h.digest():
        sys.exit('sdwrite: what was read back differs from the image')
    print('sdwrite: written and read back the same, SHA-256 %s' % h.hexdigest())


if __name__ == '__main__':
    main()
