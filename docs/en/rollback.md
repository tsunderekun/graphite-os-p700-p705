# Rollback: raw backup and restore ZIP

Rollback restores p9 (boot) and p20 (rootfs) from a raw copy. The restore
verifies the source SHA-256 **before** writing and reads the partitions back
**after**, so a damaged card cannot silently overwrite a working system.

## Make a backup

```sh
sh os/packaging/recovery/build-backup.sh graphite-backup.zip
```

Install that ZIP in recovery; it writes `p9-boot.img`, `p17-recovery.img`,
`p20-rootfs.img` and `SHA256SUMS` to `/external_sd/graphite-backup-<date>/`.
After `Backup complete`, copy the folder off the card to a computer — the card
must not be the only copy.

A backup taken in recovery (p20 unmounted) is consistent. A backup taken from
a running system needs a journal replay on first mount.

## Restore

1. Build a restore ZIP for your backup:

```sh
sh os/packaging/recovery/build-restore.sh manifest.txt graphite-restore.zip
```

`manifest.txt`:

```text
backup=graphite-backup-20261130-1200
p9_file=p9-boot.img
p20_file=p20-rootfs.img
p9_size=8388608
p20_size=2973761536
sha256 p9-boot.img <from SHA256SUMS>
sha256 p20-rootfs.img <from SHA256SUMS>
```

2. Put the ZIP and the backup folder on the microSD.
3. Recovery → install zip → `graphite-restore.zip`.
4. The installer checks the model, sizes, `ANDROID!` magic and the p20 mount
   state, compares the p9/p20 SHA-256 with the manifest (on mismatch:
   `nothing written`), unmounts `/data` (p20), writes both partitions, syncs
   and reads them back.
5. It ends with `Restore complete`. Reboot manually.

## Caveats

- Raw writes are not atomic: a power loss can leave the phone unbootable.
- p17 (recovery) is never touched, so CWM stays usable.
- A restore returns the system to the moment of the backup; data in p20
  (`/home`) is rolled back too.
- No stock Android backup is bundled — if you need one, take a raw p9/p20 copy
  before installing graphite.
