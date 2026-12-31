"""Installs one release file, uses it as a normal user and removes it again. Runs as root inside a throwaway container."""

import hashlib
import json
import os
import pathlib
import pwd
import re
import select
import shutil
import signal
import subprocess
import sys
import time

RELEASE = pathlib.Path("/release")
USER = pwd.getpwnam("ada")
HOME = pathlib.Path(USER.pw_dir)
PASSWORD = "correct horse"
IMAGE_BYTES = 40 * 1024 * 1024 + 512
FOUND_IN_SYSTEM = ("bloodetcher", "BloodEtcher")
results = []


def check(name, passed, detail=""):
    print(("PASS " if passed else "FAIL ") + name, "" if passed else f"\n     {detail}", flush=True)
    results.append(bool(passed))


def as_root(*argv, **options):
    return subprocess.run([str(word) for word in argv], capture_output=True, text=True, **options)


def user_environment(**more):
    return {
        "HOME": str(HOME),
        "USER": "ada",
        "LOGNAME": "ada",
        "PATH": "/usr/local/bin:/usr/bin:/bin",
        "LANG": "C.UTF-8",
        "TERM": "xterm",
    } | more


def as_user(argv, **more):
    options = {"user": USER.pw_uid, "group": USER.pw_gid, "extra_groups": [], "cwd": HOME, "env": user_environment(**more)}
    return subprocess.run([str(word) for word in argv], capture_output=True, text=True, timeout=120, **options)


def release_file(pattern):
    return next(RELEASE.glob(pattern))


def copy_home(source):
    target = HOME / source.name
    shutil.copy(source, target)
    os.chown(target, USER.pw_uid, USER.pw_gid)
    return target


def first(program_names):
    return next(name for name in program_names if shutil.which(name))


def install_deb():
    done = as_root("apt-get", "install", "-y", release_file("*.deb"), env=os.environ | {"DEBIAN_FRONTEND": "noninteractive"})
    return done, ["/usr/bin/bloodetcher"], lambda: as_root("apt-get", "purge", "-y", "bloodetcher")


def install_rpm():
    if shutil.which("zypper"):
        done = as_root("zypper", "--non-interactive", "install", "--allow-unsigned-rpm", release_file("*.rpm"))
        return done, ["/usr/bin/bloodetcher"], lambda: as_root("zypper", "--non-interactive", "remove", "bloodetcher")
    done = as_root("dnf", "install", "-y", release_file("*.rpm"))
    return done, ["/usr/bin/bloodetcher"], lambda: as_root("dnf", "remove", "-y", "bloodetcher")


def install_aur():
    folder = HOME / "aur"
    shutil.copytree(RELEASE / "aur", folder)
    shutil.copy(release_file("*.tar.gz"), folder)
    as_root("chown", "-R", "ada:ada", folder)
    wanted = as_user(["bash", "-c", "cd ~/aur && makepkg --printsrcinfo"]).stdout
    check("the .SRCINFO matches the PKGBUILD", wanted.strip() == (folder / ".SRCINFO").read_text().strip(), wanted)
    needed = [line.split(" = ")[1] for line in wanted.splitlines() if line.startswith("\tdepends")]
    as_root("pacman", "-S", "--noconfirm", "--needed", "--asdeps", *needed, "vulkan-swrast")
    built = as_user(["bash", "-c", "cd ~/aur && makepkg"])
    check("makepkg builds the package", built.returncode == 0, built.stderr[-1500:])
    done = as_root("pacman", "-U", "--noconfirm", next(folder.glob("*.pkg.tar.zst")))
    return done, ["/usr/bin/bloodetcher"], lambda: as_root("pacman", "-R", "--noconfirm", "bloodetcher-bin")


def install_libraries():
    names = {
        "apt-get": [
            "libwayland-client0",
            "libxkbcommon0",
            "libxcb1",
            "libharfbuzz0b",
            "libfontconfig1",
            "libfreetype6",
            "mesa-vulkan-drivers",
            "fonts-dejavu-core",
            "pkexec",
        ],
        "dnf": [
            "libwayland-client",
            "libxkbcommon",
            "libxcb",
            "harfbuzz",
            "fontconfig",
            "freetype",
            "mesa-vulkan-drivers",
            "dejavu-sans-fonts",
            "polkit",
        ],
        "zypper": [
            "libwayland-client0",
            "libxkbcommon0",
            "libxcb1",
            "libharfbuzz0",
            "fontconfig",
            "libfreetype6",
            "libvulkan_lvp",
            "dejavu-fonts",
            "polkit",
            "pkexec",
        ],
        "pacman": ["wayland", "libxkbcommon", "libxcb", "harfbuzz", "fontconfig", "freetype2", "vulkan-swrast", "ttf-dejavu", "polkit"],
    }
    manager = first(names)
    words = {
        "apt-get": ["install", "-y"],
        "dnf": ["install", "-y"],
        "zypper": ["--non-interactive", "install"],
        "pacman": ["-S", "--noconfirm"],
    }
    if manager == "apt-get" and as_root("apt-cache", "show", "pkexec").returncode != 0:
        names[manager][-1] = "policykit-1"
    done = as_root(manager, *words[manager], *names[manager])
    if done.returncode != 0:
        sys.exit(done.stderr[-1500:])


def install_appimage():
    install_libraries()
    file = copy_home(release_file("*.AppImage"))
    file.chmod(0o755)
    return as_root("true"), [str(file)], lambda: (file.unlink(), as_root("true"))[1]


def install_tarball():
    install_libraries()
    file = copy_home(release_file("*.tar.gz"))
    done = as_user(["tar", "xzf", file])
    folder = HOME / file.name.removesuffix(".tar.gz")
    return done, [str(folder / "bin" / "bloodetcher")], lambda: (shutil.rmtree(folder), file.unlink(), as_root("true"))[2]


def start_polkit():
    """A desktop has polkit running already. Here it was just installed into a running system."""
    as_root("systemctl", "daemon-reload")
    as_root("systemctl", "reload", "dbus")
    as_root("systemctl", "restart", "polkit")
    as_root("systemctl", "start", "polkit-agent-helper.socket")


def leftovers():
    found = []
    for top in ("/usr", "/etc", "/var/lib", "/opt"):
        for folder, folders, files in os.walk(top):
            found += [f"{folder}/{name}" for name in folders + files if name.startswith(FOUND_IN_SYSTEM)]
    known = re.compile(r"/var/lib/(dpkg|dnf|rpm|pacman|apt)|/usr/lib/sysimage")
    return [path for path in found if not known.match(path)]


def disk():
    listing = json.loads(as_root("lsblk", "--json", "--bytes", "--nodeps", "--output", "PATH,SIZE,SERIAL,MODEL").stdout)
    return next(found for found in listing["blockdevices"] if (found["model"] or "").strip() == "scsi_debug")


def start_as_user(argv, terminal, stdout, with_agent):
    """Starts argv on a terminal of its own; with_agent lets a password agent register for it before it runs."""
    child = os.fork()
    if child == 0:
        os.setsid()
        inside = os.open(os.ttyname(terminal), os.O_RDWR)
        for number, target in ((inside, 0), (stdout, 1), (inside, 2)):
            os.dup2(number, target)
        os.initgroups("ada", USER.pw_gid)
        os.setgid(USER.pw_gid)
        os.setuid(USER.pw_uid)
        os.chdir(HOME)
        if with_agent:
            os.kill(os.getpid(), signal.SIGSTOP)
        os.execve(argv[0], argv, user_environment())
    if with_agent:
        os.waitpid(child, os.WUNTRACED)
    return child


def write_with_password(argv, elevate):
    """Runs a write as the user and types the password where it is asked for. Returns the exit code and what was printed."""
    outside, inside = os.openpty()
    os.fchown(inside, USER.pw_uid, USER.pw_gid)
    heard_from, said_to = os.pipe()
    uses_agent = elevate == "pkexec"
    child = start_as_user(argv, inside, said_to, uses_agent)
    os.close(said_to)
    agent = agent_outside = None
    if uses_agent:
        agent_outside, agent_inside = os.openpty()
        os.fchown(agent_inside, USER.pw_uid, USER.pw_gid)
        told, tell = os.pipe()
        agent = os.fork()
        if agent == 0:
            os.setsid()
            os.dup2(os.open(os.ttyname(agent_inside), os.O_RDWR), 0)
            os.initgroups("ada", USER.pw_gid)
            os.setgid(USER.pw_gid)
            os.setuid(USER.pw_uid)
            os.set_inheritable(tell, True)
            os.execve("/usr/bin/pkttyagent", ["pkttyagent", "--process", str(child), "--notify-fd", str(tell)], user_environment())
        os.close(tell)
        select.select([told], [], [], 15)
        os.kill(child, signal.SIGCONT)
    asked, output, terminal_text = 0, b"", b""
    deadline = time.monotonic() + 45
    sources = [heard_from, outside] + ([agent_outside] if uses_agent else [])
    while heard_from in sources and time.monotonic() < deadline:
        for source in select.select(sources, [], [], 1)[0]:
            try:
                piece = os.read(source, 65536)
            except OSError:
                piece = b""
            if not piece:
                sources.remove(source)
            elif source == heard_from:
                output += piece
            else:
                terminal_text += piece
                if re.search(rb"(?i)password[^\n]*: ?$", terminal_text) and asked < 2:
                    asked += 1
                    terminal_text += b"\n"
                    time.sleep(1)
                    os.write(source, PASSWORD.encode() + b"\n")
    if agent:
        os.kill(agent, signal.SIGKILL)
        os.waitpid(agent, 0)
    if heard_from in sources:
        os.kill(child, signal.SIGKILL)
    _, status = os.waitpid(child, 0)
    return os.waitstatus_to_exitcode(status), asked, output.decode(), terminal_text.decode(errors="replace")


def written_digest(path):
    as_root("blockdev", "--flushbufs", path)
    with open(path, "rb") as drive:
        return hashlib.sha256(drive.read(IMAGE_BYTES)).hexdigest()


def write(program, elevate):
    drive = disk()
    image = HOME / f"{elevate}.img"
    image.write_bytes(os.urandom(IMAGE_BYTES - 2) + b"\x55\xaa")
    os.chown(image, USER.pw_uid, USER.pw_gid)
    planned = as_user([*program, "plan", image, "--to", drive["path"], "--no-eject", "--json"])
    try:
        plan = json.loads(planned.stdout.splitlines()[-1])
        plan_id = plan.get("plan_id") or plan["plan"]["id"]
    except (IndexError, KeyError, ValueError):
        check(f"a plan for {elevate}", False, planned.stdout + planned.stderr)
        return
    argv = [*program, "write", str(image), "--to", drive["path"], "--no-eject", "--plan", plan_id, "--elevate", elevate, "--json"]
    status, asked, output, terminal_text = write_with_password(argv, elevate)
    right = written_digest(drive["path"]) == hashlib.sha256(image.read_bytes()).hexdigest()
    detail = f"exit {status}, asked {asked} times\n{output[-1200:]}\n{terminal_text[-1200:]}"
    check(f"a normal user writes a drive through {elevate}, with a password", status == 0 and asked == 1 and right, detail)
    image.unlink()


def open_window(program):
    drawn = as_user([*program, "--headless-render", "picked", HOME / "drawn.png"])
    check("the window is drawn without a screen", drawn.returncode == 0 and (HOME / "drawn.png").exists(), drawn.stderr)
    screen = subprocess.Popen(["Xvfb", ":7", "-screen", "0", "1280x800x24"], stderr=subprocess.DEVNULL)
    time.sleep(2)
    options = {"user": USER.pw_uid, "group": USER.pw_gid, "extra_groups": [], "cwd": HOME, "env": user_environment(DISPLAY=":7")}
    window = subprocess.Popen(program, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, **options)
    tree = ""
    for _ in range(30):
        time.sleep(0.5)
        tree = as_root("xwininfo", "-root", "-tree", env=os.environ | {"DISPLAY": ":7"}).stdout
        if '"BloodEtcher"' in tree:
            break
    time.sleep(3)
    as_user(["import", "-window", "root", HOME / "window.png"], DISPLAY=":7")
    check("the window opens on a screen and stays open", '"BloodEtcher"' in tree and window.poll() is None, tree)
    window.terminate()
    print("    ", window.communicate(timeout=10)[0][-600:].strip())
    screen.kill()


WAYS = {"deb": install_deb, "rpm": install_rpm, "aur": install_aur, "appimage": install_appimage, "tarball": install_tarball}
way = sys.argv[1]
is_in_system = way in ("deb", "rpm", "aur")
as_root("systemctl", "is-system-running", "--wait", timeout=60)
done, program, uninstall = WAYS[way]()
check("it installs", done.returncode == 0, (done.stdout + done.stderr)[-2500:])
start_polkit()
version = as_user([*program, "--version"])
check(f"it starts: {version.stdout.strip()}", version.returncode == 0, version.stderr)
if is_in_system:
    page = as_user(["man", "--pager=cat", "bloodetcher"], MANWIDTH="200")
    check(
        "the man page opens", "erases the whole drive" in re.sub(r".\x08|\x1b\[[0-9;]*m", "", page.stdout), page.stdout[:900] + page.stderr
    )
    entry = as_root("desktop-file-validate", "/usr/share/applications/bloodetcher.desktop")
    check("the launcher entry is valid", entry.returncode == 0, entry.stdout)
    actions = as_user(["pkaction", "--action-id", "org.bloodetcher.write", "--verbose"])
    check("polkit knows the action", "auth_admin" in actions.stdout, actions.stderr)
open_window(program)
write(program, "sudo")
write(program, "pkexec")
mounts = pathlib.Path("/proc/mounts").read_text()
check("nothing stays mounted", ".mount_" not in mounts, mounts)
removed = uninstall()
check("it uninstalls", removed.returncode == 0, removed.stderr)
check("nothing is left behind", not leftovers(), leftovers())
sys.exit(0 if all(results) else 1)
