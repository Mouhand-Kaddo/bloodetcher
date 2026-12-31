"""Runs the real writer as root against fake removable SCSI disks. Only for a throwaway machine."""

import hashlib
import json
import os
import pathlib
import signal
import subprocess
import sys
import threading
import time

WRITER = [str(pathlib.Path(sys.argv[1]).resolve()), "--writer"]
WORK = pathlib.Path("/tmp/block-test")
IMAGE_SIZE = 60 * 1024 * 1024 + 700
CARD_SIZE = 128 << 20
MARKER = b"\x42"
TARGETS = pathlib.Path("/sys/kernel/config/target")
CRAFTED_SECTORS = 128 * 2048
BLANK_START = hashlib.sha256(bytes(4096)).hexdigest()


def run(*argv):
    return subprocess.run(argv, check=True, capture_output=True, text=True).stdout


def disks():
    listing = json.loads(run("lsblk", "--json", "--bytes", "--nodeps", "--output", "PATH,SIZE,SERIAL,MODEL,RM"))
    return listing["blockdevices"]


def target(disk, **changes):
    return {"path": disk["path"], "serial": disk["serial"] or "", "size": disk["size"]} | changes


def sequence(disk):
    return int(pathlib.Path("/sys/block", pathlib.Path(disk["path"]).name, "diskseq").read_text())


def replug(disk):
    device = pathlib.Path("/sys/block", pathlib.Path(disk["path"]).name, "device").resolve()
    host = next(part for part in device.parts if part.startswith("host"))
    (device / "delete").write_text("1")
    wait_for(lambda: not os.path.exists(disk["path"]))
    pathlib.Path("/sys/class/scsi_host", host, "scan").write_text("- - -")
    wait_for(lambda: os.path.exists(disk["path"]))


def wait_for(is_ready):
    deadline = time.monotonic() + 15
    while not is_ready() and time.monotonic() < deadline:
        time.sleep(0.2)
    run("udevadm", "settle")
    time.sleep(1)


def as_picked(image):
    found = image.stat()
    return {"image_size": found.st_size, "image_modified_ns": found.st_mtime_ns}


def is_blank(disk):
    return head_digest(disk["path"], 4096) == BLANK_START


def start_writer(image, targets, command=WRITER, **changes):
    job = {
        "image": str(image),
        "targets": targets,
        "verify": True,
        "eject": False,
        "practice_dir": "",
        "max_bytes_per_second": 0,
    } | changes
    writer = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    writer.stdin.write(json.dumps(job, separators=(",", ":")) + "\n")
    writer.stdin.flush()
    return writer


def write(image, targets, cancel_after=None, command=WRITER, **changes):
    writer = start_writer(image, targets, command, **changes)
    if cancel_after is not None:
        time.sleep(cancel_after)
        writer.stdin.write("cancel\n")
        writer.stdin.flush()
        asked = time.monotonic()
    lines = writer.stdout.read().splitlines()
    status = writer.wait()
    if cancel_after is not None:
        print(f"  stopped {time.monotonic() - asked:.2f}s after cancel")
    return status, lines


def head_digest(path, size):
    run("sync")
    run("blockdev", "--flushbufs", path)
    with open(path, "rb") as disk:
        return hashlib.sha256(disk.read(size)).hexdigest()


def check(name, passed, detail=""):
    print(("PASS " if passed else "FAIL ") + name, "" if passed else detail)
    results.append(passed)


def messages(lines):
    events = [json.loads(line) for line in lines]
    return {event["TargetFailed"]["target"]: event["TargetFailed"]["message"] for event in events if "TargetFailed" in event}


def tested_bytes(lines, index):
    events = [json.loads(line).get("Progress", {}) for line in lines]
    return max((event["bytes"], event["total"]) for event in events if event.get("target") == index and event["stage"] == "Testing")


def crafted_disk(number, name, below, table):
    """A SCSI disk over device-mapper, so that chosen areas of a whole disk fail or forget what they are given."""
    run("dmsetup", "create", name, "--table", table.format(disk=below["path"]))
    core = TARGETS / "core" / "iblock_0" / name
    core.mkdir(parents=True)
    (core / "control").write_text(f"udev_path=/dev/mapper/{name}")
    (core / "enable").write_text("1")
    (core / "wwn" / "vpd_unit_serial").write_text(f"crafted-{name}")
    address = f"naa.600140500000000{number}"
    portal = TARGETS / "loopback" / address / "tpgt_1"
    unit = portal / "lun" / "lun_0"
    unit.mkdir(parents=True)
    (portal / "nexus").write_text(f"naa.600140500000001{number}")
    (unit / "disk").symlink_to(core)
    run("udevadm", "settle")
    wait_for(lambda: any(disk["serial"] == f"crafted-{name}" for disk in disks()))
    return next(disk for disk in disks() if disk["serial"] == f"crafted-{name}")


def fake_drives(**options):
    wait_for(lambda: subprocess.run(["modprobe", "--remove", "scsi_debug"], capture_output=True).returncode == 0)
    run("modprobe", "scsi_debug", "removable=1", "per_host_store=1", *(f"{name}={value}" for name, value in options.items()))
    wait_for(lambda: sum((disk["model"] or "").strip() == "scsi_debug" for disk in disks()) == options.get("add_host", 1))
    return [disk for disk in disks() if (disk["model"] or "").strip() == "scsi_debug"]


def swap_cards():
    """Has every scsi_debug drive report another medium, of another size, to whoever asks next."""
    size = pathlib.Path("/sys/bus/pseudo/drivers/scsi_debug/virtual_gb")
    size.write_text("0" if size.read_text().strip() == "1" else "1")


def swap_midway(stage, image, targets, is_noticed=True, is_finished=False, **changes):
    """Swaps the card in the first drive during `stage`. A noticed card is filled with a marker before the writer goes on."""
    writer = start_writer(image, targets, **changes)
    lines = []
    for line in writer.stdout:
        lines.append(line)
        event = json.loads(line).get("Progress", {})
        if event.get("target") == 0 and event["stage"] == stage and event["bytes"] >= (event["total"] if is_finished else 1):
            break
    if is_noticed:
        writer.send_signal(signal.SIGSTOP)
        time.sleep(0.3)
    swap_cards()
    if is_noticed:
        with open(targets[0]["path"], "r+b") as card:
            card.write(MARKER * CARD_SIZE)
            os.fsync(card.fileno())
        writer.send_signal(signal.SIGCONT)
    lines += writer.stdout.read().splitlines()
    return writer.wait(), lines


def check_failure(name, wanted, lines, index=0):
    found = messages(lines).get(index, "nothing was reported")
    check(name, wanted in found and '"stage":"Writing"' not in "".join(line for line in lines if f'"target":{index},' in line), found)
    print("  ", found)


results = []
if os.geteuid() != 0 or not pathlib.Path("/home/user").exists():
    sys.exit("run this as root inside a boat sandbox")

WORK.mkdir(exist_ok=True)
raw = WORK / "it's an image.img"
raw.write_bytes(os.urandom(IMAGE_SIZE))
expected = hashlib.sha256(raw.read_bytes()).hexdigest()
run("xz", "-k", "-0", "-T0", str(raw))
packed = raw.with_name(raw.name + ".xz")

run("modprobe", "scsi_debug", "add_host=4", "per_host_store=1", "dev_size_mb=128", "removable=1")
run("udevadm", "settle")
sticks = [disk for disk in disks() if (disk["model"] or "").strip() == "scsi_debug"]
system = next(disk for disk in disks() if disk["path"] == "/dev/vda")
print("fake drives:", sticks)

run("parted", "-s", sticks[0]["path"], "mklabel", "msdos", "mkpart", "primary", "ext4", "1MiB", "100%")
run("udevadm", "settle")
run("mkfs.ext4", "-q", sticks[0]["path"] + "1")
mount = pathlib.Path("/media/stick with space")
mount.mkdir(parents=True, exist_ok=True)
run("mount", sticks[0]["path"] + "1", str(mount))

status, lines = write(packed, [target(stick) for stick in sticks[:3]])
check("three drives in parallel succeed", status == 0, "\n".join(lines[-6:]))
check("the mounted drive was unmounted", not os.path.ismount(mount))
for stick in sticks[:3]:
    check(f"{stick['path']} holds the image", head_digest(stick["path"], IMAGE_SIZE) == expected)
check("the untouched drive is still blank", head_digest(sticks[3]["path"], IMAGE_SIZE) == hashlib.sha256(bytes(IMAGE_SIZE)).hexdigest())

before = head_digest(system["path"], 1 << 20)
status, lines = write(raw, [target(system)])
check("the system disk is refused", status != 0 and head_digest(system["path"], 1 << 20) == before, "\n".join(lines))
print("  ", lines[-2:] if lines else lines)

status, lines = write(raw, [target(sticks[3], serial="another-drive")])
check(
    "a swapped drive is refused",
    status != 0 and head_digest(sticks[3]["path"], 4096) == BLANK_START,
    "\n".join(lines),
)
print("  ", lines[-2:] if lines else lines)

status, lines = write(raw, [target(sticks[3])], practice_dir="/tmp")
check("practice mode is refused as root", status != 0, "\n".join(lines))

run("xz", "-k", "-0", "-T1", "--suffix=.one.xz", str(raw))
status, lines = write(raw.with_name(raw.name + ".one.xz"), [target(sticks[3])])
check("an xz file in one block is written", status == 0 and head_digest(sticks[3]["path"], IMAGE_SIZE) == expected, "\n".join(lines[-4:]))

big = WORK / "big.img"
with big.open("wb") as file:
    file.truncate(200 * 1024 * 1024)
status, lines = write(big, [target(sticks[3])])
check("an image bigger than the drive is refused", status != 0, "\n".join(lines))
print("  ", lines[-2:] if lines else lines)

holder = os.open(sticks[3]["path"], os.O_RDWR | os.O_EXCL)
status, lines = write(raw, [target(sticks[3])])
os.close(holder)
check("a drive another program holds is refused", status != 0, "\n".join(lines))
print("  ", lines[-2:] if lines else lines)

status, lines = write(raw, [target(sticks[3])], cancel_after=0.7, max_bytes_per_second=10_000_000)
check("cancel stops the write", status != 0 and '"cancelled":true' in lines[-1], "\n".join(lines[-4:]))
check("a cancelled write leaves nothing to start from", is_blank(sticks[3]))


def refuses(name, message, image, disk, sequence=0, **changes):
    run("blkdiscard", "-f", "-z", disk["path"])
    refused, events = write(image, [target(disk, sequence=sequence)], **changes)
    check(name, refused != 0 and message in "".join(events) and is_blank(disk), "\n".join(events[-4:]))


spare = sticks[3]
picked = WORK / "picked.img"
picked.write_bytes(raw.read_bytes())
plan = as_picked(picked)
status, lines = write(picked, [target(spare)], checksum=f"sha256:{expected}", **plan)
check("the picked image with its checksum succeeds", status == 0, "\n".join(lines[-4:]))
status, lines = write(picked, [target(spare)], checksum=f"sha256:{'0' * 64}", **plan)
check(
    "a wrong checksum never ends in success",
    status != 0 and "does not match its checksum" in "".join(lines) and '"succeeded":0' in lines[-1],
    "\n".join(lines[-4:]),
)
swapped = WORK / "swapped.img"
swapped.write_bytes(os.urandom(IMAGE_SIZE))
swapped.replace(picked)
refuses("an image replaced after planning is refused", "The image changed", picked, spare, **plan)

first = sequence(spare)
replug(spare)
again = next((disk for disk in disks() if disk["path"] == spare["path"]), {})
same_face = again.get("serial") == spare["serial"] and again.get("size") == spare["size"]
check("the re-added drive has the same path and serial and a new sequence", same_face and sequence(spare) != first, str(disks()))
refuses(
    "a drive swapped for one with the same path and serial is refused", "A different drive is connected now", raw, spare, sequence=first
)
status, lines = write(raw, [target(spare, sequence=sequence(spare))])
check("the drive as it is now succeeds", status == 0, "\n".join(lines[-4:]))

secret = WORK / "secret.img"
secret.write_bytes(raw.read_bytes())
secret.chmod(0o600)
DENIED = "Your own account cannot read this image. Copy it to your home folder, make sure you own the copy, and try again."
through_sudo = ["sudo", "-u", "user", "sudo", "-n", *WRITER]
user_id = run("id", "-u", "user").strip()
callers = {
    "sudo": through_sudo,
    "pkexec": ["env", f"PKEXEC_UID={user_id}", *WRITER],
    "doas": ["env", "DOAS_USER=user", *WRITER],
}
for name, command in callers.items():
    refuses(f"a root-only image is refused through {name}", DENIED, secret, spare, command=command)
    status, lines = write(raw, [target(spare)], command=command)
    check(f"a readable image is written through {name}", status == 0, "\n".join(lines[-4:]))
status, lines = write(packed, [target(spare)], command=through_sudo, checksum=f"sha256:{hashlib.sha256(packed.read_bytes()).hexdigest()}")
check("a packed image with its checksum is written through sudo", status == 0, "\n".join(lines[-4:]))
refuses("a missing image is named as missing through sudo", "could not be found", WORK / "gone.img", spare, command=through_sudo)

run("apt-get", "install", "-y", "-qq", "bindfs")
private = pathlib.Path("/home/user/private")
run("sudo", "-u", "user", "mkdir", "-p", str(private))
run("sudo", "-u", "user", "bindfs", "--no-allow-other", str(WORK), str(private))
refuses(
    "an image only its owner can reach is explained", "Administrator tools cannot read", private / raw.name, spare, command=through_sudo
)
run("umount", str(private))

run("apt-get", "install", "-y", "-qq", "ntfs-3g", "udftools", "exfatprogs", "dosfstools", "gdisk", "qemu-utils")
run("modprobe", "nbd", "max_part=8")
GIB = 1 << 30
SPREAD = os.urandom(6 << 20)
MOUNT_TYPES = {"Fat32": "vfat", "ExFat": "exfat", "Ntfs": "ntfs3", "Udf": "udf", "Ext4": "ext4"}
CHECKERS = {
    "Fat32": ["fsck.fat", "-n"],
    "ExFat": ["fsck.exfat", "-n"],
    "Ntfs": ["ntfsfix", "--no-action"],
    "Udf": ["udfinfo"],
    "Ext4": ["e2fsck", "-fn"],
}
into = pathlib.Path("/mnt/formatted")
into.mkdir(exist_ok=True)


def attach(number, size):
    """A sparse disk of any size, with old random data where file systems keep their structures."""
    backing = WORK / f"disk{number}.raw"
    backing.unlink(missing_ok=True)
    with backing.open("wb") as file:
        file.truncate(size)
        for at in (0, 30 << 20, size // 2, size - len(SPREAD)):
            file.seek(at)
            file.write(SPREAD)
    path = f"/dev/nbd{number}"
    run("qemu-nbd", "--format=raw", "--cache=writeback", f"--connect={path}", str(backing))
    wait_for(lambda: next((disk["size"] for disk in disks() if disk["path"] == path), 0) == size)
    return next(disk for disk in disks() if disk["path"] == path)


def detach(disk):
    run("qemu-nbd", "--disconnect", disk["path"])
    wait_for(lambda: not pathlib.Path("/sys/block", pathlib.Path(disk["path"]).name, "pid").exists())


def format_drives(picked, layout, **changes):
    return write("", [target(disk) for disk in picked], task="Format", layout=layout, **changes)


def partition_of(disk):
    run("partprobe", disk["path"])
    run("udevadm", "settle")
    name = pathlib.Path(disk["path"]).name
    return "/dev/" + next(entry.name for entry in pathlib.Path("/sys/block", name).iterdir() if entry.name.startswith(name))


def problems_of(disk, file_system, label):
    """Checks the drive with its own tools, uses it as a person would, and checks it again."""
    part = partition_of(disk)
    found = []
    table = subprocess.run(["sfdisk", "--verify", disk["path"]], capture_output=True, text=True)
    if table.returncode or "rror" in table.stderr:
        found.append(table.stderr)
    if run("blkid", "-o", "value", "-s", "PTTYPE", disk["path"]).strip() == "gpt" and "No problems found" not in run(
        "sgdisk", "-v", disk["path"]
    ):
        found.append(run("sgdisk", "-v", disk["path"]))
    if label is not None and run("blkid", "-o", "value", "-s", "LABEL", part).strip() != label:
        found.append(run("blkid", part))
    for _ in range(2):
        checked = subprocess.run([*CHECKERS[file_system], part], capture_output=True, text=True)
        if checked.returncode:
            found.append(checked.stdout + checked.stderr)
        run("mount", "-t", MOUNT_TYPES[file_system], part, str(into))
        content = os.urandom(20 << 20)
        folder = into / "a folder"
        folder.mkdir(exist_ok=True)
        (folder / "bones \u00e9.bin").write_bytes(content)
        for i in range(50):
            (folder / f"small file number {i}").write_text(str(i))
        run("umount", str(into))
        run("mount", "-t", MOUNT_TYPES[file_system], part, str(into))
        if (folder / "bones \u00e9.bin").read_bytes() != content or len(list(folder.iterdir())) != 51:
            found.append("files changed")
        run("umount", str(into))
    return "\n".join(found)


for number, (size, wanted) in enumerate(
    [
        (100 << 20, ("Fat32", "ExFat", "Ntfs", "Udf", "Ext4")),
        (8 * GIB, ("Fat32", "Ext4")),
        (40 * GIB, ("Fat32", "ExFat", "Ntfs", "Udf", "Ext4")),
        (3 << 40, ("ExFat", "Ntfs", "Ext4")),
    ]
):
    for file_system in wanted:
        for table in ("Gpt", "Mbr") if size < 2 << 40 else ("Automatic",):
            disk = attach(number, size)
            label = "BONES" if file_system == "Fat32" else "Bones"
            began = time.monotonic()
            status, lines = format_drives([disk], {"file_system": file_system, "table": table, "label": "Bones"})
            took = time.monotonic() - began
            problems = "\n".join(lines[-4:]) if status else problems_of(disk, file_system, label)
            check(f"{size / GIB:.1f} GiB as {file_system} on {table} in {took:.1f}s", not problems, problems)
            detach(disk)

three = [attach(1, 8 * GIB), attach(2, 40 * GIB), attach(3, 200 * GIB)]
status, lines = format_drives(three, {"label": "Holiday pictures"})
wanted = [("Fat32", "HOLIDAY PIC"), ("ExFat", "Holiday pic"), ("ExFat", "Holiday pic")]
problems = "".join(problems_of(disk, *names) for disk, names in zip(three, wanted, strict=True)) if status == 0 else "\n".join(lines[-6:])
check("three drives of different sizes are formatted at once, automatically", not problems, problems)
run("mount", partition_of(three[1]), str(into))
names = sorted(entry.name for entry in into.iterdir())
autorun = (into / "AUTORUN.INF").read_text()
run("umount", str(into))
check("Windows finds the long name and the icon", "DRIVE.ICO" in names and "label=Holiday pictures" in autorun, str(names) + autorun)

status, lines = format_drives([three[0]], {"file_system": "Ntfs", "label": "Bones"})
run("mount", "-t", "ntfs3", partition_of(three[0]), str(into))
names = sorted(entry.name.upper() for entry in into.iterdir())
run("umount", str(into))
check("an NTFS drive has them too", {"AUTORUN.INF", "DRIVE.ICO"} <= set(names), str(names))

status, lines = format_drives([three[0]], {"file_system": "Ext4"}, command=through_sudo)
run("mount", partition_of(three[0]), str(into))
is_usable = subprocess.run(["sudo", "-u", "user", "touch", str(into / "mine")], check=False).returncode == 0
run("umount", str(into))
check("an ext4 drive belongs to the person who formatted it", status == 0 and is_usable, "\n".join(lines[-4:]))

for file_system, cluster in (("Fat32", 65536), ("ExFat", 512), ("ExFat", 32 << 20), ("Ntfs", 65536), ("Ext4", 1024)):
    status, lines = format_drives([three[0]], {"file_system": file_system, "cluster_bytes": cluster, "label": "Bones"})
    problems = "\n".join(lines[-4:]) if status else problems_of(three[0], file_system, None)
    check(f"{file_system} with clusters of {cluster} bytes", not problems, problems)

mkudffs = next(path for path in map(pathlib.Path, ("/usr/sbin/mkudffs", "/usr/bin/mkudffs", "/sbin/mkudffs")) if path.exists())
hidden_tool = mkudffs.with_name("mkudffs.away")
before = head_digest(three[0]["path"], 64 << 20)
mkudffs.rename(hidden_tool)
status, lines = format_drives([three[0]], {"file_system": "Udf"})
hidden_tool.rename(mkudffs)
check("a missing tool is named before anything is erased", status != 0 and "udftools" in "".join(lines), "\n".join(lines))
for layout in ({"file_system": "ReFs"}, {"cluster_bytes": 3}, {"label": "a:b"}, {"label": "x" * 40}, {"firmware": "Bios"}):
    status, lines = format_drives([three[0]], layout)
    check(f"{layout} is refused", status != 0, "\n".join(lines))
    print("  ", lines[-2])
check("nothing refused has touched the drive", head_digest(three[0]["path"], 64 << 20) == before)
status, lines = format_drives([system], {})
check("formatting the system disk is refused", status != 0 and "in use by your computer" in "".join(lines), "\n".join(lines))

run("sh", "-c", f"head -c 128M /dev/urandom > {spare['path']} || true")
status, lines = format_drives([spare], {"file_system": "ExFat", "full_format": True, "branded": False})
with open(spare["path"], "rb") as disk:
    content = disk.read()
check("a full format zeroes everything else", status == 0 and content.count(0) > len(content) * 0.999, "\n".join(lines[-4:]))
problems = problems_of(spare, "ExFat", None)
check("and leaves a sound file system", not problems, problems)
status, lines = format_drives([spare], {"full_format": True}, cancel_after=0.7, max_bytes_per_second=10_000_000)
check("cancel stops a full format", status != 0 and '"cancelled":true' in lines[-1], "\n".join(lines[-4:]))
check("a cancelled format leaves no partition table", is_blank(spare))

home = pathlib.Path("/home/user/saved drives")
run("sudo", "-u", "user", "mkdir", "-p", str(home))


def save(disk, name, command=through_sudo, **changes):
    return write(
        home / name if isinstance(name, str) else name, [target(disk, **changes.pop("face", {}))], task="Save", command=command, **changes
    )


def leftovers(folder=home):
    return [entry.name for entry in folder.iterdir() if entry.name.startswith(".bloodetcher")]


status, lines = format_drives([spare], {"file_system": "Ext4", "label": "Bones"})
part = partition_of(spare)
mount.mkdir(parents=True, exist_ok=True)
run("mount", part, str(mount))
(mount / "noise").write_bytes(os.urandom(40 << 20))
status, lines = save(spare, mount / "inside.img")
check("a file on the drive itself is refused", status != 0 and "on the drive that is being saved" in "".join(lines), "\n".join(lines))
held = subprocess.Popen(["sleep", "600"], cwd=mount)
status, lines = save(spare, "busy.img")
check(
    "a drive in use is refused and stays mounted",
    status != 0 and "still in use" in "".join(lines) and os.path.ismount(mount),
    "\n".join(lines),
)
held.kill()
held.wait()
status, lines = save(spare, "drive.img")
check("a mounted drive is unmounted and saved", status == 0 and not os.path.ismount(mount), "\n".join(lines[-4:]))
original = head_digest(spare["path"], spare["size"])
saved = home / "drive.img"
owned = (
    saved.stat().st_uid == int(user_id)
    and saved.stat().st_size == spare["size"]
    and hashlib.sha256(saved.read_bytes()).hexdigest() == original
)
check("the file is whole and belongs to the caller", owned, str(saved.stat()))
unpackers = {"drive.img.gz": ["gzip", "-dc"], "drive.img.zst": ["zstd", "-dc"], "drive.img.xz": ["xz", "-dc"]}
other = sticks[2]
for name, unpacker in unpackers.items():
    status, lines = save(spare, name)
    unpacked = subprocess.run([*unpacker, str(home / name)], capture_output=True, check=False).stdout
    check(f"{name} unpacks to the drive", status == 0 and hashlib.sha256(unpacked).hexdigest() == original, "\n".join(lines[-4:]))
    run("blkdiscard", "-f", "-z", other["path"])
    status, lines = write(home / name, [target(other)], command=through_sudo)
    check(
        f"{name} written back gives the same drive",
        status == 0 and head_digest(other["path"], other["size"]) == original,
        "\n".join(lines[-4:]),
    )
status, lines = save(spare, "drive.vhd")
info = run("qemu-img", "info", "-f", "vpc", str(home / "drive.vhd"))
same = subprocess.run(
    ["qemu-img", "compare", "-f", "vpc", "-F", "raw", str(home / "drive.vhd"), str(saved)], capture_output=True, text=True
)
check(
    "a VHD opens elsewhere with the same contents",
    status == 0 and f"({spare['size']} bytes)" in info and same.stdout.strip() == "Images are identical.",
    info + same.stdout + same.stderr,
)

run("blockdev", "--setro", spare["path"])
status, lines = save(spare, "protected.img")
run("blockdev", "--setrw", spare["path"])
check("a write-protected drive can be saved", status == 0, "\n".join(lines[-4:]))
status, lines = save(spare, "drive.img")
check(
    "an existing file is kept",
    status != 0 and "already a file" in "".join(lines) and hashlib.sha256(saved.read_bytes()).hexdigest() == original,
    "\n".join(lines),
)
os.symlink("/root", home / "to root")
os.symlink("/etc/stolen", home / "stolen.img")
for place in (pathlib.Path("/root/a.img"), home / "to root" / "a.img", home / "stolen.img", pathlib.Path("/etc/a.img")):
    status, lines = save(spare, place)
    is_kept_out = not os.path.exists("/root/a.img") and not os.path.exists("/etc/stolen") and not os.path.exists("/etc/a.img")
    check(f"{place} is out of reach", status != 0 and is_kept_out, "\n".join(lines))
    print("  ", lines[-2])
status, lines = save(spare, "swapped.img", face={"serial": "another-drive"})
check("saving a swapped drive is refused", status != 0, "\n".join(lines))
status, lines = save(system, "system.img")
check("saving the system disk is refused", status != 0, "\n".join(lines))
status, lines = save(spare, "cancelled.img", cancel_after=0.7, max_bytes_per_second=10_000_000)
check("cancel leaves no file", status != 0 and not (home / "cancelled.img").exists() and not leftovers(), str(leftovers()))

small = home / "small"
run("sudo", "-u", "user", "mkdir", "-p", str(small))
run("mount", "-t", "tmpfs", "-o", f"size=30M,uid={user_id}", "tmpfs", str(small))
status, lines = save(spare, small / "a.img")
check("a disk without room is refused at once", status != 0 and "free" in "".join(lines), "\n".join(lines))
print("  ", lines[-2])
status, lines = save(spare, small / "a.img.zst")
check(
    "a disk that fills up leaves no file", status != 0 and "is full" in "".join(lines) and not list(small.iterdir()), "\n".join(lines[-3:])
)
run("umount", str(small))
fat = WORK / "fat.raw"
with fat.open("wb") as file:
    file.truncate(12 * GIB)
run("mkfs.vfat", "-F", "32", str(fat))
run("mount", "-o", f"loop,uid={user_id}", str(fat), str(small))
status, lines = save(three[0], small / "a.img")
check(
    "a file too large for FAT32 is refused at once",
    status != 0 and "cannot hold a file this large" in "".join(lines),
    "\n".join(lines[-3:]),
)
status, lines = save(spare, small / "a.img")
check(
    "a FAT32 disk takes a smaller one",
    status == 0 and hashlib.sha256((small / "a.img").read_bytes()).hexdigest() == original,
    "\n".join(lines[-3:]),
)
run("umount", str(small))

trouble = pathlib.Path("/sys/bus/pseudo/drivers/scsi_debug/opts")
trouble.write_text("2")
run("blockdev", "--flushbufs", spare["path"])
status, lines = save(spare, "broken.img")
trouble.write_text("0")
check("the sector that cannot be read is named", status != 0 and "at sector 4660," in "".join(lines), "\n".join(lines[-3:]))
check("no unfinished file is left", not leftovers() and not (home / "broken.img").exists(), str(leftovers()))
check("saving never changed the drive", head_digest(spare["path"], spare["size"]) == original)
for disk in three:
    detach(disk)

run("modprobe", "-r", "scsi_debug")
run("modprobe", "scsi_debug", "sector_size=4096", "dev_size_mb=400", "removable=1")
run("udevadm", "settle")
wide = next(disk for disk in disks() if (disk["model"] or "").strip() == "scsi_debug")
for file_system in MOUNT_TYPES:
    for table in ("Gpt", "Mbr"):
        status, lines = format_drives([wide], {"file_system": file_system, "table": table, "label": "Bones"})
        problems = "\n".join(lines[-4:]) if status else problems_of(wide, file_system, None)
        check(f"a drive with 4096-byte sectors as {file_system} on {table}", not problems, problems)

sticks = fake_drives(add_host=4, dev_size_mb=128)
spare = sticks[3]
status, lines = write(raw, [target(stick) for stick in sticks], surface_passes=2)
check("four good drives pass two tests at once and are written", status == 0, "\n".join(lines[-4:]))
for index, stick in enumerate(sticks):
    check(f"{stick['path']} was tested whole and holds the image", tested_bytes(lines, index) == (stick["size"] * 4,) * 2)
    check(f"{stick['path']} holds the image after its test", head_digest(stick["path"], IMAGE_SIZE) == expected)

status, lines = write(raw, [target(stick) for stick in sticks], cancel_after=0.4, surface_passes=4, max_bytes_per_second=20_000_000)
check(
    "cancel stops the drive test",
    status != 0 and '"cancelled":true' in lines[-1] and "Writing" not in "".join(lines),
    "\n".join(lines[-4:]),
)

trouble.write_text("2")
status, lines = write(raw, [target(spare)], surface_passes=1)
trouble.write_text("0")
check_failure("a medium error is reported where it is", "does not keep data at 2 MB", lines)

for store, kept in [(128, "134.2 MB"), (100, "104.8 MB")]:
    fake = fake_drives(dev_size_mb=store, virtual_gb=1863)[0]
    began = time.monotonic()
    status, lines = write(raw, [target(fake)], surface_passes=1)
    took = time.monotonic() - began
    check_failure(f"a fake 2 TB drive that wraps at {store} MiB is found", f"says it holds 2 TB but only keeps {kept}", lines)
    check("the fake was found within seconds", took < 10, f"{took:.1f}s")
    print(f"   found in {took:.2f}s")

marked = hashlib.sha256(MARKER * CARD_SIZE).hexdigest()
swaps = [
    ("the drive test", "Testing", raw, {"surface_passes": 2}),
    ("writing", "Writing", raw, {}),
    ("verifying", "Verifying", raw, {}),
    ("a full format", "Writing", "", {"task": "Format", "layout": {"full_format": True}}),
    ("the check of a format", "Verifying", "", {"task": "Format", "layout": {"full_format": True}}),
    ("saving", "Writing", home / "two cards.img", {"task": "Save"}),
]
for name, stage, image, changes in swaps:
    card = fake_drives(dev_size_mb=128)[0]
    status, lines = swap_midway(stage, image, [target(card)], max_bytes_per_second=30_000_000, **changes)
    found = messages(lines).get(0, "\n".join(lines[-3:]))
    check(f"a card swapped during {name} is noticed", status != 0 and "was swapped" in found, found)
    check(f"and nothing is written to the new card after {name}", head_digest(card["path"], CARD_SIZE) == marked)
check("no file is made from two cards", not (home / "two cards.img").exists() and not leftovers(), str(leftovers()))

card, slow = fake_drives(dev_size_mb=128)[0], attach(0, GIB // 2)
status, lines = swap_midway(
    "Testing", raw, [target(card), target(slow)], is_finished=True, surface_passes=1, max_bytes_per_second=60_000_000
)
check("a card swapped while it waits for a slower drive is noticed", "was swapped" in messages(lines).get(0, ""), "\n".join(lines[-4:]))
check("and the new card is left alone", head_digest(card["path"], CARD_SIZE) == marked)
check("while the slower drive is written", '"succeeded":1,"failed":1' in lines[-1] and head_digest(slow["path"], IMAGE_SIZE) == expected)
detach(slow)

card = fake_drives(dev_size_mb=128)[0]
status, lines = swap_midway("Writing", raw, [target(card)], is_noticed=False, max_bytes_per_second=30_000_000)
found = messages(lines).get(0, "nothing was reported")
check("a swap that Linux has not noticed yet is noticed", status != 0 and "was swapped" in found, found)
check("and the new card is not blanked", head_digest(card["path"], 4096) == hashlib.sha256(raw.read_bytes()[:4096]).hexdigest())

run("modprobe", "target_core_mod")
run("modprobe", "target_core_iblock")
run("modprobe", "tcm_loop")
run("modprobe", "dm_flakey")
half = CRAFTED_SECTORS // 2
bad = 50 * 2048 + 8
below = fake_drives(add_host=4, dev_size_mb=128)
crafted = [
    crafted_disk(1, "good", below[0], f"0 {CRAFTED_SECTORS} linear {{disk}} 0"),
    crafted_disk(
        2, "bad", below[1], f"0 {bad} linear {{disk}} 0\n{bad} 8 error\n{bad + 8} {CRAFTED_SECTORS - bad - 8} linear {{disk}} {bad + 8}"
    ),
    crafted_disk(3, "forgetful", below[2], f"0 {half} linear {{disk}} 0\n{half} {half} flakey {{disk}} {half} 0 1 1 drop_writes"),
]
status, lines = write(raw, [target(disk) for disk in crafted], surface_passes=1)
check(
    "a good drive is written although two others fail their test",
    0 not in messages(lines) and '"succeeded":1,"failed":2' in lines[-1] and head_digest(crafted[0]["path"], IMAGE_SIZE) == expected,
    "\n".join(lines[-4:]),
)
check_failure("a bad area is reported where it is", "does not keep data at 50 MB", lines, 1)
check_failure("a drive that drops writes is called a fake", "says it holds 134.2 MB but only keeps 67.1 MB", lines, 2)
status, lines = format_drives(crafted, {"label": "Bones"}, surface_passes=1)
is_alone = 0 not in messages(lines) and '"succeeded":1,"failed":2' in lines[-1]
problems = problems_of(crafted[0], "Fat32", "BONES") if is_alone else "\n".join(lines[-4:])
check("a good drive is tested and formatted although two others fail", not problems and tested_bytes(lines, 0)[0] > 0, problems)
check_failure("a drive with a bad area is not formatted", "does not keep data at 50 MB", lines, 1)
check_failure("a drive that drops writes is not formatted", "but only keeps 67.1 MB", lines, 2)
status, lines = save(crafted[0], "tested.img", surface_passes=1)
check("a test while saving is refused", status != 0 and "cannot be tested while" in "".join(lines), "\n".join(lines))

status, lines = format_drives([crafted[2]], {"table": "Gpt", "full_format": True, "file_system": "ExFat"})
found = messages(lines).get(0, "nothing was reported")
check("a format that fails its check is reported", status != 0 and "did not keep what was written" in found, found)
check("and leaves no partition table", is_blank(crafted[2]))

hung, healthy = crafted[0], below[3]
run("mount", partition_of(hung), str(into))
(into / "unsaved").write_bytes(os.urandom(8 << 20))
pathlib.Path("/sys/block", pathlib.Path(hung["path"]).name, "device", "timeout").write_text("600")
run("dmsetup", "suspend", "--noflush", "--nolockfs", "good")
resume = threading.Timer(90, run, ["dmsetup", "resume", "good"])
resume.start()
began = time.monotonic()
status, lines = write(raw, [target(hung), target(healthy)])
took = time.monotonic() - began
check(
    "a hung drive fails alone",
    "takes too long" in messages(lines).get(0, "") and '"succeeded":1,"failed":1' in lines[-1],
    "\n".join(lines[-4:]),
)
check("the healthy drive does not wait for it", took < 60, f"{took:.1f}s")
check("and holds the image", head_digest(healthy["path"], IMAGE_SIZE) == expected)
print(f"   took {took:.1f}s")
resume.join()
wait_for(lambda: not os.path.ismount(into))
status, lines = write(raw, [target(hung)])
check("the hung drive works again once it answers", status == 0, "\n".join(lines[-4:]))

unplug = threading.Timer(0.7, pathlib.Path("/sys/block", pathlib.Path(healthy["path"]).name, "device", "delete").write_text, ["1"])
unplug.start()
began = time.monotonic()
status, lines = write(raw, [target(healthy)], max_bytes_per_second=10_000_000)
took = time.monotonic() - began
found = messages(lines).get(0, "nothing was reported")
check("a drive unplugged midway is called unsafe to use", status != 0 and "Do not use this drive" in found, found)
check("and nothing hangs on it", took < 5, f"{took:.1f}s")

run("apt-get", "install", "-y", "-qq", "quota")
limited = WORK / "limited.raw"
with limited.open("wb") as file:
    file.truncate(400 << 20)
run("mkfs.ext4", "-q", "-O", "quota", "-E", "quotatype=usrquota", str(limited))
run("mount", "-o", "loop,usrquota", str(limited), str(small))
run("chown", "user", str(small))
run("setquota", "-u", "user", "0", "51200", "0", "0", str(small))
status, lines = save(crafted[0], small / "a.img")
check(
    "saving stops at the quota of the user",
    status != 0 and "is full" in "".join(lines) and not list(small.glob("*.img")),
    "\n".join(lines[-3:]),
)
run("umount", str(small))

print(f"{sum(results)}/{len(results)} passed")
sys.exit(0 if all(results) else 1)
