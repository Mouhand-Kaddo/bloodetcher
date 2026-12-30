"""Times BloodEtcher, Caligula and balena CLI on the same fake SCSI disk. Only for a throwaway machine."""

import hashlib
import json
import os
import pathlib
import statistics
import subprocess
import sys
import time

BLOODETCHER, CALIGULA, BALENA = sys.argv[1:4]
WORK = pathlib.Path("/tmp/benchmark")
MEGABYTE = 1_000_000
IMAGE_BYTES = 512 * 1024 * 1024
ROUNDS = 5
USB_STICK_BYTES_PER_SECOND = 100_000_000


def run(*argv, **options):
    return subprocess.run(argv, check=True, capture_output=True, text=True, **options)


def disks():
    listing = json.loads(run("lsblk", "--json", "--bytes", "--nodeps", "--output", "PATH,SIZE,SERIAL,MODEL").stdout)
    return [disk for disk in listing["blockdevices"] if (disk["model"] or "").strip() == "scsi_debug"]


def as_fast_as_a_stick(targets):
    limits = [
        f"--property=IO{way}BandwidthMax={disk['path']} {USB_STICK_BYTES_PER_SECOND}" for disk in targets for way in ("Read", "Write")
    ]
    return ["systemd-run", "--quiet", "--pipe", "--wait", "--setenv=HOME=/root", *limits]


def bloodetcher(image, targets, launcher):
    job = {
        "image": str(image),
        "targets": [{"path": disk["path"], "serial": disk["serial"] or "", "size": disk["size"]} for disk in targets],
        "verify": True,
        "eject": False,
        "practice_dir": "",
        "max_bytes_per_second": 0,
    }
    command = [*launcher, BLOODETCHER, "--writer"]
    writer = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    writer.stdin.write(json.dumps(job, separators=(",", ":")) + "\n")
    writer.stdin.flush()
    output = writer.stdout.read()
    if writer.wait() != 0:
        raise RuntimeError(output[-600:])


def caligula(image, targets, launcher):
    options = ["--interactive", "never", "--force", "--root", "never", "--hash", "skip", "--compression", "auto"]
    run(*launcher, CALIGULA, "burn", str(image), "-o", targets[0]["path"], *options, timeout=240)


def balena(image, targets, launcher):
    run(*launcher, BALENA, "local", "flash", str(image), "--drive", targets[0]["path"], "--yes", timeout=240)


def seconds(tool, image, targets, expected, launcher):
    for disk in targets:
        run("blkdiscard", "-f", "-z", disk["path"])
    run("sync")
    pathlib.Path("/proc/sys/vm/drop_caches").write_text("3")
    image.read_bytes()
    began = time.monotonic()
    tool(image, targets, launcher)
    took = time.monotonic() - began
    for disk in targets:
        run("blockdev", "--flushbufs", disk["path"])
        with open(disk["path"], "rb") as written:
            if hashlib.file_digest(LimitedReader(written, IMAGE_BYTES), "sha256").hexdigest() != expected:
                raise RuntimeError(f"{disk['path']} does not hold the image")
    return took


class LimitedReader:
    def __init__(self, source, limit):
        self.source, self.left = source, limit

    def readable(self):
        return True

    def readinto(self, buffer):
        got = self.source.readinto(memoryview(buffer)[: min(len(buffer), self.left)])
        self.left -= got
        return got


def attempt(name, tool, image, targets, expected, launcher):
    try:
        return seconds(tool, image, targets, expected, launcher)
    except (RuntimeError, subprocess.SubprocessError) as problem:
        print(f"{name:<12} {image.name} FAILED {problem} {getattr(problem, 'stderr', '') or ''}"[:500], flush=True)
        return None


def compare(tools, image, targets, expected, launcher=(), rounds=ROUNDS):
    times = {name: [] for name, _ in tools}
    for round_number in range(rounds):
        shift = round_number % len(tools)
        for name, tool in tools[shift:] + tools[:shift]:
            times[name].append(attempt(name, tool, image, targets, expected, launcher))
    pace = " 100 MB/s stick" if launcher else ""
    for name, taken in times.items():
        if None in taken:
            continue
        median = statistics.median(taken)
        speed = IMAGE_BYTES * len(targets) / median / MEGABYTE
        spread = " ".join(f"{took:.2f}" for took in taken)
        print(f"{name:<12} {image.name:<17}{pace} drives={len(targets)} median={median:.2f}s {speed:.0f} MB/s  [{spread}]", flush=True)


if os.geteuid() != 0 or not pathlib.Path("/home/user").exists():
    sys.exit("run this as root inside a boat sandbox")
WORK.mkdir(exist_ok=True)
raw = WORK / "image.img"
half = IMAGE_BYTES // 2
pattern = (b"BloodEtcher benchmark payload. " * 40000)[: 1024 * 1024]
with raw.open("wb") as file:
    for block in range(half // len(pattern)):
        file.write(os.urandom(len(pattern)))
        file.write(block.to_bytes(8, "big") + pattern[8:])
digest = hashlib.sha256(raw.read_bytes()).hexdigest()
PACKERS = {
    "image.img.gz": "gzip -1",
    "many-blocks-0.xz": "xz -0 -T4",
    "one-block-0.xz": "xz -0 -T1",
    "many-blocks-6.xz": "xz -6 -T4",
    "one-block-6.xz": "xz -6 -T1",
}
packing = [subprocess.Popen(f"{packer} -c {raw} > {WORK / name}", shell=True) for name, packer in PACKERS.items()]
if any(packer.wait() != 0 for packer in packing):
    sys.exit("the test images could not be packed")
run("modprobe", "scsi_debug", "add_host=4", "per_host_store=1", "dev_size_mb=600", "removable=1", "delay=0")
run("udevadm", "settle")
drives = disks()
TOOLS = [("BloodEtcher", bloodetcher), ("Caligula", caligula), ("balena CLI", balena)]
os.environ.setdefault("HOME", "/root")
for image in (raw, *(WORK / name for name in PACKERS)):
    compare(TOOLS, image, drives[:1], digest)
for count in (2, 4):
    compare(TOOLS[:1], raw, drives[:count], digest)
compare(TOOLS, raw, drives[:1], digest, as_fast_as_a_stick(drives[:1]), rounds=3)
