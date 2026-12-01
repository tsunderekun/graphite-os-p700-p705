[RU](README.md) | [**English**](README.en.md)

# graphite shell — a Linux shell for the LG Optimus L7

Graphite shell is a full-screen Xlib interface for the LG Optimus L7 running Linux. The idea is to give an old phone a small, practical job: play music, browse files and notes, and see how much interface fits into a 480×800 display and 512 MB of RAM.

Version **0.2.1** is built and tested on the P705 (`u0`) and installed from a
recovery ZIP. [Install](docs/en/release.md) ·
[Rollback](docs/en/rollback.md) · [Releases](../../releases).

## Screenshots

| | | |
|---|---|---|
| ![Home](docs/assets/r-home.png) | ![Shade](docs/assets/r-shade.png) | ![Apps](docs/assets/r-apps.png) |
| ![Settings](docs/assets/r-settings.png) | ![Sound](docs/assets/r-sound.png) | ![Files](docs/assets/r-files.png) |
| ![Notes](docs/assets/r-notes.png) | ![Player](docs/assets/r-player.png) | ![Terminal](docs/assets/r-terminal.png) |
| ![Lock](docs/assets/r-lock.png) | ![Power](docs/assets/r-power.png) | ![Keyboard](docs/assets/r-keyboard.png) |

## What is in 0.2.1

- HTTPS verifies certificates again: the public CAs are in the image, and
  notes, pins and reader position can be saved — `~/.config` belongs to the
  user.
- Unlocking clears the Power panel, menu, tasks and shade and returns to the
  app that was on screen; nothing opens over the Power panel, and its Cancel
  returns to the app.
- PIN fail-closed: a damaged PIN store shows "access closed" and keys, taps and
  swipes cannot bypass it.
- The installer checks the manifest SHA-256 and `gzip -t`, writes as a stream
  and reads back exactly, without a 2.8 GB copy in `/tmp`.

## What was in 0.1.0

- Install and rollback from a single ZIP; the installer checks model, sizes
  and SHA-256 and reads p9/p20 back.
- Wi-Fi from the UI (WPA2, DHCP) with a reconnect supervisor.
- The lock screen owns Menu/Home/shade, unlocks by swipe or PIN, and volume
  still works while locked.
- 3-pole and 4-pole jacks are distinguished (headphones vs headset).
- The SSH switch is written to the runlevel and survives a reboot.
- The clock is restored from `/etc/last-time`, then chrony (the P705 has no
  working RTC).

## Older screens

![Music library](docs/assets/w-library.png)
*The library for the MPD player.*

![Dillo browser](docs/assets/w-dillo.png)
*Dillo running in an external window hosted by the shell. It won't make this phone a powerhouse for browsing, though.*

## Hardware

- LG Optimus L7 P700/P705, Qualcomm MSM7227A.
- The test unit is a **P705** (`u0`); its stock `p14` carries a P700-compatible SlimKat, so `build.prop` may report P700.
- 480×800 display, 16-bit RGB565.
- 512 MB RAM and 4 GB eMMC.
- Alpine Linux / postmarketOS on the archived downstream 3.4 kernel.

The P705 is close to the P700, but differs in its NFC configuration. A component being listed in the hardware specs does not mean it is supported by the system.

## What works

At the center is a full-screen Xlib shell, with no window manager. Alongside home, player, library, queue, settings, apps, files, notes, terminal and browser, it has a task screen (two external-app slots; long-press Home opens it), a notification shade, PIN lock, a reader for TXT/FB2/FB2.zip/EPUB 2/3, a PNG/JPEG viewer, and clock and timer screens. Wide photos are displayed in landscape in the viewer. Files can be opened from Files in the matching reader or image viewer.

Touch, physical keys and basic gestures work. Wi-Fi, audio and headphones, the SD card, battery indication and screenshots have worked on the tested setup. Results depend on the image and the individual phone; a host preview is no substitute for testing on the device.

## What does not (yet)

Telephony (SIM and calls), camera, video, GPU acceleration, Bluetooth and GPS are not implemented. Suspend is not used; a safe suspend mode has not been verified. Background work by external apps is limited. The PIN is an access barrier, not encryption. The shade shows up to three cards and `+N`, but does not keep persistent history. The viewer and clock/timer have passed host tests but have not yet been run on the phone.

## Installation

The release installs from a recovery ZIP: copy `graphite-p705-0.2.1.zip` to
the microSD, CWM → install zip, reboot. The installer saves the current boot,
checks sizes and SHA-256 and reads both partitions back. On first boot set up
Wi-Fi, then open Access, change the temporary password and enable Dropbear.

Details: [EN](docs/en/release.md) · [RU](docs/ru/release.md).
Rollback: [EN](docs/en/rollback.md) · [RU](docs/ru/rollback.md).

Building the image from scratch with pmbootstrap is described in
[install.md](docs/en/install.md); it is not needed to install the release.

## Build and run

The shell is built with `-O2`. On a configured Alpine/postmarketOS device:

```sh
cd os && ./build.sh
```

For a host build and preview, you will need Xvfb:

```sh
cd os
sh host-build.sh && sh preview.sh home
```

See [`os/README.md`](os/README.md) for dependencies, running the shell and more build details.

## Repository layout

- `os/` — the C++ shell, build and run scripts.
- `shell/` — HTML/CSS/JS mock-ups and themes.
- `docs/ru/` and `docs/en/` — technical documentation.
- `docs/assets/` — interface screenshots.

## Documentation

- [Russian documentation index](docs/ru/index.md)
- [English documentation index](docs/en/index.md)

Some notes are still working engineering drafts, and a few links may point to files from the original working tree that are not included here.

## Licenses

Code is MIT-licensed. The Medeo font is under SIL OFL 1.1, DejaVu has its own license, and Phosphor icons are MIT-licensed. See [`THIRD-PARTY.md`](THIRD-PARTY.md) for details and license texts.
