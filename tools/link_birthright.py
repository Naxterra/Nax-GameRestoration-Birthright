"""Redirect the native engine's GDI import to the local DX12 bridge."""
import argparse
from pathlib import Path
import struct
import hashlib

SUPPORTED_SHA256 = "fde59c7300368f14c581c12d5a299bb43b861e1e7c01521eed48d49084cbaca8"

SUPPORTED_IMPORTS = {
    "CreateCompatibleDC", "CreateDIBSection", "CreatePalette", "DeleteObject", "GdiFlush",
    "RealizePalette", "SelectObject", "SelectPalette", "SetDIBColorTable", "SetMapMode",
    "SetPaletteEntries", "StretchBlt", "UnrealizeObject",
}


def link(data):
    data = bytearray(data)
    if data[:2] != b"MZ":
        raise ValueError("Expected a Windows PE executable")
    pe = struct.unpack_from("<I", data, 0x3c)[0]
    if data[pe:pe + 6] != b"PE\0\0L\x01":
        raise ValueError("Only the 32-bit Windows edition is supported")
    optional = pe + 24
    if struct.unpack_from("<H", data, optional)[0] != 0x10b:
        raise ValueError("Expected a PE32 optional header")
    number = struct.unpack_from("<H", data, pe + 6)[0]
    optional_size = struct.unpack_from("<H", data, pe + 20)[0]
    sections = [struct.unpack_from("<8sIIII", data, optional + optional_size + 40 * i)
                for i in range(number)]

    def offset(rva):
        for _, _, virtual, size, position in sections:
            if virtual <= rva < virtual + size:
                return position + rva - virtual
        raise ValueError("PE address is outside file-backed sections")

    def string(position):
        return bytes(data[position:data.index(0, position)]).decode("ascii")

    rva, size = struct.unpack_from("<II", data, optional + 104)
    position = offset(rva)
    matches = []
    for _ in range(size // 20):
        original, _, _, name, first = struct.unpack_from("<IIIII", data, position)
        position += 20
        if not name:
            break
        name_position = offset(name)
        if string(name_position).upper() != "GDI32.DLL":
            continue
        symbols = set()
        thunk = offset(original or first)
        while True:
            value = struct.unpack_from("<I", data, thunk)[0]
            thunk += 4
            if not value:
                break
            if value & 0x80000000:
                raise ValueError("GDI imports by ordinal are unsupported")
            symbols.add(string(offset(value) + 2))
        if symbols != SUPPORTED_IMPORTS:
            raise ValueError("This engine has an unsupported GDI import set")
        matches.append(name_position)
    if len(matches) != 1:
        raise ValueError("Expected exactly one GDI32 import descriptor")
    data[matches[0]:matches[0] + 10] = b"NXGDI.DLL\0"
    # The loader does not require an image checksum for this user-mode executable.
    struct.pack_into("<I", data, optional + 64, 0)
    return bytes(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if args.source.resolve() == args.output.resolve():
        parser.error("The output must be a separate build artifact")
    try:
        source = args.source.read_bytes()
        if hashlib.sha256(source).hexdigest() != SUPPORTED_SHA256:
            raise ValueError("The input fixes support the supplied Preservation Patch 1.4.2.45810 engine only")
        output = link(source)
    except (ValueError, IndexError, struct.error) as error:
        parser.exit(1, f"Cannot link Birthright: {error}\n")
    args.output.write_bytes(output)
    print(f"Linked native Windows engine: {args.output}")


if __name__ == "__main__":
    main()
