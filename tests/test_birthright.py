"""Disc import and native linkage checks using synthetic, non-game files."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from disc import Disc
from link_birthright import link, SUPPORTED_IMPORTS
from prepare_birthright import prepare


def both32(value):
    return struct.pack("<I", value) + struct.pack(">I", value)


def record(name, sector, size, directory=False):
    name = name if isinstance(name, bytes) else name.encode("ascii")
    result = bytearray(33 + len(name) + (len(name) % 2 == 0))
    result[0] = len(result)
    result[2:10] = both32(sector)
    result[10:18] = both32(size)
    result[25] = 2 if directory else 0
    result[28:32] = b"\1\0\0\1"
    result[32] = len(name)
    result[33:33 + len(name)] = name
    return result


def iso(files=(('HELLO.TXT;1', b'hello'),), raw=False):
    image = bytearray(32 * 2048)
    descriptor = bytearray(2048)
    descriptor[:7] = b"\1CD001\1"
    descriptor[40:72] = b"TEST".ljust(32)
    descriptor[128:132] = b"\0\10\10\0"
    descriptor[156:190] = record(b"\0", 20, 2048, True)
    image[16 * 2048:17 * 2048] = descriptor
    entries = record(b"\0", 20, 2048, True) + record(b"\1", 20, 2048, True)
    for index, (name, contents) in enumerate(files):
        sector = 21 + index
        entries += record(name, sector, len(contents))
        image[sector * 2048:sector * 2048 + len(contents)] = contents
    image[20 * 2048:20 * 2048 + len(entries)] = entries
    if raw:
        image = b"".join(b"\0" * 16 + image[p:p + 2048] + b"\0" * 288
                         for p in range(0, len(image), 2048))
    return image


def pe(symbols=None):
    result = bytearray(4096)
    result[:2] = b"MZ"
    struct.pack_into("<I", result, 0x3c, 0x80)
    result[0x80:0x86] = b"PE\0\0L\x01"
    struct.pack_into("<H", result, 0x86, 1)
    struct.pack_into("<H", result, 0x94, 224)
    struct.pack_into("<H", result, 0x98, 0x10b)
    struct.pack_into("<II", result, 0x98 + 104, 0x1000, 40)
    struct.pack_into("<8sIIII", result, 0x178, b".idata", 3584, 0x1000, 3584, 512)
    struct.pack_into("<IIIII", result, 512, 0x1080, 0, 0, 0x1040, 0x1080)
    result[576:586] = b"GDI32.DLL\0"
    position = 0x200
    for index, name in enumerate(sorted(SUPPORTED_IMPORTS if symbols is None else symbols)):
        struct.pack_into("<I", result, 640 + index * 4, 0x1000 + position)
        encoded = b"\0\0" + name.encode() + b"\0"
        result[512 + position:512 + position + len(encoded)] = encoded
        position += len(encoded)
    return result


class NativeLinkTests(unittest.TestCase):
    def test_cli_rejects_unknown_fingerprint_without_replacing_existing_engine(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "WINBR.EXE"
            original = pe()
            source.write_bytes(original)
            output = root / "BirthrightEngine.exe"
            output.write_bytes(b"previous working build")
            command = Path(__file__).resolve().parents[1] / "tools" / "link_birthright.py"
            result = subprocess.run([sys.executable, str(command), str(source), str(output)],
                                    capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("1.4.2.45810", result.stderr)
            self.assertEqual(source.read_bytes(), original)
            self.assertEqual(output.read_bytes(), b"previous working build")

    def test_redirect_preserves_file_size_and_changes_only_import_and_checksum(self):
        source = pe()
        result = link(source)
        self.assertEqual(len(result), len(source))
        self.assertEqual(result[576:586], b"NXGDI.DLL\0")
        self.assertEqual(result[:576], source[:576])
        self.assertEqual(result[586:], source[586:])
        self.assertEqual(source[576:586], b"GDI32.DLL\0")

    def test_dos_x64_and_unknown_import_sets_are_refused(self):
        for source in (b"DOS file", pe({"StretchBlt"}), b"\0" * 512):
            with self.subTest(source=source[:8]), self.assertRaises((ValueError, struct.error)):
                link(source)
        source = pe()
        source[0x84:0x86] = b"\x64\x86"
        with self.assertRaises(ValueError):
            link(source)

    def test_a_second_link_is_refused(self):
        with self.assertRaises(ValueError):
            link(link(pe()))


class DiscTests(unittest.TestCase):
    def test_iso_and_raw_cue_extract_identical_files_without_changing_sources(self):
        for raw in (False, True):
            with self.subTest(raw=raw), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                content = iso(raw=raw)
                source = root / ("disc.bin" if raw else "disc.iso")
                source.write_bytes(content)
                if raw:
                    cue = root / "disc.cue"
                    cue.write_text('FILE "disc.bin" BINARY\n TRACK 01 MODE1/2352\n INDEX 01 00:00:00\n')
                    entry = cue
                else:
                    entry = source
                with Disc(entry) as image:
                    self.assertEqual(image.extract(root / "out"), 1)
                self.assertEqual((root / "out" / "HELLO.TXT").read_bytes(), b"hello")
                self.assertEqual(source.read_bytes(), content)

    def test_existing_destination_is_preserved(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "disc.iso"
            source.write_bytes(iso())
            out = root / "out"
            out.mkdir()
            save = out / "save.dat"
            save.write_bytes(b"saved game")
            with Disc(source) as image, self.assertRaises(ValueError):
                image.extract(out)
            self.assertEqual(save.read_bytes(), b"saved game")

    def test_unsafe_and_duplicate_names_are_refused(self):
        for names in (("../BAD;1",), ("CON.TXT;1",), ("BAD:ADS;1",), ("A;1", "A;2")):
            with self.subTest(names=names), tempfile.TemporaryDirectory() as directory:
                source = Path(directory) / "disc.iso"
                source.write_bytes(iso([(name, b"x") for name in names]))
                with self.assertRaises(ValueError):
                    Disc(source)

    def test_truncated_file_extent_is_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "disc.iso"
            source.write_bytes(iso()[:21 * 2048 + 2])
            with Disc(source) as image, self.assertRaises(ValueError):
                image.extract(Path(directory) / "out")

    def test_multitrack_cue_is_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "disc.cue"
            source.write_text('FILE "disc.bin" BINARY\n TRACK 01 AUDIO\n INDEX 01 00:00:00')
            with self.assertRaises(ValueError):
                Disc(source)

    def test_official_and_preservation_mappings_apply_in_order_with_renames(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "disc.iso"
            source.write_bytes(iso([("WINBR.EXE;1", b"old"), ("BRSETUP.CFG;1", b"old config"),
                                    ("STRDAT.DAT;1", b"old data")]))
            patch = root / "patch"
            app = patch / "{app}"
            app.mkdir(parents=True)
            (app / "WINBR.EXE").write_bytes(b"patched executable")
            (app / "STRDAT,1.DAT").write_bytes(b"official patch")
            (app / "STRDAT,2.DAT").write_bytes(b"preservation patch")
            (patch / "install_script.iss").write_text(
                '[Files]\nSource: "{app}\\WINBR.EXE"; DestDir: "{app}"; Flags: ignoreversion\n'
                'Source: "{app}\\STRDAT,1.DAT"; DestDir: "{app}"; DestName: "STRDAT.DAT";\n'
                'Source: "{app}\\STRDAT,2.DAT"; DestDir: "{app}"; DestName: "STRDAT.DAT";\n')
            out = root / "game"
            prepare(source, patch, out)
            self.assertEqual((out / "WINBR.EXE").read_bytes(), b"patched executable")
            self.assertEqual((out / "STRDAT.DAT").read_bytes(), b"preservation patch")
            self.assertIn(b"[CD_BYPASS]\r\n1\r\n", (out / "BRSETUP.CFG").read_bytes())
            self.assertEqual((app / "STRDAT,2.DAT").read_bytes(), b"preservation patch")

    def test_failed_preparation_keeps_destination_empty_and_removes_partial_import(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "disc.iso"
            source.write_bytes(iso([("WINBR.EXE;1", b"old"), ("BRSETUP.CFG;1", b"old config"),
                                    ("STRDAT.DAT;1", b"truncated data")])[:23 * 2048 + 2])
            patch = root / "patch"
            app = patch / "{app}"
            app.mkdir(parents=True)
            (app / "WINBR.EXE").write_bytes(b"patched executable")
            (patch / "install_script.iss").write_text(
                '[Files]\nSource: "{app}\\WINBR.EXE"; DestDir: "{app}"; Flags: ignoreversion\n')
            out = root / "game"
            out.mkdir()
            with self.assertRaises(ValueError):
                prepare(source, patch, out)
            self.assertTrue(out.is_dir())
            self.assertEqual(list(out.iterdir()), [])
            self.assertEqual(list(root.glob(".birthright-*")), [])
            self.assertEqual((app / "WINBR.EXE").read_bytes(), b"patched executable")


if __name__ == "__main__":
    unittest.main()
