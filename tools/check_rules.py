"""Repository rules that no off-the-shelf linter covers. Each message says what to do instead."""

import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MAX_FILE_BYTES = 1_000_000

PROGRAM_OWNERS = {
    "umount": ({"drives"}, "call drives.unmount, which refuses system drives"),
    "udisksctl": ({"drives"}, "call drives.eject, which refuses system drives"),
    "pkexec": ({"app", "command"}, "only app and command may raise privileges, and only to start the writer"),
    "sudo": ({"command"}, "only command may use sudo, and only to start the writer"),
    "doas": ({"command"}, "only command may use doas, and only to start the writer"),
    "sh": (set(), "run the program directly with an argument list; a shell would interpret file names"),
    "bash": (set(), "run the program directly with an argument list; a shell would interpret file names"),
    "dd": (set(), "write through engine, which confirms the drive first"),
    "wipefs": (set(), "write through engine, which confirms the drive first"),
}
STRING = re.compile(r'"(?:\\.|[^"\\])*"')
PLAIN_COMMENT = re.compile(r"(?<!/)//(?!/)")
REAL_HOST = re.compile(r"std\.sys\.(?:Host|SystemProcess)\b")
DRIVE_ACTION = re.compile(r"(?<!fn )\b(?:unmount|eject)\(")
TEST_START = re.compile(r"^(?=(?:@\w+.*\n)*test \")", re.MULTILINE)


def check_source(path: str, text: str) -> list[str]:
    problems = []
    package = path.split("/")[0]
    is_test = path.endswith("_tests.blood")
    for number, line in enumerate(text.splitlines(), 1):
        if PLAIN_COMMENT.search(STRING.sub('""', line)):
            problems.append(f"{path}:{number}: comment in code. Rename or restructure so the code says it; /// docs are fine")
        for literal in STRING.findall(line):
            owners, instead = PROGRAM_OWNERS.get(literal[1:-1], ({package}, ""))
            if not is_test and package not in owners:
                problems.append(f"{path}:{number}: {literal} is not allowed in {package}/: {instead}")
    if is_test:
        for block in TEST_START.split(text):
            if REAL_HOST.search(block) and DRIVE_ACTION.search(block):
                name = block.strip().splitlines()[0]
                problems.append(f"{path}: {name} can unmount or eject a real drive. Provide a fake std.sys.Process instead")
    return problems


def check_package(package: str, files: list[str]) -> list[str]:
    if any(name.startswith(f"{package}/") and name.endswith("_tests.blood") for name in files):
        return []
    return [f"{package}/: has no *_tests.blood file. Add tests next to the code"]


def check_size(path: str, size: int) -> list[str]:
    if size <= MAX_FILE_BYTES:
        return []
    return [f"{path}: {size} bytes is too large for git. Generate it in tools/ or keep it in practice/, which is ignored"]


def main() -> int:
    listing = subprocess.run(
        ["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
        cwd=ROOT,
        check=True,
        capture_output=True,
        text=True,
    )
    files = [name for name in listing.stdout.split("\0") if name and (ROOT / name).is_file()]
    problems = []
    for name in files:
        problems += check_size(name, (ROOT / name).stat().st_size)
        if name.endswith(".blood") and "/" in name:
            problems += check_source(name, (ROOT / name).read_text())
    members = re.search(r"members: \[(.*)\]", (ROOT / "workspace.blood").read_text())
    for package in re.findall(r'"([^"]+)"', members.group(1)):
        problems += check_package(package, files)
    print("\n".join(problems), end="\n" if problems else "")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
