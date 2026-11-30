# Release 0.1.0 — install and rollback

First public release: **P705 (u0)**, recovery ZIP, tested on the reference
unit (CWM 6.0.3.2). P700 is not supported.

## Requirements

- LG Optimus L7 **P705**, battery ≥ 50% (100% preferred).
- ZIP-capable recovery (**CWM 6.0.3.2** on the tested unit).
- microSD (FAT32) with ~470 MB free.
- `graphite-p705-0.1.0.zip` and its SHA-256 from the release notes.

## Install

1. Copy the ZIP to the microSD, verify SHA-256.
2. Recovery → **install zip** → `graphite-p705-0.1.0.zip`
   (signature verification may be disabled).
3. The installer checks the model and sizes, saves the current boot to
   `graphite-boot-backup.img`, writes p9 (boot) and p20 (rootfs), then reads
   both back. It ends with `Install complete`.
4. **reboot system now**. First boot takes 1–3 minutes.

## First boot

1. Unlock with a swipe up.
2. **Settings → Network** — join Wi-Fi (WPA2) and enter the key.
3. **Settings → Access** — change the temporary password of `user`, then
   enable Dropbear (SSH) if needed. The switch survives a reboot.
4. Time: the P705 has no working RTC; it is restored from `/etc/last-time` and
   synced by chrony once the network is up.

## Rollback

Raw p9/p20 backup plus a restore ZIP. Details in [rollback.md](rollback.md).
In short:

1. Take a raw backup (`os/packaging/recovery/build-backup.sh`) **before**
   installing if you want to return to the current system.
2. Restore: a restore ZIP with a manifest; the source SHA-256 is checked
   **before** writing and the written partitions are read back after. p17
   (recovery) is never touched.

## Limitations

- No modem (calls/SMS), Bluetooth, GPS, NFC or camera.
- No hardware acceleration: the compositor renders frames on the CPU.
- Wi-Fi: WPA2; WPA3-SAE/OWE is not supported by the driver.
- The session starts from `/etc/local.d`, so the `local` service stays in
  `starting` (moving it to OpenRC is planned).
