# Firmware helper (kernel 3.4, CONFIG_FW_LOADER_USER_HELPER)

Ядро 3.4 собирается с `CONFIG_FW_LOADER_USER_HELPER`: `request_firmware()`
отдаёт запрос в userspace и ждёт, пока кто-то запишет файл через
`/sys/class/firmware/<dev>/{loading,data}`. В systemd-udev этого хелпера
давно нет, поэтому без него любой `request_firmware()` ждёт 60 с и падает.

Симптом на P705: `open("/dev/kgsl-3d0")` висит в D-state
(`_request_firmware_load`), затем `request_firmware(yamato_pm4.fw) failed: -2`
и `kernel BUG at drivers/gpu/msm/adreno.c:1590`. GPU при этом никогда не
стартует (`/proc/interrupts` — 0 прерываний kgsl-3d0).

## Установка

```sh
sudo install -m 755 load-firmware /usr/local/libexec/load-firmware
sudo install -m 644 50-firmware.rules /etc/udev/rules.d/50-firmware.rules
sudo udevadm control --reload-rules
```

Файлы прошивки GPU (Adreno 200) — `yamato_pm4.fw` и `yamato_pfp.fw` — лежат
в Android-разделе p14: `p14/etc/firmware/`. Скопировать:

```sh
sudo mount -o ro /dev/mmcblk0p14 /mnt/p14
sudo cp /mnt/p14/etc/firmware/yamato_*.fw /lib/firmware/
sudo umount /mnt/p14
```

Лицензия: прошивка Qualcomm/LG, в репозиторий не кладётся.

## Проверка

```sh
sudo sh -c 'exec 3</dev/kgsl-3d0; echo opened'   # должен вернуться сразу
cat /sys/class/kgsl/kgsl-3d0/reset_count          # растёт на каждый open
grep kgsl /proc/interrupts                        # IRQ появляется при работе
```
