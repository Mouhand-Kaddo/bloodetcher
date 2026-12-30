"""Assembles winstick/boot/*.s and compares the result with winstick/bootcode.blood, or writes it there with --write."""

import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
CODE = ROOT / "winstick" / "bootcode.blood"
PROGRAMS = {"DISK_CODE": ("disk.s", 0x600, 440), "PARTITION_CODE": ("partition.s", 0x7C00 + 92, 500 - 92)}


def assemble(source, address, limit):
    with tempfile.TemporaryDirectory() as folder:
        thing, flat = pathlib.Path(folder) / "code.o", pathlib.Path(folder) / "code.bin"
        subprocess.run(["clang", "--target=i386-unknown-linux-gnu", "-c", "-o", thing, source], check=True)
        linker = [
            "ld.lld",
            "-m",
            "elf_i386",
            f"--image-base={address & ~0xFFF:#x}",
            f"-Ttext={address:#x}",
            "--oformat=binary",
            "-o",
            flat,
            thing,
        ]
        subprocess.run(linker, check=True)
        code = flat.read_bytes()
    if len(code) > limit:
        sys.exit(f"{source.name} is {len(code)} bytes long and must fit in {limit}")
    return code


def render():
    lines = ["namespace winstick", "", "/// Made by `tools/boot_code.py --write` from the programs in `winstick/boot`."]
    for name, (source, address, limit) in PROGRAMS.items():
        code = assemble(ROOT / "winstick" / "boot" / source, address, limit)
        text = "".join(f"\\x{byte:02x}" for byte in code)
        lines.append(f'priv const {name}: [u8; {len(code)}] = b"{text}"')
    return "\n".join(lines) + "\n"


if "--write" in sys.argv:
    CODE.write_text(render())
elif re.sub(r"\s+", "", render()) != re.sub(r"\s+", "", CODE.read_text()):
    sys.exit("winstick/bootcode.blood does not match winstick/boot. Run: python3 tools/boot_code.py --write")
