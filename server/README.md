# 🌐 codeclub — Server Edition (lvl 3)

A minimalist `x86_64` iron Linux host for containerized workloads and services.

**Stack**: Linux kernel · BusyBox · ZFS · Git · Docker · unified POSIX `/bin/sh` init (**PR-200**).

Instead of maintaining a separate distro, Server Edition is **carved directly out of Desktop** (`desktop/rootfs/` by default, or `/` inside Desktop) by selecting only the required ELF binaries, shared libraries (resolved via `readelf` against `$sysroot`), and configs via `library/script/binpick.sh` and `server/picks.sh`.

Server-exclusive packages (`busybox`, `docker`) are installed into `/opt/server/` by `desktop/chapter/server.sh`, while shared base `/etc` templates (Layer 0) are inherited from `library/etc/base/`.

---

## Building & Testing

```bash
./server/build.sh list               # inspect profiles & pick_* units in server/picks.sh
./server/build.sh host               # assemble full iron-server rootfs in server/rootfs + ELF check
./server/build.sh minimal            # assemble minimal bootable server (no docker/zfs)
./server/build.sh ssh docker         # run one or more specific pick_* units
./server/build.sh check              # verify zero missing ELF libs & critical paths in server/rootfs
./server/test.sh rootfs              # sync delta server/rootfs -> sys.img (<1s) & boot QEMU (SSH :2020)
CLUB_QEMU_NOGFX=1 ./server/test.sh rootfs   # headless serial console mode
```

| Pick group (`server/picks.sh`) | What it selects |
| :--- | :--- |
| Base & Init | `layout`, `nss`, `etc_base` (`library/etc/base/` + TLS CAs + `sysctl.conf`), `init` (PR-200 `/etc/club`, `club-diag`, crontab). |
| Net & Firewall | `net` (`ip`, `dhcpcd`, `chronyd`), `ssh` (OpenSSH 10 + `libexec/sshd-{session,auth}` + `sftp-server`), `iptables`, `rsync`. |
| Storage & A/B | `disk` (`e2fsprogs`, `fdisk`, `lsblk`, `blkid`, `findfs`, `pivot_root`, `mount`), `zfs`, `modules`. |
| Runtime & Shell | `docker` (`/opt/server/docker` + bounded `daemon.json`), `git` (+ `git-remote-https`), `busybox` (always last, fills gaps). |

---

## PR-200 Init System (`library/etc/club/`)

Pure **POSIX `/bin/sh`** (BusyBox `ash` compatible, zero bashisms). Every boot stage, daemon, task, and project follows the shared `unit.sh` contract (`start | stop | restart | status | build`).

### Boot Sequence (`boot/`)

| Order | Unit | Responsibility |
| :---: | :--- | :--- |
| `00` | `00_sys.sh` | Pseudo-FS (`/proc`, `/sys`, `/dev`, `/run`, `/tmp`, `cgroup2` at `/sys/fs/cgroup`), `mdev`/`udevd`, hostname, `sysctl`, pre-flight health check (RAM & root disk space). |
| `05` | `05_term.sh` | Optional console / `club-term` setup. |
| `10` | `10_network.sh` | `lo`, DHCP/static/WiFi, bounded route wait (`CLUB_NET_WAIT`), clean offline degradation. |
| `15` | `15_time.sh` | Synchronous NTP sync with POSIX timeout (`CLUB_TIME_WAIT`) + min-year sanity check (`CLUB_TIME_MIN_YEAR`) **before** mounting data pools. |
| `20` | `20_data.sh` | `mount -a`, ZFS pool import (`CLUB_DATA_ZFS=1`), mount verification (`CLUB_DATA_MOUNTS`), and `club_persist_sync` flush (`/run/club` → `/var/club` & `/var/log/club`). |
| `30` | `30_service.sh` | Launches supervised daemons enabled in `/etc/club/svc/` (`svc.sh`). |
| `50` | `50_project.sh` | Starts PR-200 Docker projects in `/home/<proj>/checkout/<subproj>/prod.sh` (`CLUB_PROJECTS` first, then auto-discovery). |

### Supervised Services (`svc-avail/` → `svc/`)

Enable a daemon by symlinking it from `/etc/club/svc-avail/` into `/etc/club/svc/`. Services can define `pre()`, `run()`, `ready()` (e.g. `20_dockerd.sh` waits for `/var/run/docker.sock`), and `post_stop()`.

| Service | Purpose |
| :--- | :--- |
| `05_syslogd.sh` | BusyBox `syslogd -s 1024 -b 5` + `klogd` → `/var/log/syslog`. |
| `10_sshd.sh` | OpenSSH server (auto-runs `ssh-keygen -A` in `pre()`). |
| `20_dockerd.sh` | Docker engine with `ready()` socket probe. |
| `30_chrony.sh` | Continuous NTP daemon (optional alongside `15_time.sh`). |
| `35_crond.sh` | BusyBox `crond` running hourly `tasks/logrotate.sh` and periodic tasks. |

Example service unit:

```sh
#!/bin/sh
SVC_NAME="Secure Shell Host"
SVC_RESPAWN=1

pre() { ssh-keygen -A; }
run() { exec /usr/sbin/sshd -e -D; }

. /etc/club/svc.sh
```

When a service exhausts retries, the supervisor writes a diagnostic report in `/var/club/error/` **without mutating `/etc/club/svc/`**.

---

## Observability, Logs & `/sbin/club` CLI

| Path | Persistence | Contents |
| :--- | :--- | :--- |
| `/run/club/` | `tmpfs` (ephemeral) | Live state: `boot.state` (`booting\|running\|degraded\|shutting_down`), `diag.env`, `boot/*.state`, `svc/*`, `project/*`, early `log/boot.log`. |
| `/var/club/` | Persistent | `boot.last` (snapshot of last `diag.env` + stages), `error/*.report` (memory, disk & last 50 lines/16 KB of log), `pkg/*.{ver,files}`. |
| `/var/log/club/` | Persistent | `boot.log`, `svc/*.log`, `project/*.log` rotated hourly by POSIX `tasks/logrotate.sh` (`copytruncate`, ZFS-friendly `CLUB_LOG_COMPRESS=0`, per-dir override via `/home/<user>/log/.rotate.conf`). |

```sh
club status                 # live boot state, stages, services, projects & backup
club status 20_dockerd      # inspect a single unit
club diag                   # current pre-flight diagnostics (RAM, disk, timings)
club diag last              # diagnostics from previous boot (/var/club/boot.last)
club errors                 # list persistent failure reports in /var/club/error/
club errors clear           # clear acknowledged error reports
club restart 20_dockerd     # start | stop | restart across svc/, boot/, tasks/
club start logrotate        # trigger log rotation manually
club project create <name>  # provision user + ZFS datasets (checkout, file, db, log, run + tmp)
club project list | info <name> | backup <name> <ds> <on|off>
club backup [status|run|snap|sync [target]|purge [target]]
club slot [status|check|prepare|try|commit|cancel|rollback]
```

Machine-specific overrides live in `/etc/club/local/host.conf`, `/etc/club/local/backup.targets` and `/etc/club/local/{sys,network,time,data,projects}.sh` (see `library/etc/club/local.examples/`).

For zero-bootloader-risk **A/B upgrades** on 2-disk iron hosts (using `pivot_root`, one-shot `slot.try` and automatic dead-man's switch rollback), see [AB_UPGRADE.md](AB_UPGRADE.md).

---

## Users, ZFS Datasets & Multi-Target Backups

### ZFS dataset layout (`club project create <name>`)

Users and projects are provisioned under `${CLUB_ZFS_POOL}/${CLUB_ZFS_HOMES}/<name>` with workload-tuned ZFS properties (`compression=${CLUB_ZFS_COMP}`, `atime=off`, `club:backup=on|off`):

| Dataset | Record size | `club:backup` | Notes |
| :--- | :---: | :---: | :--- |
| `~` (root) | default | `on` | Home root, `.ssh/authorized_keys` |
| `~/checkout` | `128k` | `on` | Source code & PR-200 `prod.sh` scripts |
| `~/file` | `64k` | `on` | General file storage |
| `~/db` | `16k` | `on` | Databases (`atime=off`) |
| `~/log` | `1M` | `on` | Default quota (`CLUB_ZFS_LOG_QUOTA=2G`), rotated hourly by `tasks/logrotate.sh` (`log/*.log` & `log/*/*.log`) |
| `~/run` | `64k` | `off` | Runtime sockets/PIDs (excluded from snapshots/replication) |
| `~/tmp` | `tmpfs` | — | Auto-mounted `tmpfs` by `20_data.sh` (`CLUB_PROJECT_TMPFS=1`, zero manual `fstab`) |

### Daily Snapshots & Multi-Target Replication (`tasks/backup.sh`)

- Runs daily via `crond` (`03:30`) or manually via `club backup run` (`snap` → `sync` → `purge`).
- **Source retention**: 2–3 days (`CLUB_BACKUP_KEEP_LOCAL=3`).
- **Multi-target**: configured declaratively in `/etc/club/local/backup.targets` (local secondary pool with on-demand `import=<pool>`/`export`, and 1..N remote multi-region SSH targets with independent retention days).
- **Resilient deltas**: per-target 0-byte **ZFS bookmarks** on source prevent local purging from ever breaking remote incrementals; uses compressed send (`-c`) and resumable receive (`-s -F -u -x mountpoint`).
- **Observability**: logs to `/var/log/club/backup.log` (auto-rotated), records target state in `/var/club/backup.state`, and files failures in `/var/club/error/` (`club errors`).

### Project lifecycle (`prod.sh` / `project.sh`)

Projects follow the same `start | stop | restart | status | build` convention:

```sh
CMD="${1:-start}"
case "$CMD" in
    start|stop|restart|status|build) "${CMD}_${2:-all}" ;;
    *) echo "uso: $0 <start|stop|restart|status|build> <service|all>"; exit 1 ;;
esac
```

Environments are versioned entry points (e.g. `prod.sh` under `/home/<proj>/checkout/<subproj>/prod.sh`) that inject variables before sourcing `project.sh`:

```sh
RUN_ARGS="-v /home/app/file:/data -p 8080:8080"
. ./project.sh
```

### Publication

A dedicated `vhosts` project runs **Traefik** for HTTP routing and automatic TLS certificates. Other projects expose external endpoints simply by adding Docker labels with their target domain.
