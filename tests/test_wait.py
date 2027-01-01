#!/usr/bin/env python3
"""The wait that lets a stick stay in at power-on (src/wait.c), on pictures of sticks.

    build.sh host out/bootmenu && python3 tests/test_wait.py out/bootmenu
"""
import os
import resource
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

CODE = bytes.fromhex("33c08ed0bc007c8ec08ed8be007cbf0006b90002fcf3a450681c06cbfbb90400bdbe07807e00007c0b0f850e0183c510e2f1cd18") * 9
FAT32 = 0x0c


def entry(start, count, kind=FAT32, flag=0):
    return struct.pack("<B3sB3sII", flag, b"\xfe\xff\xff", kind, b"\xfe\xff\xff", start, count)


def vol_id(picture):
    """What the SP-16's own check reads of a whole drive, from its machine code (libvolume_id.so.0.81.0, volume_id_probe_vfat).
    None when it does not take it for FAT32, else where it looked for the folder, and how much at a time."""
    with open(picture, "rb") as f:
        b = f.read(512)
        size, cluster, reserved, tables = struct.unpack_from("<HBHB", b, 11)
        folder, small, media, short = struct.unpack_from("<HHBH", b, 17)
        large, length = struct.unpack_from("<II", b, 32)
        if b[510:] != b"\x55\xaa" or b[3:7] == b"NTFS" or b[82:87] != b"MSWIN" or not reserved or not tables:
            return None
        if media not in range(0xf0, 0x100) or not cluster or cluster & (cluster - 1) or not size or size & (size - 1) or short or not length:
            return None
        assert not folder and not small
        f.seek(struct.unpack_from("<H", b, 48)[0] * size)
        info = f.read(512)
        if info[:4] != b"RRaA" or info[484:488] != b"rrAa":
            return None
        at, seen = struct.unpack_from("<I", b, 44)[0], []
        for _ in range(100):
            seen.append((reserved + tables * length + cluster * (at - 2)) * size & 0xffffffff)
            f.seek(reserved * size + 4 * at)
            at = struct.unpack("<I", f.read(4))[0] & 0xfffffff
            if not 2 <= at < 0xffffff0:
                break
        return seen, size * cluster


class Wait(unittest.TestCase):
    def setUp(self):
        self.box = Path(tempfile.mkdtemp(dir="/dev/shm" if os.path.isdir("/dev/shm") else None))
        self.addCleanup(shutil.rmtree, self.box)
        self.stick, self.picture = self.box / "stick", self.box / "drive.img"
        self.stick.mkdir()
        self.saved = self.stick / "data/bootmenu/first-sector.bin"
        self.start = 2048

    def make(self, start=2048, count=200000, kind=FAT32, code=b"", space=b"", table=None, size=None, signature=b"\x55\xaa"):
        table = entry(start, count, kind) if table is None else table
        self.first = code[:440].ljust(440, b"\0") + b"\x12\x34\x56\x78\0\0" + table.ljust(64, b"\0") + signature
        self.start = start
        with open(self.picture, "wb") as f:
            f.truncate((start + count if size is None else size) * 512)
            f.write(self.first + space)
            f.seek(start * 512)
            f.write(b"\xeb\x58\x90MSDOS5.0 the partition".ljust(600, b"!"))
        return self.head()

    def head(self, sectors=2100):
        with open(self.picture, "rb") as f:
            return f.read(sectors * 512)

    def run_it(self, status=0, unit="sp16", cut=None, BM_WAIT_BAD="0", **more):
        env = {**os.environ, "BM_WAIT_BAD": BM_WAIT_BAD, "BM_DISK": str(self.picture), "BM_START": str(self.start), "BM_UNIT": unit, **({"BM_WAIT_CUT": cut} if cut else {})}
        r = subprocess.run([PROGRAM, "wait", "--stick", self.stick], env=env, capture_output=True, text=True, timeout=60, **more)
        self.assertEqual(r.returncode, 9 if cut else status, r.stderr)
        self.assertNotIn("runtime error", r.stderr)
        return r.stderr

    def refused(self, why, before, status=1, **more):
        self.assertIn(why, self.run_it(status, **more))
        self.assertEqual(self.head(), before)
        self.assertFalse(self.saved.exists())

    def holds(self, before):
        """The unit reads its 100 clusters, others see what they saw, and nothing but the empty space is written."""
        now = self.head()
        places, size = vol_id(self.picture)
        self.assertEqual((len(places), len(set(places)), size), (100, 100, 65536))
        self.assertLessEqual(max(places) + size, os.path.getsize(self.picture))
        self.assertGreaterEqual(min(abs(a - b) for a in places for b in places if a != b), size) # so none comes from memory
        self.assertEqual(struct.unpack_from("<H", now, 11)[0], 8192) # no FAT driver takes more than 4096
        self.assertNotIn(now[0], (0xeb, 0xe9, 0xe8))
        self.assertNotIn(b"FAT", now[:90]) # where small devices and U-Boot look before they look for partitions
        self.assertEqual(now[32:36], b"\xff" * 4) # larger than any stick: fsck.fat gives up
        self.assertEqual(now[:3], b"\xcd\x18\xf4" if any(before[:3]) else before[:3])
        self.assertEqual(now[90:512], before[90:512])
        end = min(self.start // 16, 65) * 16 * 512
        self.assertLessEqual(end, self.start * 512)
        self.assertEqual(now[end:], before[end:])
        return now

    def test_added_once(self):
        for start in (2048, 1040, 1039, 8192, 63, 32, 56, 128):
            for code in (b"", CODE):
                with self.subTest(start=start, code=bool(code)):
                    before = self.make(start, code=code)
                    self.assertIn("is added", self.run_it())
                    now = self.holds(before)
                    self.assertEqual(self.saved.read_bytes(), before[:512])
                    os.utime(self.picture, (1, 1))
                    self.assertIn("is on this stick", self.run_it())
                    self.assertEqual((self.head(), os.stat(self.picture).st_mtime), (now, 1)) # not written again
                    self.saved.unlink()

    def test_small_and_large_drives(self):
        steps = [(65 + 8 * (110 * step + 50)) * 16 - 2048 for step in (7, 17, 119, 1024)] # those that meet the signature, and 4 GB in a circle
        for count in (1800, 66000, 60_000_000, 500_000_000, 0xffffffff - 2048, *steps):
            with self.subTest(count=count):
                before = self.make(count=count)
                if count == 1800:
                    self.refused("no room", before)
                    continue
                self.run_it()
                self.holds(before)
                self.saved.unlink()

    def test_what_cannot_have_it(self):
        other = "another kind of partition table"
        for why, how in {
            "no partition table": dict(signature=b"\0\0"), "no partition table ": dict(table=b""),
            "more than one partition": dict(table=entry(2048, 90000) + entry(100000, 90000)),
            "more than one partition ": dict(table=entry(2048, 90000) + entry(100000, 90000, 0x83)),
            other: dict(kind=0xee), other + "    ": dict(table=entry(40, 409600, 0xee) + entry(411648, 90000, 0x0b)), other + " ": dict(kind=0x0f), other + "  ": dict(kind=0x83), other + "   ": dict(table=entry(2048, 9000, flag=0x33)),
            "no room": dict(start=31), "no room ": dict(start=1), "larger than the stick": dict(size=150000),
            "something else": dict(space=b"\0" * 300 + b"GRUB"), "something else ": dict(space=b"EFI PART"),
            "something else  ": dict(space=b"\0" * 1038 * 512 + b"x"),
            "a file system's": dict(code=b"\xeb\x58\x90MSDOS5.0".ljust(82, b"\1") + b"FAT32   "),
            "a file system's ": dict(code=b"\xeb\x3c\x90MSDOS5.0".ljust(54, b"\1") + b"FAT16   ")}.items():
            with self.subTest(how=how):
                self.refused(why.strip(), self.make(**how))
        before = self.make() # the unit has mounted another partition than the one in the table
        self.start = 4096
        self.refused(other, before)
        self.start = 0 # and one without any
        self.refused("no partition table", before)

    def test_behind_it_is_not_looked_at(self):
        before = self.make(space=b"\0" * 1039 * 512 + b"x")
        self.run_it()
        self.holds(before)

    def test_a_pc_starts_from_it(self):
        before = self.make(code=CODE)
        for name in ("bootmgr", "ldlinux.sys", "syslinux", "boot/isolinux"):
            (self.stick / name).mkdir(parents=True)
            self.refused("a PC can start", before)
            (self.stick / name).rmdir()
        before = self.make() # without start code nothing can
        (self.stick / "bootmgr").mkdir()
        self.run_it()
        self.holds(before)

    def test_only_an_sp16s(self):
        before = self.make()
        self.assertEqual(self.run_it(unit="djs1000"), "")
        self.assertEqual(self.head(), before)

    def test_cut_at_any_moment(self):
        before = self.make(code=CODE)
        self.run_it()
        whole = self.head()
        for cut in ("1", "1:1", "1:15", "1:16", "1:500", "1:1039", "2"):
            with self.subTest(cut=cut):
                self.make(code=CODE)
                self.run_it(cut=cut)
                self.assertEqual(self.head(1), before[:512])
                self.assertIsNone(vol_id(self.picture))
                self.assertEqual(self.head()[1040 * 512:], before[1040 * 512:])
                self.assertIn("is added", self.run_it())
                self.assertEqual(self.head(), whole)
                self.assertEqual(self.saved.read_bytes(), before[:512])

    def test_the_old_sector_cannot_be_saved(self):
        before = self.make()
        (self.stick / "data").write_text("a file")
        self.refused("could not be saved", before, status=0)

    def test_the_drive_takes_nothing(self):
        before = self.make()
        few = lambda: (resource.setrlimit(resource.RLIMIT_FSIZE, (700, 700)), __import__("signal").signal(__import__("signal").SIGXFSZ, __import__("signal").SIG_IGN))
        self.assertIn("does not take it", self.run_it(1, preexec_fn=few))
        self.assertEqual(self.head(1), before[:512])

        self.make()
        self.assertIn("the stick does not take it\n", self.run_it(1, BM_WAIT_BAD="2")) # the first sector: the old one comes back
        self.assertEqual(self.head(1), before[:512])
        self.run_it()
        self.holds(before)

    def test_a_stick_that_was_erased(self):
        """Erasing writes a new table and leaves the space: the circle there is for another place and size of the partition."""
        for first, then in (((63, 9_000_000), (2048, 200000)), ((2048, 200000), (63, 9_000_000)), ((2048, 200000), (8192, 60_000_000)),
                            ((32, 242192), (2048, 100000)), ((2048, (65 + 8 * (110 * 119 + 50)) * 16 - 2048), (2048, 70000))):
            with self.subTest(first=first, then=then):
                self.make(*first)
                self.run_it()
                space = self.head(min(first[0] // 16, 65) * 16)[512:]
                before = self.make(*then, space=space[:(then[0] - 1) * 512])
                self.assertIn("is added", self.run_it())
                end = min(then[0] // 16, 65) * 16 # what is used of the space
                self.holds(before[:512] + b"\0" * (end - 1) * 512 + before[end * 512:])
                self.assertEqual(self.saved.read_bytes(), before[:512])

    def test_the_space_was_emptied(self):
        before = self.make()
        self.run_it()
        whole = self.head()
        with open(self.picture, "r+b") as f:
            f.seek(512)
            f.write(b"\0" * 1000 * 512)
        self.assertIn("is added", self.run_it())
        self.assertEqual(self.head(), whole)
        self.assertEqual(self.saved.read_bytes(), before[:512])

    def test_the_saved_sector_is_another_sticks(self):
        before = self.make()
        self.run_it()
        other = bytearray(CODE[:440] + b"\1" * 72)
        self.saved.write_bytes(other)
        (self.stick / "bootmenu.conf").write_text("wait=no\n")
        self.run_it()
        self.assertEqual(self.head(), before)

    def test_off(self):
        conf = self.stick / "bootmenu.conf"
        for code in (b"", CODE):
            before = self.make(code=code)
            conf.write_text("wait=no\n")
            self.assertIn("is off", self.run_it())
            self.assertEqual(self.head(), before)
            conf.write_text("wait=yes\n")
            self.run_it()
            whole = self.head()
            conf.write_text("wait=No   # it stays out\n")
            self.assertIn("taken away", self.run_it())
            self.assertEqual(self.head(), before)
            conf.unlink()
            self.run_it()
            self.assertEqual(self.head(), whole)
            conf.write_text("wait=no\n")
            self.run_it(cut="2") # the space is still full
            self.assertEqual(self.head(1), before[:512])
            conf.unlink()
            self.run_it()
            self.assertEqual(self.head(), whole)
            conf.write_text("wait=no\n")
            self.saved.unlink() # without the old sector: nothing in its place
            self.run_it()
            self.assertEqual(self.head(), b"\0" * 90 + before[90:])
            self.assertFalse(self.saved.exists())
            conf.unlink()

    def test_an_earlier_form_and_another_place(self):
        before = self.make()
        self.run_it()
        whole = self.head()
        with open(self.picture, "r+b") as f: # the one of 2026-12-31: other numbers, and more of the space
            f.seek(11)
            f.write(struct.pack("<HBHBHHBH", 512, 128, 64, 1, 0, 0, 0xf8, 0))
            f.seek(64 * 512)
            f.write(b"\1\2\3\0" * 128 * 1000)
        self.assertIn("is added", self.run_it())
        self.assertEqual(self.head(1040), whole[:1040 * 512])
        self.assertEqual(self.saved.read_bytes(), before[:512]) # still the one from before any
        with open(self.picture, "r+b") as f: # partitioned anew, by a tool that leaves the sector's beginning
            f.seek(446)
            f.write(entry(63, 190000))
        self.start = 63
        moved = self.head()
        self.run_it()
        self.holds(moved)
        with open(self.picture, "r+b") as f: # a start program for PCs has kept the bytes, as GRUB does
            f.write(b"\xeb\x63\x90")
        before = self.head()
        (self.stick / "syslinux").mkdir()
        self.assertIn("a PC can start", self.run_it(1))
        self.assertEqual(self.head(), before)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    PROGRAM = str(Path(sys.argv.pop(1)).resolve())
    unittest.main()
