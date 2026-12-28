#!/usr/bin/env python3
"""check_version.py FOLDER: does every image in a version folder (vX.Y.Z) call itself X.Y.Z?
Reads the app's own description from the image. Ends with 1 if any does not, or none is there."""
import pathlib
import re
import struct
import sys

APP_AT = 0x20000            # where the app sits in a merged image
MAGIC = 0xABCD5432          # the start of the app's description, 32 bytes into the app


def version(data, at):
    if len(data) < at + 0x50 or struct.unpack_from("<I", data, at + 0x20)[0] != MAGIC:
        return None
    return data[at + 0x30:at + 0x50].split(b"\0")[0].decode("ascii", "replace")


def main(folder):
    folder = pathlib.Path(folder).resolve()
    named = re.match(r"v(\d+\.\d+\.\d+)", folder.name)
    if not named:
        sys.exit(f"{folder.name}: not a version folder")
    images = sorted(folder.glob("brick*.bin"))
    bad = not images
    for image in images:
        data = image.read_bytes()
        says = version(data, APP_AT if "merged" in image.name else 0)
        # the timing image adds "-time-..." to the number
        ok = says is not None and says.split("-time-")[0] == named[1]
        bad |= not ok
        print(f"{'ok  ' if ok else 'WRONG'} {image.name}: says {says}, folder {named[1]}")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
