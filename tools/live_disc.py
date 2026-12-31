"""Makes a tiny disc that passes for a live Debian image: python tools/live_disc.py OUT.iso"""

import pathlib
import struct
import sys

SECTOR = 2048
SIZE = 2 << 20
MENU = b"linux /live/vmlinuz boot=live quiet\n"
MENU_AT = 31 * SECTOR


def record(name: bytes, sector: int, length: int, is_folder: bool) -> bytes:
    body = struct.pack("<xxI4xI4x7xB6xB", sector, length, 2 if is_folder else 0, len(name)) + name
    body += bytes(len(body) % 2)
    return bytes([len(body)]) + body[1:]


def live_disc() -> bytes:
    info = b"Official Debian GNU/Linux Live 13.8.0"
    disc = bytearray(SIZE)
    places = {
        446: struct.pack("<8BII", 0x80, 0, 1, 0, 0, 0xFE, 0xFF, 0xFF, 64, SIZE // 512 - 64),
        510: b"\x55\xaa",
        16 * SECTOR: b"\x01CD001",
        16 * SECTOR + 156: record(b"\x00", 20, SECTOR, True),
        17 * SECTOR: b"\xffCD001",
        20 * SECTOR: record(b".disk", 21, SECTOR, True) + record(b"boot", 22, SECTOR, True),
        21 * SECTOR: record(b"info", 30, len(info), False),
        22 * SECTOR: record(b"grub", 23, SECTOR, True),
        23 * SECTOR: record(b"grub.cfg", 31, len(MENU), False),
        30 * SECTOR: info,
        MENU_AT: MENU,
    }
    for at, content in places.items():
        disc[at : at + len(content)] = content
    return bytes(disc)


if __name__ == "__main__":
    pathlib.Path(sys.argv[1]).write_bytes(live_disc())
