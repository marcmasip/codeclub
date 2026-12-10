# `library/etc/base/` — Criterio de `/etc` en codeclub

Plantillas base de userspace (Capa 0) instaladas en `stage2/files` y reutilizables en perfiles `server`/`club`.

## Capas de propiedad de `/etc` (un fichero = un dueño)

1. **Capa 0 — Base (`library/etc/base/` → `stage2/files`)**
   Esqueleto mínimo POSIX/glibc necesario desde el minuto 0:
   `passwd`, `group`, `shadow`, `gshadow`, `nsswitch.conf`, `hosts`, `resolv.conf` (fallback),
   `ld.so.conf`, `shells`, `profile`, `inputrc`, `os-release` y symlink `mtab`.
2. **Capa 1 — Datos runtime (`KEEP_ETC_PKGS` en `desktop/prune.conf`)**
   Solo paquetes cuyos ficheros en `/etc` son datos imprescindibles en ejecución:
   `iana_etc` (`protocols`, `services`), `glibc` (`rpc`), `locale` (`localtime`),
   `shadow` (`login.defs`, `default/useradd`), `ca_certificates` (`ssl/certs/*`), `eudev` (`udev/udev.conf`).
3. **Capa 2 — Defaults de paquetes (`/usr/share/etc/<pkg>/`)**
   Todo el resto de paquetes nunca ensucia `/etc`; se promueve intencionalmente con `install.sh etc promote <pkg>`.
4. **Capa 3 — Arranque y máquina (`/etc/club/` + `/etc/club/local/`)**
   Init PR-200 (`library/etc/club/`), `fstab`, `hostname`, `sysctl.conf` y overrides por host.

## Convención unificada de UID / GID

- `0–99`: sistema, grupos de hardware (`eudev`) y demonios fijos (`messagebus=18`, `www-data=33`, `render=36`, `kvm=61`, `sshd=74`, `uuidd=80`, `wheel=97`).
- `100–999`: grupos compartidos de sistema (`users=100`, `docker=999`).
- `1000+`: usuarios humanos locales (creados por máquina).
- `9000+`: roles AZ en edición `server`.
- `65534`: `nobody` / `nogroup`.
