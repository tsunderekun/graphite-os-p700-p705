# graphite for LG P705 — release notes

> Template for **LG P705 only**. Do not install on another model.

- Version: `{{VERSION}}`
- ZIP: `{{ZIP}}`
- SHA-256: `{{SHA256}}`
- Date: `{{DATE}}`
- Commit: `{{COMMIT}}`
- Kernel: 3.4.0-CM #23-postmarketOS
- Layout: boot on p9, rootfs on p20; p20 is 5,808,128 sectors.

## WARNING: destructive full installation

The installer overwrites boot p9 and the entire p20 root filesystem. All p20 data, including `/home`, will be erased. Stop if model, recovery, or partition layout differs.

## Before and during installation

Confirm P705 and CWM 6.0.3.2. Charge the battery and use reliable power. Make a verified backup outside p20 and ensure you can restore it; have recovery access ready. Verify the ZIP SHA-256. Copy it to the external card, select it in CWM, and proceed only after rechecking the model, checksum, and loss of `/home`. Do not interrupt power or writes. On error, save the recovery log and do not blindly reboot.

## Limitations and rollback

SIM/cellular service, camera, Bluetooth, GPS, and video may not work; the UI is Russian-only (no English localization yet). These are limitations, not promises of a fix.

Roll back only with a verified boot/rootfs backup for this P705 using a known recovery procedure. Stop if the backup or target partition is uncertain.
