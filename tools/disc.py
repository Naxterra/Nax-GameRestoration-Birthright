"""Read ISO-9660 files from a single data track, without mounting the disc."""
from dataclasses import dataclass
from pathlib import Path, PurePosixPath
import re
import struct


@dataclass(frozen=True)
class Entry:
    path: PurePosixPath
    sector: int
    size: int
    directory: bool


class Disc:
    def __init__(self, source):
        source = Path(source).resolve()
        if source.suffix.lower() == ".cue":
            cue = source.read_text(encoding="utf-8-sig")
            match = re.fullmatch(
                r'\s*FILE "([^"\r\n]+)" BINARY\s+TRACK 01 MODE1/2352\s+'
                r'INDEX 01 00:00:00\s*', cue, re.IGNORECASE)
            if not match:
                raise ValueError("Only a single MODE1/2352 track starting at 00:00:00 is supported")
            track = Path(match[1])
            if track.is_absolute() or len(track.parts) != 1 or ":" in match[1] or "\\" in match[1]:
                raise ValueError("The CUE track must be a filename beside the CUE")
            source = (source.parent / track).resolve()
        self.path = source
        self.file = source.open("rb")
        try:
            self.length = source.stat().st_size
            for self.stride, self.offset in ((2048, 0), (2352, 16)):
                self.file.seek(16 * self.stride + self.offset)
                pvd = self.file.read(2048)
                if len(pvd) == 2048 and pvd[:7] == b"\x01CD001\x01":
                    break
            else:
                raise ValueError("No ISO-9660 primary volume descriptor found")
            if struct.unpack_from("<H", pvd, 128)[0] != 2048:
                raise ValueError("Unsupported ISO logical block size")
            self.label = pvd[40:72].decode("ascii").strip()
            root = pvd[156:190]
            self.root = Entry(PurePosixPath(), self._both32(root, 2), self._both32(root, 10), True)
            self.entries = []
            self._walk(self.root, set())
        except BaseException:
            self.close()
            raise

    @staticmethod
    def _both32(record, offset):
        little = struct.unpack_from("<I", record, offset)[0]
        if little != struct.unpack_from(">I", record, offset + 4)[0]:
            raise ValueError("Inconsistent ISO extent or length")
        return little

    def read(self, sector, size):
        if sector < 0 or size < 0 or (size and
                (sector + (size - 1) // 2048) * self.stride + self.offset +
                (size - 1) % 2048 + 1 > self.length):
            raise ValueError("ISO extent is outside the image")
        result = bytearray()
        while size:
            self.file.seek(sector * self.stride + self.offset)
            amount = min(size, 2048)
            block = self.file.read(amount)
            if len(block) != amount:
                raise ValueError("Truncated disc image")
            result.extend(block)
            sector += 1
            size -= amount
        return bytes(result)

    def _walk(self, parent, ancestors):
        if parent.sector in ancestors or len(parent.path.parts) > 32:
            raise ValueError("Cyclic or excessively deep ISO directory")
        data = self.read(parent.sector, parent.size)
        position = 0
        names = set()
        while position < len(data):
            length = data[position]
            if not length:
                position = (position // 2048 + 1) * 2048
                continue
            if length < 34 or position + length > len(data) or position % 2048 + length > 2048:
                raise ValueError("Invalid ISO directory record")
            record = data[position:position + length]
            position += length
            name_length = record[32]
            if 33 + name_length > length or not name_length:
                raise ValueError("Invalid ISO filename")
            raw = record[33:33 + name_length]
            if raw in (b"\0", b"\1"):
                continue
            name = raw.decode("ascii").split(";")[0]
            if (not name or name in (".", "..") or name.endswith((".", " ")) or
                    any(c in name for c in '/\\:<>"|?*') or any(ord(c) < 32 for c in name) or
                    name.split(".")[0].upper() in {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"} or
                    re.fullmatch(r"(?:COM|LPT)[0-9]", name.split(".")[0], re.IGNORECASE)):
                raise ValueError("Unsafe ISO filename")
            if name.casefold() in names:
                raise ValueError("Duplicate ISO filename")
            names.add(name.casefold())
            if record[1] or record[26] or record[27] or record[25] & 0x80:
                raise ValueError("Extended attributes, interleaved and multi-extent files are unsupported")
            item = Entry(parent.path / name, self._both32(record, 2),
                         self._both32(record, 10), bool(record[25] & 2))
            self.entries.append(item)
            if item.directory:
                self._walk(item, ancestors | {parent.sector})

    def extract(self, destination, include=lambda entry: True):
        destination = Path(destination).resolve()
        if destination.exists() and any(destination.iterdir()):
            raise ValueError("The extraction destination must be empty")
        selected = [e for e in self.entries if include(e)]
        if self.path.is_relative_to(destination):
            raise ValueError("The destination must not contain the source image")
        destination.mkdir(parents=True, exist_ok=True)
        for entry in selected:
            target = destination.joinpath(*entry.path.parts)
            if not target.resolve().is_relative_to(destination):
                raise ValueError("Extraction path leaves the destination")
            if entry.directory:
                target.mkdir(parents=True, exist_ok=True)
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            # Exclusive creation also refuses an unexpected existing file or symlink.
            with target.open("xb") as output:
                remaining, sector = entry.size, entry.sector
                while remaining:
                    amount = min(remaining, 2048 * 256)
                    output.write(self.read(sector, amount))
                    remaining -= amount
                    sector += amount // 2048
        return sum(not e.directory for e in selected)

    def close(self):
        self.file.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()
