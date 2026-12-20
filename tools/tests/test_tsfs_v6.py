#!/usr/bin/env python3
"""Tests of the host side TSFS tools on volumes of version 6 (design 7.3,
"形式のバージョン6"), and of the conversion from versions 4 and 5.

    python3 tools/tests/test_tsfs_v6.py [-v] [TestCase ...]

Everything runs on image files in a temporary directory (TMPDIR), so
nothing here touches a device. TestR1500 writes the tools of R1.500
(git 0532d49f) out with git archive, makes volumes of version 5 with
them and looks at one of version 6 with them; it is skipped when git or
the repository is not there.
"""

import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import uuid

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
ROOT = os.environ.get("TSFS_REPO") or os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
sys.path.insert(0, HERE)

from tsfs_py import BlockImage, Superblock, TsfsError, Volume     # noqa: E402
from tsfs_py import head as headmod                               # noqa: E402
from tsfs_py.layout import (COMPAT_CONVREQ, INCOMPAT_FMT5,         # noqa: E402
                            INCOMPAT_FMT6, MAGIC_OBJ, NIL_UUID, T_MAX_SEC,
                            T_MIN_SEC, TRON_EPOCH, VERSION, VERSION5,
                            VERSION6)
from tsfs_py.obj import (F_APPEND, F_FMT6, FORM_TREEN, HEAD_SIZE,  # noqa: E402
                         I_SPARSE, OB_CSUM, OB_MADE, OB_OWNER, OB_PLACE,
                         OB_NPLACE, OB_TIMES, OB_UPDATED, OB_V6_FROM,
                         RUN_UNWRITTEN, TM_CHANGED, TM_MADE, TM_READ,
                         TM_UPDATED, Place)
from test_tsfs_v5 import (export_files, fsck, make_set, meta, put,  # noqa: E402
                          run, same_dirs)

PY = sys.executable
R1500 = "0532d49f"


def digest(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def raw_store(o):
    """The block written as it is held, without what store() does on a
    volume of version 6 (to6, the generation)."""
    o.vol.write_block(o.blk, headmod.seal(o.hdr, o.vol.sb.vol_uuid,
                                          o.vol.sb.journal_seq, MAGIC_OBJ,
                                          o.blk, o.owner))


class Base(unittest.TestCase):

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="tsfs6py_")
        self.addCleanup(shutil.rmtree, self.dir, True)

    def p(self, *names):
        return os.path.join(self.dir, *names)

    def assertClean(self, img, *opts):
        code, rep = fsck(img, *opts)
        self.assertEqual(code, 0, rep.get("errors"))
        return rep

    def mk(self, img, dirs, size="64M", fmt=None):
        args = ["-q", "--size", size]
        if fmt:
            args += ["--format", str(fmt)]
        for d in dirs:
            args += ["--from", d]
        return run("mktsfs", *(args + [img]))

    def made(self, fmt=None, src=None):
        """An image made by mktsfs from a set of objects: (image, UUIDs)."""
        src = src or self.p("src")
        u = make_set(src)
        img = self.p("v.img")
        code, text = self.mk(img, [src], fmt=fmt)
        self.assertEqual(code, 0, text)
        return img, u


# ---------------------------------------------------------------- superblock

class TestSuperblock(Base):

    def test_versions_and_features(self):
        sb = Superblock()
        sb.total_blocks = 4096
        sb.ag_blocks = 1024
        sb.ag_count = 3
        sb.journal_blocks = 100
        good = ((VERSION, 0), (VERSION5, INCOMPAT_FMT5),
                (VERSION6, INCOMPAT_FMT5 | INCOMPAT_FMT6))
        bad = ((VERSION, INCOMPAT_FMT5), (VERSION, INCOMPAT_FMT6),
               (VERSION5, 0), (VERSION5, INCOMPAT_FMT5 | INCOMPAT_FMT6),
               (VERSION6, INCOMPAT_FMT6), (VERSION6, INCOMPAT_FMT5),
               (VERSION6, 0))
        for ver, inc in good:
            sb.version, sb.incompat = ver, inc
            got = Superblock.unpack(sb.pack())
            self.assertEqual(got.format_version, ver)
        for ver, inc in bad:
            sb.version, sb.incompat = ver, inc
            self.assertRaises(TsfsError, Superblock.unpack, sb.pack())

    def test_kept_fields_round_trip(self):
        sb = Superblock()
        sb.total_blocks = 4096
        sb.ag_blocks = 1024
        sb.ag_count = 3
        sb.version, sb.incompat = VERSION6, INCOMPAT_FMT5 | INCOMPAT_FMT6
        sb.csum_root, sb.refc_nodes, sb.resv_blocks = 7, 8, 9
        sb.usage_uuid = uuid.uuid4()
        got = Superblock.unpack(sb.pack())
        self.assertEqual((got.csum_root, got.refc_nodes, got.resv_blocks,
                          got.usage_uuid),
                         (7, 8, 9, sb.usage_uuid))
        self.assertEqual(len(got.rsv_fields()), 4)
        got.rsv_clear()
        self.assertEqual(got.rsv_fields(), [])

    def test_mismatched_copy_is_not_read(self):
        """A copy whose version and features do not agree is a damaged
        copy: the volume opens from the other."""
        img, _u = self.made()
        with Volume.open(BlockImage(img, writable=True)) as vol:
            gen = vol.sb.generation
            bad = vol.sb.copy()
            bad.incompat &= ~INCOMPAT_FMT6
            bad.generation = gen + 1
            vol.raw_write(bad.generation & 1, bad.pack())
            vol.writable = False
        with Volume.open(BlockImage(img)) as vol:
            self.assertEqual(vol.sb.generation, gen)
            self.assertTrue(vol.sb.v6)
            bad_copies = [c for c in vol.sb_copies if not c.ok]
            self.assertEqual(len(bad_copies), 1)


# ---------------------------------------------------------------- making

class TestMake(Base):

    def test_default_is_6(self):
        img, u = self.made()
        rep = self.assertClean(img)
        self.assertEqual(rep["warnings"], [])
        with Volume.open(BlockImage(img)) as vol:
            self.assertEqual(vol.sb.version, VERSION6)
            self.assertTrue(vol.sb.incompat & INCOMPAT_FMT5)
            self.assertTrue(vol.sb.incompat & INCOMPAT_FMT6)
            self.assertEqual(vol.sb.rsv_fields(), [])
            when = (1795219200 - TRON_EPOCH, 0)    # 2026-11-21T00:00:00Z
            for k, obj_uuid in u.items():
                o = vol.object(obj_uuid)
                self.assertTrue(o.flags & F_FMT6, k)
                self.assertGreaterEqual(o.generation, 1, k)
                self.assertEqual(bytes(o.hdr[OB_MADE:OB_MADE + 24]), bytes(24))
                self.assertEqual(o.times(), [when] * 4, k)

    def test_round_trip(self):
        src = self.p("src")
        make_set(src)
        img = self.p("v.img")
        code, text = self.mk(img, [src])
        self.assertEqual(code, 0, text)
        e1 = export_files(img, self.p("e1"))
        img2 = self.p("w.img")
        code, text = run("tsfs-import", "--size", "64M", e1, img2)
        self.assertEqual(code, 0, text)
        self.assertClean(img2)
        with Volume.open(BlockImage(img2)) as vol:
            self.assertTrue(vol.sb.v6)
        e2 = export_files(img2, self.p("e2"))
        self.assertIsNone(same_dirs(e1, e2))

    def test_dates(self):
        """The dates of the metadata to the part of a second; one before
        1985 kept on version 6 and 0 on version 5; out to the second."""
        src = self.p("src")
        os.makedirs(src)
        u = uuid.uuid4()
        put(src, "%s.json" % u, json.dumps(meta(
            "古い", 1, makeDate="1970-01-01T00:00:01.5Z",
            updateDate="2026-12-14T01:02:03.123456789Z",
            accessDate="1985-01-01T00:00:00Z")))
        put(src, "%s_0.xtad" % u, "<document/>")
        upd = (1797210123 - TRON_EPOCH, 123456789)
        for fmt, made in ((6, (1 - TRON_EPOCH, 500000000)), (5, (0, 0))):
            img = self.p("d%d.img" % fmt)
            code, text = self.mk(img, [src], fmt=fmt)
            self.assertEqual(code, 0, text)
            self.assertClean(img)
            with Volume.open(BlockImage(img)) as vol:
                o = vol.object(u)
                self.assertEqual(o.made, made, fmt)
                self.assertEqual(o.updated, upd, fmt)
                self.assertEqual(o.changed, upd, fmt)
                self.assertEqual(o.read, (0, 0), fmt)
            out = export_files(img, self.p("o%d" % fmt))
            with open(os.path.join(out, "%s.json" % u), encoding="utf-8") as f:
                d = json.load(f)
            self.assertEqual(d["updateDate"], "2026-12-14T01:02:03Z")
            self.assertNotIn("accessDate", d)       # 0 is no time
            if fmt == 6:
                self.assertEqual(d["makeDate"], "1970-01-01T00:00:01Z")
            else:
                self.assertNotIn("makeDate", d)


# ---------------------------------------------------------------- conversion

class TestConvert(Base):

    def converted(self, img, before):
        rep = self.assertClean(img)
        self.assertEqual(rep["warnings"], [])
        with Volume.open(BlockImage(img)) as vol:
            self.assertEqual(vol.sb.version, VERSION6)
            self.assertTrue(vol.sb.incompat & INCOMPAT_FMT5)
            self.assertTrue(vol.sb.incompat & INCOMPAT_FMT6)
            self.assertFalse(vol.sb.compat & COMPAT_CONVREQ)
            self.assertEqual(vol.journal.head_version, 5)
            # no object block is written by the conversion
            for obj_uuid, blk in vol.objects():
                self.assertFalse(vol.object(obj_uuid, blk).flags & F_FMT6)
        after = export_files(img, self.p("after"))
        self.assertIsNone(same_dirs(before, after))
        shutil.rmtree(after)

    def test_from_4_and_5(self):
        for fmt in (4, 5):
            img, _u = self.made(fmt=fmt, src=self.p("src%d" % fmt))
            before = export_files(img, self.p("before"))
            with Volume.open(BlockImage(img, writable=True)) as vol:
                vol.sb.compat |= COMPAT_CONVREQ
                vol.write_sb(both=True, spares=True)
            code, text = run("tsfs-convert", "-n", img)
            self.assertEqual(code, 0, text)
            with Volume.open(BlockImage(img)) as vol:
                self.assertEqual(vol.sb.version, fmt)
            code, text = run("tsfs-convert", img)
            self.assertEqual(code, 0, text)
            self.converted(img, before)
            code, text = run("tsfs-convert", img)
            self.assertEqual(code, 0, text)
            self.assertIn("version 6 already", text)
            os.remove(img)
            shutil.rmtree(before)

    def test_cut_after_superblock_from_4(self):
        img, _u = self.made(fmt=4)
        before = export_files(img, self.p("before"))
        code, text = run("tsfs-convert", "--stop-after", "5", img)
        self.assertEqual(code, 1, text)
        with Volume.open(BlockImage(img)) as vol:
            self.assertTrue(vol.sb.v6)
            self.assertEqual(vol.journal.head_state, "old")
        code, text = run("tsfs-convert", img)
        self.assertEqual(code, 0, text)
        self.converted(img, before)

    def test_old_times_then_rewritten(self):
        """An object block without F_FMT6 is read from the fields of
        version 5; written again it is of version 6, the table holding the
        same times and the fields of version 5 0."""
        img, u = self.made(fmt=5)
        t_made = (100, 0)
        t_upd = (1000000000, 123456789)
        t_read = (1000000001, 5)
        with Volume.open(BlockImage(img, writable=True)) as vol:
            o = vol.object(u["doc"])
            o.made, o.updated, o.read = t_made, t_upd, t_read
            o.changed = (5, 5)              # nowhere to go on version 5
            o.store()
            self.assertFalse(o.flags & F_FMT6)
            self.assertEqual(bytes(o.hdr[OB_V6_FROM:HEAD_SIZE]),
                             bytes(HEAD_SIZE - OB_V6_FROM))
            self.assertEqual(struct.unpack_from("<Q", o.hdr, OB_UPDATED)[0],
                             t_upd[0] * 1000000000 + t_upd[1])
        code, text = run("tsfs-convert", img)
        self.assertEqual(code, 0, text)
        self.assertClean(img)
        with Volume.open(BlockImage(img, writable=True)) as vol:
            o = vol.object(u["doc"])
            self.assertFalse(o.is6)
            self.assertEqual(o.times(), [t_made, t_upd, t_read, t_upd])
            o.store()
        with Volume.open(BlockImage(img)) as vol:
            o = vol.object(u["doc"])
            self.assertTrue(o.flags & F_FMT6)
            self.assertEqual(o.generation, 1)
            self.assertEqual(bytes(o.hdr[OB_MADE:OB_MADE + 24]), bytes(24))
            self.assertEqual(o.times(), [t_made, t_upd, t_read, t_upd])
            self.assertEqual(bytes(o.hdr[OB_OWNER:HEAD_SIZE]),
                             bytes(HEAD_SIZE - OB_OWNER))
        self.assertClean(img)

    def test_damaged_not_converted(self):
        img, _u = self.made(fmt=5)
        with Volume.open(BlockImage(img, writable=True)) as vol:
            u, blk = vol.objects()[0]
            o = vol.object(u, blk)
            o.refcnt = o.refcnt + 3
            o.store()
        want = digest(img)
        code, text = run("tsfs-convert", img)
        self.assertEqual(code, 1, text)
        self.assertEqual(digest(img), want)


# ---------------------------------------------------------------- objects

class TestTimes(Base):

    def test_clamp_and_generation(self):
        img, u = self.made()
        with Volume.open(BlockImage(img, writable=True)) as vol:
            o = vol.object(u["doc"])
            g = o.generation
            o.updated = (T_MAX_SEC + 10, 5)
            o.made = (T_MIN_SEC - 1, 7)
            o.read = (-1, 999999999)
            o.store()
            o.store()
            self.assertEqual(o.generation, g + 2)
        with Volume.open(BlockImage(img)) as vol:
            o = vol.object(u["doc"])
            self.assertEqual(o.updated, (T_MAX_SEC, 999999999))
            self.assertEqual(o.made, (T_MIN_SEC, 0))
            self.assertEqual(o.read, (-1, 999999999))
        self.assertClean(img)
        out = export_files(img, self.p("out"))
        with open(os.path.join(out, "%s.json" % u["doc"]), encoding="utf-8") as f:
            d = json.load(f)
        self.assertEqual(d["makeDate"], "0001-01-01T00:00:00Z")
        self.assertEqual(d["updateDate"], "9999-12-31T23:59:59Z")
        self.assertEqual(d["accessDate"], "1984-12-31T23:59:59Z")

    def test_v5_keeps_old_form(self):
        img, u = self.made(fmt=5)
        with Volume.open(BlockImage(img, writable=True)) as vol:
            o = vol.object(u["doc"])
            o.made = (-5, 0)                # before 1985: 0 on version 5
            o.store()
            self.assertFalse(o.flags & F_FMT6)
            self.assertEqual(o.made, (0, 0))
            self.assertEqual(bytes(o.hdr[OB_TIMES:HEAD_SIZE]),
                             bytes(HEAD_SIZE - OB_TIMES))
        self.assertClean(img)


# ---------------------------------------------------------------- fsck

class TestFsck(Base):

    def test_broken_fields_found_and_fixed(self):
        img, u = self.made()
        with Volume.open(BlockImage(img, writable=True)) as vol:
            o = vol.object(u["doc"])
            off = OB_TIMES + TM_UPDATED * 16
            struct.pack_into("<I", o.hdr, off + 8, 0xFFFFFFFF)
            struct.pack_into("<q", o.hdr, OB_TIMES + TM_MADE * 16, T_MAX_SEC + 1)
            struct.pack_into("<I", o.hdr, OB_TIMES + TM_READ * 16 + 12, 1)
            struct.pack_into("<Q", o.hdr, OB_MADE, 12345)
            o.hdr[OB_OWNER] = 1
            o.hdr[OB_CSUM + 9] = 0xAA
            raw_store(o)
            p = vol.object(u["pic"])
            struct.pack_into("<q", p.hdr, OB_TIMES + TM_CHANGED * 16, T_MIN_SEC - 9)
            raw_store(p)
            vol.sb.csum_root = 77
            vol.sb.usage_uuid = uuid.uuid4()
            vol.write_sb(both=True, spares=True)
        before = digest(img)
        code, rep = fsck(img)
        self.assertEqual(code, 1)
        text = json.dumps(rep["errors"])
        self.assertIn("csum_root", text)
        self.assertIn("usage_uuid", text)
        self.assertIn("out of its range", text)
        self.assertIn("not 0", text)
        self.assertEqual(digest(img), before)
        code, rep = fsck(img, "--fix")
        self.assertEqual(code, 0, rep.get("errors"))
        rep = self.assertClean(img)
        with Volume.open(BlockImage(img)) as vol:
            self.assertEqual(vol.sb.rsv_fields(), [])
            self.assertEqual(vol.sb.usage_uuid, NIL_UUID)
            o = vol.object(u["doc"])
            self.assertEqual(o.time_raw(TM_UPDATED)[1], 999999999)
            self.assertEqual(o.made, (T_MAX_SEC, 999999999))
            self.assertEqual(o.time_raw(TM_READ)[2], 0)
            self.assertEqual(bytes(o.hdr[OB_MADE:OB_MADE + 24]), bytes(24))
            self.assertEqual(bytes(o.hdr[OB_OWNER:OB_OWNER + 40]), bytes(40))
            self.assertEqual(bytes(o.hdr[OB_CSUM:HEAD_SIZE]),
                             bytes(HEAD_SIZE - OB_CSUM))
            self.assertEqual(vol.object(u["pic"]).changed, (T_MIN_SEC, 0))

    def test_old_block_with_fields(self):
        """A block without F_FMT6 whose fields from OB_TIMES are not 0 is
        wrong; the fix writes it as one of version 6."""
        img, u = self.made(fmt=5)
        code, text = run("tsfs-convert", img)
        self.assertEqual(code, 0, text)
        with Volume.open(BlockImage(img, writable=True)) as vol:
            o = vol.object(u["box"])
            upd = o.updated
            o.hdr[OB_TIMES + 50] = 3
            raw_store(o)
        code, rep = fsck(img)
        self.assertEqual(code, 1)
        code, rep = fsck(img, "--fix")
        self.assertEqual(code, 0, rep.get("errors"))
        with Volume.open(BlockImage(img)) as vol:
            o = vol.object(u["box"])
            self.assertTrue(o.flags & F_FMT6)
            self.assertEqual(o.times(), [o.made, upd, o.read, upd])

    def test_unknown_feature_left_alone(self):
        img, u = self.made()
        with Volume.open(BlockImage(img, writable=True)) as vol:
            o = vol.object(u["doc"])
            o.incompat = 0x2
            o.hdr[OB_CSUM] = 1
            raw_store(o)
            blk = o.blk
            want = bytes(o.vol.read_block(blk))
        code, rep = fsck(img, "--fix")
        self.assertEqual(code, 1)
        self.assertIn("incompatible features of its own",
                      json.dumps(rep["errors"]))
        with Volume.open(BlockImage(img)) as vol:
            self.assertEqual(bytes(vol.read_block(blk)), want)

    def test_flags(self):
        img, u = self.made(fmt=5)
        with Volume.open(BlockImage(img, writable=True)) as vol:
            o = vol.object(u["doc"])
            o.flags = o.flags | F_FMT6
            raw_store(o)
        code, rep = fsck(img)
        self.assertEqual(code, 1)
        self.assertIn("F_FMT6 on a volume of version 5", json.dumps(rep["errors"]))
        img, u = self.made()
        with Volume.open(BlockImage(img, writable=True)) as vol:
            o = vol.object(u["doc"])
            o.flags = o.flags | F_APPEND
            o.store()
        code, rep = fsck(img)
        self.assertEqual(code, 1)
        self.assertIn("unknown flags 0x8", json.dumps(rep["errors"]))

    def test_rocompat_not_written(self):
        img, _u = self.made()
        with Volume.open(BlockImage(img, writable=True)) as vol:
            vol.sb.ro_compat = 0x1
            vol.write_sb(both=True, spares=True)
        code, rep = fsck(img)
        self.assertIn("read-only features", json.dumps(rep["warnings"]))
        want = digest(img)
        code, rep = fsck(img, "--fix")
        self.assertEqual(code, 2)
        self.assertEqual(digest(img), want)
        code, text = run("tsfs-convert", img)
        self.assertEqual(code, 0, text)        # version 6 already
        self.assertEqual(digest(img), want)

    def test_sparse_holes(self):
        """The records of an object with I_SPARSE may leave blocks out of
        their run tree, also at the end, and have runs marked unwritten;
        without I_SPARSE the same tree is wrong."""
        img, u = self.made()
        with Volume.open(BlockImage(img, writable=True)) as vol:
            o = vol.object(u["doc"])
            pl = o.placements()
            e = [x for x in pl if x.rid == 2][0]
            o.dseg_free(e.place)
            b = [vol.alloc_blk() for _ in range(5)]
            leaf_a, leaf_b, root, d0, d1 = b
            d2 = vol.alloc_blk()
            # blocks 0, 2 (unwritten) under leaf A (0+3), 9 under leaf B (8+2)
            o._seal_node(leaf_a, 2, 0, [(0, d0, 1), (2, d1, 1 | RUN_UNWRITTEN)])
            o._seal_node(leaf_b, 1, 0, [(9, d2, 1)])
            o._seal_node(root, 2, 1, [(0, leaf_a, 3), (8, leaf_b, 2)])
            nbytes = 14 * 4096 - 100      # a hole at the end, past block 9
            e.nbytes = nbytes
            e.place = Place(FORM_TREEN, nbytes, root, 3)
            o.set_table(OB_PLACE, OB_NPLACE, pl)
            o.incompat = I_SPARSE
            o.store()
            vol.flush()
        rep = self.assertClean(img)
        self.assertEqual(rep["warnings"], [])
        with Volume.open(BlockImage(img, writable=True)) as vol:
            o = vol.object(u["doc"])
            o.incompat = 0
            o.store()
        code, rep = fsck(img)
        self.assertEqual(code, 1, rep)
        # the count of runs of an F_TREEN that is not its tree's: damage
        with Volume.open(BlockImage(img, writable=True)) as vol:
            o = vol.object(u["doc"])
            o.incompat = I_SPARSE
            pl = o.placements()
            e = [x for x in pl if x.rid == 2][0]
            e.place = Place(FORM_TREEN, e.nbytes, e.place.a, 4)
            o.set_table(OB_PLACE, OB_NPLACE, pl)
            o.store()
            vol.flush()
        code, rep = fsck(img)
        self.assertEqual(code, 1, rep)
        self.assertIn("says 4 runs, its tree 3", json.dumps(rep["errors"]))


# ---------------------------------------------------------------- R1.500

class TestR1500(Base):
    """The tools of R1.500 make the volumes of version 5 that are
    converted, and refuse one of version 6 without writing to it."""

    old = None

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="tsfs6py_r1500_")
        try:
            arch = subprocess.run(
                ["git", "-c", "safe.directory=*", "-C", ROOT, "archive", R1500,
                 "tools/mktsfs", "tools/fsck.tsfs", "tools/tsfs_py"],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True).stdout
            subprocess.run(["tar", "-x", "-C", cls.tmp], input=arch, check=True)
            cls.old = os.path.join(cls.tmp, "tools")
        except (OSError, subprocess.CalledProcessError) as e:
            shutil.rmtree(cls.tmp, True)
            raise unittest.SkipTest("the tools of R1.500 are not there: %s" % e)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, True)

    def old_tool(self, name, *args):
        e = dict(os.environ)
        e.pop("MAKELEVEL", None)
        e.pop("TSFS_FORMAT", None)
        r = subprocess.run([PY, os.path.join(self.old, name)] + list(args),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           universal_newlines=True, env=e)
        return r.returncode, r.stdout

    def refused(self, img):
        want = digest(img)
        for opts in ([], ["--fix"], ["--relink"], ["--fix", "--relink"]):
            code, text = self.old_tool("fsck.tsfs", *(opts + [img]))
            self.assertEqual(code, 2, (opts, text))
            self.assertEqual(digest(img), want, opts)

    def test_convert_r1500_volume(self):
        src = self.p("src")
        make_set(src)
        img = self.p("old.img")
        code, text = self.old_tool("mktsfs", "-q", "--size", "64M",
                                   "--from", src, img)
        self.assertEqual(code, 0, text)
        with Volume.open(BlockImage(img)) as vol:
            self.assertEqual(vol.sb.version, VERSION5)
        before = export_files(img, self.p("before"))
        code, text = run("tsfs-convert", img)
        self.assertEqual(code, 0, text)
        rep = self.assertClean(img)
        self.assertEqual(rep["warnings"], [])
        with Volume.open(BlockImage(img)) as vol:
            self.assertEqual(vol.sb.version, VERSION6)
        after = export_files(img, self.p("after"))
        self.assertIsNone(same_dirs(before, after))
        self.refused(img)

    def test_r1500_refuses_version6(self):
        img, _u = self.made()
        self.assertClean(img)
        self.refused(img)


if __name__ == "__main__":
    unittest.main()
