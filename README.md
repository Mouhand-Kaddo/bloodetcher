<img src="assets/icon.svg" width="64" height="64" alt="">

# BloodEtcher

Writes operating system images to USB sticks and SD cards on Linux and Windows, several at once, and compares every one with the image afterwards. It has a window and a terminal command.

**[Website, with downloads and guides](https://mouhand-kaddo.github.io/bloodetcher/)**

<img src="docs/writing.png" width="720" alt="BloodEtcher writing one image to several drives">

**Writing erases the whole drive.** BloodEtcher will not let you pick system drives, and it asks before it writes. Still check the name and size of the drive yourself.

It is new. It is written in [Blood](https://blood-lang.org), a language that is still in pre-alpha, and AI agents wrote much of the code. It was tested mostly on fake and virtual drives, and on one model of real USB stick. Keep a backup of anything you cannot lose.

## Install

Get a file from the [releases](https://github.com/Mouhand-Kaddo/bloodetcher/releases). They are for 64-bit Intel and AMD computers.

| System | File | Then |
|---|---|---|
| Windows 10 and 11 | `-windows-x64-setup.exe` | start it |
| Windows, without installing | `-windows-x64.zip` | unpack it and start `bloodetcher.exe` |
| Debian 12, Ubuntu 22.04 and newer | `.deb` | `sudo apt install ./bloodetcher_*_amd64.deb` |
| Fedora 44, openSUSE Tumbleweed | `.rpm` | `sudo dnf install ./bloodetcher-*.x86_64.rpm`, or `sudo zypper install --allow-unsigned-rpm` with the same file |
| Other Linux | `.AppImage` | make it executable and start it |
| Other Linux, without FUSE | `.tar.gz` | unpack it and start `bin/bloodetcher` |

Prefer the `.deb` or `.rpm` where you can: they put the program where only an administrator can change it. The AppImage and the unpacked folder ask for your password too, but any program you run could replace them first.

On Windows, the files are not signed. Windows warns about an unknown publisher: choose *More info*, then *Run anyway*. The installer puts the program where only an administrator can change it. Before you unpack the zip, open its Properties, tick *Unblock* and choose *OK*, or Windows may warn about every file from it. Unpack it to a folder that other programs and people cannot write to. Windows asks for administrator rights each time you write, format or save a drive.

With [Scoop](https://scoop.sh) on Windows:

```powershell
scoop bucket add bloodetcher https://github.com/Mouhand-Kaddo/scoop-bloodetcher
scoop install bloodetcher
```

Scoop keeps programs in a folder that your other programs can change, so prefer the installer where you can.

From 0.1.1 on, [AppImageUpdate](https://github.com/AppImageCommunity/AppImageUpdate) of October 2025 or newer can update the AppImage, and downloads only the parts that changed.

To check that a file was built from this repository: `gh attestation verify FILE --repo Mouhand-Kaddo/bloodetcher`.

## What it does

- **Images:** `.img`, `.iso` and other raw images, plain or packed as gzip, xz, zstd, bzip2 or zip. They are unpacked while writing.
- **Windows:** a Windows install ISO becomes a working install stick with nothing to set. It starts computers with UEFI, also with Secure Boot on, and old BIOS computers when the ISO has files for them. A packed one is unpacked to your cache folder first, and one rebuilt without UDF works unless its file names were cut off. Unplug other USB drives before you install Windows: Windows Setup may follow a setup file (`autounattend.xml`) that it finds on one of them.
- **Windows on a stick:** the same ISO can become a stick that Windows runs from, without touching the disks of the computer. This is new and was tried only in virtual machines so far. It needs Windows 11 24H2, Windows Server 2025 or newer and a drive of 64 GB or more, best a fast one. The first start takes a long time, and if the power goes off while Windows sets itself up, you may have to write the stick again. Microsoft dropped its own version of this, Windows To Go, in 2020. If the computer only keeps restarting from the stick, turn it off, take the stick out and write it again. Of a drive over 2.2 TB, it uses only the first 2.2 TB.
- **Live Linux that remembers:** a live stick of Ubuntu 22.04 or Debian 12, or newer, can get room where it keeps your files and settings after a restart. Choose the size under More options, or with `--keep-files 8GB`. The word that turns this on is added to the start menu; the rest of the image stays as it is. BloodEtcher says so before it erases anything when an image cannot do this.
- **Options when you want them:** everything is automatic until you open More options. It shows only what fits the image, says what Automatic picks, and will not let you choose things that cannot work together.
- **Parallel:** the image is read and unpacked once, and each drive has its own writer. All drives are verified at the same time. A drive that fails does not hold up the others.
- **Drive test:** on request, every drive is filled with random data and read back before it is written or formatted. That finds bad blocks, and fake sticks with their real size, most of them within seconds.
- **Any way in:** drop an image on the window, choose it, paste it with Ctrl+V, or pick one of the newest from Downloads.
- **Careful:** system drives cannot be picked. The writer checks the drive's path, serial number and size again right before it writes, and refuses a drive that changed.
- **Least privilege:** the window runs as you. Only the writer asks for your password, or on Windows for administrator rights.

## Limits

- Leave memory cards in their reader while BloodEtcher works. It checks for a swapped card before every write and stops, but some readers and Linux kernels before 5.15 do not report a swap. On Windows, a card swapped in the moment that Windows starts to format as NTFS or UDF can still be erased.
- No macOS, and no Linux or Windows on ARM.
- On Linux, the window needs a working Vulkan driver. The terminal command does not.
- Drives cannot be formatted as ReFS.
- An ext4 drive made on Windows belongs to user 1000, the first user on most Linux computers.
- Windows adds a folder of its own to a Debian live stick once it is made, so Debian's *verify checksums* start entry may report `efi.img`.
- Windows sticks started in virtual machines, with old BIOS and with UEFI and Secure Boot; one of them was a real USB stick. No physical computer was tried.
- Live Linux sticks that keep files started in virtual machines, with old BIOS and with UEFI and Secure Boot: Debian 12 and 13 without a desktop, and Ubuntu Desktop 22.04, 24.04 and 26.04. No physical computer was tried.
- If the power goes off while a drive is being written, write it again. It may show a start menu and still not start.
- The Windows version was tried on one computer with Windows 11, with virtual disks and a real USB stick. Not tried there: Windows 10, accounts without administrator rights, and starting a computer from a stick it made.

BloodEtcher is not connected to balena or balenaEtcher.

## Build it, and try it without a USB stick

```sh
tools/setup      # Blood 0.0.28 and wgpu-native, both checksum-verified
tools/build
tools/practice   # files in practice/ stand in for drives
```

You need Clang 19 or newer, a Vulkan driver, `lsblk`, `pkexec`, `udisksctl`, and the development packages for Wayland, XCB, xkbcommon, FreeType, HarfBuzz and Fontconfig. `zenity` or `kdialog` gives you the file picker; `xz` unpacks the few xz files that need more than the built-in decoder.

## Use it on real drives

```sh
dist/bin/bloodetcher                 # or: dist/bin/bloodetcher ~/Downloads/some.iso
sudo tools/install                   # optional: adds it to /usr and your app launcher
```

## On Windows

You need Windows 10 or 11 on x86-64, PowerShell 7, Blood 0.0.28 and Clang 19 or newer. Nothing else has to be installed to run the result.

```powershell
tools/build.ps1       # makes dist/windows, a folder that runs from anywhere
tools/practice.ps1    # files in practice/ stand in for drives
tools/check.ps1       # lints, rules and tests, in a normal terminal
tools/test-disks.ps1  # the real writer on virtual disks, in an administrator terminal
tools/test-install-stick.ps1 ISO  # a real Windows ISO on a virtual disk, compared file by file; -Options and -Packed test more
tools/test-run-from-stick.ps1 ISO  # the same for a stick that Windows runs from; -Apply also unpacks Windows onto it
```

`bloodetcher.exe` opens the window. `bloodetcher.com` is the same program for terminals, and typing `bloodetcher` finds it. Drives are named `\\.\PhysicalDrive2` or by letter, such as `E:`. Everything works as on Linux. FAT32, exFAT and ext4 are made by BloodEtcher, NTFS and UDF by Windows itself.

## In the terminal

<img src="docs/terminal.png" width="720" alt="BloodEtcher writing one image to three drives in a terminal">

```sh
bloodetcher write                                # one screen from choosing to done
bloodetcher drives --json                        # everything also speaks JSON, for scripts and agents
bloodetcher inspect some.iso --checksums         # MD5, SHA-1, SHA-256 and SHA-512, in one read
bloodetcher plan some.iso --to /dev/sdX          # shows what would be erased, and a plan id
bloodetcher write some.iso --to /dev/sdX --plan ID
bloodetcher format --to /dev/sdX                 # plans to format a drive; add --plan ID to do it
bloodetcher save stick.img --from /dev/sdX       # plans to copy a drive into a file
```

`write`, `format` and `save` only run with the id of a plan that still matches the image and the drives. There is no force option. Agents can read [skills/bloodetcher/SKILL.md](skills/bloodetcher/SKILL.md) or run `bloodetcher guide`.

## How it fits together

| Folder | Does |
|---|---|
| `etch` | Types shared by every package, and the messages between window and writer |
| `drives` | Lists drives, decides which are unsafe, unmounts and ejects |
| `winstick` | Recognises Windows ISOs and builds the install stick: partitions, start code for old BIOS, FAT32, split `install.wim` |
| `firststart` | Writes the script that unpacks Windows onto the stick it started from |
| `setupanswers` | Writes the answer file that lets Windows Setup skip its checks and questions |
| `windisc` | Makes small Windows and live Linux images for tests |
| `ntfs` | Plans an NTFS volume with its files, down to the last byte |
| `blank` | Plans empty drives: partition table, FAT32 and exFAT, and what the tools for other file systems are asked |
| `ext4` | Makes empty ext4 file systems, for drives and for the room where live Linux keeps files |
| `livestick` | Recognises live Ubuntu and Debian images and plans the room where they keep files |
| `source` | Recognises and unpacks images |
| `engine` | Writes, formats, saves and verifies in parallel; also the privileged writer process |
| `command` | The terminal commands |
| `win` | What only Windows can do: raw disks, locks, UAC, formatting as NTFS and UDF, and the file pickers |
| `app` | The window |
| `site` | The [website](https://mouhand-kaddo.github.io/bloodetcher/): a program that writes its pages |

## Tests

```sh
tools/check                # every lint, rule and test; the commit hook and CI run it too
tools/test                 # only the tests, in parallel, on this machine
tools/test-boat            # the same, one boat.dev sandbox per package
tools/test-block-devices   # the real writer as root, on fake SCSI disks in a sandbox
tools/test-windows-stick URL   # builds sticks from a real Windows ISO in a sandbox
tools/test-live-linux URL      # starts a live stick in QEMU twice and looks for a file it kept
tools/benchmark            # speed against Caligula and balena CLI, in a sandbox
```

## Releases

`packaging/build` makes the Linux files in `dist/release` with Docker, on Ubuntu 22.04. `packaging/test/run dist/release debian:13 deb appimage tarball` installs, uses and removes them, inside a sandbox. `packaging/version` prints the version number; `packaging/version 1.2.3` sets it and gives the unreleased changes in `CHANGELOG.md` that heading. `packaging/windows/build.ps1` makes the Windows files on Windows, with Inno Setup. Pushing the tag `v` plus the version number makes both and puts them into a draft release. Starting the `release` workflow by hand builds the files without a release.

## Website

`tools/build-site` writes the pages into `dist/site`, with downloads of the version that `packaging/version` prints. `tools/site-pictures` draws the pictures again after the window has changed; it needs `tools/build`, ImageMagick and `rsvg-convert`. `tools/site-terminal-picture` does the same for the terminal, with files as drives in a hidden desktop; it also needs sway, foot, grim and wtype. The `site` workflow publishes the pages when they change on `master` and when a release is published. It stops if a download is not there yet.

## Licence

[MIT](LICENSE). What the released files contain from others is listed in [THIRD_PARTY.md](THIRD_PARTY.md).
