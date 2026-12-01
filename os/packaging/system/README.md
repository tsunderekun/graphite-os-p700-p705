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
| `session.initd` | `/etc/init.d/session` (boot + default) | сессия (X + шелл / desktop / плеер) как управляемый сервис; `start-stop-daemon` + `/run/session.pid` |
| `session-run.sh` | `/usr/local/bin/session-run` | выбор режима из `/etc/lgtest-mode` и ожидание реального процесса сессии (`Xorg`/`lp7player`) |
| `fstab.graphite` | `/etc/fstab` (через `--fstab`) | root c `noatime`, `/tmp` tmpfs 32 МиБ |
| `install.sh` | — | установка/rollback на устройстве |
| `verify.sh` | — | read-only проверка после reboot |

```sh
sh install.sh                                # логи + last_kmsg + noatime + сессия
sh install.sh --fstab --root-uuid <UUID>     # + /etc/fstab (проверяет UUID)
sh verify.sh                                 # после reboot
sh install.sh --rollback                     # откат
```

`logrotate` ставится из Alpine edge (`main`, 3.22.0-r0), сервиса у пакета
нет: его запускает `/etc/periodic/daily/logrotate` по расписанию
`/etc/crontabs/root` (`run-parts /etc/periodic/daily`) под busybox `crond`
(сервис из `busybox-openrc`). Наш часовой runner — в `/etc/periodic/hourly`.

## Сессия как сервис (`session.initd` + `session-run.sh`)

Раньше сессию поднимал `/etc/local.d/zz-mode.start` через `exec`, поэтому
сервис `local` навсегда оставался в `starting` (и держал openrc-lock:
`Call to flock failed` при логине), а `stop`/`restart` сессии не
существовали. Теперь:

- `/etc/init.d/session` запускает `/usr/local/bin/session-run` через
  `start-stop-daemon --background --make-pidfile` (`/run/session.pid`);
- `session-run` читает `/etc/lgtest-mode` (`shell` → `session-shell`,
  `desktop` → `session-desktop`, иначе `session-player`) и **не уходит
  exec'ом в сторону** для desktop/player: он ждёт настоящий процесс сессии
  (`Xorg` / `lp7player`), поэтому pid в pidfile живёт столько же, сколько
  сессия. В режиме `shell` он делает `exec session-shell` — pid не меняется,
  а `session-shell` при сбое X сам делает `exec lp7player` (у него же свой
  guard от цикла перезапусков, `/run/graphite-session.starts`);
- `stop` шлёт TERM pid'у, затем TERM/KILL известным процессам сессии
  (`graphite-shell`, `fbpan-ng`, `fbdmg`, `lp7player`, `Xorg`, …), убирает
  `/tmp/.X0-lock`, `/tmp/.X11-unix/X0`, `/run/graphite/Xauthority` и
  возвращает подсветку/панель в видимое состояние (яркость из
  `/etc/lgtest-settings`, консоль fb обратно ядру);
- `start` отказывается стартовать второй экземпляр: живой pidfile, X-сокет
  или процессы `graphite-shell`/`lp7player` → `eerror` и код 1;
- `supervise-daemon` намеренно **не** используется: плеер завершается при
  выключении, а respawn на ядре 3.4 устраивал циклы
  (`notes/SYSTEM-SERVICES.md`).

Порядок загрузки сохранён: `need localmount`, `after wifi boot-time local`;
сервис добавлен и в `boot`, и в `default` (как `wifi`) — OpenRC стартует
сервис один раз, второй runlevel-запись ничего не делает.

`/etc/local.d/zz-mode.start` при установке уходит в `.graphite-bak`;
`sh install.sh --rollback` возвращает его и удаляет сервис.

Важно: recovery-хук initramfs (`init_2nd.sh`) на каждом boot копирует
`/fix/zz-mode.start` и `/fix/session-*` в rootfs. Если в `/fix` лежит старый
`zz-mode.start`, следующий boot вернёт `exec` и снова повесит `local` —
обновите `/fix` до reboot (команды и предупреждение установщика —
`notes/P1-16-OPENRC.md`).

Проверка на устройстве (полные шаги — `notes/P1-16-OPENRC.md`):

```sh
rc-status | grep -E 'local|session'     # local — started (не starting)
rc-service session status               # status: started (pid …, mode shell)
rc-service session restart              # экран гаснет и поднимается заново
cat /run/session.pid; pidof Xorg graphite-shell
```

Установщик сам сессию не стартует и не перезапускает: обычно он идёт по
SSH внутри той же сессии. После установки — `reboot` либо
`rc-service session restart`.
