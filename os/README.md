# graphite shell

Исходники оболочки: свой X11-композитор на Xlib (`XPutImage`), FreeType,
PNG, ZIP/EPUB. Экраны — в `screens/`, ядро (App, Canvas, Gfx, ввод) — в
`src/`, публичные заголовки — в `include/`.

```sh
sh host-build.sh          # сборка для хоста (WSL/Ubuntu)
sh preview.sh home :99    # PNG в ../artifacts/host/
```

Кросс-сборка ARM, образ rootfs и recovery ZIP — см. `docs/ru/release.md`,
`docs/ru/rollback.md` и `os/packaging/`.

The shell sources: a custom X11 compositor on Xlib (`XPutImage`), FreeType,
PNG, ZIP/EPUB. Screens live in `screens/`, the core (App, Canvas, Gfx,
input) in `src/`, public headers in `include/`.

See `docs/en/release.md`, `docs/en/rollback.md` and `os/packaging/` for the
ARM cross build, rootfs image and recovery ZIP.
