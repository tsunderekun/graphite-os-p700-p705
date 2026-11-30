# Installing graphite on LG P705

> LG P705 only. This full installation is destructive: boot p9 and all of p20 are overwritten; `/home` and other p20 data are erased.

1. Confirm P705 and CWM 6.0.3.2; stop if either differs.
2. Charge the battery and connect reliable power where possible.
3. Make a verified boot/rootfs backup on external storage, not p20; ensure you know how to restore it.
4. Check release version `{{VERSION}}`, date `{{DATE}}`, commit `{{COMMIT}}`, and ZIP `{{ZIP}}`. Copy the archive to the external card. On a trusted computer run `sha256sum {{ZIP}}`; it must match `{{SHA256}}`. Do not install on mismatch.
5. In CWM choose install ZIP from external storage, select the archive, and recheck it is for P705. Proceed only if you accept erasing `/home`.
6. Do not disconnect power or interrupt writes. On error save the recovery log and do not blindly reboot.
7. After completion reboot and check startup; use rollback if startup fails.

## Access and security

- The image ships with `dropbear` (SSH) and `telnetd` **disabled**: nothing
  listens on the network after installation.
- Enable SSH in Settings → Access → Dropbear. Wi-Fi lives in Settings → Network.
- While the password is unchanged (`/etc/graphite-default-password` marker
  exists), enabling Dropbear is blocked and asks to set a password first.
- Change the `user` password in the terminal (`passwd user`) before enabling
  SSH; the image password is meant for local sign-in only.
- MPD listens on `127.0.0.1` only; X starts with a cookie
  (`/run/graphite/Xauthority`), never `-ac`.

## Rollback

In recovery restore verified boot/rootfs backups for this P705 using a known procedure. Do not select unknown partitions or use a backup of uncertain origin. Stop if restoration cannot be confirmed.
