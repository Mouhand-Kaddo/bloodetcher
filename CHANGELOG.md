# Changelog

## 0.1.1

- Live sticks of Ubuntu 22.04 or Debian 12, or newer, can get room where the system keeps your files and settings after a restart: choose the size under More options, or use `--keep-files 8GB`. The image has to be an `.iso` that is not packed. Other images are refused before anything is erased. It was tried only in virtual machines, with Debian 12.15 and 13.8 (standard) and Ubuntu Desktop 22.04.5, 24.04.5 and 26.04.1, with Secure Boot and with old BIOS: all kept a file after a restart and after the plug was pulled. Not tried: physical computers, real USB drives, Debian with a desktop, other kinds of Ubuntu such as Kubuntu, and more room than 4 GB.
- Makes sticks that Windows runs from, without installing it, from ISOs of Windows 11 24H2, Windows Server 2025 or newer. It was tried only in virtual machines, with evaluation ISOs of Windows 11 Enterprise LTSC and Windows Server 2025: to the desktop, through a restart, and with power cuts during the first start. With old BIOS it was tried only as far as the first questions Windows asks. Not tried: physical computers, real USB drives, ordinary Windows 11 Home and Pro ISOs, activation, Windows updates, sleep, and moving the stick between computers.
- The window is light or dark as the computer is set, and follows a change while it is open. It stays dark when the computer does not say.
- The AppImage can be updated with AppImageUpdate and similar tools, which download only the parts that changed. This starts with this version: the AppImage of 0.1.0 does not know where to look for updates, so download this one by hand.
- On Windows, a drive with a read-only partition, such as an Ubuntu stick, can be written and formatted again. Version 0.1.0 said that the drive stopped accepting data. The drive is fine.
- The Linux program loads its bundled library only from its own folder. Version 0.1.0 also looked in `/usr/local/lib`.
- Makes ext4 by itself, so that formatting as ext4 and room to keep files work on Windows too, and Linux no longer needs e2fsprogs.

## 0.1.0

The first release. Blood, the language it is written in, is in pre-alpha. Expect rough edges, and keep a backup of what matters.

- Writes raw images and ISOs to one or more USB sticks and SD cards at once, and compares every drive with the image afterwards. Images may be packed as gzip, xz, zstd, bzip2 or zip.
- Makes Windows install sticks from Windows ISOs, for UEFI and old BIOS computers.
- Tests drives for bad blocks and false sizes when asked.
- Empties drives, and saves whole drives to files.
- Has a window and a terminal command, which also speaks JSON.
- Refuses system drives, and checks path, serial number and size again right before it writes.
- Windows 10 and 11 on x86-64: an installer and a `.zip`. They are not signed, so Windows warns about an unknown publisher. Windows asks for administrator rights for every write, format and save. Formatting as ext4 or ReFS is not offered there. It was tried on Windows 11 only, not on Windows 10 or with a standard account, and no computer was started from a stick made on Windows.
- Linux packages for x86-64: `.deb`, `.rpm`, AppImage and `.tar.gz`. They need glibc 2.35 or newer.
