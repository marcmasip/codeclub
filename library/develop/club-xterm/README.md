<p align="center">
  <img src="logo.png" alt="club-xterm" width="140">
</p>

<h1 align="center">club-xterm</h1>

<p align="center">
  <strong>The Formula 1 of X11 Terminals</strong> — pure C11, EGL/OpenGL ES 3.0, zero bloat, unapologetically fast.<br>
  <em>“Understanding over abstraction · Intent over excess”</em>
</p>

<p align="center">
  <img src="../../media/club-xterm-helpnice.png" alt="club-xterm running --helpnice over the procedural grid shader with an Alt+Drag rectangular selection frame, live counter tab, and GPU HUD context menu open" width="760" />
</p>

---

## Why build yet another terminal?

Because opening a shell shouldn't feel like booting a browser engine.

Modern GPU terminals are nice, right up until you notice a 50 MB binary, 40 shared libraries, a 10-minute Rust rebuild, and 100 MB of RAM per window just to draw monospaced letters on a dark rectangle.

**`club-xterm`** takes the opposite route: strip away every layer that doesn't earn its keep, push the actual work straight to the GPU, and keep the whole thing small enough to read in an afternoon and recompile in **under a second**.

| Metric | Typical modern GPU terminal | **`club-xterm`** |
| :--- | :--- | :--- |
| Binary size | ~40–60 MB | **~156 KB** |
| Build time | minutes (Cargo / CMake) | **< 1 second** (`gcc -O2`) |
| Runtime graphics/UI deps | GTK / Qt / HarfBuzz / Fontconfig / OpenSSL… | **`libX11`, `libEGL`, `libGLESv2`, `libm`** |
| Opening a 2nd window | new process + ~50–100 MB RAM | **~2 ms handoff, shared `EGLContext` & VRAM** |
| Draw calls per frame | dozens / hundreds | **3 draw calls total** |
| 120-frame 960×540 GIF background | ~237 MB VRAM (or slideshows) | **~2.0 MB VRAM** (streaming LZW decoder) |

*(No, it won't render Arabic calligraphy with OpenType contextual ligatures. Yes, it will open before your finger leaves the key.)*

---

## Why is it this fast?

Four deliberate engineering shortcuts that cover 99% of daily terminal life at 1% of the complexity:

1. **Single-Draw-Call Cell-Grid Shader (`GL_RGBA32UI`)**  
   No CPU vertex buffers, no quad tessellation, no geometry rebuilds on resize. Only dirty rows are re-uploaded via `glTexSubImage2D` while the cursor is driven directly by shader uniforms; **one fullscreen fragment shader** computes the cell under each pixel, fetches the exact glyph via integer `texelFetch` (zero UV bleed), and composites Bold, Italic, Undercurl, Blink, Overline, Strikethrough, and Color Emojis in one shot.

2. **Offline-Baked Font & Emoji Atlases (`.catlas` v2)**  
   Font shaping doesn't need to happen on every frame of your life. Bake your favorite monospace font once — via our CLI baker or straight in a web browser (`tools/bake_font.html`) — into a binary `.catlas` containing **Regular, Bold, Italic, and 1,273 full-color Noto emojis** (yes, including the parrot 🦜). At runtime `club-xterm` just `mmap()`s the file and uploads it to the GPU in < 1 ms. Zero FreeType, zero HarfBuzz, zero Fontconfig linked into the terminal.

3. **Auto-Daemon Shared-VRAM Mode**  
   The first `club-xterm` opens a Unix socket (`$XDG_RUNTIME_DIR/club-xterm-<DISPLAY>.sock`) and creates **one `EGLContext`**. Every subsequent `club-xterm` invocation forwards its CLI flags (`--bg`, `--dim`, `--icon`, `--title`, `--cwd`, `-e`…) in **~2 ms** and exits. All windows live in one `poll()` loop sharing the exact same font atlas textures and ref-counted background cache in VRAM. Close the first window and the rest keep running seamlessly; close the last window and the daemon cleans up its socket and exits. *(Pass `--standalone` whenever you want an isolated process.)*

4. **Hybrid Animated GIF & GLSL Background Engine**  
   - **4 built-in procedural GLSL shaders** (`shader:nebula`, `shader:aurora`, `shader:grid`, `shader:matrix`) + load any custom `.glsl` file — smooth shaders render into a cached low-res FBO, and unfocused/idle windows drop to **0% CPU/GPU**.
   - **Self-contained GIF87a/89a LZW decoder** (zero external libs): compact GIFs live in a `GL_TEXTURE_2D_ARRAY` (0% CPU playback), while long/HD GIFs automatically switch to single-texture streaming (~2 MB VRAM for unlimited frames).
   - **GPU typing particles & precision selection HUD** batched right into Pass 3 alongside the menu (0 extra draw calls).

---

## Features (Daily-Driver Grade)

- **Typography & Console Effects**: `Hack` Regular/Bold/Italic + 1,273 color emojis, perceptual sRGB stem-darkening (`--font-gamma` / `--font-boost`), instant crisp per-window zoom (`12 / 14 / 15 / 16 / 18 px`), `SGR` Bold (with bold-is-bright), Dim, Italic, Underline, Double Underline (`4:2`), Curly Undercurl (`4:3` for Neovim LSP), smooth Blink, Reverse, Hidden, Strikethrough, Overline, and `DECSCUSR` dynamic cursor shapes (block / bar / underline for `vim`/`neovim`/`fish`).
- **GPU HUD Context Menu (zero GTK)**: Opens on right-click in < 0.5 ms with **automatic mnemonic shortcut assignment by item name** — press the underlined letter (`C` Copy, `P` Paste, `F` Find, `O` Open URL…) to trigger immediately.
- **Rock-Solid Copy & Paste + Precision Selection HUD**: Full X11 ICCCM `CLIPBOARD` + `PRIMARY` with `UTF8_STRING`, `TARGETS`, **`INCR`** (huge pastes without truncation), **Bracketed Paste**, **`OSC 52`** (copy straight from `tmux`/`neovim`/`ssh`), char / word / logical wrapped-line / `Alt+drag` rectangular block selection framed with corner L-brackets and an attached live counter tab (`RECT 2x43 | 79 ch`, `WORD`, `LINE`, `2L`).
- **Scrollback Discipline**: 10,000-line ring buffer, viewport pin when reading logs (new output won't yank you away), incremental case-insensitive search (`Ctrl+Shift+F`), SGR mouse reporting (`1000/1002/1003/1006`) with universal `Shift+Mouse` bypass for `tmux`/`vim`, Visual Bell rim glow, and custom window icons (`logo.png` by default or `--icon 🦜` / `🐳` / `🔥` straight from the emoji atlas!).

---

## Quick Start

```bash
# 1. Build the ~156 KB binary (< 1 second)
make

# 2. Bake the 5-size Hack + 1,273 color-emoji atlas pack (12/14/15/16/18 px)
make atlas

# 3. See the full-color overview in your terminal
./club-xterm --helpnice

# 4. Launch!
./club-xterm
```

### Fun launch examples

```bash
# Animated GIF background with comfortable dimming (all frames, ~2 MB VRAM)
club-xterm --bg /usr/share/club/backgrounds-term/molino.gif --dim 0.72

# Shared-VRAM sibling window with aurora shader + Docker whale taskbar icon
club-xterm --bg shader:aurora --icon 🐳 --title "Docker"

# Full retro CRT mode + Matrix rain + parrot taskbar icon
club-xterm --bg shader:matrix --fx crt --icon 🦜 --dim 0.65

# Fine-tune font weight live without recompiling
club-xterm --font-gamma 1.42 --font-boost 1.04
```

---

## Controls & Hotkeys

| Shortcut | Action |
| :--- | :--- |
| **Right-Click** | Open GPU HUD context menu (press underlined `[Key]` to fire instantly) |
| **`Ctrl+Shift+C` / `V`** | Copy / Paste (`CLIPBOARD` + Bracketed Paste) |
| **`Ctrl+Shift+F`** | Incremental search across 10,000 lines of scrollback (`Enter` / `Shift+Enter` / `Esc`) |
| **`Ctrl+Shift+N`** | Open new sibling window (same CWD, shared EGL/VRAM) |
| **`Ctrl+Shift+B`** | Cycle built-in GLSL background shaders (`nebula` / `aurora` / `grid` / `matrix` / `none`) |
| **`Ctrl+Shift+[` / `]`** | Darken / brighten background dim (`--dim`) live |
| **`Ctrl+Shift+X`** | Cycle visual FX preset (`off` / `subtle` / `full` / `crt`) |
| **`Ctrl++` / `Ctrl+-` / `Ctrl+0`** | Live crisp font zoom (`12 / 14 / 15 / 16 / 18 px`) — also `Ctrl+Wheel` |
| **`Ctrl+Left-Click`** | Open URL under cursor directly (`xdg-open`) |
| **`Alt+Drag`** | Rectangular block selection |
| **Double / Triple Click** | Select word / full logical wrapped line |
| **`Shift+Mouse`** | Bypass app mouse capture inside `tmux` / `vim` / `btop` |
| **`Shift+PgUp` / `PgDn`** | Scroll history half-page |

---

## Configuration

Three simple layers (each overrides the previous):

1. **Compile-time (`src/config.h`)**: clean C constants (`make` rebuilds in < 1 s).
2. **User file (`~/.config/club-xterm/config`)**: tiny `key = value` parser, zero TOML/JSON/Lua bloat:
   ```ini
   # ~/.config/club-xterm/config
   bg = shader:nebula
   dim = 0.62
   opacity = 0.94
   bg_pause_unfocused = true # pause BG animation when unfocused (0% CPU/GPU)
   bg_idle_ms = 0            # 0 = keep animated BG running while focused (e.g. 8000 to pause after 8s idle)
   cursor_blink = true       # false for steady cursor (auto-settles after 8s idle)
   fx = off                  # off | subtle | full | crt
   particles = true          # GPU typing sparks (on by default)
   font_gamma = 1.42
   font_boost = 1.04
   icon = logo
   ```
3. **CLI flags**: `--bg`, `--dim`, `--icon`, `--atlas`, `--font-gamma`, `--font-boost`, `--fx`, `--particles` / `--no-particles`, `--opacity`, `--parallax`, `--cols`, `--rows`, `--title`, `--cwd`, `--standalone`, `-e <cmd ...>`.

---

## Baking Custom Font Atlases

- **CLI (fastest, uses FreeType + Cairo offline only)**:
  ```bash
  ./tools/club-atlas-bake --font /path/to/MyMono.ttf --bold /path/to/MyMono-Bold.ttf --size 15 -o ~/.config/club-xterm/default.catlas
  ```
- **Browser (zero toolchain needed)**: open `tools/bake_font.html` in any browser, pick a font/size/emojis, check the live mockup preview, and download your `.catlas`.
- **Custom Window Icon**: drop your PNG as `logo.png` and run `make icon && make`.

---

## Part of `codeclub`

Built as the native X11 companion to `club-term` inside [codeclub](../../../README.md). Install as an official package with:

```bash
./desktop/install.sh gui club_xterm
```
