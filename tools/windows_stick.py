"""Builds Windows install sticks from a real ISO on file-backed SCSI disks and checks them with standard tools.

Only for a throwaway machine, as root: python3 tools/windows_stick.py dist/bin/bloodetcher windows.iso
Runs the app as root, or as the user named in $FRONT_USER, whose writer then asks sudo.
Options for the plan go in $LAYOUT, such as "--file-system ntfs --computers uefi".
A packed or rebuilt image goes in front of the ISO it came from: ... windows.iso.xz windows.iso
Downloads the ISO from $ISO_URL first when the file is not there yet.
Needs gdisk, dosfstools, wimtools and the target_core_file and tcm_loop kernel modules.
"""

import filecmp
import json
import os
import pathlib
import subprocess
import sys
import time

APP = str(pathlib.Path(sys.argv[1]).resolve())
FRONT_USER = os.environ.get("FRONT_USER")
FRONT = ["sudo", "-n", "-H", "-u", FRONT_USER, APP] if FRONT_USER else [APP]
LAYOUT = os.environ.get("LAYOUT", "").split()
HAS_NTFS = "ntfs" in LAYOUT
HAS_GPT = "uefi" in LAYOUT or "gpt" in LAYOUT
IMAGE = pathlib.Path(sys.argv[2]).resolve()
ISO = pathlib.Path(sys.argv[-1]).resolve()
WORK = pathlib.Path("/tmp/windows-stick")
CONFIG = pathlib.Path("/sys/kernel/config/target")
GIB = 1 << 30
STICKS = {"small": (10 if HAS_NTFS else 8) * GIB, "large": 12 * GIB + 512}
WIM_FOLDER = "sources"

results = []


def run(*argv):
    return subprocess.run([str(word) for word in argv], check=True, capture_output=True, text=True).stdout


def check(name, passed, detail=""):
    print(("PASS " if passed else "FAIL ") + name, "" if passed else detail, flush=True)
    results.append(passed)


def tool_agrees(name, *argv):
    done = subprocess.run([str(word) for word in argv], capture_output=True, text=True)
    output = (done.stdout + done.stderr).strip()
    check(name, done.returncode == 0, output[-1500:])
    return output


def plug_in(number, name, size):
    backing = WORK / f"{name}.disk"
    with backing.open("wb") as file:
        file.truncate(size)
    store = CONFIG / "core" / "fileio_0" / name
    store.mkdir(parents=True)
    (store / "control").write_text(f"fd_dev_name={backing},fd_dev_size={size}")
    (store / "wwn/vpd_unit_serial").write_text(f"stick-{name}")
    (store / "enable").write_text("1")
    group = CONFIG / "loopback" / f"naa.500140500000000{number}" / "tpgt_1"
    group.mkdir(parents=True)
    (group / "nexus").write_text(f"naa.600140500000000{number}")
    lun = group / "lun/lun_0"
    lun.mkdir()
    (lun / "disk").symlink_to(store)


def find_sticks():
    listing = json.loads(run("lsblk", "--json", "--bytes", "--nodeps", "--output", "PATH,SIZE,SERIAL,VENDOR"))
    return {disk["size"]: disk for disk in listing["blockdevices"] if "LIO" in (disk["vendor"] or "") and disk["size"] in STICKS.values()}


def write_sticks(disks):
    words = [str(IMAGE), *LAYOUT, "--no-eject", "--json"]
    for disk in disks:
        words += ["--to", disk["path"]]
    plan = json.loads(run(*FRONT, "plan", *words))["plan"]
    check("the plan makes Windows install sticks", plan["image"]["windows_install_stick"], str(plan))
    agreed = ["--allow-unusual", "--elevate", "sudo" if FRONT_USER else "auto", "--plan", plan["id"]]
    done = subprocess.run([*FRONT, "write", *agreed, *words], capture_output=True, text=True)
    return done.returncode, (done.stdout + done.stderr).splitlines()


def files_under(folder):
    return {str(path.relative_to(folder)) for path in folder.rglob("*") if path.is_file()}


def check_stick(name, disk, iso):
    path = disk["path"]
    if HAS_GPT:
        report = tool_agrees(f"{name}: sgdisk finds no problem", "sgdisk", "--verify", path)
        check(f"{name}: sgdisk says so in words", "No problems found" in report, report)
    else:
        tool_agrees(f"{name}: sfdisk finds no problem", "sfdisk", "--verify", path)
        listed = json.loads(run("sfdisk", "--json", path))["partitiontable"]
        starters = [part for part in listed["partitions"] if part.get("bootable")]
        check(f"{name}: one FAT32 partition starts old computers", [part["type"] for part in starters] == ["c"], str(listed))
    run("partprobe", path)
    run("udevadm", "settle")
    partition = path + "1"
    tool_agrees(f"{name}: fsck.vfat finds no problem", "fsck.vfat", "-n", "-v", path + ("2" if HAS_NTFS else "1"))
    mount = WORK / f"mount-{name}"
    mount.mkdir(exist_ok=True)
    run("mount", "-o", "ro", partition, mount)
    on_iso, on_stick = files_under(iso), files_under(mount)
    split = {entry for entry in on_stick - on_iso if entry.startswith(f"{WIM_FOLDER}/install") and entry.endswith(".swm")}
    if HAS_NTFS:
        check(f"{name}: NTFS holds every file under its own name", on_iso == on_stick, str(on_iso ^ on_stick))
    else:
        check(
            f"{name}: only install.wim was replaced",
            on_iso - on_stick == {f"{WIM_FOLDER}/install.wim"} and on_stick - on_iso == split,
            str(on_iso ^ on_stick),
        )
    different = [entry for entry in on_iso & on_stick if not filecmp.cmp(iso / entry, mount / entry, shallow=False)]
    check(f"{name}: {len(on_iso & on_stick)} files equal the ISO", not different, str(different))
    if HAS_NTFS:
        run("umount", mount)
        return
    print("  parts:", {entry: (mount / entry).stat().st_size for entry in sorted(split)})
    parts = mount / WIM_FOLDER
    tool_agrees(
        f"{name}: wimlib verifies every SHA-1 in the parts", "wimlib-imagex", "verify", parts / "install.swm", f"--ref={parts}/install*.swm"
    )
    run("umount", mount)


if os.geteuid() != 0 or not pathlib.Path("/home/user").exists():
    sys.exit("run this as root inside a boat sandbox")

WORK.mkdir(exist_ok=True)
if not ISO.exists():
    run("curl", "-fsSL", "-o", ISO, os.environ["ISO_URL"])
run("modprobe", "target_core_file")
run("modprobe", "tcm_loop")
for number, (name, size) in enumerate(STICKS.items(), 1):
    plug_in(number, name, size)
time.sleep(2)
run("udevadm", "settle")
found = find_sticks()
sticks = {name: found[size] for name, size in STICKS.items()}
print("fake sticks:", sticks)

started = time.monotonic()
status, lines = write_sticks(sticks.values())
check("both sticks are written at once", status == 0, "\n".join(lines[-6:]))
print(f"  took {time.monotonic() - started:.0f}s: {lines[-1]}", flush=True)

iso_mount = WORK / "iso"
iso_mount.mkdir(exist_ok=True)
run("mount", "-o", "loop,ro", "-t", "udf", ISO, iso_mount)
for name, disk in sticks.items():
    check_stick(name, disk, iso_mount)
run("umount", iso_mount)
sys.exit(0 if all(results) else 1)
