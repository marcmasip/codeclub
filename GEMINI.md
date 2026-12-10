# codeclub — Guía rápida de arquitectura y convenciones

Sistema Linux personal minimalista (*understanding over abstraction*, *intent over excess*) con dos ediciones principales (**Desktop** laboratorio y **Server** hierro para contenedores) más perfiles discretos (`club`: Pi, Mac, etc.).

Ver hoja de ruta viva y estado de acometidas en [TODO.md](TODO.md).

---

## 1. Mapa del repositorio y `library/release` (CDN)

```text
conf.sh                    # Configuración global compartida (CLUB_LVL=3, clib, rdir, pdir, fdir, kdir, kcdir, patchdir, ksrc)
desktop/
├── conf.sh                # Variables desktop (rootfs, mdir, oimg, kimg)
├── prune.conf             # Poda declarativa OverlayFS y KEEP_ETC_PKGS
├── prepare.sh             # Fase 1: tools, join, quit, snapshot, disk-pack, disk-sync, disk-export
├── install.sh             # Gestor de paquetes/recetas (OverlayFS ins_safe + paquetes versionados)
├── macro.sh               # Macros de compilación (autodetect + atajos abreviados)
├── chapter/*.sh           # Recetas ins_<pkg>() por capítulo (stage1, stage2, core, boot, dev, xorg, media, gui, server, hw, extra)
├── kernel.sh              # Compilación multi-perfil de kernels (library/kernel/.config-linux-club-*)
└── test.sh                # Emulación QEMU (rootfs | image | disk | usb)
server/
├── conf.sh                # Variables server (rootfs, mdir, oimg, kimg, sysroot=desktop/rootfs)
├── build.sh               # Constructor del perfil server hierro (host | minimal | check | pick)
├── picks.sh               # Selección plana de binarios ELF, ZFS, Docker, Git y /etc/club
├── disk.sh                # Empaquetado rootfs -> ext4 (pack/sync/join/flash)
└── test.sh                # Emulación QEMU del servidor (rootfs | image | ab | disk | usb)
library/
├── script/                # Helpers bash compartidos (show.sh, disk.sh, qemu.sh, binpick.sh)
├── etc/base/              # Plantillas Capa 0 /etc (passwd, group, shadow, nsswitch.conf...)
├── etc/club/              # Sistema init PR-200 unificado (server & desktop, POSIX /bin/sh)
├── kernel/                # Configs de kernel por dispositivo (.config-linux-club-*)
├── firmware/              # Firmware de hardware de terceros (desvinculado de lvl)
├── develop/               # Árboles de código editables (modo `dev`/`patch`, `club-*`, `linux` -> versión activa)
├── tarball/               # Caché local de tarballs y clones git
└── release/               # Árbol listo para servir como CDN
    ├── 3/                 # ABI userspace lvl 3 (glibc/gcc/merged-/usr)
    │   ├── base/          # Snapshot base {usr,etc,var/club}
    │   └── package/       # <pkg>/<pkg>-<ver>.tar.gz + latest.tar.gz (+ legacy plano)
    ├── kernel/            # Kernels compilados (desvinculados de lvl)
    └── patch/             # Parches auto-aplicados por desktop/macro.sh
```

### Reglas clave de diseño
- **`lvl` (`CLUB_LVL=3`)** define la **ABI de userspace**. **Kernels y firmware van desvinculados de `lvl`**.
- **Layout merged-`/usr`**: `bin`, `sbin`, `lib`, `lib32` son symlinks a `usr/...`.
- **Empaquetado en Desktop**: se usa **OverlayFS (`ins_safe`)** en `desktop/install.sh` con poda declarativa (`desktop/prune.conf` + hook opcional `clean_<pkg>()`). `DESTDIR` se reserva a cross-compile (`chapter/stage1.sh`) y multilib (`mi32`/`cm32`/`nin32`).
- **`/etc` intencional y registro `/var/club/pkg/`**: los ficheros en `/etc` de cada paquete se mueven a `/usr/share/etc/<pkg>/` para no ensuciar `/etc`, y se promueven a mano con `install.sh etc promote <pkg>` (con `diff`). Todo paquete instalado se registra en `/var/club/pkg/<pkg>.{ver,files}` (con `ldconfig` automático y `install.sh pkg [files|remove]`).
- **Fase 1 en directorio (`desktop/rootfs/`)**: se compila y entra con `join` sobre directorio; para emular en QEMU se usa `disk-pack` (`mkfs.ext4 -d`, sin loop) o `disk-sync` (delta `<1s` vía `rsync`).

---

## 2. Comandos habituales

### Desktop (Fase 1, chroot, paquetes y emulación)
```bash
# Fase 1 (cross-toolchain hacia desktop/rootfs/)
./desktop/prepare.sh tools list          # ver estado (.done en var/club/stage1/)
./desktop/prepare.sh tools once          # ejecuta/retoma etapas pendientes
./desktop/prepare.sh tools <item>        # rehace una etapa concreta (ej. binutils, gcc1)

# Entrar al rootfs (monta todo el repo en /root/club)
./desktop/prepare.sh join

# Emular en QEMU (sincroniza delta rootfs -> sys.img y arranca)
./desktop/test.sh rootfs
./desktop/prepare.sh snapshot            # vuelca base a library/release/3/base/

# Instalar / empaquetar recetas dentro del sistema
./desktop/install.sh list                      # [✅] instalado, [🛠️] develop/
./desktop/install.sh <cap> <pkg>               # modo safe (OverlayFS -> poda -> [L]ist/[S]hell -> empaqueta/instala)
./desktop/install.sh <cap> <pkg> package [ver]
./desktop/install.sh <cap> <pkg> dev           # copia fuentes con git base a library/develop/<pkg>
./desktop/install.sh <cap> <pkg> patch         # genera library/release/patch/<pkg>.patch
./desktop/install.sh etc [pkg|promote <pkg>]   # audita o promueve defaults desde /usr/share/etc/<pkg>
./desktop/install.sh pkg [files|remove <pkg>]  # lista, inspecciona o desinstala desde /var/club/pkg/

# Kernels
./desktop/kernel.sh list
./desktop/kernel.sh <conf|save|make|modules|install> <perfil>
```

### Server
```bash
./server/build.sh list
./server/build.sh host                   # construye rootfs server hierro en server/rootfs
./server/test.sh rootfs                  # sincroniza delta y prueba en QEMU
```

---

## 3. Cheat-sheet de `desktop/macro.sh`

Todas las recetas `ins_<pkg>()` en `desktop/chapter/*.sh` usan estas macros:

- **Fuentes**: `at <url|git|local> [ver] [ext] [dir]` · `at_gnu [pkg] <ver> [ext]` · `at_git <url> [ref]` · `at_local <path>` · `ato ...` (`at && o`).
  - `at_gnu` **no** pisa `$project`; `at_name` toma nombre explícito > nombre del tarball > `$project`, y mantiene `$src` sincronizado.
- **Universal (autodetección en `cf`/`mo`/`mi`/`oa`)**: detecta `meson.build` → `configure` → `CMakeLists.txt` → `pyproject.toml`/`setup.py` → `Cargo.toml` → `Makefile`.
  - `o` (obtener) · `cf` (configurar) · `mo` (compilar) · `mi` (instalar, pasa todos los args + `$mia`) · `oa` (`o+cf+mo+mi`) · `ca` (`cf+mo+mi`) · `oc` (`o+cf`).
  - En `cf`, `--prefix` y `--build` son dinámicos (nunca inyecta `--build=$otar` si pasas `--build=`, `--host=` o `--target=`).
- **Atajos explícitos**:
  - **CMake + Ninja**: `cmc <args>` · `cm <args>` (`o+cmc+mo+mi`) · `cm32 <args>` (legacy: `cmn`, `cmn2`, `cmn32`).
  - **Meson + Ninja**: `msc <args>` · `ms <args>` (`o+msc+mo+mi`) · `ms32 <args>` (legacy: `mes32`, `mess32`, `nin`, `nin32`).
  - **Makefile plano**: `mk <args>` (`o+mo+mi`) · `mk32 <args>`.
  - **Python / Pip**: `py [args]` (wheel local si hubo `at`, o `pipi` directo) · `pipb` · `pipi <pkgs>`.
  - **Cargo**: `cg <args>` (`o + cargo build --release`).
  - **Multilib 64+32 en 1 línea**: `o2 <args>` / `oa32 <args>` (64-bit + limpieza + 32-bit según modo).
  - **Directorios**: `wbd` (limpia/crea `$bdir/$n`) · `bd` (`cd` a build/src) · `di [pkg]` (limpia).

---

## 4. Sistema de arranque PR-200 (`library/etc/club/`, POSIX `/bin/sh`)

Todo el init es **POSIX `/bin/sh` puro** (compatible BusyBox `ash`, sin bashismos). Cada unidad sigue el contrato `unit.sh` (`start|stop|restart|status|build`).

### Orden de arranque (`boot/`)
1. **`00_sys.sh`**: pseudo-FS (`/proc`, `/sys`, `/dev`, `/run`, `/tmp`, **`cgroup2` en `/sys/fs/cgroup`**), `udevd`/`mdev`, hostname, sysctl y **diagnóstico pre-vuelo** (`RAM`, espacio `/`, `CLUB_MIN_RAM_MB`, `CLUB_MIN_ROOT_MB`).
2. **`10_network.sh`**: `lo`, DHCP/estática/WiFi + espera acotada `net_wait_route` (`CLUB_NET_WAIT`), degradación limpia offline.
3. **`15_time.sh`**: sincronización NTP síncrona con timeout POSIX (`CLUB_TIME_WAIT`) + sanity check de año (`CLUB_TIME_MIN_YEAR`) **antes** de montar datos.
4. **`20_data.sh`**: `mount -a`, ZFS (`CLUB_DATA_ZFS=1`), verificación `CLUB_DATA_MOUNTS` y **volcado `club_persist_sync`** (`/run/club` → `/var/club` y `/var/log/club`).
5. **`30_service.sh`**: demonios supervisados en `/etc/club/svc/` (`svc.sh`) con soporte de `pre()`, `run()`, `ready()` (ej. `20_dockerd.sh` espera `/var/run/docker.sock`) y `post_stop()`. Al agotar reintentos escribe reporte en `/var/club/error/` sin mutar `/etc/club/svc/`.
6. **`50_project.sh`**: proyectos Docker PR-200 en `/home/<proj>/checkout/<subproj>/prod.sh` (primero `CLUB_PROJECTS`, luego autodescubrimiento).

### Observabilidad, errores y logs
- **`/run/club/` (tmpfs, efímero)**: `boot.state` (`booting|running|degraded|shutting_down`), `diag.env`, `boot/*.state`, `svc/*`, `project/*`, `log/boot.log` temprano.
- **`/var/club/` (persistente)**: `boot.last` (copia del último `diag.env` + etapas), `error/*.report` (incidentes de boot/svc/project con memoria, disco y últimas 50 líneas/16 KB de log), `pkg/*.{ver,files}`.
- **Logs (Server)**: `/var/log/syslog` (BusyBox `syslogd -s 1024 -b 5` + `klogd`), `/var/log/club/{boot.log,svc/,project/}`, Docker acotado en `daemon.json`, y **`tasks/logrotate.sh`** (`copytruncate` horario vía `crond`, ZFS-friendly `CLUB_LOG_COMPRESS=0`, override por carpeta `/home/<user>/log/.rotate.conf`). Desktop mantiene configuración por defecto.
- **CLI `/sbin/club`**: `club status [unidad]` · `club diag [last]` · `club errors [clear]` · `club start|stop|restart <unidad>` (busca en `svc/`, `boot/` y `tasks/`).
- **Overrides por máquina**: `/etc/club/local/host.conf`, `local/{sys,network,time,data,projects}.sh`.
