# Откат: raw-бэкап и restore-ZIP

Откат возвращает разделы p9 (boot) и p20 (rootfs) из raw-копии. Restore
проверяет SHA-256 исходников **до** записи и делает readback **после**:
повреждённая карта не затирает рабочую систему.

## Сделать бэкап

```sh
sh os/packaging/recovery/build-backup.sh graphite-backup.zip
```

ZIP устанавливается в recovery и пишет `p9-boot.img`, `p17-recovery.img`,
`p20-rootfs.img` и `SHA256SUMS` в `/external_sd/graphite-backup-<дата>/`.
После `Backup complete` скопируй каталог с карты на компьютер: карта не
должна быть единственной копией.

Бэкап, снятый в recovery (p20 размонтирован), консистентен. Бэкап с живой
системы требует journal replay при первом монтировании.

## Восстановить

1. Собери restore-ZIP под свой бэкап:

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
sha256 p9-boot.img <из SHA256SUMS>
sha256 p20-rootfs.img <из SHA256SUMS>
```

2. Положи ZIP и каталог бэкапа на microSD.
3. Recovery → install zip → `graphite-restore.zip`.
4. Установщик проверит модель, размеры, магию `ANDROID!`, свободность p20,
   сверит SHA-256 p9/p20 с манифестом (при несовпадении — `nothing written`),
   размонтирует `/data` (p20), запишет разделы, сделает `sync` и readback.
5. В конце — `Restore complete`. Перезагрузка — вручную.

## Ограничения и риски

- Запись raw-разделов неатомарна: потеря питания может оставить телефон без
  загрузки.
- p17 (recovery) не трогается — CWM остаётся рабочим.
- Восстановление возвращает систему на момент бэкапа; данные в p20
  (`/home`) тоже откатываются.
- Бэкапа стокового Android в комплекте нет — если он нужен, сними raw-копию
  p9/p20 до установки graphite.
