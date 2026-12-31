"""Writes live Linux sticks that keep files, starts them in QEMU and looks for the files after a restart.

With --quick it leaves out sticks without the option, power cuts while writing and a full stick.
Everything happens in files below LIVE_TEST_DIR (default /var/tmp/live-test). OVMF_DIR says where the UEFI firmware is.
"""

import contextlib
import json
import os
import pathlib
import shutil
import signal
import socket
import subprocess
import sys
import time

WRITER = [str(pathlib.Path(sys.argv[1]).resolve()), "--writer"]
IS_QUICK = "--quick" in sys.argv
IMAGES = [pathlib.Path(name).resolve() for name in sys.argv[2:] if name != "--quick"]
WORK = pathlib.Path(os.environ.get("LIVE_TEST_DIR", "/var/tmp/live-test"))
OVMF = pathlib.Path(os.environ.get("OVMF_DIR", "/usr/share/OVMF"))
SHOTS = WORK / "shots"
STICK = WORK / "stick.drive"
MIB = 1 << 20
GIB = 1 << 30
KEYS = {" ": "spc", "\n": "ret", "/": "slash", "-": "minus", ".": "dot", ";": "semicolon", "=": "equal", ",": "comma"}
SHIFTED = {"(": "9", ")": "0", ">": "dot", "|": "backslash", "*": "8", '"': "apostrophe", "_": "minus", "&": "7"}
PATIENCE = 20 * 60
results = []
computers = []


def check(name, passed, detail=""):
    print(("PASS " if passed else "FAIL ") + name, "" if passed else detail, flush=True)
    results.append(bool(passed))


def run(*argv):
    done = subprocess.run(argv, capture_output=True, text=True, check=False)
    return done.returncode, done.stdout + done.stderr


def never(_event, _writing_rounds):
    return False


def write(image, size, keeps, cut_when=never, cancel_when=never, **changes):
    """Runs the writer. cut_when kills it like a power cut, cancel_when asks it to stop; both see every event."""
    if STICK.exists() and STICK.stat().st_size != size:
        STICK.unlink()
    if not STICK.exists():
        with STICK.open("wb") as file:
            file.truncate(size)
    job = {
        "image": str(image),
        "targets": [{"path": str(STICK), "serial": STICK.name, "size": size}],
        "verify": True,
        "eject": False,
        "practice_dir": str(WORK),
        "max_bytes_per_second": 0,
        "layout": {"persistence_bytes": keeps},
    } | changes
    writer = subprocess.Popen(WRITER, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    writer.stdin.write(json.dumps(job) + "\n")
    writer.stdin.flush()
    said, stage, rounds = [], "", 0
    for line in writer.stdout:
        said.append(line)
        event = next(iter(json.loads(line).values()))
        now = event.get("stage", stage)
        rounds += now == "Writing" and stage != "Writing"
        stage = now
        if cut_when(event, rounds):
            writer.kill()
            break
        if cancel_when(event, rounds):
            cancel_when = never
            writer.stdin.write("cancel\n")
            writer.stdin.flush()
    return writer.wait(), "".join(said)[-1500:]


class Computer:
    """A PC that starts from the stick, driven by its keyboard and heard through its serial port."""

    def __init__(self, is_uefi):
        (WORK / "qmp").unlink(missing_ok=True)
        self.serial = WORK / "serial.log"
        self.serial.unlink(missing_ok=True)
        shutil.copy(OVMF / "OVMF_VARS_4M.ms.fd", WORK / "vars.fd")
        firmware = [
            *("-machine", "q35,smm=on,accel=kvm", "-global", "driver=cfi.pflash01,property=secure,value=on"),
            *("-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={OVMF / 'OVMF_CODE_4M.ms.fd'}"),
            *("-drive", f"if=pflash,format=raw,unit=1,file={WORK / 'vars.fd'}"),
        ]
        self.process = subprocess.Popen(
            [
                *("qemu-system-x86_64", "-cpu", "host", "-smp", "4", "-m", "4096", "-display", "none", "-vga", "std", "-nic", "none"),
                *(firmware if is_uefi else ["-machine", "q35,accel=kvm"]),
                *("-device", "qemu-xhci", "-drive", f"if=none,id=stick,format=raw,file={STICK}"),
                *("-device", "usb-storage,drive=stick,bootindex=1,removable=on"),
                *("-serial", f"file:{self.serial}", "-qmp", f"unix:{WORK / 'qmp'},server,nowait"),
            ]
        )
        computers.append(self)
        self.began = time.monotonic()
        self.line = self.reach()
        self.ask("qmp_capabilities")
        self.pass_the_start_menu()

    def reach(self):
        while self.process.poll() is None and time.monotonic() < self.began + 60:
            line = socket.socket(socket.AF_UNIX)
            try:
                line.connect(str(WORK / "qmp"))
            except OSError:
                line.close()
                time.sleep(0.2)
            else:
                return line
        self.process.terminate()
        raise RuntimeError("QEMU did not start")

    def ask(self, command, **arguments):
        self.line.sendall(json.dumps({"execute": command, "arguments": arguments}).encode() + b"\n")
        time.sleep(0.03)
        self.line.recv(65536)

    def pass_the_start_menu(self):
        """Presses only Enter for a while, because letters open the menu's own editor."""
        for _ in range(30):
            self.press("ret")
            time.sleep(1)

    def press(self, *keys):
        self.ask("send-key", keys=[{"type": "qcode", "data": key} for key in keys])
        time.sleep(0.03)

    def type(self, text):
        for letter in text:
            if letter in SHIFTED:
                self.press("shift", SHIFTED[letter])
            elif letter.isupper():
                self.press("shift", letter.lower())
            else:
                self.press(KEYS.get(letter, letter))

    def log_in(self):
        """Gets a shell on a text console. Debian logs in by itself, Ubuntu wants its live user and an empty password."""
        while time.monotonic() < self.began + PATIENCE:
            self.press("ctrl", "alt", "f4")
            time.sleep(1)
            self.press("ctrl", "c")
            time.sleep(2)
            for line, pause in (("ubuntu", 3), ("", 5), ("echo hello | sudo tee /dev/ttyS0", 4)):
                self.type(line + "\n")
                time.sleep(pause)
            if "hello" in self.serial.read_text(errors="replace"):
                print(f"   ready to use after {time.monotonic() - self.began:.0f}s")
                return True
        self.picture("never-ready")
        return False

    def says(self, command, token, minutes):
        """Types the command until the token arrives at the serial port."""
        deadline = time.monotonic() + minutes * 60
        while time.monotonic() < deadline:
            self.press("ctrl", "alt", "f4")
            time.sleep(1)
            self.press("ret")
            time.sleep(1)
            self.type(command + "\n")
            time.sleep(8)
            if token in self.serial.read_text(errors="replace"):
                return True
        return False

    def heard(self, letters):
        """The end of what came through the serial port, on one line."""
        return " ".join(self.serial.read_text(errors="replace").split())[-letters:]

    def picture(self, name):
        """Saves what the screen shows."""
        self.ask("screendump", filename=str(SHOTS / f"{name}.png"), format="png")
        time.sleep(1)

    def pull_the_plug(self):
        if self.process.poll() is None:
            with contextlib.suppress(OSError):
                self.ask("quit")
            try:
                self.process.wait(30)
            except subprocess.TimeoutExpired:
                self.process.terminate()
                self.process.wait(30)
        self.line.close()

    def shut_down(self):
        self.press("ctrl", "alt", "f4")
        time.sleep(2)
        self.type("sync; sudo systemctl poweroff -i\n")
        for _ in range(45):
            time.sleep(4)
            if self.process.poll() is not None:
                break
            with contextlib.suppress(OSError):
                self.press("ret")
        check("it turns itself off", self.process.poll() is not None)
        self.pull_the_plug()


def tables_are_sound():
    """Debian's own two partitions overlap, so only the added one has to stand clear of the others."""
    table = json.loads(subprocess.check_output(["sfdisk", "--json", STICK], stderr=subprocess.DEVNULL))["partitiontable"]
    *others, room = table["partitions"]
    is_clear = all(part["start"] + part["size"] <= room["start"] for part in others)
    fits = (room["start"] + room["size"]) * 512 <= STICK.stat().st_size
    return is_clear and fits and (table["label"] != "gpt" or "No problems found" in run("sgdisk", "-v", str(STICK))[1])


def seen_from(first_byte):
    """The stick as someone sees it who opens its first partition, which has directory trees of its own."""
    if not first_byte:
        return STICK
    view = WORK / "partition.view"
    view.unlink(missing_ok=True)
    with STICK.open("rb") as stick, view.open("wb") as copy:
        os.lseek(stick.fileno(), first_byte, os.SEEK_SET)
        while os.copy_file_range(stick.fileno(), copy.fileno(), GIB):
            pass
    return view


def lists_are_right(tree, first_byte=0):
    """Checks the start menus against the disc's own checksum lists, through one of its directory trees."""
    place = WORK / "disc"
    run("chmod", "-R", "u+w", str(place))
    shutil.rmtree(place, ignore_errors=True)
    place.mkdir()
    source = seen_from(first_byte)
    for name in ("boot/grub/grub.cfg", "isolinux/live.cfg", "md5sum.txt", "sha256sum.txt"):
        run("xorriso", "-read_fs", tree, "-indev", f"stdio:{source}", "-osirrox", "on", "-extract", f"/{name}", str(place / name))
    is_right = True
    for tool in ("md5sum", "sha256sum"):
        listing = place / f"{tool}.txt"
        if listing.exists():
            menus = ("./boot/grub/grub.cfg", "./isolinux/live.cfg")
            lines = "".join(line + "\n" for line in listing.read_text().splitlines() if line.endswith(menus))
            is_right &= (
                bool(lines) and subprocess.run([tool, "-c", "--quiet"], cwd=place, input=lines, text=True, check=False).returncode == 0
            )
    return is_right and " persisten" in (place / "boot/grub/grub.cfg").read_text()


def roomy_drive(image):
    return image.stat().st_size // GIB * GIB + 6 * GIB + 512 * 7


def firmware_name(is_uefi):
    return "UEFI with Secure Boot" if is_uefi else "old BIOS"


def starts(image, name, is_uefi):
    """Starts the stick once and says whether someone can work on it."""
    computer = Computer(is_uefi)
    works = computer.log_in()
    computer.picture(f"{image.stem}-{name}")
    computer.pull_the_plug()
    return works


def prove_keeping(image):
    for is_uefi in (True, False):
        word, kept, kind = f"bones{int(is_uefi)}x{int(time.time())}", f"kept{int(is_uefi)}", firmware_name(is_uefi)
        first = Computer(is_uefi)
        works = first.log_in() and first.says(f"echo {word} > {kept}; sync; cat {kept} | sudo tee /dev/ttyS0", word, 1)
        check(f"{image.name} starts on {kind}", works)
        if works:
            first.says("(mokutil --sb-state; echo done) 2>&1 | sudo tee /dev/ttyS0", "done", 1)
            if "ubuntu" in image.name:
                first.says("cat /run/casper-md5check.json | sudo tee /dev/ttyS0", '"result"', 15)
                check("Ubuntu's own check of the disc passes", '"result": "pass"' in first.heard(100_000), first.heard(300))
            print("  ", first.heard(200))
        first.picture(f"{image.stem}-first-{int(is_uefi)}")
        if is_uefi:
            first.shut_down()
        else:
            first.pull_the_plug()
        second = Computer(is_uefi)
        found = second.log_in() and second.says(f"cat {kept} | sudo tee /dev/ttyS0", word, 1)
        second.picture(f"{image.stem}-restarted-{int(is_uefi)}")
        second.press("ctrl", "alt", "f2")
        time.sleep(5)
        second.picture(f"{image.stem}-restarted-{int(is_uefi)}-desktop")
        check(f"and finds its file again after {'a restart' if is_uefi else 'the plug was pulled'} on {kind}", found)
        if is_uefi and not IS_QUICK:
            is_full = second.says(
                "(test -e fill || dd if=/dev/zero of=fill bs=1M; sync; df /; echo did fill) 2>&1 | sudo tee /dev/ttyS0", "did fill", 6
            )
            print("  ", second.heard(400))
            check("the room for files can be filled up", is_full and " 100% /" in second.heard(100_000))
            second.pull_the_plug()
            third = Computer(is_uefi)
            found = third.log_in() and third.says(f"(cat {kept}; df /; ls -l) 2>&1 | sudo tee /dev/ttyS0", word, 1)
            third.picture(f"{image.stem}-full")
            print("  ", third.heard(300))
            check("a stick without any room left still starts and has the file", found and " 100% /" in third.heard(100_000))
            third.says("rm fill; sync; echo emptied | sudo tee /dev/ttyS0", "emptied", 2)
            second = third
        second.shut_down()
    check("the stick is still sound", tables_are_sound())


def prove_plain(image, size):
    status, said = write(image, size, 0)
    check("without the option it is written", status == 0, said)
    check("and holds exactly the image", run("cmp", "-n", str(image.stat().st_size), str(image), str(STICK))[0] == 0)
    for is_uefi in (True, False):
        check(f"and starts on {firmware_name(is_uefi)}", starts(image, f"without-option-{int(is_uefi)}", is_uefi))


def prove_power_cuts(image, size):
    """The later cuts leave the whole image on the stick, so it starts. The first one leaves half of it."""
    half = image.stat().st_size // 2
    moments = [
        ("half-an-image", False, lambda event, rounds: rounds == 1 and event.get("bytes", 0) > half),
        ("half-the-room", True, lambda event, rounds: rounds == 2 and event.get("stage") == "Writing" and event.get("bytes", 0) > 0),
        ("before-the-table", True, lambda event, rounds: rounds == 2 and event.get("stage") == "Flushing"),
    ]
    for name, must_start, moment in moments:
        STICK.unlink(missing_ok=True)
        slowly = 40 * MIB if name == "half-the-room" else 0
        status, said = write(image, size, 4 * GIB, cut_when=moment, max_bytes_per_second=slowly)
        check(f"the power is cut: {name}", status < 0, said)
        print("  ", said.splitlines()[-1], run("sfdisk", "-l", str(STICK))[1].splitlines()[-1])
        works = starts(image, f"cut-{name}", True)
        if must_start:
            check("the stick got its whole image, so it starts", works)
        else:
            check("the stick got half its image, so it does not start", not works)
    status, said = write(image, size, 4 * GIB)
    check("and the same stick can be written again", status == 0 and tables_are_sound(), said)


def prove(image):
    size = roomy_drive(image)
    STICK.unlink(missing_ok=True)
    if not IS_QUICK:
        prove_plain(image, size)
    began = time.monotonic()
    status, said = write(image, size, 4 * GIB)
    check(f"{image.name} is written with room to keep files in {time.monotonic() - began:.0f}s", status == 0, said)
    if status:
        return
    check("its partition table is sound", tables_are_sound(), run("sfdisk", "-l", str(STICK))[1])
    views = [(tree, first_byte) for tree in ("nojoliet", "norock") for first_byte in (0, 64 * 512)]
    wrong = [view for view in views if not lists_are_right(*view)]
    (WORK / "partition.view").unlink(missing_ok=True)
    check("its checksum lists are right in every directory tree, from the whole drive and from its first partition", not wrong, wrong)
    prove_keeping(image)
    if not IS_QUICK:
        prove_power_cuts(image, size)


def prove_refusals(image):
    STICK.unlink(missing_ok=True)
    status, said = write(image, image.stat().st_size // GIB * GIB + 2 * GIB, 4 * GIB)
    check(
        "a drive without room is refused and stays as it was",
        status and "has room to keep at most" in said and not STICK.stat().st_blocks,
        said,
    )
    status, said = write(image, 64 * MIB, 4 * GIB)
    check("a tiny drive is refused and stays as it was", status and not STICK.stat().st_blocks, said)
    print("  ", said[:300])
    status, said = write(image, roomy_drive(image), 4 * GIB, cancel_when=lambda event, _: event.get("bytes", 0) > 200 * MIB)
    check("cancel stops the job", status and '"cancelled":true' in said, said)
    STICK.unlink()


def prove_all():
    SHOTS.mkdir(parents=True, exist_ok=True)
    for image in IMAGES:
        if "arch" in image.name:
            STICK.unlink(missing_ok=True)
            status, said = write(image, 8 * GIB, 4 * GIB)
            is_untouched = not STICK.stat().st_blocks
            check(
                "an image that cannot keep files is refused and the drive stays as it was",
                status and "cannot keep files" in said and is_untouched,
                said,
            )
            continue
        prove(image)
        prove_refusals(image)


signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
try:
    prove_all()
finally:
    for computer in computers:
        if computer.process.poll() is None:
            computer.process.terminate()
            computer.process.wait(60)
print(f"{sum(results)}/{len(results)} passed")
sys.exit(0 if all(results) else 1)
