"""Prepare a private working copy from the owner's CD and unpacked patch."""
import argparse
from pathlib import Path
import re
import shutil
import sys
import tempfile

from disc import Disc


GAME_DIRECTORIES = {
    "GRAPHICS", "INTRO", "MUSIC", "RESFILES", "SAVEGAME", "SCENES", "TEXT", "WADS",
    "WAVE00", "WAVE10", "WAVE20", "WAVE30", "WAVE384", "WAVELOOP", "HELP", "ENGLISH",
}


def prepare(disc, patch, destination):
    destination = Path(destination).resolve()
    patch = Path(patch).resolve()
    app = patch / "{app}"
    script = patch / "install_script.iss"
    if not script.is_file() or not (app / "WINBR.EXE").is_file():
        raise ValueError("Unpack the Preservation Patch installer with innounp first")
    # Read only the installer's explicit file mappings. Never execute its code.
    mappings = []
    in_files = False
    for line in script.read_text(encoding="utf-8-sig").splitlines():
        if line.startswith("["):
            in_files = line.upper() == "[FILES]"
        if not in_files or not line.startswith('Source: "{app}\\'):
            continue
        match = re.match(r'Source: "\{app\}\\([^"]+)"; DestDir: "\{app\}([^"{}]*)";(.*)', line)
        if not match:
            raise ValueError("Unsupported patch file mapping")
        source_name, directory, options = match.groups()
        rename = re.search(r'DestName: "([^"{}]+)"', options)
        name = rename[1] if rename else source_name.split("\\")[-1]
        relative = Path(*(directory.strip("\\").split("\\") if directory else []), name)
        source = app.joinpath(*source_name.split("\\")).resolve()
        target = (destination / relative).resolve()
        if not source.is_relative_to(app.resolve()) or not target.is_relative_to(destination):
            raise ValueError("Patch path leaves its folder")
        if not source.is_file():
            raise ValueError(f"Missing patch file: {source_name}")
        mappings.append((source, relative))
    if not mappings:
        raise ValueError("The patch contains no recognized file mappings")
    if destination.exists() and any(destination.iterdir()):
        raise ValueError("Choose an empty working folder to preserve existing saves and settings")
    config = ("[INSTALL_TYPE]\r\n2\r\n[CD]\r\nC\r\n[INSTALL_PATH]\r\n" + str(destination) +
              "\r\n[CD_BYPASS]\r\n1\r\n").encode("ascii")
    if patch.is_relative_to(destination):
        raise ValueError("The working folder must not contain the patch source")
    destination.parent.mkdir(parents=True, exist_ok=True)
    with Disc(disc) as image, tempfile.TemporaryDirectory(prefix=".birthright-", dir=destination.parent) as temporary:
        paths = {str(e.path).upper() for e in image.entries}
        if not {"WINBR.EXE", "BRSETUP.CFG", "STRDAT.DAT"} <= paths:
            raise ValueError("This disc does not contain the expected Birthright Windows edition")
        replaced = {str(relative).replace("\\", "/").upper() for _, relative in mappings}
        # Files wholly replaced by the patch need not be read from the CD.
        working = Path(temporary)
        count = image.extract(working, lambda e:
                              (e.directory and e.path.parts[0].upper() in GAME_DIRECTORIES) or
                              (not e.directory and str(e.path).upper() not in replaced and
                               (len(e.path.parts) == 1 or e.path.parts[0].upper() in GAME_DIRECTORIES)))
        for source, relative in mappings:
            target = working / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
        # A full local copy is required by the patch's supported CD bypass mode.
        (working / "BRSETUP.CFG").write_bytes(config)
        if destination.exists():
            destination.rmdir()  # Only the previously checked empty directory.
        working.replace(destination)
    return count, len(mappings)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disc", required=True, type=Path)
    parser.add_argument("--patch", required=True, type=Path, help="innounp extraction directory")
    parser.add_argument("--output", required=True, type=Path, help="Empty private working directory")
    args = parser.parse_args()
    try:
        count, updates = prepare(args.disc, args.patch, args.output)
    except (ValueError, OSError, UnicodeError) as error:
        print(f"Preparation failed: {error}", file=sys.stderr)
        return 1
    print(f"Prepared {count} CD files and applied {updates} patch file mappings in {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
