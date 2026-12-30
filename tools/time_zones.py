"""Rebuilds command/zones.blood from Unicode CLDR. Run it again when CLDR adds a time zone."""

import re
import urllib.request
from pathlib import Path

RELEASE = "release-48"
SOURCE = f"https://raw.githubusercontent.com/unicode-org/cldr/{RELEASE}/common"
TARGET = Path(__file__).resolve().parent.parent / "command" / "zones.blood"
HEADER = f"""/// Which Windows time zone each time zone of this computer is. Made by tools/time_zones.py.
namespace command

/// `Windows name=IANA names`, from windowsZones.xml and timezone.xml of Unicode CLDR {RELEASE}.
/// Copyright Unicode, Inc. SPDX-License-Identifier: Unicode-3.0
priv const WINDOWS_ZONES: str = \"\"\"
"""


def fetch(name: str) -> str:
    with urllib.request.urlopen(f"{SOURCE}/{name}") as answer:
        return answer.read().decode()


def spellings(text: str) -> dict[str, list[str]]:
    groups = {}
    for alias in re.findall(r'<type name="[^"]+" description="[^"]*"[^>]*? alias="([^"]+)"', text):
        names = alias.split()
        groups.update(dict.fromkeys(names, names))
    return groups


def main() -> None:
    same = spellings(fetch("bcp47/timezone.xml"))
    zones: dict[str, set[str]] = {}
    for windows, names in re.findall(r'<mapZone other="([^"]+)" territory="[^"]+" type="([^"]+)"', fetch("supplemental/windowsZones.xml")):
        for name in names.split():
            zones.setdefault(windows, set()).update(same.get(name, [name]))
    lines = [f"{windows}={' '.join(sorted(names))}\n" for windows, names in sorted(zones.items())]
    TARGET.write_text(f'{HEADER}{"".join(lines)}"""\n')


if __name__ == "__main__":
    main()
