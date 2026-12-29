#!/usr/bin/env python3
"""A package (.tpk): an application, or the system itself, in one file,
to be installed by dropping it on the list of the バージョン sheet of
システム環境設定.

  tools/mktpk.py --from DIR [--from DIR ...] --program ID|UUID -o OUT.tpk
  tools/mktpk.py --system --machine M --arch A --version R1.200
                 [--over DIR ...] --from DIR [--from DIR ...] [--user DIR ...]
                 [--exclude NAME ...] [--keep UUID ...]
                 [--boot PATH=FILE ...] [--boot-keep PATH=FILE ...] -o OUT.tpk
  tools/mktpk.py --system --machine M --arch A --version R1.200
                 [--over, --from, --user, --exclude, --keep as above] --manifest DIR
  tools/mktpk.py --tree DIR --id ID [--name NAME] --version V --arch A -o OUT.tpk
  tools/mktpk.py --list PKG.tpk

The objects are taken in the TADjs form the system's definitions are
kept in ({uuid}.json, {uuid}_N.xtad, {uuid}_N.bin, {uuid}.ico,
{uuid}_N_M.ext), spread over the --from directories.

An application's package holds the program object, found by its id or
its UUID, the templates its metadata names ("tessronos.program.base")
and the objects it uses that are not templates ("tessronos.program.res":
its menu, its licence), which its record 0 links to so that they go with it. The version is the one the program's
metadata says ("tessronos.program.version", R1.000).

The system's package (--system) holds what an image of one machine is
made of: every object of the --over and --from directories, read as
tools/mktsfs reads them for the system volume (a file of an --over
directory replaces the same file of the --from ones; --exclude leaves a
file out), and of the --user directories (the objects the person starts
with, etc/xtad) only the templates the programs name. Each object says
how an update treats it, in its metadata ("tessronos.update"):

  (nothing)  the system's own: its metadata, icon, records and resources
             are made the package's
  "keep"     the person's (the settings, the user dictionary, the
             browser's store, the home): made only when the system does
             not have it, and never written over
  "links"    a box the person adds to (the program box, the font box,
             the system box): made when missing; otherwise kept as it
             is, with a link added to each object the package's box
             links to and the system's does not

The system volume keeps the same list (package.json's "objects", "keep",
"links" and "outer_links", with the version, the machine and the
processor, but not the boot files) as record 1 of the system box (システム): --manifest DIR
writes it as {uuid}_1.bin for tools/mktsfs to take with --from, and an
update writes the package's there. システム登録 reads it to put the
system's objects on a disk the system was put on before, as an update
would, leaving the rest there as it is.

"outer_links" says, for each box of "links" that has them, its links to
objects the package does not hold ({"box UUID": ["UUID", ...]}): those
the kernel keeps (proc, the list of the devices) and any other not on
the volume. An update is done by the system before it, which gives a
box a link only to an object it has; the first start of the new
version gives the boxes those it lacks (dtsysup.c dt_sysup_fill).

--keep names one more object to be kept (one a build step makes, whose
metadata the build does not write: the Wi-Fi settings). The files the
firmware and the loader read are entries "boot/PATH", PATH as a medium
of tools/mksd.py has the file; the update puts each where the running
system keeps it (a PC installed by システム登録 in \\EFI\\TESSRON\\).
--boot ones are put on the boot partition anew, the one there kept
beside as PATH.old;
--boot-keep ones only where there is none (the start-up settings the
person writes). --machine is the machine the package is for (rpi5,
rpi4, x64, qemu_virt), --arch the processor's architecture.

The file, all of it little endian:

  0   "TSPK"
  4   UH  format (1)
  6   UH  n, the entries
  8   UW  0
  12  UW  0
  16  n entries of 64 bytes:
        name[48]  the file's name as above, "boot/PATH", or "package.json";
                  NUL filled
        UW offset from the start of the file
        UW size
        UW record type (OB_RT_*: 1 xmlTAD, 9 an executable, 15 bytes)
        UW the record's subtype (0 in an application's package)
  ... the bytes of each entry

"package.json" says what it is:
  {"format":1,"program":"UUID","id":"...","name":"...","version":"R1.000",
   "objects":["UUID",...]}
  {"format":1,"kind":"system","id":"tessronos","name":"TessronOS",
   "version":"R1.200","machine":"rpi5","arch":"aarch64","tsfs_format":6,
   "objects":["UUID",...],"keep":["UUID",...],"links":["UUID",...],
   "boot":["PATH",...],"bootkeep":["PATH",...]}
A package of a tree (--tree) holds a tree of files that are not
objects of the system's form, such as a toolchain of the Linux programs
(lx), made into the objects the file layer would make of them (objfs,
design 5.8.1): each directory a box -- a plain object of links that opens
in 仮身一覧 -- whose record 0 links to what is in it, each file an object
of the file's form (peripheral_kernel/obj/xf.c: the bytes in record 1, record 0
showing it, "tessronos.file" saying what it was, "tessronos.exec" when
it may be run), each symbolic link a link object ("tessronos.file.link").
A hard link is made a symbolic link, relative, to the shortest of the
names of its file, as an object shows one name. The top is a box named
NAME (default ID), which the install links from "/" (SYSDEF_ROOT), so
that its programs are /NAME/bin/... to the Linux programs; it is the
"program" of the package as the program object is an application's.
  {"format":1,"kind":"tree","id":"aarch64-none-elf-gcc",
   "name":"aarch64-none-elf-gcc","version":"15.2.0-1","arch":"x86_64",
   "top":"UUID","files":N,"bytes":N,"objects":["UUID",...]}
"arch" is the processor the programs run on, "files" and "bytes" the
files and their bytes, "objects" every object, those below a box before
it and the top last, the files of each one after another in the
package. The version is numbers parted by points, with a revision
after a hyphen, compared number by number. The UUIDs are made from ID
and the path in the tree (tree_uuid), so that an update writes over the
same objects; the install keeps package.json as record 1 of the top, by
which the next update knows what this one brought. The entry of each
object's metadata ({uuid}.json) holds in the place of the subtype the
permission bits of the file (mode & 0777), which the install makes the
object's protection.

"tsfs_format" is the version of the format of the native volume (TSFS)
the system's kernel makes and converts its system volume to
(docs/design 7.3). An update to a package whose format is newer than
the running system volume's tells the person that the disk is
converted at the next start, and asks for it (CONVREQ); a package
without it is taken to be of the volume's own format.
"""

import argparse
import hashlib
import json
import os
import re
import struct
import sys
import uuid as uuidmod

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

MAGIC = b"TSPK"
FORMAT = 1
TSFS_FORMAT = 6                 # TSFSBLK_VERSION6 of include/ts/tsfsblk.h
HEAD = 16
ENTRY = 64
NAME_MAX = 48
RT_TAD, RT_PROG, RT_SYSDATA = 1, 9, 15
VERSION_RE = re.compile(r"^R[0-9]+\.[0-9]{3}$")
TREE_VER_RE = re.compile(r"^[0-9]+(\.[0-9]+)*(-[0-9]+)?$")
FILE_RE = re.compile(r"^([0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12})"
                     r"(\.json|\.ico|_([0-9]+)\.(xtad|bin))$")
MACHINES = ("rpi5", "rpi4", "x64", "qemu_virt")
ARCHS = ("aarch64", "x86_64")
UPDATES = ("keep", "links")
SYSTEM_BOX = "01a0d8c4-5211-7c52-9e0a-3b61d27f4c85"     # システム (SYSDEF_SYSTEM_BOX)
MANIFEST_REC = 1        # its record that lists the system's objects (dtsysup.c SU_MAN_REC)
U32 = 0xFFFFFFFF


def files_of(dirs, uuid):
    """Every file of one object, by its name, from wherever it is"""
    out = {}
    for d in dirs:
        for name in sorted(os.listdir(d)):
            m = FILE_RE.match(name)
            if m and m.group(1) == uuid and name not in out:
                out[name] = os.path.join(d, name)
    return out


def find_program(dirs, want):
    for d in dirs:
        for name in sorted(os.listdir(d)):
            m = FILE_RE.match(name)
            if not m or m.group(2) != ".json":
                continue
            try:
                meta = json.load(open(os.path.join(d, name), encoding="utf-8"))
            except ValueError:
                continue
            prog = meta.get("tessronos", {}).get("program") if isinstance(meta, dict) else None
            if isinstance(prog, dict) and want in (m.group(1), prog.get("id")):
                return m.group(1), meta, prog
    return None, None, None


def record_type(name, data):
    if name.endswith(".xtad"):
        return RT_TAD
    if name.endswith(".bin") and data[:4] == b"\x7fELF":
        return RT_PROG
    return RT_SYSDATA


def write_package(path, entries):
    """entries: [(name, bytes or a file's path, rt, sub)], written in order"""
    sizes = []
    for name, src, _rt, _sub in entries:
        nb = name.encode("utf-8")
        if len(nb) >= NAME_MAX:
            sys.exit("mktpk: the name %s is too long" % name)
        sizes.append(len(src) if isinstance(src, (bytes, bytearray)) else os.path.getsize(src))
    at = HEAD + ENTRY * len(entries)
    if len(entries) > 0xFFFF or at + sum(sizes) > U32:
        sys.exit("mktpk: %d entries of %d bytes do not fit in a package"
                 % (len(entries), sum(sizes)))
    with open(path, "wb") as f:
        f.write(struct.pack("<4sHHII", MAGIC, FORMAT, len(entries), 0, 0))
        for (name, _src, rt, sub), size in zip(entries, sizes):
            f.write(struct.pack("<48sIIII", name.encode("utf-8"), at, size, rt, sub))
            at += size
        for name, src, _rt, _sub in entries:
            if isinstance(src, (bytes, bytearray)):
                f.write(src)
            else:
                with open(src, "rb") as g:
                    while True:
                        b = g.read(1 << 20)
                        if not b:
                            break
                        f.write(b)
    return at


def make(args):
    uuid, meta, prog = find_program(args.dirs, args.program)
    if uuid is None:
        sys.exit("mktpk: no program %s in %s" % (args.program, ", ".join(args.dirs)))
    ver = prog.get("version", "")
    if not VERSION_RE.match(ver):
        sys.exit("mktpk: the program's version %r is not R1.000's form" % ver)
    objects = [uuid] + [b for b in prog.get("base", []) + prog.get("res", []) if b != uuid]
    entries = []
    for u in objects:
        fs = files_of(args.dirs, u)
        if u + ".json" not in fs:
            sys.exit("mktpk: the object %s has no metadata" % u)
        for name, path in fs.items():
            data = open(path, "rb").read()
            entries.append((name, data, record_type(name, data), 0))
    manifest = {"format": FORMAT, "program": uuid, "id": prog.get("id", ""),
                "name": prog.get("name") or meta.get("name", ""), "version": ver,
                "objects": objects}
    entries.insert(0, ("package.json",
                       json.dumps(manifest, ensure_ascii=False).encode("utf-8"), RT_SYSDATA, 0))
    size = write_package(args.output, entries)
    print("%s: %s %s (%s), %d objects, %d bytes"
          % (args.output, manifest["name"], ver, manifest["id"], len(objects), size))


# ---------------------------------------------------------------- the system's package

def boot_pairs(specs, what):
    out = []
    for s in specs:
        path, eq, src = s.partition("=")
        path = path.strip("/")
        if not eq or not path or not os.path.isfile(src):
            sys.exit("mktpk: %s %r is not PATH=FILE of a file there is" % (what, s))
        if ".." in path.split("/"):
            sys.exit("mktpk: %s %r goes out of the boot partition" % (what, s))
        out.append((path, src))
    return out


def system_objects(args):
    """The objects of the system as the image has them, each with how an
    update treats it: [(UUID text, its set, None | "keep" | "links")] in
    UUID order, and those left out with why. The package (make_system)
    and the list the system volume keeps (make_manifest) both take
    theirs from here, so that the two say the same."""
    from tsfs_py import transfer

    if args.machine not in MACHINES:
        sys.exit("mktpk: --machine is one of %s" % ", ".join(MACHINES))
    if args.arch not in ARCHS:
        sys.exit("mktpk: --arch is one of %s" % ", ".join(ARCHS))
    if not VERSION_RE.match(args.version or ""):
        sys.exit("mktpk: the system's version %r is not R1.200's form" % args.version)

    problems = []
    sets = transfer.scan(args.over + args.dirs, problems, len(args.over), args.exclude)
    user = transfer.scan(args.user, problems, 0, args.exclude) if args.user else {}
    for p in problems:
        sys.stderr.write("mktpk: %s\n" % p)

    # the templates the programs name, of the objects the person starts with
    def program_of(s):
        try:
            d = json.load(open(s.json, encoding="utf-8"))
        except (ValueError, OSError):
            return None
        p = d.get("tessronos", {}).get("program") if isinstance(d, dict) else None
        return p if isinstance(p, dict) else None

    for s in list(sets.values()):
        p = program_of(s) if s.json else None
        for b in (p or {}).get("base", []):
            try:
                bu = uuidmod.UUID(b)
            except ValueError:
                continue
            if bu not in sets and bu in user:
                sets[bu] = user[bu]

    # the help texts the programs link to (relationship tessronos.help), of
    # the objects the person starts with, and the texts they link to in
    # turn: 操作説明 goes with the system, and an update puts the new texts
    # in place of the old ones (what the person wrote in them is lost)
    def links_of(s):
        if not s.recs:
            return []
        text = open(s.recs[0][1], encoding="utf-8", errors="replace").read()
        return re.findall(r'<link\b[^>]*>', text)

    def link_id(el):
        m = re.search(r'\bid="([0-9a-f-]{36})', el)
        try:
            return uuidmod.UUID(m.group(1)) if m else None
        except ValueError:
            return None

    todo = []
    for s in list(sets.values()):
        if s.json is None or program_of(s) is None:
            continue
        todo += [link_id(el) for el in links_of(s) if 'relationship="tessronos.help"' in el]
    while todo:
        hu = todo.pop()
        if hu is None or hu in sets or hu not in user:
            continue
        sets[hu] = user[hu]
        todo += [link_id(el) for el in links_of(user[hu])]

    # the objects of the person's that システム links to by a role and that
    # an update adds links to (the system's 原紙箱, "update": "links")
    sysbox = uuidmod.UUID(SYSTEM_BOX)
    if sysbox in sets and sets[sysbox].recs:
        text = open(sets[sysbox].recs[0][1], encoding="utf-8", errors="replace").read()
        for m in re.finditer(r'<link\b[^>]*\bid="([0-9a-f-]{36})_0\.xtad"', text):
            lu = uuidmod.UUID(m.group(1))
            if lu in sets or lu not in user:
                continue
            try:
                d = json.load(open(user[lu].json, encoding="utf-8"))
            except (ValueError, OSError, TypeError):
                continue
            if isinstance(d, dict) and d.get("tessronos", {}).get("update") == "links":
                sets[lu] = user[lu]

    # the samples the first window of 標準 of USERS links to (relationship
    # usres.sample, design 8.7.7), of the objects the person starts with,
    # and what they link to in turn: a new person's own object is made
    # from 標準, so they go with the system, and an update makes them only
    # where they are missing
    samples = set()
    todo = []
    for s in list(sets.values()):
        todo += [link_id(el) for el in links_of(s) if 'relationship="usres.sample"' in el]
    if todo:
        while todo:
            su = todo.pop()
            if su is None or su in sets or su not in user:
                continue
            sets[su] = user[su]
            samples.add(str(su))
            todo += [link_id(el) for el in links_of(user[su])]

    keep_more = set(k.lower() for k in args.keep) | samples
    picked, left = [], []
    for u in sorted(sets, key=str):
        s = sets[u]
        transfer.prepare(s)
        if s.problem:
            left.append((str(u), s.problem))
            continue
        us = str(u)
        d = json.load(open(s.json, encoding="utf-8"))
        how = d.get("tessronos", {}).get("update") if isinstance(d, dict) else None
        if how is not None and how not in UPDATES:
            sys.exit("mktpk: %s says it is updated as %r, not one of %s"
                     % (s.json, how, ", ".join(UPDATES)))
        if us in keep_more:
            how = "keep"
        picked.append((us, s, how))
    return picked, left


def outer_links(picked):
    """The links of each box of "links" to objects the package does not
    hold, in the order its record 0 has them: {box: [UUID, ...]}, a box
    without any left out"""
    held = set(us for us, _s, _h in picked)
    out = {}
    for us, s, how in picked:
        if how != "links" or not s.recs:
            continue
        try:
            text = open(s.recs[0][1], encoding="utf-8", errors="replace").read()
        except OSError:
            continue
        ids = []
        for m in re.finditer(r'<link\b[^>]*\bid="([0-9a-f-]{36})_', text):
            t = m.group(1)
            if t != us and t not in held and t not in ids:
                ids.append(t)
        if ids:
            out[us] = ids
    return out


def system_manifest(args, picked):
    """What the system is: package.json of its package without the boot
    files, as the record MANIFEST_REC of the system box holds it too"""
    return {"format": FORMAT, "kind": "system", "id": "tessronos", "name": "TessronOS",
            "version": args.version, "machine": args.machine, "arch": args.arch,
            "tsfs_format": TSFS_FORMAT,
            "objects": [us for us, _s, _h in picked],
            "keep": [us for us, _s, h in picked if h == "keep"],
            "links": [us for us, _s, h in picked if h == "links"],
            "outer_links": outer_links(picked)}


def make_manifest(args):
    """The list of the system's objects, as the record the system volume
    keeps it in: {SYSTEM_BOX}_{MANIFEST_REC}.bin in the directory given,
    which tools/mktsfs takes with --from"""
    picked, left = system_objects(args)
    man = system_manifest(args, picked)
    os.makedirs(args.manifest, exist_ok=True)
    path = os.path.join(args.manifest, "%s_%d.bin" % (SYSTEM_BOX, MANIFEST_REC))
    data = json.dumps(man, ensure_ascii=False).encode("utf-8")
    with open(path + ".tmp", "wb") as f:
        f.write(data)
    os.replace(path + ".tmp", path)
    for u, why in left:
        sys.stderr.write("mktpk: %s left out: %s\n" % (u, why))
    print("%s: TessronOS %s (%s, %s), %d objects (%d kept, %d boxes added to)"
          % (path, args.version, args.machine, args.arch, len(man["objects"]),
             len(man["keep"]), len(man["links"])))
    return 0                    # what is left out is said; the image goes on without it, as mktsfs does


def make_system(args):
    from tsfs_py import meta as metamod

    picked, left = system_objects(args)
    entries = []
    for us, s, _how in picked:
        entries.append((us + ".json", s.json, RT_SYSDATA, 0))
        if s.icon is not None:
            entries.append((us + ".ico", bytes(s.icon), RT_SYSDATA, 0))
        for pos in range(len(s.recs)):
            kind, path = s.recs[pos]
            r = s.records[pos]
            ext = "xtad" if kind == metamod.REC_XTAD else "bin"
            entries.append(("%s_%d.%s" % (us, pos, ext), path, r["rt"], r.get("sub", 0)))
        for (pos, resno) in sorted(s.res):
            ext, path = s.res[(pos, resno)]
            entries.append((os.path.basename(path), path, RT_SYSDATA, 0))

    boot, bootkeep = [], []
    for path, src in boot_pairs(args.boot, "--boot"):
        boot.append(path)
        entries.append(("boot/" + path, src, RT_SYSDATA, 0))
    for path, src in boot_pairs(args.boot_keep, "--boot-keep"):
        bootkeep.append(path)
        entries.append(("boot/" + path, src, RT_SYSDATA, 0))
    if len(set(boot + bootkeep)) != len(boot + bootkeep):
        sys.exit("mktpk: a boot file is named twice")

    manifest = system_manifest(args, picked)
    manifest["boot"] = boot
    manifest["bootkeep"] = bootkeep
    entries.insert(0, ("package.json",
                       json.dumps(manifest, ensure_ascii=False).encode("utf-8"), RT_SYSDATA, 0))
    size = write_package(args.output, entries)
    for u, why in left:
        sys.stderr.write("mktpk: %s left out: %s\n" % (u, why))
    print("%s: TessronOS %s (%s, %s), %d objects (%d kept, %d boxes added to), "
          "%d boot files, %d bytes"
          % (args.output, args.version, args.machine, args.arch, len(manifest["objects"]),
             len(manifest["keep"]), len(manifest["links"]), len(boot) + len(bootkeep), size))
    return 1 if left else 0


# ---------------------------------------------------------------- a package of a tree of files

TREE_PREFIX = bytes.fromhex("01a0d8c45d70")    # the first 48 bits of every object of a tree
TREE_SOURCE = "package"
TEXT_MAX = 256 * 1024           # XF_TEXT_MAX: the bytes of a text record 0 shows line by line
EXEC_HEAD = 4096                # XF_EXEC_HEAD: the bytes the exec mark is made from

# The extensions peripheral_kernel/obj/xf.c knows (xf_ext): kind and media type
K_TAD, K_ELF, K_FONT, K_DICT, K_IMAGE, K_TEXT, K_BINARY, K_ARCHIVE = 1, 2, 3, 4, 5, 6, 7, 8
XF_EXT = {
    ".xtad": (K_TAD, "application/x-xmltad"), ".elf": (K_ELF, "application/x-elf"),
    ".ttf": (K_FONT, "font/ttf"), ".otf": (K_FONT, "font/otf"), ".ttc": (K_FONT, "font/collection"),
    ".png": (K_IMAGE, "image/png"), ".jpg": (K_IMAGE, "image/jpeg"), ".jpeg": (K_IMAGE, "image/jpeg"),
    ".pic": (K_IMAGE, "image/x-tessronos-picture"),
    ".txt": (K_TEXT, "text/plain"), ".md": (K_TEXT, "text/markdown"), ".csv": (K_TEXT, "text/csv"),
    ".json": (K_TEXT, "application/json"), ".xml": (K_TEXT, "application/xml"),
    ".html": (K_TEXT, "text/html"), ".c": (K_TEXT, "text/x-c"), ".h": (K_TEXT, "text/x-c"),
    ".py": (K_TEXT, "text/x-python"), ".sh": (K_TEXT, "text/x-shellscript"),
    ".log": (K_TEXT, "text/plain"), ".dic": (K_DICT, "application/x-dictionary"),
    ".bpk": (K_ARCHIVE, "application/x-btron-archive"), ".pdf": (K_BINARY, "application/pdf"),
}
RT_FONT, RT_DICT = 11, 12


def tree_uuid(pid, rel):
    """The object of the path rel ("" the top) of the tree of the package
    pid: a version 7 UUID whose time is fixed and whose rest is the
    hash of the two, so that every build and every update of the package
    names the same object by the same UUID"""
    h = bytearray(hashlib.sha1(("tessronos-tree:%s/%s" % (pid, rel)).encode("utf-8")).digest()[:16])
    h[0:6] = TREE_PREFIX
    h[6] = 0x70 | (h[6] & 0x0F)
    h[8] = 0x80 | (h[8] & 0x3F)
    return str(uuidmod.UUID(bytes=bytes(h)))


def ext_at(name):
    """Where the extension of a name starts (its dot), or its end (xf.c ext_at)"""
    i = name.rfind(".")
    return i if i > 0 else len(name)


def kind_of(name, head):
    """What a file is, from its first bytes and then its name (xf.c kind_of)"""
    x = XF_EXT.get(name[ext_at(name):].lower())
    i = 3 if head[:3] == b"\xef\xbb\xbf" else 0
    while i < len(head) and head[i:i + 1] in (b" ", b"\n", b"\r", b"\t"):
        i += 1
    if i + 5 < len(head) and head[i:i + 2] == b"<?":
        j = head.find(b"?>", i)
        i = len(head) if j < 0 else j + 2
        while i < len(head) and head[i:i + 1] in (b" ", b"\n", b"\r"):
            i += 1
    if head[i:i + 4] == b"<tad":
        return K_TEXT, "application/x-xmltad"     # kept in record 1 as it is, as objfs keeps it
    if head[:4] == b"\x7fELF":
        return K_ELF, "application/x-elf"
    if head[:4] in (b"\0\1\0\0", b"OTTO", b"ttcf"):
        return K_FONT, x[1] if x and x[0] == K_FONT else "font/ttf"
    if head[:4] == b"\x89PNG":
        return K_IMAGE, "image/png"
    if head[:2] == b"\xff\xd8":
        return K_IMAGE, "image/jpeg"
    if x and x[0] not in (K_TAD, K_ELF, K_FONT):
        return x
    return K_BINARY, "application/octet-stream"


def kind_rt(kind):
    return {K_ELF: RT_PROG, K_FONT: RT_FONT, K_DICT: RT_DICT}.get(kind, RT_SYSDATA)


def xml_text(b):
    """Bytes as text of an XML element or attribute (xf.c put_xml): cut at a NUL, \\r left out"""
    b = b.split(b"\0", 1)[0].replace(b"\r", b"")
    return (b.replace(b"&", b"&amp;").replace(b"<", b"&lt;").replace(b">", b"&gt;")
            .replace(b'"', b"&quot;"))


def iso(t):
    import time
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(int(t)))


def elf_brand(h):
    """(arch, abi) of an ELF program from its first bytes (xf.c elf_brand)"""
    if len(h) < 64 or h[4] != 2 or h[5] != 1:
        return "", "linux"
    mach = struct.unpack_from("<H", h, 18)[0]
    arch = {183: "aarch64", 62: "x86_64"}.get(mach, "")
    phoff = struct.unpack_from("<Q", h, 32)[0]
    phent, phnum = struct.unpack_from("<HH", h, 54)
    if phent < 56:
        return arch, "linux"
    for i in range(phnum):
        ph = phoff + i * phent
        if ph + phent > len(h):
            break
        if struct.unpack_from("<I", h, ph)[0] != 4:
            continue
        off = struct.unpack_from("<Q", h, ph + 8)[0]
        end = off + struct.unpack_from("<Q", h, ph + 32)[0]
        if end > len(h) or end < off:
            continue
        while off + 12 <= end:
            nsz, dsz, typ = struct.unpack_from("<III", h, off)
            if nsz > end or dsz > end:
                break
            if typ == 1 and nsz == 10 and h[off + 12:off + 22] == b"TessronOS\0":
                return arch, "tessronos-1"
            off += 12 + ((nsz + 3) & ~3) + ((dsz + 3) & ~3)
    return arch, "linux"


def exec_of(h):
    """"tessronos.exec" of a file marked executable (xf.c put_exec)"""
    arch, abi = elf_brand(h)
    typ = ("application/x-elf" if h[:4] == b"\x7fELF"
           else "text/x-shellscript" if h[:2] == b"#!" else "application/octet-stream")
    return {"record": 1, "type": typ, "arch": arch, "abi": abi}


def rec0_file(fname, kind, text):
    """Record 0 of a file: its lines when it is text, else its name (xf.c write_rec0)"""
    out = b'<tad version="1.0" encoding="UTF-8" filename="' + xml_text(fname[:ext_at(fname)].encode("utf-8"))
    out += b'"><document>'
    if kind == K_TEXT:
        out += b"".join(b"<p>" + xml_text(l) + b"</p>" for l in text[:TEXT_MAX].split(b"\n"))
    else:
        out += b"<p>" + xml_text(fname.encode("utf-8")) + b"</p>"
    return out + b"</document></tad>"


def meta_file(fname, kind, mtype, size, mtime, link=None, exe=None):
    """The metadata of an object of the file's form (xf.c meta_of)"""
    tf = {"name": fname}
    if link is not None:
        tf["link"] = link
    tf.update({"mediatype": mtype, "size": size, "mtime": iso(mtime), "source": TREE_SOURCE})
    ts = {"file": tf, "records": [{"n": 0, "rt": RT_TAD}, {"n": 1, "rt": kind_rt(kind)}]}
    if exe is not None:
        ts["exec"] = exe
    app = ({"basic-text-editor": {"defaultOpen": True}} if kind in (K_TAD, K_TEXT)
           else {"archive-manager": {"name": "書庫管理", "defaultOpen": True}} if kind == K_ARCHIVE
           else {})
    return {"name": fname[:ext_at(fname)], "relationship": [], "linktype": False, "refCount": 0,
            "recordCount": 2, "editable": link is None, "deletable": True, "readable": True,
            "applist": app, "tessronos": ts}


def meta_box(name, records):
    """The metadata of a box: a plain object of links that opens in 仮身一覧 (objfs.c of_mkdir)"""
    return {"name": name, "relationship": [], "linktype": False, "refCount": 0,
            "recordCount": records, "editable": True, "deletable": True, "readable": True,
            "applist": {"virtual-object-list": {"name": "仮身一覧", "defaultOpen": True}}}


def rec0_box(name, links):
    """Record 0 of a box: a figure of closed links, one below another as
    knl_obj_link_add lays them out; links: [(the box's UUID, the
    object's UUID, its name)]"""
    import vobjw
    out = ['<tad version="1.0" encoding="UTF-8" filename="%s">\n<figure>\n'
           % xml_text(name.encode("utf-8")).decode("utf-8")]
    top = vobjw.PAD
    h = vobjw.closed_h()
    for box, u, n in links:
        vid = uuidmod.uuid5(uuidmod.UUID(box), u)
        out.append('<link id="%s_0.xtad" vobjid="%s" vobjleft="%d" vobjtop="%d" vobjright="%d" '
                   'vobjbottom="%d" height="%d" chsz="%d" frcol="#000000" chcol="#000000" '
                   'tbcol="#ffffff" bgcol="#ffffff" pictdisp="true" namedisp="true" framedisp="true"/>\n'
                   % (u, vid, vobjw.PAD, top, vobjw.PAD + vobjw.closed_w(n), top + h, h, vobjw.CHSZ))
        top += h + vobjw.GAP
    out.append("</figure>\n</tad>\n")
    return "".join(out).encode("utf-8")


def tree_links(top):
    """The hard links of the tree made symbolic: {path: where it leads}.
    Of each set of names of one file the shortest path (bin/x-gcc before
    x/bin/gcc) is the object, the others links to it, relative"""
    sets = {}
    for d, _dirs, names in os.walk(top):
        for n in names:
            p = os.path.join(d, n)
            st = os.lstat(p)
            if not os.path.islink(p) and st.st_nlink > 1:
                sets.setdefault((st.st_dev, st.st_ino), []).append(p)
    out = {}
    for paths in sets.values():
        paths.sort(key=lambda p: (p.count(os.sep), len(p), p))
        for p in paths[1:]:
            out[p] = os.path.relpath(paths[0], os.path.dirname(p))
    return out


def make_tree(args):
    """A package of the tree args.tree (see the top)"""
    top = os.path.abspath(args.tree)
    if args.arch not in ARCHS:
        sys.exit("mktpk: --arch is one of %s" % ", ".join(ARCHS))
    if not TREE_VER_RE.match(args.version):
        sys.exit("mktpk: the version %r is not of numbers, points and hyphens" % args.version)
    if not os.path.isdir(top):
        sys.exit("mktpk: %s is not a directory" % args.tree)
    pid = args.id
    name = args.name or pid
    hard = tree_links(top)
    entries, objects = [], []
    counts = {"files": 0, "bytes": 0, "links": 0, "boxes": 0}
    folded = []

    def obj(path, rel):
        """The objects of path and of what is below it, the deepest first: its UUID"""
        u = tree_uuid(pid, rel)
        fname = name if rel == "" else os.path.basename(path)
        st = os.lstat(path)
        mode = st.st_mode & 0o777
        if os.path.isdir(path) and not os.path.islink(path):
            kids = sorted(os.listdir(path))
            seen = {}
            for k in kids:
                if k.lower() in seen:
                    folded.append(os.path.join(rel, k))
                seen[k.lower()] = k
            links = [(u, obj(os.path.join(path, k), k if rel == "" else rel + "/" + k), k) for k in kids]
            nrec = 2 if rel == "" else 1
            entries.append((u + ".json", json.dumps(meta_box(fname, nrec), ensure_ascii=False,
                                                    separators=(",", ":")).encode("utf-8"),
                            RT_SYSDATA, mode))
            entries.append((u + "_0.xtad", rec0_box(fname, links), RT_TAD, 0))
            counts["boxes"] += 1
        elif os.path.islink(path) or path in hard:
            target = os.readlink(path) if os.path.islink(path) else hard[path]
            tb = target.encode("utf-8")
            m = meta_file(fname, K_TEXT, "inode/symlink", len(tb), st.st_mtime, link=target)
            entries.append((u + ".json", json.dumps(m, ensure_ascii=False, separators=(",", ":"))
                            .encode("utf-8"), RT_SYSDATA, 0o777))
            entries.append((u + "_0.xtad", rec0_file(fname, K_TEXT, tb), RT_TAD, 0))
            entries.append((u + "_1.bin", tb, RT_SYSDATA, 0))
            counts["links"] += 1
        elif os.path.isfile(path):
            with open(path, "rb") as f:
                head = f.read(TEXT_MAX)
            kind, mtype = kind_of(fname, head)
            exe = exec_of(head[:EXEC_HEAD]) if mode & 0o111 else None
            m = meta_file(fname, kind, mtype, st.st_size, st.st_mtime, exe=exe)
            entries.append((u + ".json", json.dumps(m, ensure_ascii=False, separators=(",", ":"))
                            .encode("utf-8"), RT_SYSDATA, mode))
            entries.append((u + "_0.xtad", rec0_file(fname, kind, head), RT_TAD, 0))
            entries.append((u + "_1.bin", path, kind_rt(kind), 0))
            counts["files"] += 1
            counts["bytes"] += st.st_size
        else:
            sys.exit("mktpk: %s is neither a file, a directory nor a link" % path)
        objects.append(u)
        return u

    topu = obj(top, "")
    if len(set(objects)) != len(objects):
        sys.exit("mktpk: two paths of the tree have the same UUID")
    for f in folded:
        sys.stderr.write("mktpk: %s differs from another name of its directory only by case\n" % f)
    manifest = {"format": FORMAT, "kind": "tree", "id": pid, "name": name, "version": args.version,
                "arch": args.arch, "top": topu, "files": counts["files"], "bytes": counts["bytes"],
                "objects": objects}
    entries.insert(0, ("package.json", json.dumps(manifest, ensure_ascii=False, separators=(",", ":"))
                       .encode("utf-8"), RT_SYSDATA, 0))
    size = write_package(args.output, entries)
    print("%s: %s %s (%s), %d files of %d bytes, %d links, %d boxes, %d objects, %d bytes"
          % (args.output, name, args.version, args.arch, counts["files"], counts["bytes"],
             counts["links"], counts["boxes"], len(objects), size))
    return 0


def show(path):
    with open(path, "rb") as f:
        magic, fmt, n, _, _ = struct.unpack("<4sHHII", f.read(HEAD))
        if magic != MAGIC:
            sys.exit("mktpk: %s is not a package" % path)
        table = f.read(ENTRY * n)
        for i in range(n):
            name, off, size, rt, sub = struct.unpack_from("<48sIIII", table, ENTRY * i)
            name = name.rstrip(b"\0").decode("utf-8")
            print("%-44s %10d  type %2d %d" % (name, size, rt, sub))
            if name == "package.json":
                f.seek(off)
                print("  " + f.read(size).decode("utf-8"))


def main():
    p = argparse.ArgumentParser(prog="mktpk")
    p.add_argument("--from", dest="dirs", action="append", default=[])
    p.add_argument("--over", action="append", default=[])
    p.add_argument("--user", action="append", default=[])
    p.add_argument("--exclude", action="append", default=[])
    p.add_argument("--keep", action="append", default=[])
    p.add_argument("--boot", action="append", default=[])
    p.add_argument("--boot-keep", dest="boot_keep", action="append", default=[])
    p.add_argument("--program")
    p.add_argument("--system", action="store_true")
    p.add_argument("--machine")
    p.add_argument("--arch")
    p.add_argument("--version")
    p.add_argument("-o", "--output")
    p.add_argument("--manifest")
    p.add_argument("--list")
    p.add_argument("--tree")
    p.add_argument("--id")
    p.add_argument("--name")
    a = p.parse_args()
    if a.list:
        show(a.list)
        return 0
    if a.tree:
        if not a.id or not a.version or not a.arch or not a.output:
            p.error("--tree needs --id, --version, --arch and -o")
        return make_tree(a)
    if a.system and a.manifest:
        if not a.dirs:
            p.error("--system --manifest needs --from")
        return make_manifest(a)
    if a.system:
        if not a.dirs or not a.output:
            p.error("--system needs --from and -o")
        return make_system(a)
    if not a.dirs or not a.program or not a.output:
        p.error("--from, --program and -o are needed")
    make(a)
    return 0


if __name__ == "__main__":
    sys.exit(main())
