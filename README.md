<p align="center">
  <img src="library/media/logo-stack-photo.png" alt="codeclub emblem" width="240" />
</p>

<h1 align="center">codeclub 🐧</h1>

<p align="center">
  <em>Just enough operating system: understanding over abstraction, intent over excess.</em> 🕊️
</p>

---

A personal Linux experiment inspired by *Linux From Scratch* and minimalist systems such as *Tiny Core Linux*.

An attempt to build **just enough operating system** to support modest desktop, server, and discrete hardware setups, where every component is visible, sourced, and open to exploration.

> **Public mirror & notebook:** This repository is a personal technical notebook mirrored publicly for occasional demos and reference. It is not looking to build a community or pitch a universal distribution. It is an open log of the expedition to understand how the pieces of an open system actually fit together (currently **lvl 3**, pure `x86_64`, merged-`/usr`, no `systemd`, no PAM).

---

## Components

| Component | Role | Entry point |
| :--- | :--- | :--- |
| ⚗️ **[Desktop](desktop/README.md)** | Full build lab: milestone chapters (`stage1` → `stage2` → `core` → `boot` → `dev` → `xorg`/`media`/`gui` + `server`/`hw`/`extra`), OverlayFS packaging, kernels, and QEMU testing. | `desktop/prepare.sh`, `desktop/install.sh` |
| 🌐 **[Server Edition](server/README.md)** | Minimal bare-metal host for containers & services: binary-picked from Desktop (`BusyBox`, `ZFS`, `Git`, `Docker`) with ZFS datasets, A/B slots, and PR-200 lifecycle. | `server/build.sh`, `server/test.sh` |
| 🔌 **`library/etc/club/`** | Unified POSIX `/bin/sh` init system (**PR-200**): ordered boot, daemon supervision, runtime observability (`/run/club` + `/var/club`), native `logrotate`, and `/sbin/club` CLI. | `library/etc/club/init`, `/sbin/club` |
| 🛠️ **`library/develop/`** | Live workbench for homegrown C utilities (`club-diag`, `club-term`, `club-xterm`, `club-watch`) and temporary source forks turned into reusable patches. | `library/develop/` |
| 📦 **`library/release/`** | Structured public release tree holding base snapshots, versioned packages, prebuilt kernels, and patches, ready to consume locally or serve statically. | `library/release/3/{base,package}` |

---

## Principles

- **Peaceful anarchy in practice:** stay minimalist and shape the system around the actual job it needs to do. Strip away generic assumptions, optimize for discrete targets, and keep every moving part small enough to read in one sitting.
- **Pre-tuned hardware, profiled systems:** keep *kernel + drivers* precomputed per device (Desktop, Server, Mac, Pi) and pair them with a userspace tailored to the role, instead of shipping one bloated image trying to guess every machine.
- **"The cutest package manager" (OverlayFS):** packaging stays almost disarmingly simple and versatile. Recipes stay short (`at <url> && oa`) without forcing `DESTDIR` across every build system; builds run in an ephemeral OverlayFS layer, get pruned declaratively, can be inspected live (`[L]ist` / `[S]hell`), and emit clean versioned tarballs.
- **Living lab workflow:** any package can be forked into `library/develop/<pkg>`, hacked live, built straight through `install.sh`, and exported back as a clean patch in `library/release/patch/`.

---

## Highlights & New Subprojects

### `club-xterm`: A ~156 KB GPU X11 Terminal

Opening a shell shouldn't feel like booting a browser engine. Built as the native X11 companion to `club-term`, [`club-xterm`](library/develop/club-xterm/README.md) strips away every layer that doesn't earn its keep, pushes the grid straight to OpenGL ES 3.0, and stays small enough to read in an afternoon and recompile in **under a second**:

- **Pure C11, minimal runtime deps:** ~156 KB binary linking only `libX11`, `libEGL`, `libGLESv2`, and `libm` (zero GTK, Qt, FreeType, or HarfBuzz at runtime)
- **3 GPU draw calls per frame:** a single-call `GL_RGBA32UI` cell-grid fragment shader renders text, Bold, Italic, Undercurl, Overline, and 1,273 color emojis from offline-baked `.catlas` textures, with partial dirty-row uploads, uniform-driven cursor, cached low-res shader FBOs, and zero-CPU/GPU unfocused pause
- **Shared-VRAM auto-daemon:** one process and one `EGLContext` serve every window (`~2 ms` sibling handoff), sharing font atlases and ref-counted backgrounds
- **Procedural GLSL & streaming GIF backdrops + native GPU HUD:** 4 built-in shaders (`nebula`, `aurora`, `grid`, `matrix`), long GIFs streamed in ~2 MB VRAM, precision selection frames with a live counter tab (char / word / line / `Alt+Drag` block), and a right-click HUD menu with automatic mnemonic shortcuts

<p align="center">
  <img src="library/media/club-xterm-helpnice.png" alt="club-xterm running --helpnice over the procedural grid shader with an Alt+Drag rectangular selection frame, live counter tab, and GPU HUD context menu open" width="760" />
</p>

---

### PR-200: The Joke Hits the Bare Metal

**Procedure Nº 200** is a native service orchestrator fully defined and implemented by five lines of POSIX shell:

<p align="center">
  <img src="library/media/pr200.jpg" alt="PR-200 five-line orchestrator" width="760" />
</p>

```sh
CMD="${1:-start}"
case "$CMD" in
    start|stop|restart|status|build) "${CMD}_${2:-all}" ;;
    *) echo "usage: $0 <start|stop|restart|status|build> <service|all>"; exit 1 ;;
esac
```

It looks like a joke. Yet, despite its obvious limits, it holds up on real hardware. Implicit methods specialized for each unit are parameterized so entry points simply supply context and invoke the action. Originally born for hosted projects, the exact same convention ended up running the server's entire boot sequence, supervised services, and maintenance tasks.

---

### `club-diag`: DIY Diagnostics & Observability

Aligning the whole stack from kernel to init unlocks a few shameless *"cheap shots"*: real KPIs without heavy agents, daemons, or enterprise ceremony.

[`club-diag`](library/develop/club-diag/) is a single zero-dependency C11 binary reading straight from the kernel and `/run/club`:
- Fast pre-flight snapshots during boot (`--env`, `<5ms` with `--fast`)
- Live cgroup2 service & process view (`--top`) alongside CPU, thermal, and RAPL telemetry
- Dense crash context embedded straight into `/var/club/error/*.report` (`--compact`)
- Historical `min / avg / p95 / max` reports from flat `logfmt` metrics (`--report`)

---

### `club-term`: From Boot Aesthetics to an Embedded UI Base

What began as a whim to stylize boot screens quietly grew into an application with far more potential than expected.

[`club-term`](library/develop/club-term/) is a C11 terminal projected straight onto the Linux framebuffer (`/dev/fb0`, with an optional SDL2 backend for desktop iteration) featuring:
- Custom drawing primitives, retro HUD, floating panels, and live telemetry fed by `club-diag`
- Interactive accessories and clean fallbacks capable of rendering completely arbitrary widgets
- **Zero Xorg required:** an ideal starting point for lightweight, custom graphical interfaces on embedded systems, with natural synergy alongside **`club-pi`** home automation (custom dashboards and touchscreens on Raspberry Pi directly over framebuffer)

<p align="center">
  <img src="library/media/club-term-20261210-200935.png" alt="club-diag live report and KPIs" width="760" />
</p>

<p align="center">
  <img src="library/media/club-term-20261210-200757.png" alt="club-term running on framebuffer" width="760" />
</p>

> *No, I didn't forget typing particle effects.*

---

## Accept the Challenge: Map & Quick Flow

Curious enough to explore or build it from scratch? Here is how the repository is laid out and the shortest path from a host machine to a running Desktop rootfs or bare-metal Server image.

<details>
<summary><strong>Repository Map</strong> (click to expand)</summary>

```text
conf.sh                    # Global paths & level config (CLUB_LVL=3, clib, rdir, pdir, fdir, kdir, kcdir, patchdir)
desktop/
├── prepare.sh             # Stage 1 host tooling, fetch, chroot join/quit, snapshot, disk-*
├── install.sh             # Layered package manager (OverlayFS safe, pkg, etc, dev, patch, fetch)
├── macro.sh               # Build DSL (autodetect Meson/Autotools/CMake/Python/Cargo/Make)
├── prune.conf             # Declarative OverlayFS pruning & Layer-1 KEEP_ETC_PKGS
├── chapter/               # Milestone chapters (stage1, stage2, core, boot, dev, xorg, media, gui, server, hw, extra)
├── kernel.sh              # Multi-profile kernel builder (library/kernel/.config-linux-club-*)
└── test.sh                # QEMU launcher (rootfs | image | disk | usb)
server/
├── build.sh               # Iron server builder (host | minimal | check | pick | <piece>)
├── picks.sh               # Flat ELF + dependency selectors into server/rootfs/
├── disk.sh                # Rootfs packing, sync, loop mount, chroot & flash
└── test.sh                # Server QEMU test harness (rootfs | image | ab | disk | usb)
library/
├── script/                # Shared bash helpers (show, disk, qemu, binpick)
├── etc/base/              # Layer-0 POSIX /etc templates + UID/GID conventions
├── etc/club/              # Unified PR-200 POSIX init, boot stages, services, tasks & CLI
├── kernel/                # Per-device kernel configs (.config-linux-club-*)
├── firmware/              # Third-party hardware firmware blobs
├── develop/               # Live editable source trees (dev/patch mode + club-* tools + active kernel)
├── tarball/               # Shared source tarball & git mirror cache
└── release/               # Public artifact tree: <lvl>/{base,package}, kernel/ & patch/
```

</details>

```bash
# 1. Cross-toolchain & minimal temporary tools into desktop/rootfs/
./desktop/prepare.sh tools once

# 2. Pre-fetch stage2 + core sources (up to curl) from host into library/tarball/
./desktop/prepare.sh fetch

# 3. Enter chroot (repo mounted at /root/club) and walk the chapters
./desktop/prepare.sh join
cd /root/club/desktop
./install.sh stage2 once
CLUB_AUTO=1 ./install.sh core once safe   # builds, prunes, packages to release/3/package/ & installs
CLUB_AUTO=1 ./install.sh boot once safe   # installs PR-200 /etc/club init, network, SSH & club tools

# 4. Back on host: boot in QEMU, snapshot base, or assemble Server Edition
./desktop/test.sh rootfs
./desktop/prepare.sh snapshot
./server/build.sh host
```

Deep dives: **[desktop/README.md](desktop/README.md)** (build notebook & recipe DSL), **[server/README.md](server/README.md)** (PR-200 init & container host), and **[library/etc/base/README.md](library/etc/base/README.md)** (`/etc` layout criteria).

---

## Review Note & Disclaimer

This recent pass of organization, cleanup, and implementation rigor was worked through with **Google Gemini (Gemini 4 Neon, high reasoning)** via **Antigravity CLI**.

Some say there is no need to mention AI assistance anymore, yet here its depth and practical feedback were genuinely decisive in bringing structure and consistency to the *"peaceful anarchy"*, while still honoring the reality of a personal project built for discrete setups. Treat everything here with reasonable care: reviewed as far as practical, battle-tested on personal hardware, and offered with zero promises.

*Bonus easter egg:* even though the top-level docs are in English, you may find it mildly entertaining to stumble across Spanish comments scattered throughout the scripts and recipes: they happen more often than not. 🙂

---

## Motivation

This project started as a way to step away from increasingly monetized, bloated software ecosystems and return to software that simply does its job, inspired by open tools like *Redmine*, built to work rather than to extract value.

Building a Linux system by hand is a practical way to answer one recurring question:

> *What are all these pieces actually solving?*

This is not a universal distro. It is a personal ecosystem: a controlled, **peaceful anarchy** where experimentation is the rule and the system evolves with you.

**Code exists to solve problems and remain versatile.**
