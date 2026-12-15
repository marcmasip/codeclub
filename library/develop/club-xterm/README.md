<p align="center">
  <img src="logo.png" alt="club-xterm" width="140">
</p>

<h1 align="center">club-xterm</h1>

<p align="center">
  A lightweight GPU-accelerated X11 terminal in pure C11 — EGL / OpenGL ES 3.0, &lt;200 KB, builds in &lt;1 second.<br>
  <em>“Understanding over abstraction · Intent over excess”</em>
</p>

<p align="center">
  <img src="../../media/club-xterm-helpnice.png" alt="club-xterm running --helpnice over the procedural grid shader with an Alt+Drag rectangular selection frame, live counter tab, and GPU HUD context menu open" width="760" />
</p>

---

## Why build yet another terminal?

Because opening a shell shouldn't feel like booting a browser engine.

Modern GPU terminals do a lot right, yet a simple shell often ends up pulling in tens of megabytes of binary, dozens of shared libraries, multi-minute rebuilds, and a hefty chunk of RAM per window just to render monospaced text over a living backdrop.

**`club-xterm`** is a modest sidequest in the opposite direction: strip away every layer that doesn't earn its keep, push the grid straight to OpenGL ES 3.0, and keep the codebase small enough to read in an afternoon and recompile in **under a second** (`<200 KB` binary linking only `libX11`, `libEGL`, `libGLESv2`, and `libm`).

---

## Why it's fast

Four deliberate shortcuts that cover daily terminal work at a fraction of the usual complexity:

1. **Single-Draw-Call Cell-Grid Shader (`GL_RGBA32UI`)**  
   No vertex buffers, no quad tessellation, and no geometry rebuilds on resize. Only dirty rows re-upload via `glTexSubImage2D`, the cursor is driven directly by uniforms, and one scissored fullscreen fragment shader fetches exact glyphs via integer `texelFetch` — early-discarding empty cells while compositing Bold, Italic, Undercurl, Overline, Blink, and color emojis in a single pass.

2. **Offline-Baked Font & Emoji Atlases (`.catlas` v2)**  
   Font shaping doesn't need to happen on every frame. Bake a monospace font once — via the CLI baker or straight in a browser (`tools/bake_font.html`) — into a binary `.catlas` with Regular, Bold, Italic, and 1,273 full-color Noto emojis. At runtime `club-xterm` simply `mmap()`s and uploads it to VRAM in `<1 ms`, with zero FreeType, HarfBuzz, or Fontconfig linked.

3. **Shared-VRAM Auto-Daemon**  
   The first instance opens a Unix socket (`$XDG_RUNTIME_DIR/club-xterm-<DISPLAY>.sock`) with a single `EGLContext`. Every subsequent launch forwards its flags in `~2 ms` and exits; all windows share one `poll()` loop, the same font atlases, and a ref-counted backdrop cache in VRAM. Close the last window and the daemon cleans up and exits (`--standalone` isolates a process whenever needed).

4. **Lazy Rendering & Idle Discipline**  
   Smooth procedural shaders (`nebula`, `aurora`) render into a cached low-res FBO (9×–16× fewer shaded pixels) and hardware-blit with `GL_LINEAR`. Solid backdrops skip shaders altogether (`glClear`), Pass 3 skips when no HUD is visible, the cursor settles after idle, and unfocused windows drop to **0% CPU/GPU**.

---

## Presentation & Functional Effects

Visuals are treated as part of a pleasant workspace rather than bolted-on noise, split between living backdrops and lightweight HUD feedback batched into Pass 3 with zero extra draw calls:

- **Procedural Shaders & Custom GLSL**: 4 built-in backdrops (`shader:nebula`, `shader:aurora`, `shader:grid`, `shader:matrix`) plus any custom `.glsl` file, with live dim control (`Ctrl+Shift+[` / `]`), compositor opacity, and optional parallax.
- **Self-Contained Streaming GIF Engine**: built-in GIF87a/89a LZW decoder with zero external image libraries. Compact GIFs upload to a `GL_TEXTURE_2D_ARRAY` for zero-CPU playback, while long or HD GIFs automatically switch to single-texture streaming (`~2 MB` VRAM regardless of frame count).
- **Precision Selection HUD**: character, word, logical wrapped-line, and `Alt+Drag` rectangular selections are framed with corner L-brackets and a live counter tab (`RECT 2x43 | 79 ch`, `WORD`, `LINE`).
- **Silent Visual Cues**: a brief glowing rim replaces the jarring terminal bell, a minimal scrollbar fades in with a `+N LINES` pill when browsing history, and unobtrusive toasts confirm live adjustments.
- **Tactile & Retro FX**: subtle GPU typing sparks (on by default, toggleable), optional post-FX presets (`subtle`, `full`, `crt` scanlines with cell phosphor decay), and custom taskbar icons (`logo.png` or any emoji from the atlas via `--icon 🐳` / `🦜`).

---

## Practical Features

- **Typography & Styling**: Hack Regular/Bold/Italic + 1,273 color emojis, perceptual sRGB stem-darkening, live crisp zoom (`12 / 14 / 15 / 16 / 18 px`), full SGR attributes (including LSP undercurl `4:3`, double underline, overline, dim, smooth blink), and `DECSCUSR` dynamic cursor shapes.
- **Native GPU Context Menu**: opens on right-click in `<0.5 ms` with automatic `[Key]` mnemonics derived from each item name — zero GTK or Qt.
- **Clipboard & Links**: full X11 `CLIPBOARD` + `PRIMARY` with `INCR` for large pastes without truncation, Bracketed Paste, `OSC 52` (copy straight from `tmux`/`neovim`/`ssh`), and `Ctrl+Left-Click` URL opening.
- **Scrollback & Terminal Apps**: 10,000-line ring buffer that stays pinned while reading logs, incremental case-insensitive search (`Ctrl+Shift+F`), SGR mouse reporting with `Shift+Mouse` bypass for `tmux`/`vim`, and Kitty keyboard protocol support.

---

## Quick Start

```bash
# 1. Build the <200 KB binary (< 1 second)
make

# 2. Bake the 5-size Hack + 1,273 color-emoji atlas pack (12/14/15/16/18 px)
make atlas

# 3. View the full-color overview right in your terminal
./club-xterm --helpnice

# 4. Launch
./club-xterm
```

### Launch examples

```bash
# Animated GIF backdrop with comfortable dimming (~2 MB VRAM streaming)
club-xterm --bg /usr/share/club/backgrounds-term/molino.gif --dim 0.72

# Shared-VRAM sibling window with aurora shader + Docker whale taskbar icon
club-xterm --bg shader:aurora --icon 🐳 --title "Docker"

# Retro CRT preset + Matrix rain + parrot taskbar icon
club-xterm --bg shader:matrix --fx crt --icon 🦜 --dim 0.65
```

---

## Controls & Hotkeys

| Shortcut | Action |
| :--- | :--- |
| **Right-Click** | Open GPU HUD context menu (press the underlined `[Key]` to fire) |
| **`Ctrl+Shift+C` / `V`** | Copy / Paste (`CLIPBOARD` + Bracketed Paste) |
| **`Ctrl+Shift+F`** | Incremental search across 10,000 lines of scrollback (`Enter` / `Shift+Enter` / `Esc`) |
| **`Ctrl+Shift+N`** | Open new sibling window (same CWD, shared EGL/VRAM) |
| **`Ctrl+Shift+B`** | Cycle built-in GLSL shaders (`nebula` / `aurora` / `grid` / `matrix` / `none`) |
| **`Ctrl+Shift+[` / `]`** | Darken / brighten background dim (`--dim`) live |
| **`Ctrl+Shift+X`** | Cycle visual FX preset (`off` / `subtle` / `full` / `crt`) |
| **`Ctrl++` / `Ctrl+-` / `Ctrl+0`** | Live crisp font zoom (`12 / 14 / 15 / 16 / 18 px`) — also `Ctrl+Wheel` |
| **`Ctrl+Left-Click`** | Open URL under cursor (`xdg-open`) |
| **`Alt+Drag`** | Rectangular block selection |
| **Double / Triple Click** | Select word / full logical wrapped line |
| **`Shift+Mouse`** | Bypass app mouse capture inside `tmux` / `vim` / `btop` |
| **`Shift+PgUp` / `PgDn`** | Scroll history half-page |

---

## Configuration

Three simple layers, each overriding the previous:

1. **Compile-time (`src/config.h`)**: clean C constants (`make` rebuilds in `<1 s`).
2. **User file (`~/.config/club-xterm/config`)**: minimal `key = value` parser, zero TOML/JSON/Lua dependencies:
   ```ini
   bg = shader:nebula
   dim = 0.62
   opacity = 0.94
   bg_pause_unfocused = true
   fx = off
   particles = true
   icon = logo
   ```
3. **CLI flags**: override any setting per window (run `club-xterm --help` for the full list).

---

## Baking Custom Atlases & Icons

- **CLI (uses FreeType + Cairo offline only)**:
  ```bash
  ./tools/club-atlas-bake --font /path/to/MyMono.ttf --bold /path/to/MyMono-Bold.ttf --size 15 -o ~/.config/club-xterm/default.catlas
  ```
- **Browser (zero toolchain needed)**: open `tools/bake_font.html` in any browser, pick a font, size, and emojis, preview the mockup, and download your `.catlas`.
- **Custom Window Icon**: drop a PNG as `logo.png` and run `make icon && make`.

---

## Part of `codeclub`

Built as the native X11 companion to `club-term` inside [codeclub](../../../README.md). Install as a package with:

```bash
./desktop/install.sh gui club_xterm
```
