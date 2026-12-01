# graphite OS recovery ZIP

This is a destructive full installer for the confirmed LG P700/P705 `u0` layout. It overwrites boot p9 and the complete rootfs p20; existing rootfs data (including `/home`) is lost. It must not be published or used until the exact recovery build and partition map have passed the device checklist in `notes/RECOVERY-RELEASE-PLAN.md`.

The verified unit runs ClockworkMod Recovery 6.0.3.2 for `u0`, not TWRP. `update-binary` is written for the AOSP/CWM/TWRP updater protocol (three arguments, `ui_print` over the updater fd) and is expected to work in both CWM and TWRP, but only a device run can confirm it.

## Read-only preflight

`build-preflight.sh` creates a tiny ZIP whose `update-binary` only collects model, cmdline, partition sizes, mounts, tools and memory, then copies the report to the first writable SD path. It never writes to a block device.

```sh
sh os/packaging/recovery/build-preflight.sh artifacts/graphite-preflight.zip
```

Install that ZIP in recovery (signature verification off), reboot, and read `graphite-preflight.txt` from the SD card. Do this before the full installer.

## Raw backup

`build-backup.sh` creates a ZIP that writes `p9-boot.img`, `p17-recovery.img` and `p20-rootfs.img` plus `SHA256SUMS` to `/external_sd/graphite-backup-<stamp>/`. It unmounts p20 first and never writes to a partition.

```sh
sh os/packaging/recovery/build-backup.sh artifacts/graphite-backup.zip
```

On CWM 6.0.3.2, plain `backup` targets the internal datamedia path inside p20 and filled the root filesystem during testing. Use `backup to external sdcard` or this raw backup ZIP instead.

## Build

From the repository root (host needs POSIX `sh`, `gzip`, `zip`, `sha256sum`):

```sh
sh os/packaging/recovery/build-zip.sh artifacts/boot.img artifacts/rootfs.img 1.0 artifacts/graphite-p700-1.0-full.zip
```

The builder validates boot size and Android magic, creates a gzip `-1` rootfs stream, writes a payload manifest, and packages the already-compressed payload with `zip -X -0`. It packs into `<out>.tmp`, runs `unzip -t`, then publishes `<out>` and `<out>.sha256`; a failed build leaves the previous archive untouched. It only builds an archive; it never invokes the installer. `update-binary` must be executable in the ZIP (the builder sets mode 0755).

## Restore from a raw backup

`build-restore.sh` creates a few-kilobyte ZIP that writes `p9` and `p20` back from a raw backup folder already on the external SD (the folder does not need to be re-uploaded). The ZIP carries only `manifest.txt` and `update-binary`; the manifest names the backup folder, the two files, their sizes and SHA-256 hashes. Before writing, the installer checks the tools, model, p9 boot magic, p20 ext4 superblock, file sizes, both source hashes and the p20 mount state, unmounts p20 and aborts on any mismatch. After writing it syncs and verifies both partitions by readback hash against the manifest. It does not touch p17 and never reboots automatically.

```sh
sh os/packaging/recovery/build-restore.sh artifacts/restore-20250727.manifest artifacts/graphite-restore-20250727.zip
unzip -p artifacts/graphite-restore-20250727.zip manifest.txt
```

Manifest format:

```text
backup=graphite-backup-20250727-054534
p9_file=p9-boot.img
p20_file=p20-rootfs.img
p9_size=8388608
p20_size=2973761536
sha256 p9-boot.img <sha256>
sha256 p20-rootfs.img <sha256>
```

## Verify the archive

```sh
unzip -l artifacts/graphite-p700-1.0-full.zip
unzip -p artifacts/graphite-p700-1.0-full.zip rootfs.img.gz | gzip -dc | wc -c
unzip -p artifacts/graphite-p700-1.0-full.zip manifest.txt
sha256sum -c artifacts/graphite-p700-1.0-full.zip.sha256
```

Compare the decompressed byte count with the manifest's `rootfs_size`; independently verify the archive and payload hashes before copying it to recovery media.

## Installer checks and failure handling

Before any block write it requires readable ZIP entries and tools, a `u0` kernel cmdline (or the exact p20 sector count 5808128 as a fallback), p9/p20 block devices, manifest checksums for the compressed rootfs, a valid gzip stream, a 4 KiB-aligned raw rootfs size, valid boot magic/size, rootfs fitting p20 (sector-based `awk` arithmetic, no 32-bit overflow), and an unmounted p20. The identical fail-closed mount preflight is embedded in `update-binary`, `restore-binary` and `backup-binary`: `/proc/self/mountinfo` is authoritative and field 3 (`MAJ:MIN`) must equal the checked `/sys/class/block/mmcblk0p20/dev` value. `/proc/self/mounts` is used only when mountinfo is unavailable, and that compatibility path remains conservative. Mountpoint escapes `\040`, `\011`, `\012` and `\134` are decoded; any malformed table or list-building error aborts. A missing, empty or malformed table, a mount at `/`, an unsuccessful ordinary unmount, or a matching entry after rereading the table aborts with exit status 1. Busy is a hard refusal: there is no lazy-unmount fallback. For host tests only, `GRAPHITE_MOUNTINFO`, `GRAPHITE_MOUNTS` and `GRAPHITE_SYS_BLOCK` replace the proc/sys paths.

Immediately before the p9 and p20 I/O, each binary takes another validated mountinfo snapshot and refuses the operation if p20 has reappeared. This narrows the race but does not create a kernel lock: another process can mount p20 after the snapshot and before the `open()`/I/O. Recovery must therefore be quiescent; only a kernel-level lock or coordinated mount namespace could close that residual window, and this script does not promise to eliminate it.

For update installs, before the first partition write a FIFO-fed gzip pre-pass fully decompresses `rootfs.img.gz`, counts the raw bytes and hashes the raw stream. Both values must match `rootfs_size` and `sha256 rootfs.img`; a mismatch aborts before p9. The verified raw stream is then written with an exact byte count, and a count mismatch or write error aborts. This adds a full rootfs read and increases recovery time, intentionally trading time for a pre-write length/hash check. The raw rootfs hash and boot readback are truncated to their exact byte sizes (not rounded down to MiB) after the write. Missing `sha256sum`, `awk` or `mkfifo` is a hard failure. It saves the current p9 image to `/external_sd` or `/sdcard` when available, otherwise `/tmp`, syncs, and verifies both partitions by readback. It does not format p20 or reboot automatically. A failed install is not reported as complete.

The host regression suite is `sh os/packaging/recovery/tests/mount-check-test.sh`. It runs the preflight in all three binaries against mountinfo and fallback mount-table fixtures, including `/data`, `/`, MAJ:MIN aliases, multiple mounts, all supported escaped mountpoints, busy unmount, malformed structure (extra fields, relative point, non-numeric fields and broken MAJ:MIN), unreadable/empty input, and an unrelated-only happy path. It also checks exact-byte hashes and the update pre-pass with command stubs. The suite never opens a real partition.

If recovery reports `ERROR`/FAIL, do not reboot or interrupt power while a write may still be in progress. Save the recovery log, preserve the ZIP and boot backup (copy it off `/tmp` immediately if recovery remains available), and diagnose the specific failing check. Do not rerun blindly. Restore only from a verified backup and known-good recovery procedure; if the target partition identity is uncertain, stop and seek device-specific help.

## Risks / device gate

Raw partition writes are non-atomic: power loss can leave the phone unbootable. A wrong p9/p20 mapping can damage unrelated critical data. Old TWRP builds may lack required utilities or behave differently in their updater protocol. Before publication, on each exact model verify `/proc/cmdline`, block symlinks and partition sizes, `unzip`/`gzip`/`dd`/`sha256sum`, p20 unmounted state, external TWRP backup and boot rollback. Then perform a controlled install, validate readback and cold boots, and prove rollback. P705 support must be validated separately.
