# Release 0.2.1 — install and rollback

**P705 (u0)**, recovery ZIP, tested on the reference unit (CWM 6.0.3.2).
The P700 is not supported.

Archive: `graphite-p705-0.2.1.zip`, 519 741 522 bytes,
`SHA-256: b3ce01faf647b6d76aa9d88c6afe5c121fa82e7c2586dcb161cadca3dbc29574`.

## What changed in 0.2.1

- HTTPS verifies certificates again: the public CAs are in the image.
- `~/.config` belongs to the user, so notes, pins and reader position are
  saved.
- Unlocking clears the Power/menu/tasks/shade panels and returns to the app;
  nothing opens over the Power panel and its Cancel returns to the app.
- PIN fail-closed: a damaged PIN store closes access; keys, taps and swipes
  cannot bypass it.
- Installer: manifest SHA-256, `gzip -t`, streaming write and exact readback
  without a 2.8 GB copy in `/tmp`.

## Requirements

- LG Optimus L7 **P705**, charge ≥ 50 % (100 % preferred).
- A ZIP-capable recovery (**CWM 6.0.3.2** on the tested unit).
- microSD (FAT32) with ~520 MB free.
- `graphite-p705-0.2.1.zip` and its SHA-256 from the release notes.

## Install

1. Copy the ZIP to the microSD and verify its SHA-256.
2. Recovery → **install zip** → `graphite-p705-0.2.1.zip`
   (signature verification may be disabled).
3. The installer checks the model and sizes, saves the current boot to
   `graphite-boot-backup.img`, writes p9 (boot) and p20 (rootfs) and reads them
   back. It ends with `Install complete`. Recovery reads the SD slowly: the
   install can take 20–40 minutes. Do not interrupt power.
4. **reboot system now**. First boot takes 1–3 minutes.

## First boot

1. Unlock with an upward swipe (no PIN is set in the image; enable it in
   Settings → Access).
2. **Settings → Network** — Wi-Fi (WPA2) and password.
3. **Settings → Access** — change the temporary password of `user`, then enable
   Dropbear (SSH). The switch survives a reboot.
4. Time: the P705 has no working RTC; the clock is restored from
   `/etc/last-time` and synced by chrony once the network is up.

## Rollback

Raw p9/p20 backup plus a restore ZIP. Details: [rollback.md](rollback.md).
In short:

1. Take a raw backup (`os/packaging/recovery/build-backup.sh`) **before**
   installing if you want to return to the current system.
2. Restore: a restore ZIP with a manifest verifies SHA-256 **before** writing
   and reads back afterwards; p17 (recovery) is not touched.

## Limitations

- No modem (calls/SMS), Bluetooth, GPS, NFC or camera.
- No hardware acceleration: the compositor renders on the CPU.
- Wi-Fi: WPA2; the driver does not support WPA3-SAE/OWE.
- SD auto-mount in `/etc/fstab` uses the UUID of the build card; edit the
  `/media/sd` line for another card.
