# ⚗️ desktop — codeclub Lab (lvl 3)

The full-featured laboratory environment used to bootstrap, hack, compile, inspect, and package the system (`x86_64` pure, merged-`/usr`, no `systemd`, no PAM).

Everything in `desktop/` is built around two scripts:
- **`prepare.sh`** — Host-side bootstrap into `desktop/rootfs/`, source pre-fetching, chroot `join`/`quit`, snapshots, and fast ext4 image packing/syncing for QEMU.
- **`install.sh`** — Layered package & recipe manager with **OverlayFS sandboxing (`safe`)**, declarative pruning (`prune.conf`), intentional `/etc` promotion, live `dev`/`patch` trees, and `/var/club/pkg/` manifests.

---

## End-to-End Bootstrap Guide

### 1. Stage 1 — Cross-toolchain & temporary tools (from host)

Compiles the cross-toolchain and minimal tools directly into `desktop/rootfs/` (stamps tracked in `desktop/rootfs/var/club/stage1/*.done`):

```bash
./desktop/prepare.sh tools list     # inspect status
./desktop/prepare.sh tools once     # run/resume pending items
./desktop/prepare.sh tools gcc1     # rebuild a single stage1 item
```

### 2. Pre-fetch sources before entering chroot (from host)

Because the chroot has no TLS/HTTP client until `openssl` → `ca_certificates` → `libpsl` → `curl` are built mid-way through `core`, pre-fetch the required tarballs into `library/tarball/` (shared inside chroot at `/root/club/library/tarball/`):

```bash
./desktop/prepare.sh fetch          # stage2 + core up to curl (default)
./desktop/prepare.sh fetch all      # stage1 + stage2 + entire core
./desktop/install.sh core fetch     # fetch any specific chapter
```

### 3. Stage 2 — Chroot skeleton & temporary tools (inside chroot)

```bash
./desktop/prepare.sh join           # mounts /dev, /proc, /sys, /run, /tmp & repo at /root/club
cd /root/club/desktop
./install.sh stage2 list
./install.sh stage2 once            # installs /etc base (layer 0), gettext, perl, python, texinfo, bison, util-linux & cleans /tools
```

### 4. Core — Self-hosted base system & packages (inside chroot)

Once `core` crosses `openssl` → `ca_certificates` → `libpsl` → `curl`, the chroot becomes self-sufficient for upstream tarballs, PyPI wheels (`pip`), and CDN packages.

```bash
# Recommended: resumable + OverlayFS pruning + saves .tar.gz into library/release/3/package/
./install.sh core once safe

# Unattended (auto-accepts [A] package + install on every recipe)
CLUB_AUTO=1 ./install.sh core once safe

# Inspect & promote optional /etc defaults when ready (e.g. sudo, openssl, e2fsprogs)
./install.sh etc
./install.sh etc promote sudo
```

### 5. Boot Milestone, QEMU & Snapshot Base

Install the `boot` chapter (PR-200 `/etc/club` init + `/sbin/init`, `dbus`, `acpid`, `iproute2`, `dhcpcd`, `chrony`, `openssh`, `club-*` tools) so the rootfs is bootable:

```bash
# Inside chroot:
CLUB_AUTO=1 ./install.sh boot once safe
./install.sh etc promote sudo openssh dhcpcd

# Back on host:
./desktop/test.sh rootfs            # syncs delta rootfs -> sys.img (<1s via rsync) and boots QEMU
./desktop/prepare.sh snapshot       # exports base to library/release/3/base/
./desktop/prepare.sh snapshot /tmp/checkpoint.tar.gz   # or save a tarball checkpoint
```

---

## `install.sh` Modes & Batch Reference

### Chapter actions (`./install.sh <chapter> <action> [mode]`)

| Command | Mode | OverlayFS & Prune | Saves to `release/3/package/` | Resumable (skips done) |
| :--- | :--- | :---: | :---: | :---: |
| `<cap> list` | — | — | — | — |
| `<cap> fetch [until]` | `fetch` | — | — (downloads to `library/tarball/`) | ✅ (skips cached) |
| `<cap> once` | `direct` | ❌ | ❌ (installs straight to `/`) | ✅ |
| `<cap> all` | `safe` | ✅ | ✅ (on `[A]` / `[P]`) | ❌ (rebuilds all) |
| **`<cap> once safe`** | **`safe`** | **✅** | **✅ (on `[A]` / `[P]`)** | **✅** |
| **`CLUB_AUTO=1 <cap> once safe`** | **`safe` (auto)** | **✅** | **✅ (unattended `[A]`)** | **✅** |

### Single-package modes (`./install.sh <chapter> <pkg> [mode]`)

| Mode | What it does |
| :--- | :--- |
| `safe` *(default)* | Compiles in OverlayFS, prunes via `prune.conf` + `clean_<pkg>()`, shows layer summary and opens `[A]ll / [P]ackage / [U]pload / [I]nstall / [L]ist / [S]hell / [O]mit`. |
| `direct` | Compiles and installs straight into `$odir`, records stamp (`.done` or `/var/club/pkg/<pkg>.ver`) and runs `ldconfig`. |
| `once` | Same as `direct`, skips if already installed. |
| `unsafe` | Raw build/install without stamps (used internally inside the OverlayFS chroot). |
| `package [ver]` | Installs a prebuilt tarball from `library/release/3/package/<pkg>/` or remote CDN (`CLUB_PREFER_CDN=1`). |
| `fetch` | Downloads upstream tarball / clones git cache into `library/tarball/` without extracting. |
| `obtain` | Downloads and extracts sources into `/tmp/club/src/<pkg>`. |
| `dev` | Unpacks upstream into `library/develop/<pkg>` with an initial git commit so you can edit live. |
| `patch` | Diffs `library/develop/<pkg>` against `HEAD` and writes `library/release/patch/<pkg>.patch` (auto-applied on future builds). |
| `clean` | Removes `/tmp/club/src/<pkg>`, `/tmp/club/build/<pkg>` and OverlayFS layers. |

### Package & `/etc` inspection

```bash
./install.sh list                      # all chapters in layer order ([✅] installed, [🛠️] develop/)
./install.sh pkg                       # list installed packages in /var/club/pkg/
./install.sh pkg files curl            # show every file installed by curl
./install.sh pkg remove curl           # cleanly uninstall using recorded manifest + ldconfig
./install.sh etc                       # audit package config defaults in /usr/share/etc/
./install.sh etc openssl               # compare /usr/share/etc/openssl against /etc
./install.sh etc promote openssl       # interactive diff-based promotion into /etc
```

### Useful environment knobs

| Variable | Default | Purpose |
| :--- | :--- | :--- |
| `CLUB_AUTO` / `CLUB_AUTO_ACTION` | `0` / `a` | Skip interactive prompts in `safe` (`a`=pack+install, `p`=pack only, `i`=install only, `u`=upload) and `package`. |
| `CLUB_JOBS` | `$(nproc)` | Parallel build jobs (`-j`). |
| `CLUB_NO_PRUNE` | `0` | Set `1` to disable `prune.conf` trimming in `safe`. |
| `CLUB_KEEP_ETC` | `0` | Set `1` to keep package `/etc` files directly in `/etc` instead of `/usr/share/etc/<pkg>/`. |
| `CLUB_NO_DEV` / `CLUB_NO_PATCH` | `0` / `0` | Temporarily ignore `library/develop/<pkg>` or `library/release/patch/<pkg>.patch`. |
| `CLUB_WATCH` | `1` | Set `0` (or `CLUB_RAW=1`) to bypass `club-watch` UI and print raw compiler output. |

---

## Milestone Chapters (`desktop/chapter/`)

Each chapter is an **executable milestone** ordered top-to-bottom (`# Libraries` → `# Programs`), so running `./install.sh <chapter> once safe` builds a coherent, self-contained stage with no circular dependencies:

| Chapter | Milestone / Contents |
| :--- | :--- |
| `stage1` | Cross-toolchain & temporary tools built from host into `desktop/rootfs/`. |
| `stage2` | Chroot `/etc` skeleton (`files`), `gettext`, `perl`, `python`, `texinfo`, `bison`, `util_linux`, `finish`. |
| `core` | Self-hosted LFS base (`glibc`, `gcc`, `openssl` → `ca_certificates` → `libpsl` → `curl`, `python`, `meson`/`ninja`, `eudev`, `util_linux`, `e2fsprogs`, `sudo`…). |
| `boot` | **Bootable milestone**: `club_init` (PR-200 `/etc/club` + `/sbin/init`), `dbus`, `acpid`, `pciutils`, `dosfstools`, `iproute2`, `inetutils`, `dhcpcd`, `chrony`, `openssh`, `wget`, `club_{diag,watch,term}`. |
| `dev` | Core libraries (`pcre2`, `icu`, `libxml2`, `sqlite`, `libuv`, `libarchive`, `libusb`…) + everyday tools (`git`, `cmake`, `yasm`, `nasm`, `lua`). |
| `xorg` | Acyclic graphics & display stack: imaging/fonts/input → X11 client libs → Cairo/DRM/LLVM/SPIR-V/VAAPI/Mesa/Epoxy → Xorg apps, fonts & `xorg_server` (`fbdev` + `libinput`). |
| `media` | Audio (`alsa_*`, `pulseaudio`, `flac`, `libsndfile`), codecs (`vorbis`, `opus`, `lame`, `aom`, `dav1d`, `vpx`, `x264`, `x265`, `libass`), `ffmpeg`, `sdl2`/`sdl3`, `imlib2`. |
| `gui` | `glib`/`gtk3`/XFCE libs + lightweight desktop apps (`jwm`, `picom`, `xterm`, `thunar`, `geany`, `conky`, `yad`, `ImageMagick`). |
| `server` | Server Edition dependencies (`libmnl`, `libnftnl`, `nftables`, `iptables`, `bridge_utils`, `fuse`, `zfs`) + optional `/opt` web stack (`nginx`, `php`, `memcached`). |
| `hw` *(pick)* | Machine-specific: bootloaders (`grub`, `efivar`, `efibootmgr`, `syslinux`), WiFi (`libnl`, `iw`, `wpa_supplicant`), Mac/Intel sensors & drivers (`lm_sensors`, `mbpfan`, `powertop`, `xf86_video_intel`, `synaptics`), smartcards/tracing. |
| `extra` *(pick)* | Heavy/optional labs: `rustc`/`cargo_c`/`librsvg`/`wezterm`, `mingw_w64`/`wine`, `virglrenderer`/`qemu`, `libtirpc`/`libnsl`, `links`, `xmms`. |

### Intentional `/etc` (4-layer ownership)

See [library/etc/base/README.md](../library/etc/base/README.md) for full details and UID/GID conventions:

1. **Layer 0 (`library/etc/base/` → `stage2/files`)**: minimal POSIX skeleton (`passwd`, `group`, `shadow`, `nsswitch.conf`, `hosts`, `resolv.conf`, `ld.so.conf`, `profile`, `os-release`).
2. **Layer 1 (`KEEP_ETC_PKGS` in `prune.conf`)**: runtime-essential `/etc` data kept directly in `/etc` (`iana_etc`, `glibc`, `locale`, `shadow`, `ca_certificates`, `eudev`, `club_init`).
3. **Layer 2 (`/usr/share/etc/<pkg>/`)**: all other package configs are parked outside `/etc` and promoted explicitly via `install.sh etc promote <pkg>`.
4. **Layer 3 (`/etc/club/` + `/etc/club/local/`)**: unified PR-200 boot/init config and per-machine overrides.

---

## Writing Recipes (`desktop/macro.sh`)

Every recipe is a Bash function named `ins_<pkg>()` in `desktop/chapter/<chapter>.sh`. `desktop/macro.sh` auto-detects **Meson → Autotools (`./configure`) → CMake (Ninja) → Python PEP 517 → Cargo → plain Makefile**.

```bash
# Standard autotools / meson / cmake (auto-detected)
ins_foo() {
    at_desc "Short human note shown in metadata"
    at https://example.org/foo-1.2.3.tar.xz &&
    oa --disable-static
}

# GNU mirror shorthand + GCC 15/16 C17 compatibility helper
ins_bar() {
    at_gnu bar 4.2 && c17 oa
}

# Plain Makefile or local tree in library/develop/
ins_club_diag() {
    at_local club-diag 0.1.0 &&
    mk PREFIX=/usr
}

# Optional per-package prune hook (runs in OverlayFS safe mode)
clean_foo() {
    local upper="$1"
    rm -rf "$upper/usr/share/foo/unused"
}
```

### Macro cheat-sheet

| Category | Macros |
| :--- | :--- |
| **Sources** | `at <url\|git\|local> [ver] [ext] [dir]` · `at_gnu [pkg] <ver> [ext]` · `at_git <url> [ref]` · `at_local <path> [ver]` · `ato ...` (`at && o`) |
| **Universal** | `o` (obtain) · `cf` (autodetect configure) · `mo` (build) · `mi` (install) · `oa` (`o+cf+mo+mi`) · `ca` (`cf+mo+mi`) · `oc` (`o+cf`) |
| **Explicit** | `cm` / `cmc` (CMake+Ninja) · `ms` / `msc` (Meson+Ninja) · `mk` (plain Makefile) · `py` / `pipb` / `pipi` (Python) · `cg` (Cargo) |
| **Helpers** | `c17 <cmd>` (`-std=gnu17` wrapper) · `wbd` (clean/create build dir) · `bd` (`cd` build/src) · `di [pkg]` (cleanup) |

---

## Kernels & QEMU Testing

```bash
# Multi-profile kernels (decoupled from CLUB_LVL, stored in library/release/kernel/)
./desktop/kernel.sh list
./desktop/kernel.sh conf    mac        # menuconfig using library/kernel/.config-linux-club-mac
./desktop/kernel.sh save    mac        # persist .config back to repo
./desktop/kernel.sh make    mac        # compile bzImage + modules
./desktop/kernel.sh install mac        # install into release/kernel/

# Disk image & QEMU iteration
./desktop/prepare.sh disk-pack         # build desktop/sys.img from rootfs (mkfs.ext4 -d, no loop)
./desktop/prepare.sh disk-sync         # incremental rsync delta rootfs -> sys.img (<1s)
./desktop/test.sh rootfs               # disk-sync + boot QEMU with kernel
./desktop/prepare.sh flash /dev/sdX    # write sys.img to physical disk
```
