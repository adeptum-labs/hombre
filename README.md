<p align="center">
  <img src="docs/logo.png" alt="Hombre OS" width="480">
</p>

Hombre is an operating system for x86-64 PCs that is compatible with AmigaOS
and MorphOS. It aims to run classic Amiga 680x0 applications alongside native
software, on modern hardware and in virtual machines.

![The Hombre Workbench with drawers open and Clock running](docs/workbench.png)

## Features

- Runs unmodified Amiga 68000, 68020 and 68040 programs, floating point
  included, through a built-in 68k to x86-64 translator.
- Native AmigaOS libraries and devices written in C++. No Kickstart ROM
  needed.
- A Workbench desktop with file operations and the 3.1 Preferences editors.
- HombreShell, which runs the 3.1 `C:` commands and AmigaDOS scripts.
- ADF and DMS floppy images, and writable Amiga hard disk partitions on
  virtio, SATA (AHCI or IDE mode), parallel ATA and NVMe.
- PAL, NTSC and widescreen modes up to 3840x2160, in 8, 16 and 24-bit.
- A first part of an ECS chipset, for programs that drive the copper,
  bitplanes, blitter, CIAs and Paula themselves.
- A System screen on F12 to stop a hung program, swap floppies, set the
  sound volume or set up the network.
- Wired networking with DHCP, and a built-in `bsdsocket.library`, so Amiga
  programs use TCP, UDP and host names with no stack to install. AmiSSL and
  the AWeb browser work over http and https. Raw sockets, IPv6 and reverse
  lookups are not there.
- WiFi with open and WPA2-Personal networks, joined from the Network tab of
  the System screen, on the Intel 4965AGN card (2.4 GHz) and on the Intel
  Wi-Fi 6 AX200 (2.4 and 5 GHz, at 802.11a/g rates and below; not yet tried
  on a real card).
- Resource tracking: a program that is killed gives back its windows, files
  and memory.
- Boots from a USB stick or CD on UEFI or legacy BIOS PCs, offers the
  Amiga disks on that medium in the monitor, and installs itself to a hard
  disk from the boot loader.
- Reads and writes USB sticks (xHCI and EHCI), lets you browse FAT sticks
  from the monitor, also when plugged in later, and restarts itself from the
  monitor with a disk kept in DF0:.
- A 64-bit kernel with UEFI boot and preemptive multitasking, with as many
  tasks and processes as memory allows.
- Multi-core: Amiga tasks run side by side on all of the machine's processor
  cores, while `Forbid`, `Disable` and the AmigaOS locks still exclude other
  tasks.

## Quick start

Requirements:

- clang 14 or newer, g++ 12 or newer and GNU make
- GNU binutils with the i386pep target, and `binutils-m68k-linux-gnu`
- mtools and sgdisk
- QEMU with KVM, and OVMF installed at `/usr/share/OVMF`
- the Wuffs submodule, fetched with `git submodule update --init`

Build and boot a Workbench disk:

```sh
make
make run DISK="path/to/Workbench.dms"
```

`DISK=` is the floppy in DF0:, a DMS archive or a raw ADF image. `DISK1=`,
`DISK2=` and `DISK3=` put disks in DF1: to DF3:. Without `DISK=`, Hombre
boots a generated test disk.

Hombre ships no AmigaOS files. Use your own, legally owned AmigaOS disks.

Hombre runs the disk's `S:Startup-Sequence`. On the Workbench 3.1 disk it
ends with `LoadWB`, so you land on the Workbench. Press Ctrl+D while Hombre
boots to stop the script and get the shell prompt instead.

Add a hard disk image with `HDF=`. `mkhdf` makes one, here a 128 MB disk
whose bootable DH0: holds a copy of the floppy:

```sh
make build/tools/mkhdf
build/tools/mkhdf --size 128 dh0.hdf "path/to/Workbench.dms"
make run HDF=dh0.hdf
```

Hombre writes to the image, so a file you save is there after the next
boot.

`make test` runs the host unit tests and `make check` the headless boot
checks.
[Getting started](https://github.com/adeptum-labs/hombre/wiki/Getting-Started)
has the other options of `make run`, and the
[Developer notes](https://github.com/adeptum-labs/hombre/wiki/Developer-Notes)
the other checks.

## Documentation

The wiki has the full story:

- **[Feature tour](https://github.com/adeptum-labs/hombre/wiki/Feature-Tour)**:
  the Workbench, Amiga programs, Preferences, the shell and disks, with
  screenshots.
- **[Getting started](https://github.com/adeptum-labs/hombre/wiki/Getting-Started)**:
  requirements, building, and booting your Workbench disks.
- **[Installation](https://github.com/adeptum-labs/hombre/wiki/Installation)**:
  making a USB stick or CD, putting Amiga disks on it, and installing to a
  hard disk, with screenshots.
- **[HombreShell](https://github.com/adeptum-labs/hombre/wiki/HombreShell)**:
  builtins, commands and keys.
- **[System screen](https://github.com/adeptum-labs/hombre/wiki/System-Monitor)**:
  what F12 shows and does, with screenshots.
- **[Networking](https://github.com/adeptum-labs/hombre/wiki/Networking)**:
  getting online, and what Amiga programs can use.
- **[Compatibility and status](https://github.com/adeptum-labs/hombre/wiki/Compatibility-and-Status)**:
  what runs today and what comes next.
- **[Library coverage](https://github.com/adeptum-labs/hombre/wiki/Library-Coverage)**:
  how much of each AmigaOS 3.9 library Hombre implements.
- **[Supported hardware](https://github.com/adeptum-labs/hombre/wiki/Supported-Hardware)**:
  the processor, firmware, display, input and disks Hombre needs.
- **[How it works](https://github.com/adeptum-labs/hombre/wiki/How-It-Works)**:
  the design, explained with diagrams.
- **[The Amiga hardware](https://github.com/adeptum-labs/hombre/wiki/Amiga-Hardware)**:
  the chips Amiga programs find, register by register, with diagrams.
- **[Performance](https://github.com/adeptum-labs/hombre/wiki/Performance)**:
  SysInfo's speed test on Hombre, and how to read it.
- **[The kernel](https://github.com/adeptum-labs/hombre/wiki/Kernel)**:
  the boot, memory and faults, with diagrams.
- **[Resource tracking](https://github.com/adeptum-labs/hombre/wiki/Resource-Tracking)**:
  what Hombre gives back when a program ends or is killed.
- **[Developer notes](https://github.com/adeptum-labs/hombre/wiki/Developer-Notes)**:
  make targets, tests, boot checks and the probe script.

## License

Hombre is free software under the GNU General Public License, version 3 or
later. See `LICENSE`.

Hombre decodes PNG and JPEG pictures with
[Wuffs](https://github.com/google/wuffs), kept as a git submodule in
`third_party/wuffs`. Wuffs is licensed under the Apache License 2.0 or the
MIT license (`Apache-2.0 OR MIT`); see the `LICENSE`, `LICENSE-APACHE` and
`LICENSE-MIT` files there.

Hombre reads LHA archives with the decoders of
[lhasa](https://github.com/fragglet/lhasa) 0.6.0, copied unmodified into
`third_party/lhasa`. lhasa is licensed under the ISC license, "Copyright (c)
2011-2025, Simon Howard"; see `third_party/lhasa/COPYING.md`.

Hombre ships Intel's WiFi firmware unmodified, under Intel's licence, from
`firmware/intel` in the source (see
`firmware/intel/LICENCE.iwlwifi_firmware`); the boot images carry it in
`firmware`.

Parts of the Intel 4965 driver are ported from OpenBSD's `iwn` (ISC,
Damien Bergamini), and the AES code from OpenBSD (MIT, Thomas Pornin).

The firmware for the Intel Wi-Fi 6 AX200 ships the same way. The driver for
that card is ported from OpenBSD's `iwx` (ISC, and Intel's BSD-3-Clause);
`third_party/openbsd/NOTICE.iwx` holds its notices, and the boot images carry
that file in `firmware` too.
