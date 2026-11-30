# os/packaging/system — системная гигиена graphite

Готовые файлы для устройства. Устанавливаются вручную (SSH/копирование),
в сборку образа автоматически не входят. Полный отчёт, риски и rollback —
`notes/SYSTEM-HYGIENE.md`.

| файл | куда | что делает |
|---|---|---|
| `logrotate-graphite.conf` | `/etc/logrotate.d/graphite` | размерные лимиты для `messages` и `.log`-файлов |
| `periodic-graphite-logrotate` | `/etc/periodic/hourly/graphite-logrotate` (0755, имя без точки — требование `run-parts`) | раз в час: logrotate + cap `Xorg.0.log` 256 КиБ + предупреждение при `/var/log` > 2 МиБ |
| `lastkmsg.initd` | `/etc/init.d/lastkmsg` | boot-oneshot: копирует `/proc/last_kmsg` в `/var/log/last_kmsg.prev` |
| `remount-noatime.start` | `/etc/local.d/remount-noatime.start` | `mount -o remount,rw,noatime /` на загрузке |
| `fstab.graphite` | `/etc/fstab` (через `--fstab`) | root c `noatime`, `/tmp` tmpfs 32 МиБ |
| `install.sh` | — | установка/rollback на устройстве |
| `verify.sh` | — | read-only проверка после reboot |

```sh
sh install.sh                                # логи + last_kmsg + noatime
sh install.sh --fstab --root-uuid <UUID>     # + /etc/fstab (проверяет UUID)
sh verify.sh                                 # после reboot
sh install.sh --rollback                     # откат
```

`logrotate` ставится из Alpine edge (`main`, 3.22.0-r0), сервиса у пакета
нет: его запускает `/etc/periodic/daily/logrotate` по расписанию
`/etc/crontabs/root` (`run-parts /etc/periodic/daily`) под busybox `crond`
(сервис из `busybox-openrc`). Наш часовой runner — в `/etc/periodic/hourly`.
