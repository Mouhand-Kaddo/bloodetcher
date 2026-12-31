"""Packs PNG drawings of the app icon as a Windows icon and stores it in blank/icon.blood."""

import base64
import pathlib
import re
import struct
import sys

SIZES = (16, 32, 48)

drawings = [pathlib.Path(sys.argv[1], f"{size}.png").read_bytes() for size in SIZES]
index = struct.pack("<HHH", 0, 1, len(SIZES))
offset = len(index) + 16 * len(SIZES)
for size, drawing in zip(SIZES, drawings, strict=True):
    index += struct.pack("<BBBBHHII", size, size, 0, 0, 1, 32, len(drawing), offset)
    offset += len(drawing)
packed = base64.b64encode(index + b"".join(drawings)).decode()
source = pathlib.Path(sys.argv[2])
source.write_text(re.sub(r'(DRIVE_ICON: str = )"[^"]*"', rf'\1"{packed}"', source.read_text()))
